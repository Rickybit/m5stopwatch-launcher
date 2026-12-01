/*
 * App slots and the app store client. See app_slots.h and docs/spec/app-manager.md.
 */
#include "app_slots.h"
#include "appstore_config.h"
#include <hal/utils/settings/settings.h>

#include <ArduinoJson.h>
#include <sdkconfig.h>
#if CONFIG_ESP_HTTP_CLIENT_ENABLE_HTTPS
#include <esp_crt_bundle.h>
#endif
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <nvs.h>
#include <mooncake_log.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>

namespace app_slots {
namespace {

constexpr const char* _tag         = "AppSlots";
constexpr const char* _nvs_ns      = "appslots";
constexpr size_t _catalog_max_size = 64 * 1024;
constexpr size_t _sig_max_size     = 1024;
constexpr int _catalog_format      = 1;  // highest catalog.json "format" this menu reads
constexpr size_t _chunk_size       = 4096;
constexpr int _connect_timeout_ms  = 8000;
constexpr int _max_redirects       = 5;
// The Wi-Fi setup page (esp-wifi-connect, Advanced > Custom OTA URL) stores this; the
// App Manager uses it as the store URL. "?token=..." in it becomes the X-Token header.
constexpr const char* _wifi_nvs_ns  = "wifi";
constexpr const char* _store_url_key = "ota_url";

std::mutex _mutex;
JobState _job;
std::vector<CatalogApp> _catalog;
bool _has_catalog = false;

// Job arguments, owned by the job task while it runs.
struct InstallArgs {
    int slot = 0;
    SlotMeta meta;
};

std::string to_hex(const uint8_t* data, size_t len)
{
    static const char* digits = "0123456789abcdef";
    std::string out(len * 2, '0');
    for (size_t i = 0; i < len; ++i) {
        out[i * 2]     = digits[data[i] >> 4];
        out[i * 2 + 1] = digits[data[i] & 0x0f];
    }
    return out;
}

/* ---------------------------------------------------------------- Store ---- */
struct Store {
    std::string base;   // "https://example.pages.dev" (no trailing slash, no token)
    std::string token;  // X-Token, sent to the store's own host only
    std::string host;
    bool secure       = false;  // https
    bool privateHost  = false;  // a LAN address: plain HTTP and unsigned catalogs are allowed
};

/* "http://user@host:port/path" -> "host" (lower case). */
std::string url_host(const std::string& url)
{
    size_t start = url.find("://");
    start        = start == std::string::npos ? 0 : start + 3;
    size_t end   = url.find_first_of("/?#", start);
    std::string authority = url.substr(start, end == std::string::npos ? std::string::npos : end - start);
    size_t at = authority.rfind('@');
    if (at != std::string::npos) {
        authority = authority.substr(at + 1);
    }
    size_t colon = authority.find(':');
    std::string host = authority.substr(0, colon);
    std::transform(host.begin(), host.end(), host.begin(), [](unsigned char c) { return std::tolower(c); });
    return host;
}

/* 10/8, 172.16/12, 192.168/16, 127/8 and 169.254/16 IPv4 literals. */
bool is_private_host(const std::string& host)
{
    int a = 0, b = 0, c = 0, d = 0;
    char tail = 0;
    if (std::sscanf(host.c_str(), "%d.%d.%d.%d%c", &a, &b, &c, &d, &tail) != 4) {
        return false;
    }
    if (a < 0 || a > 255 || b < 0 || b > 255 || c < 0 || c > 255 || d < 0 || d > 255) {
        return false;
    }
    return a == 10 || a == 127 || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168) ||
           (a == 169 && b == 254);
}

std::string read_store_url_setting()
{
    std::string value;
    nvs_handle_t nvs;
    if (nvs_open(_wifi_nvs_ns, NVS_READONLY, &nvs) != ESP_OK) {
        return value;
    }
    size_t len = 0;
    if (nvs_get_str(nvs, _store_url_key, nullptr, &len) == ESP_OK && len > 1) {
        value.resize(len);
        if (nvs_get_str(nvs, _store_url_key, value.data(), &len) == ESP_OK) {
            value.resize(len - 1);
        } else {
            value.clear();
        }
    }
    nvs_close(nvs);
    return value;
}

std::string trim(const std::string& s)
{
    size_t start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) {
        return "";
    }
    size_t end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
}

