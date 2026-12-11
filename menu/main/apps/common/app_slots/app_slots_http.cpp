/*
 * HTTP(S) to the store: transport rules, redirects, the X-Token header and the catalog
 * signature. See docs/spec/app-manager.md (Which store, Loading the app list).
 */
#include "app_slots_internal.h"
#include "appstore_config.h"

#include <sdkconfig.h>
#if CONFIG_ESP_HTTP_CLIENT_ENABLE_HTTPS
#include <esp_crt_bundle.h>
#endif
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <mooncake_log.h>

#include <cstring>

namespace app_slots {
namespace detail {
namespace {

constexpr int _connect_timeout_ms = 8000;
constexpr int _max_redirects      = 5;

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

}  // namespace

/* GitHub and some CDNs answer 302: redirects are followed, an https URL never to plain http. */
esp_http_client_handle_t open_get(const Store& store, const std::string& url, int64_t& contentLength, int& status,
                                  std::string& error)
{
    if (!check_transport(url, error)) {
        return nullptr;
    }
    esp_http_client_config_t config = {};
    config.url               = url.c_str();
    config.timeout_ms        = _connect_timeout_ms;
    config.buffer_size       = ChunkSize;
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
        mclog::tagInfo(Tag, "redirected to {}", url_host(next));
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

bool fetch_small(const Store& store, const std::string& path, size_t limit, std::string& body, int& status,
                 std::string& error)
{
    int64_t length = 0;
    HttpClient client(open_get(store, join_url(store, path), length, status, error));
    if (!client) {
        return false;
    }
    if (status == 404) {
        return true;
    }
    if (status != 200) {
        error = http_error(client.get(), status);
        return false;
    }
    if (!read_body(client.get(), body, limit)) {
        error = path + " from the store is too large or was cut off";
        return false;
    }
    return true;
}

/* ------------------------------------------------------------ Signature ---- */
int count_store_keys()
{
    int n = 0;
    while (APPSTORE_PUBLIC_KEYS[n] != nullptr) {
        ++n;
    }
    return n;
}

const char* store_key_id(int index)
{
    static_assert(sizeof(APPSTORE_PUBLIC_KEY_IDS) == sizeof(APPSTORE_PUBLIC_KEYS),
                  "appstore_config.h: one id per key (scripts/env_config.py)");
    return index >= 0 && index < count_store_keys() ? APPSTORE_PUBLIC_KEY_IDS[index] : "";
}

/* catalog.sig: an ECDSA P-256 / SHA-256 signature (DER) of catalog.json by one of the
 * store's keys, made by appstore/server.py. */
int verify_catalog(const std::string& body, const std::string& sig)
{
    uint8_t hash[32];
    if (mbedtls_sha256(reinterpret_cast<const unsigned char*>(body.data()), body.size(), hash, 0) != 0) {
        return -1;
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
            return i;
        }
    }
    return -1;
}

const char* menu_version()
{
    return MENU_VERSION;
}

uint32_t menu_build()
{
    return MENU_BUILD;
}

}  // namespace detail
}  // namespace app_slots
