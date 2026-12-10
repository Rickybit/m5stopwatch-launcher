/*
 * Which store, and what the watch keeps in NVS about it: the slot records and the
 * highest catalog serial read from each store. See docs/spec/app-manager.md.
 */
#include "app_slots_internal.h"
#include "appstore_config.h"
#include <hal/utils/settings/settings.h>

#include <mbedtls/sha256.h>
#include <mooncake_log.h>
#include <nvs.h>

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace app_slots {
namespace detail {
namespace {

// The Wi-Fi setup page (esp-wifi-connect, Advanced > Custom OTA URL) stores this; the
// App Manager uses it as the store URL. "?token=..." in it becomes the X-Token header.
constexpr const char* _wifi_nvs_ns   = "wifi";
constexpr const char* _store_url_key = "ota_url";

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

/* NVS key for the highest catalog serial read from this store: "cat" + 8 hex digits of the
 * SHA-256 of its URL (without the token), so that each store keeps its own. */
std::string serial_key(const Store& store)
{
    uint8_t hash[32];
    mbedtls_sha256(reinterpret_cast<const unsigned char*>(store.base.data()), store.base.size(), hash, 0);
    return "cat" + to_hex(hash, 4);
}

}  // namespace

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

/* ---------------------------------------------------------- Slot records ---- */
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
    Settings settings(NvsNamespace, false);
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
    Settings settings(NvsNamespace, true);
    settings.SetString(label, text);
}

void erase_meta(const std::string& label)
{
    Settings settings(NvsNamespace, true);
    settings.EraseKey(label);
}

/* ------------------------------------------------------- Catalog serial ---- */
/* A signed catalog stays valid forever, so a host could send an old one again to bring back
 * a version the store has since deleted. Refuse a signed catalog older than one already read
 * from the same store. Unsigned (LAN) catalogs are not checked: anyone could set their serial. */
bool check_serial(const Store& store, uint32_t serial, std::string& error)
{
    const std::string key = serial_key(store);
    uint32_t seen         = 0;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NvsNamespace, NVS_READWRITE, &nvs);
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
        mclog::tagWarn(Tag, "catalog serial {} is older than {}", serial, seen);
        error = "The store sent an older app list than this watch has already seen. Try again later.";
        return false;
    }
    if (serial > seen) {
        err = nvs_set_u32(nvs, key.c_str(), serial);
        if (err == ESP_OK) {
            err = nvs_commit(nvs);
        }
        if (err != ESP_OK) {  // still safe to show: it is newer than anything seen
            mclog::tagWarn(Tag, "cannot save catalog serial: {}", esp_err_to_name(err));
        }
    }
    nvs_close(nvs);
    return true;
}

}  // namespace detail

/* --------------------------------------------------------------- Public ---- */
bool isStoreConfigured()
{
    return !detail::current_store().base.empty();
}

std::string storeUrl()
{
    return detail::current_store().base;
}

}  // namespace app_slots