/* The store URL from the Wi-Fi setup page wins; otherwise the one built in from .env. */
Store current_store()
{
    Store store;
    std::string url = trim(read_store_url_setting());
    if (!url.empty()) {
        size_t q = url.find('?');
        if (q != std::string::npos) {
            std::string query = url.substr(q + 1);
            url.erase(q);
            size_t pos = 0;
            while (pos <= query.size()) {
                size_t amp       = query.find('&', pos);
                std::string pair = query.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
                if (pair.rfind("token=", 0) == 0) {
                    store.token = pair.substr(6);
                }
                if (amp == std::string::npos) {
                    break;
                }
                pos = amp + 1;
            }
        }
        if (url.find("://") == std::string::npos) {
            url = "https://" + url;
        }
    } else {
        url         = APPSTORE_URL;
        store.token = APPSTORE_TOKEN;
    }
    while (!url.empty() && url.back() == '/') {
        url.pop_back();
    }
    store.base        = url;
    store.host        = url_host(url);
    store.secure      = url.rfind("https://", 0) == 0;
    store.privateHost = is_private_host(store.host);
    return store;
}

std::string join_url(const Store& store, const std::string& path)
{
    if (path.rfind("http://", 0) == 0 || path.rfind("https://", 0) == 0) {
        return path;
    }
    return store.base + (path.empty() || path[0] != '/' ? "/" : "") + path;
}

/* Plain HTTP only inside the LAN: on the Internet anyone on the way could swap the images. */
bool check_transport(const std::string& url, std::string& error)
{
    if (url.rfind("https://", 0) == 0) {
        return true;
    }
    if (url.rfind("http://", 0) == 0 && is_private_host(url_host(url))) {
        return true;
    }
    error = "Plain HTTP is allowed only for a store on the LAN (a 192.168.x.x address). Use https://";
    return false;
}

int count_store_keys()
{
    int n = 0;
    while (APPSTORE_PUBLIC_KEYS[n] != nullptr) {
        ++n;
    }
    return n;
}

/* catalog.sig: an ECDSA P-256 / SHA-256 signature (DER) of catalog.json by one of the
 * store's keys, made by appstore/server.py. */
bool verify_catalog(const std::string& body, const std::string& sig)
{
    uint8_t hash[32];
    if (mbedtls_sha256(reinterpret_cast<const unsigned char*>(body.data()), body.size(), hash, 0) != 0) {
        return false;
    }
    for (int i = 0; APPSTORE_PUBLIC_KEYS[i] != nullptr; ++i) {
        const char* pem = APPSTORE_PUBLIC_KEYS[i];
        mbedtls_pk_context pk;
        mbedtls_pk_init(&pk);
        bool ok = mbedtls_pk_parse_public_key(&pk, reinterpret_cast<const unsigned char*>(pem), std::strlen(pem) + 1) ==
                      0 &&
                  mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, hash, sizeof(hash),
                                    reinterpret_cast<const unsigned char*>(sig.data()), sig.size()) == 0;
        mbedtls_pk_free(&pk);
        if (ok) {
            return true;
        }
    }
    return false;
}

void set_job(JobState::Status status, const std::string& message)
{
    JobState::Kind kind;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _job.status  = status;
        _job.message = message;
        kind         = _job.kind;
    }
    if (status == JobState::Failed) {
        mclog::tagError(_tag, "{} failed: {}", kind == JobState::Catalog ? "app list" : "install", message);
    }
}

void set_progress(uint32_t done)
{
    std::lock_guard<std::mutex> lock(_mutex);
    _job.done = done;
}

/* ----------------------------------------------------------------- NVS ---- */
std::vector<Entry> parse_entries(JsonArrayConst array)
{
    std::vector<Entry> entries;
    for (JsonObjectConst e : array) {
        Entry entry;
        entry.name = e["name"] | "";
        entry.mode = e["mode"] | 0;
        entry.icon = e["icon"] | "";
        if (!entry.name.empty() && entries.size() < static_cast<size_t>(MaxEntries)) {
            entries.push_back(std::move(entry));
        }
    }
    return entries;
}

