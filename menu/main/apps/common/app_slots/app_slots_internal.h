/*
 * Shared by the app_slots_*.cpp files only; the rest of the menu uses app_slots.h.
 */
#pragma once
#include "app_slots.h"

#include <ArduinoJson.h>
#include <esp_http_client.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

namespace app_slots {
namespace detail {

constexpr const char* Tag          = "AppSlots";
constexpr const char* NvsNamespace = "appslots";  // slot records and catalog serials
constexpr size_t ChunkSize         = 4096;        // HTTP buffer and flash write piece

std::string to_hex(const uint8_t* data, size_t len);

/* ------------------------------------------------ app_slots_store.cpp ---- */
struct Store {
    std::string base;   // "https://example.pages.dev" (no trailing slash, no token)
    std::string token;  // X-Token, sent to the store's own host only
    std::string host;
    bool secure      = false;  // https
    bool privateHost = false;  // a LAN address: plain HTTP and unsigned catalogs are allowed
};

/* "http://user@host:port/path" -> "host" (lower case). */
std::string url_host(const std::string& url);
/* 10/8, 172.16/12, 192.168/16, 127/8 and 169.254/16 IPv4 literals. */
bool is_private_host(const std::string& host);
/* The store URL from the Wi-Fi setup page wins; otherwise the one built in from .env. */
Store current_store();
std::string join_url(const Store& store, const std::string& path);

std::vector<Entry> parse_entries(JsonArrayConst array);
bool load_meta(const std::string& label, SlotMeta& meta);
void save_meta(const std::string& label, const SlotMeta& meta);
void erase_meta(const std::string& label);
/* Refuses a signed catalog older than one already read from the same store. */
bool check_serial(const Store& store, uint32_t serial, std::string& error);

/* ------------------------------------------------- app_slots_http.cpp ---- */
/* GET with redirects followed. `contentLength` is 0 when the answer has none (chunked). */
esp_http_client_handle_t open_get(const Store& store, const std::string& url, int64_t& contentLength, int& status,
                                  std::string& error);
void close_client(esp_http_client_handle_t client);
/* The error text of a non-200 answer (reads its body). */
std::string http_error(esp_http_client_handle_t client, int status);
/* GET a small file. 404 is returned as a status, not as an error. */
bool fetch_small(const Store& store, const std::string& path, size_t limit, std::string& body, int& status,
                 std::string& error);
int count_store_keys();
/* ECDSA P-256 / SHA-256 signature (DER) of `body` by one of the store's keys. */
bool verify_catalog(const std::string& body, const std::string& sig);

/* Closes the connection when it goes out of scope. */
struct HttpClientCloser {
    void operator()(esp_http_client_handle_t client) const
    {
        close_client(client);
    }
};
using HttpClient = std::unique_ptr<std::remove_pointer_t<esp_http_client_handle_t>, HttpClientCloser>;

/* ---------------------------------------------- app_slots_install.cpp ---- */
/* The one background job (catalog or install). */
bool start_job(JobState::Kind kind, int slot, uint32_t total, TaskFunction_t fn, void* arg, const char* message);
void set_job(JobState::Status status, const std::string& message);
/* A job that failed before its task started (no store set). */
void fail_job(JobState::Kind kind, const std::string& message);
bool is_installing(int slot);

}  // namespace detail
}  // namespace app_slots
