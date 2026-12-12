/*
 * The app list: catalog.json (signed by the store), its job, and the copy kept until the
 * next reload. See docs/spec/app-manager.md (Loading the app list).
 */
#include "app_slots_internal.h"

#include <esp_partition.h>
#include <mooncake_log.h>

#include <algorithm>
#include <mutex>

namespace app_slots {
namespace {

using namespace detail;

constexpr size_t _catalog_max_size = 256 * 1024;
constexpr size_t _sig_max_size     = 1024;
constexpr int _catalog_format      = 1;  // highest catalog.json "format" this menu reads

constexpr size_t _menu_version_max = 40;

std::mutex _catalog_mutex;
std::vector<CatalogApp> _catalog;
MenuRelease _latest_menu;  // build 0: the catalog announces none
bool _has_catalog = false;

/* What catalog.json says besides the apps. */
struct CatalogExtras {
    uint32_t serial = 0;               // the time of the store's last change (0: none)
    MenuRelease menu;                  // the newest menu release ("menu"; build 0: none)
    std::vector<std::string> revokes;  // ids of revoked signing keys ("revoked_keys")
};

/* A version the launcher font can show: printable ASCII. */
bool is_printable(const std::string& text)
{
    return std::all_of(text.begin(), text.end(), [](char c) { return c >= 0x20 && c <= 0x7e; });
}

bool is_key_id(const std::string& id)
{
    return id.size() == 64 &&
           std::all_of(id.begin(), id.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

bool parse_catalog(const std::string& body, std::vector<CatalogApp>& apps, CatalogExtras& extras, std::string& error)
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
    extras.serial = doc["serial"] | 0u;
    JsonObjectConst menu = doc["menu"].as<JsonObjectConst>();
    if (!menu.isNull()) {
        std::string version = menu["version"] | "";
        uint32_t build      = menu["build"] | 0u;
        if (!version.empty() && version.size() <= _menu_version_max && is_printable(version) && build > 0) {
            extras.menu = MenuRelease{version, build};
        }
    }
    for (JsonVariantConst id : doc["revoked_keys"].as<JsonArrayConst>()) {
        std::string text = id | "";
        if (is_key_id(text)) {
            extras.revokes.push_back(text);
        }
    }
    for (JsonObject a : doc["apps"].as<JsonArray>()) {
        CatalogApp app;
        app.id      = a["id"] | "";
        app.name    = a["name"] | "";
        app.icon    = a["icon"] | "";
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
                    if (save_meta(slot.label, meta) == ESP_OK) {
                        mclog::tagInfo(Tag, "{} matches {} {}", slot.label, app.id, ver.version);
                    }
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

/* catalog.json and its signature. A store on the Internet must sign its catalog with a key
 * built into this menu; a LAN store may leave it unsigned. A LAN store running an older
 * server.py has only /api/apps. `signer` is the index of the key that signed it, -1 when it
 * is unsigned. Whether that key is revoked is checked afterwards (accept_signed_catalog). */
bool load_catalog(const Store& store, std::string& body, int& signer, std::string& error)
{
    signer     = -1;
    int status = 0;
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
        mclog::tagInfo(Tag, "unsigned catalog from the LAN store (old server.py)");
        return true;
    }

    std::string sig;
    if (!fetch_small(store, "/catalog.sig", _sig_max_size, sig, status, error)) {
        return false;
    }
    if (status == 404 || sig.empty()) {
        if (store.privateHost) {
            mclog::tagInfo(Tag, "unsigned catalog from the LAN store");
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
    signer = verify_catalog(body, sig);
    if (signer < 0) {
        error = "The catalog's signature does not match this menu's store key";
        return false;
    }
    mclog::tagInfo(Tag, "catalog signature ok (key {})", signer + 1);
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
    CatalogExtras extras;
    int signer = -1;
    // Revocations count only in a signed catalog: anyone could write an unsigned one.
    if (!load_catalog(store, body, signer, error) || !parse_catalog(body, apps, extras, error) ||
        (signer >= 0 && !accept_signed_catalog(store, signer, extras.revokes, extras.serial, error))) {
        set_job(JobState::Failed, error);
        return;
    }
    match_unknown_slots(apps);
    {
        // Stored before the job reads Done, so that whoever waits for it finds the list.
        std::lock_guard<std::mutex> lock(_catalog_mutex);
        _catalog     = std::move(apps);
        _latest_menu = extras.menu;
        _has_catalog = true;
    }
    set_job(JobState::Done, "Loaded");
}

void catalog_task(void*)
{
    load_catalog_job();
    vTaskDelete(nullptr);
}

}  // namespace

/* --------------------------------------------------------------- Public ---- */
const CatalogVersion* CatalogApp::find(const std::string& version) const
{
    for (const auto& v : versions) {
        if (v.version == version) {
            return &v;
        }
    }
    return nullptr;
}

bool startCatalogJob()
{
    if (!isStoreConfigured()) {
        fail_job(JobState::Catalog, "No store is set");
        return false;
    }
    return start_job(JobState::Catalog, 0, 0, catalog_task, nullptr, "Loading the app list");
}

std::vector<CatalogApp> catalog()
{
    std::lock_guard<std::mutex> lock(_catalog_mutex);
    return _catalog;
}

bool hasCatalog()
{
    std::lock_guard<std::mutex> lock(_catalog_mutex);
    return _has_catalog;
}

MenuRelease runningMenu()
{
    return MenuRelease{detail::menu_version(), detail::menu_build()};
}

bool menuUpdateAvailable(MenuRelease& latest)
{
    const uint32_t mine = detail::menu_build();
    std::lock_guard<std::mutex> lock(_catalog_mutex);
    // A menu built outside a git checkout (build 0) cannot tell whether it is older.
    if (!_has_catalog || mine == 0 || _latest_menu.build <= mine) {
        return false;
    }
    latest = _latest_menu;
    return true;
}

bool findCatalogApp(const std::string& id, CatalogApp& out)
{
    std::lock_guard<std::mutex> lock(_catalog_mutex);
    for (const auto& app : _catalog) {
        if (app.id == id) {
            out = app;
            return true;
        }
    }
    return false;
}

}  // namespace app_slots