bool load_meta(const std::string& label, SlotMeta& meta)
{
    Settings settings(_nvs_ns, false);
    std::string text = settings.GetString(label);
    if (text.empty()) {
        return false;
    }
    JsonDocument doc;
    if (deserializeJson(doc, text)) {
        return false;
    }
    meta.id      = doc["id"] | "";
    meta.name    = doc["name"] | "";
    meta.version = doc["version"] | "";
    meta.icon    = doc["icon"] | "";
    meta.url     = doc["url"] | "";
    meta.sha256  = doc["sha256"] | "";
    meta.size    = doc["size"] | 0;
    meta.entries = parse_entries(doc["entries"].as<JsonArrayConst>());
    return !meta.id.empty();
}

void save_meta(const std::string& label, const SlotMeta& meta)
{
    JsonDocument doc;
    doc["id"]      = meta.id;
    doc["name"]    = meta.name;
    doc["version"] = meta.version;
    doc["icon"]    = meta.icon;
    doc["url"]     = meta.url;
    doc["sha256"]  = meta.sha256;
    doc["size"]    = meta.size;
    if (!meta.entries.empty()) {
        JsonArray entries = doc["entries"].to<JsonArray>();
        for (const auto& e : meta.entries) {
            JsonObject o = entries.add<JsonObject>();
            o["name"]    = e.name;
            o["mode"]    = e.mode;
            o["icon"]    = e.icon;
        }
    }
    std::string text;
    serializeJson(doc, text);
    Settings settings(_nvs_ns, true);
    settings.SetString(label, text);
}

void erase_meta(const std::string& label)
{
    Settings settings(_nvs_ns, true);
    settings.EraseKey(label);
}

/* ---------------------------------------------------------------- HTTP ---- */
bool is_redirect(int status)
{
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

/* The token goes to the store's own host only, never to a host a redirect points at. */
void set_token_header(esp_http_client_handle_t client, const Store& store, const std::string& url)
{
    if (!store.token.empty() && url_host(url) == store.host) {
        esp_http_client_set_header(client, "X-Token", store.token.c_str());
    } else {
        esp_http_client_delete_header(client, "X-Token");
    }
}

/* GET with redirects followed (GitHub and some CDNs answer 302). `contentLength` is 0
 * when the answer has no Content-Length (chunked). */
esp_http_client_handle_t open_get(const Store& store, const std::string& url, int64_t& contentLength, int& status,
                                  std::string& error)
{
    if (!check_transport(url, error)) {
        return nullptr;
    }
    esp_http_client_config_t config = {};
    config.url               = url.c_str();
    config.timeout_ms        = _connect_timeout_ms;
    config.buffer_size       = _chunk_size;
    config.buffer_size_tx    = 1024;
#if CONFIG_ESP_HTTP_CLIENT_ENABLE_HTTPS
    config.crt_bundle_attach = esp_crt_bundle_attach;  // used for https URLs only
#else
    if (url.rfind("https://", 0) == 0) {
        error = "https store URLs need CONFIG_ESP_HTTP_CLIENT_ENABLE_HTTPS";
        return nullptr;
    }
#endif

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == nullptr) {
        error = "HTTP client init failed";
        return nullptr;
    }
    set_token_header(client, store, url);
    bool require_https = url.rfind("https://", 0) == 0;
    for (int hop = 0;; ++hop) {
        esp_err_t err = esp_http_client_open(client, 0);
        if (err != ESP_OK) {
            error = std::string("Cannot reach the store (") + esp_err_to_name(err) + ")";
            esp_http_client_cleanup(client);
            return nullptr;
        }
        contentLength = esp_http_client_fetch_headers(client);
        status        = esp_http_client_get_status_code(client);
        if (status <= 0) {
            // No status line: the store took the connection but never answered (hung or stopped).
            error = contentLength == -ESP_ERR_HTTP_EAGAIN
                        ? "The store did not answer within " + std::to_string(_connect_timeout_ms / 1000) + " s"
                        : "The store closed the connection without answering";
            esp_http_client_close(client);
            esp_http_client_cleanup(client);
            return nullptr;
        }
        if (!is_redirect(status)) {
            if (contentLength < 0 || esp_http_client_is_chunked_response(client)) {
                contentLength = 0;
            }
            return client;
        }
        if (hop >= _max_redirects) {
            error = "The store redirected too many times";
            break;
        }
        // Moves to the Location URL; an https page may not send us to plain http.
        err = esp_http_client_set_redirection(client);
        if (err != ESP_OK) {
            error = std::string("The store sent a redirect that cannot be followed (") + esp_err_to_name(err) + ")";
            break;
        }
        esp_http_client_flush_response(client, nullptr);
        char next[512] = {};
        if (esp_http_client_get_url(client, next, sizeof(next)) != ESP_OK) {
            error = "The store redirected to a URL that is too long";
            break;
        }
        if (require_https && std::strncmp(next, "https://", 8) != 0) {
            error = "An HTTPS store may not redirect to plain HTTP";
            break;
        }
        if (!check_transport(next, error)) {
            break;
        }
        if (std::strncmp(next, "https://", 8) == 0) {
            require_https = true;
        }
        set_token_header(client, store, next);
        mclog::tagInfo(_tag, "redirected to {}", url_host(next));
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return nullptr;
}

void close_client(esp_http_client_handle_t client)
{
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
}

/* Reads a whole (small) body. False when it is larger than `limit` or the read fails. */
bool read_body(esp_http_client_handle_t client, std::string& body, size_t limit)
{
    char buf[512];
    while (true) {
        int n = esp_http_client_read(client, buf, sizeof(buf));
        if (n < 0) {
            return false;
        }
        if (n == 0) {
            return true;
        }
        if (body.size() + n > limit) {
            return false;
        }
        body.append(buf, n);
    }
}

std::string http_error(esp_http_client_handle_t client, int status)
{
    std::string body;
    read_body(client, body, 2048);
    JsonDocument doc;
    if (!deserializeJson(doc, body) && doc["error"].is<const char*>()) {
        return "Store: " + std::string(doc["error"].as<const char*>());
    }
    if (status == 401) {
        return "Store refused the token (APPSTORE_TOKEN)";
    }
    return "Store answered HTTP " + std::to_string(status);
}

/* ------------------------------------------------------------- Catalog ---- */
/* `serial` is the time of the store's last change (0 when the catalog has none). */
bool parse_catalog(const std::string& body, std::vector<CatalogApp>& apps, uint32_t& serial, std::string& error)
{
    JsonDocument doc;
    if (deserializeJson(doc, body)) {
        error = "The store sent a catalog that cannot be read";
        return false;
    }
    int format = doc["format"] | 1;
    if (format > _catalog_format) {
        error = "The store's catalog is newer than this menu. Update the menu over USB.";
        return false;
    }
    serial = doc["serial"] | 0u;
    for (JsonObject a : doc["apps"].as<JsonArray>()) {
        CatalogApp app;
        app.id     = a["id"] | "";
        app.name   = a["name"] | "";
        app.icon   = a["icon"] | "";
        app.latest  = a["latest"] | "";
        app.entries = parse_entries(a["entries"].as<JsonArrayConst>());
        for (JsonObject v : a["versions"].as<JsonArray>()) {
            CatalogVersion ver;
            ver.version = v["version"] | "";
            ver.url     = v["url"] | "";
            ver.sha256  = v["sha256"] | "";
            ver.digest  = v["digest"] | "";
            ver.notes   = v["notes"] | "";
            ver.size    = v["size"] | 0;
            if (!ver.version.empty() && !ver.url.empty() && ver.sha256.size() == 64) {
                app.versions.push_back(std::move(ver));
            }
        }
        if (!app.id.empty() && !app.versions.empty()) {
            apps.push_back(std::move(app));
        }
    }
    return true;
}

/* A slot written over USB has no record. If its image is one the store has, record it. */
void match_unknown_slots(const std::vector<CatalogApp>& apps)
{
    for (const auto& slot : list()) {
        if (!slot.hasImage || slot.hasMeta) {
            continue;
        }
        uint8_t digest[32];
        if (esp_partition_get_sha256(slot.partition, digest) != ESP_OK) {
            continue;
        }
        const std::string hex = to_hex(digest, sizeof(digest));
        bool matched          = false;
        for (const auto& app : apps) {
            for (const auto& ver : app.versions) {
                if (ver.digest == hex) {
                    SlotMeta meta{app.id, app.name, ver.version, app.icon, ver.url, ver.sha256, ver.size, app.entries};
                    save_meta(slot.label, meta);
                    mclog::tagInfo(_tag, "{} matches {} {}", slot.label, app.id, ver.version);
                    matched = true;
                    break;
                }
            }
            if (matched) {
                break;
            }
        }
    }
}

/* GET a small file. 404 is returned as a status, not as an error. */
bool fetch_small(const Store& store, const std::string& path, size_t limit, std::string& body, int& status,
                 std::string& error)
{
    int64_t length                  = 0;
    esp_http_client_handle_t client = open_get(store, join_url(store, path), length, status, error);
    if (client == nullptr) {
        return false;
    }
    if (status == 404) {
        close_client(client);
        return true;
    }
    if (status != 200) {
        error = http_error(client, status);
        close_client(client);
        return false;
    }
    bool ok = read_body(client, body, limit);
    close_client(client);
    if (!ok) {
        error = path + " from the store is too large or was cut off";
    }
    return ok;
}

/* catalog.json and its signature. A store on the Internet must sign its catalog with a key
 * built into this menu; a LAN store may leave it unsigned. A LAN store running an older
 * server.py has only /api/apps. */
bool load_catalog(const Store& store, std::string& body, bool& signedCatalog, std::string& error)
{
    signedCatalog = false;
    int status    = 0;
    if (!fetch_small(store, "/catalog.json", _catalog_max_size, body, status, error)) {
        return false;
    }
    if (status == 404) {
        body.clear();
        if (!store.privateHost) {
            error = "The store has no catalog.json";
            return false;
        }
        if (!fetch_small(store, "/api/apps?limit=10", _catalog_max_size, body, status, error)) {
            return false;
        }
        if (status == 404) {
            error = "The store has no catalog";
            return false;
        }
        mclog::tagInfo(_tag, "unsigned catalog from the LAN store (old server.py)");
        return true;
    }

    std::string sig;
    if (!fetch_small(store, "/catalog.sig", _sig_max_size, sig, status, error)) {
        return false;
    }
    if (status == 404 || sig.empty()) {
        if (store.privateHost) {
            mclog::tagInfo(_tag, "unsigned catalog from the LAN store");
            return true;
        }
        error = "The store's catalog is not signed";
        return false;
    }
    if (count_store_keys() == 0) {
        if (store.privateHost) {
            return true;
        }
        error = "This menu was built without the store's key (appstore/store_keys.pem)";
        return false;
    }
    if (!verify_catalog(body, sig)) {
        error = "The catalog's signature does not match this menu's store key";
        return false;
    }
    mclog::tagInfo(_tag, "catalog signature ok");
    signedCatalog = true;
    return true;
}

/* NVS key for the highest catalog serial read from this store: "cat" + 8 hex digits of the
 * SHA-256 of its URL (without the token), so that each store keeps its own. */
std::string serial_key(const Store& store)
{
    uint8_t hash[32];
    mbedtls_sha256(reinterpret_cast<const unsigned char*>(store.base.data()), store.base.size(), hash, 0);
    return "cat" + to_hex(hash, 4);
}

/* A signed catalog stays valid forever, so a host could send an old one again to bring back
 * a version the store has since deleted. Refuse a signed catalog older than one already read
 * from the same store. Unsigned (LAN) catalogs are not checked: anyone could set their serial. */
bool check_serial(const Store& store, uint32_t serial, std::string& error)
{
    const std::string key = serial_key(store);
    uint32_t seen         = 0;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(_nvs_ns, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        error = std::string("Cannot open NVS (") + esp_err_to_name(err) + ")";
        return false;
    }
    err = nvs_get_u32(nvs, key.c_str(), &seen);
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
        nvs_close(nvs);
        error = std::string("Cannot read NVS (") + esp_err_to_name(err) + ")";
        return false;
    }
    if (serial < seen) {
        nvs_close(nvs);
        mclog::tagWarn(_tag, "catalog serial {} is older than {}", serial, seen);
        error = "The store sent an older app list than this watch has already seen. Try again later.";
        return false;
    }
    if (serial > seen) {
        err = nvs_set_u32(nvs, key.c_str(), serial);
        if (err == ESP_OK) {
            err = nvs_commit(nvs);
        }
        if (err != ESP_OK) {  // still safe to show: it is newer than anything seen
            mclog::tagWarn(_tag, "cannot save catalog serial: {}", esp_err_to_name(err));
        }
    }
    nvs_close(nvs);
    return true;
}

/* A task never returns, and vTaskDelete() does not run destructors: the work of a job is
 * in a function of its own, so that its strings and vectors are freed before the task ends. */
void load_catalog_job()
{
    Store store = current_store();
    std::string body;
    std::string error;
    std::vector<CatalogApp> apps;
    bool signedCatalog = false;
    uint32_t serial    = 0;
    if (!load_catalog(store, body, signedCatalog, error) || !parse_catalog(body, apps, serial, error) ||
        (signedCatalog && !check_serial(store, serial, error))) {
        set_job(JobState::Failed, error);
        return;
    }
    match_unknown_slots(apps);
    std::lock_guard<std::mutex> lock(_mutex);
    _catalog     = std::move(apps);
    _has_catalog = true;
    _job.status  = JobState::Done;
    _job.message = "Loaded";
}

void catalog_task(void*)
{
    load_catalog_job();
    vTaskDelete(nullptr);
}

/* ------------------------------------------------------------- Install ---- */
void fail_install(const esp_partition_t* partition, esp_ota_handle_t* ota, const std::string& message)
{
    if (ota != nullptr) {
        esp_ota_abort(*ota);
    }
    // A partly written image would still show a valid header: wipe it. The old app is
    // gone by now too, so say so.
    esp_partition_erase_range(partition, 0, 0x1000);
    set_job(JobState::Failed, message + ". The slot is now empty.");
}

void run_install_job(const InstallArgs* args)
{
    Slot slot;
    if (!get(args->slot, slot)) {
        set_job(JobState::Failed, "No such slot");
        return;
    }
    const SlotMeta& meta = args->meta;
    if (meta.size > slot.capacity) {
        set_job(JobState::Failed, "The app does not fit in this slot");
        return;
    }

    int64_t length = 0;
    int status     = 0;
    std::string error;
    Store store                     = current_store();
    esp_http_client_handle_t client = open_get(store, join_url(store, meta.url), length, status, error);
    if (client == nullptr) {
        set_job(JobState::Failed, error);
        return;
    }
    if (status != 200) {
        error = http_error(client, status);
        close_client(client);
        set_job(JobState::Failed, error);
        return;
    }
    // No Content-Length (chunked): the byte count and the SHA-256 below still decide.
    if (length != 0 && length != static_cast<int64_t>(meta.size)) {
        close_client(client);
        set_job(JobState::Failed, "The store sent a different size than its catalog");
        return;
    }

    const int64_t started = esp_timer_get_time();
    mclog::tagInfo(_tag, "downloading {} {} ({} KB) into {}", meta.id, meta.version, meta.size / 1024, slot.label);

    // From here on the old program is overwritten. Forget its record first, so that
    // a power cut midway does not leave the slot labelled as the old app.
    erase_meta(slot.label);
    set_job(JobState::Running, "Writing " + slot.label);
    esp_ota_handle_t ota = 0;
    esp_err_t err        = esp_ota_begin(slot.partition, OTA_WITH_SEQUENTIAL_WRITES, &ota);
    if (err != ESP_OK) {
        close_client(client);
        fail_install(slot.partition, nullptr, std::string("Cannot open the slot (") + esp_err_to_name(err) + ")");
        return;
    }

    auto* buf = static_cast<char*>(heap_caps_malloc(_chunk_size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);

    uint32_t received = 0;
    uint32_t next_log = 256 * 1024;  // log the pace at 256 KB, then every MB
    bool read_failed  = buf == nullptr;
    int chunks        = 0;
    while (!read_failed && received < meta.size) {
        int n = esp_http_client_read(client, buf, _chunk_size);
        if (n <= 0) {
            read_failed = true;
            break;
        }
        if (received + n > meta.size) {
            read_failed = true;
            break;
        }
        err = esp_ota_write(ota, buf, n);
        if (err != ESP_OK) {
            break;
        }
        mbedtls_sha256_update(&sha, reinterpret_cast<const unsigned char*>(buf), n);
        received += n;
        set_progress(received);
        if (received >= next_log) {
            mclog::tagInfo(_tag, "{} KB after {} ms", received / 1024, (esp_timer_get_time() - started) / 1000);
            next_log = next_log < 1024 * 1024 ? 1024 * 1024 : next_log + 1024 * 1024;
        }
        if (++chunks % 16 == 0) {
            vTaskDelay(1);  // let the idle task run (task watchdog)
        }
    }
    close_client(client);
    heap_caps_free(buf);

    uint8_t hash[32];
    mbedtls_sha256_finish(&sha, hash);
    mbedtls_sha256_free(&sha);

    if (err != ESP_OK) {
        fail_install(slot.partition, &ota, std::string("Flash write failed (") + esp_err_to_name(err) + ")");
    } else if (read_failed || received != meta.size) {
        fail_install(slot.partition, &ota, "Download stopped at " + std::to_string(received / 1024) + " KB");
    } else if (to_hex(hash, sizeof(hash)) != meta.sha256) {
        fail_install(slot.partition, &ota, "SHA-256 does not match the store's");
    } else if ((err = esp_ota_end(ota)) != ESP_OK) {
        // esp_ota_end() checks the image; the handle is freed either way.
        fail_install(slot.partition, nullptr, std::string("The image is not valid (") + esp_err_to_name(err) + ")");
    } else {
        save_meta(slot.label, meta);
        int64_t ms = std::max<int64_t>(1, (esp_timer_get_time() - started) / 1000);
        mclog::tagInfo(_tag, "installed {} {} in {} ({} ms, {} KB/s)", meta.id, meta.version, slot.label, ms,
                       static_cast<uint64_t>(meta.size) * 1000 / 1024 / ms);
        set_job(JobState::Done, "Installed in " + slot.label);
    }
}

void install_task(void* arg)
{
    {
        std::unique_ptr<InstallArgs> args(static_cast<InstallArgs*>(arg));
        run_install_job(args.get());
    }
    vTaskDelete(nullptr);
}

bool start_job(JobState::Kind kind, int slot, uint32_t total, TaskFunction_t fn, void* arg, const char* message)
{
    {
        std::lock_guard<std::mutex> lock(_mutex);
        if (_job.status == JobState::Running) {
            return false;
        }
        _job         = JobState();
        _job.kind    = kind;
        _job.status  = JobState::Running;
        _job.slot    = slot;
        _job.total   = total;
        _job.message = message;
    }
    // Internal RAM stack: the task writes flash, which turns the PSRAM cache off. 16 KB
    // for the TLS handshake and the signature check.
    if (xTaskCreate(fn, "app_slots_job", 16 * 1024, arg, 4, nullptr) != pdPASS) {
        set_job(JobState::Failed, "Out of memory");
        return false;
    }
    return true;
}

}  // namespace

/* -------------------------------------------------------------- Public ---- */
std::string Slot::displayName() const
{
    if (!hasImage) {
        return "";
    }
    if (hasMeta && !meta.name.empty()) {
        return meta.name;
    }
    // Arduino builds all report the core's project name, which says nothing.
    if (!project.empty() && project != "arduino-lib-builder") {
        return project;
    }
    return "App " + std::to_string(index);
}

std::vector<Entry> Slot::launchEntries() const
{
    if (!hasImage) {
        return {};
    }
    if (hasMeta && !meta.entries.empty()) {
        return meta.entries;
    }
    return {Entry{displayName(), 0, hasMeta ? meta.icon : ""}};
}

const CatalogVersion* CatalogApp::find(const std::string& version) const
{
    for (const auto& v : versions) {
        if (v.version == version) {
            return &v;
        }
    }
    return nullptr;
}

bool isStoreConfigured()
{
    return !current_store().base.empty();
}

std::string storeUrl()
{
    return current_store().base;
}

std::vector<Slot> list()
{
    std::vector<Slot> slots;
    const esp_partition_t* running = esp_ota_get_running_partition();
    esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, nullptr);
    for (; it != nullptr; it = esp_partition_next(it)) {
        const esp_partition_t* p = esp_partition_get(it);
        if (p->subtype < ESP_PARTITION_SUBTYPE_APP_OTA_MIN || p->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_MAX ||
            p == running || running == nullptr || p->address == running->address) {
            continue;
        }
        Slot slot;
        slot.index     = p->subtype - ESP_PARTITION_SUBTYPE_APP_OTA_MIN;
        slot.partition = p;
        slot.label     = p->label;
        slot.capacity  = p->size;
        esp_app_desc_t desc;
        slot.hasImage = esp_ota_get_partition_description(p, &desc) == ESP_OK;
        if (slot.hasImage) {
            slot.project = desc.project_name;
            slot.hasMeta = load_meta(slot.label, slot.meta);
        }
        slots.push_back(std::move(slot));
    }
    esp_partition_iterator_release(it);
    std::sort(slots.begin(), slots.end(), [](const Slot& a, const Slot& b) { return a.index < b.index; });
    return slots;
}

bool get(int index, Slot& out)
{
    for (auto& slot : list()) {
        if (slot.index == index) {
            out = std::move(slot);
            return true;
        }
    }
    return false;
}

int pickSlot(const std::vector<Slot>& slots, const CatalogApp& app, uint32_t size)
{
    for (const auto& slot : slots) {
        if (slot.hasMeta && slot.meta.id == app.id && size <= slot.capacity) {
            return slot.index;
        }
    }
    int best          = -1;
    uint32_t best_cap = UINT32_MAX;
    for (const auto& slot : slots) {
        if (!slot.hasImage && size <= slot.capacity && slot.capacity < best_cap) {
            best     = slot.index;
            best_cap = slot.capacity;
        }
    }
    return best;
}

bool launch(int index, uint8_t mode, std::string& error)
{
    Slot slot;
    if (!get(index, slot) || !slot.hasImage) {
        error = "This slot is empty";
        return false;
    }
    // u8, as the voice app reads it with Preferences::getUChar().
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(LaunchNvsNamespace, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_u8(nvs, LaunchNvsKey, mode);
        if (err == ESP_OK) {
            err = nvs_commit(nvs);
        }
        nvs_close(nvs);
    }
    if (err != ESP_OK) {
        error = std::string("Cannot write the launch mode (") + esp_err_to_name(err) + ")";
        return false;
    }
    // Checks the whole image before switching.
    err = esp_ota_set_boot_partition(slot.partition);
    if (err != ESP_OK) {
        error = std::string("Cannot start it (") + esp_err_to_name(err) + ")";
        return false;
    }
    std::string name = slot.displayName();
    for (const auto& entry : slot.launchEntries()) {
        if (entry.mode == mode) {
            name = entry.name;
            break;
        }
    }
    mclog::tagInfo(_tag, "starting {} ({}, mode {})", name, slot.label, mode);
    esp_restart();
    return true;
}

bool remove(int index, std::string& error)
{
    Slot slot;
    if (!get(index, slot)) {
        error = "No such slot";
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(_mutex);
        if (_job.status == JobState::Running && _job.kind == JobState::Install && _job.slot == index) {
            error = "This slot is being installed";
            return false;
        }
    }
    esp_err_t err = esp_partition_erase_range(slot.partition, 0, 0x1000);
    if (err != ESP_OK) {
        error = std::string("Erase failed (") + esp_err_to_name(err) + ")";
        return false;
    }
    erase_meta(slot.label);
    mclog::tagInfo(_tag, "removed {} from {}", slot.displayName(), slot.label);
    return true;
}

bool startCatalogJob()
{
    if (!isStoreConfigured()) {
        std::lock_guard<std::mutex> lock(_mutex);
        _job         = JobState();
        _job.kind    = JobState::Catalog;
        _job.status  = JobState::Failed;
        _job.message = "No store is set";
        return false;
    }
    return start_job(JobState::Catalog, 0, 0, catalog_task, nullptr, "Loading the app list");
}

bool startInstallJob(int slot, const CatalogApp& app, const CatalogVersion& version)
{
    auto* args = new InstallArgs();
    args->slot = slot;
    args->meta = SlotMeta{app.id,  app.name,       version.version, app.icon,
                          version.url, version.sha256, version.size,    app.entries};
    if (!start_job(JobState::Install, slot, version.size, install_task, args, "Connecting")) {
        delete args;
        return false;
    }
    return true;
}

bool startReinstallJob(int slot)
{
    Slot s;
    if (!get(slot, s) || !s.hasMeta || s.meta.url.empty()) {
        return false;
    }
    auto* args = new InstallArgs();
    args->slot = slot;
    args->meta = s.meta;
    if (!start_job(JobState::Install, slot, s.meta.size, install_task, args, "Connecting")) {
        delete args;
        return false;
    }
    return true;
}

JobState jobState()
{
    std::lock_guard<std::mutex> lock(_mutex);
    return _job;
}

std::vector<CatalogApp> catalog()
{
    std::lock_guard<std::mutex> lock(_mutex);
    return _catalog;
}

bool hasCatalog()
{
    std::lock_guard<std::mutex> lock(_mutex);
    return _has_catalog;
}

void clearJob()
{
    std::lock_guard<std::mutex> lock(_mutex);
    if (_job.status != JobState::Running) {
        _job = JobState();
    }
}

}  // namespace app_slots
