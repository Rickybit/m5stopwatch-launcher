/*
 * App slots: the OTA partitions after ota_0 (this menu) hold separately built programs.
 *
 * The App Manager downloads images from the app store (appstore/server.py) into a
 * slot, checks their SHA-256 before (PSRAM staging) or while (streaming) it writes, and
 * keeps a short record of what is in each slot in NVS. Opening a slot sets it as the boot
 * partition and restarts. See docs/spec/app-manager.md.
 *
 * The code is split by job: app_slots.cpp (slots, launch, delete), app_slots_store.cpp
 * (store URL, NVS records), app_slots_http.cpp (HTTP, catalog signature),
 * app_slots_catalog.cpp (app list) and app_slots_install.cpp (jobs, install).
 */
#pragma once
#include <esp_partition.h>
#include <cstdint>
#include <string>
#include <vector>

namespace app_slots {

/* Before starting a slot, the menu writes the entry's mode to NVS (namespace "launch",
 * key "mode", u8). A program with several modes reads it at boot (the voice app: 0 =
 * voice chat, 1 = Mac Pad); others ignore it. */
constexpr const char* LaunchNvsNamespace = "launch";
constexpr const char* LaunchNvsKey       = "mode";
constexpr int MaxEntries                 = 4;

/* One launcher entry of an app. An app without entries has one: its name, mode 0. */
struct Entry {
    std::string name;
    uint8_t mode = 0;
    std::string icon;  // built-in icon key: "avatar", "mac_pad"; "" for the generic icon
};

/* What the App Manager installed into a slot (NVS namespace "appslots", key = partition label). */
struct SlotMeta {
    std::string id;       // app id in the store
    std::string name;     // name in the launcher (ASCII)
    std::string version;  // store version
    std::string icon;     // built-in icon key, "" for the generic icon
    std::string url;      // path of the image on the store, for reinstalling
    std::string sha256;   // of the whole image file
    uint32_t size = 0;
    std::vector<Entry> entries;  // empty: one entry {name, 0, icon}
};

struct Slot {
    int index = 0;  // N of ota_N
    const esp_partition_t* partition = nullptr;
    std::string label;      // "ota_1"
    uint32_t capacity = 0;  // partition size in bytes
    bool hasImage     = false;
    bool hasMeta      = false;  // installed by the App Manager (or matched to the store)
    SlotMeta meta;
    std::string project;  // esp_app_desc_t project_name of the image

    /* Name for lists; empty when the slot holds no program. */
    std::string displayName() const;
    /* Launcher entries of the program in the slot (none when it is empty). */
    std::vector<Entry> launchEntries() const;
};

struct CatalogVersion {
    std::string version;
    std::string url;
    std::string sha256;
    std::string digest;  // SHA-256 appended to the image
    std::string notes;
    uint32_t size = 0;
};

struct CatalogApp {
    std::string id;
    std::string name;
    std::string icon;
    std::string latest;
    std::vector<Entry> entries;
    std::vector<CatalogVersion> versions;  // newest first

    const CatalogVersion* find(const std::string& version) const;
};

/* A build of this menu: `git describe` of its source, and its commit time in seconds. */
struct MenuRelease {
    std::string version;
    uint32_t build = 0;  // 0: unknown
};

/* The store: the URL from the Wi-Fi setup page (Advanced > Custom OTA URL, "?token=..."
 * for a LAN store's read token) or else the one built in from .env (APPSTORE_URL,
 * APPSTORE_TOKEN). */
bool isStoreConfigured();
std::string storeUrl();

/* Slots ota_1 ... ota_N (every OTA app partition except the one running). */
std::vector<Slot> list();
bool get(int index, Slot& out);

/* Slot to install `app` into: the slot that already holds this app, else the smallest
 * empty slot that fits `size`. -1 when every slot that fits is in use. */
int pickSlot(const std::vector<Slot>& slots, const CatalogApp& app, uint32_t size);

/* Writes `mode` to NVS, sets the slot as boot partition and restarts. Returns only on failure. */
bool launch(int index, uint8_t mode, std::string& error);

/* Makes the slot empty (erases the image header) and forgets its record. */
bool remove(int index, std::string& error);

/* ------------------------------------------------------------------ Jobs ---- */
/* One background job at a time: loading the catalog or installing an image. */

struct JobState {
    enum Kind { None, Catalog, Install };
    enum Status { Idle, Running, Done, Failed };
    /* The step of an install: `done` counts the bytes of the step named in `message`
     * ("Downloading" into PSRAM, then "Writing ota_1"; "Writing ota_1" alone when the
     * image is streamed straight into the slot). */
    enum Step { Connecting, Downloading, Writing };
    Kind kind       = None;
    Status status   = Idle;
    Step step       = Connecting;
    uint32_t done   = 0;  // bytes of the current step (install)
    uint32_t total  = 0;  // image size (install)
    int slot        = 0;
    std::string message;  // what is happening, or the error
    std::string warning;  // Done, but the user should know this (install); usually empty
};

bool startCatalogJob();
bool startInstallJob(int slot, const CatalogApp& app, const CatalogVersion& version);
/* Reinstall what a slot recorded (same version, same URL). */
bool startReinstallJob(int slot);
JobState jobState();
/* The catalog from the last finished catalog job. */
std::vector<CatalogApp> catalog();
bool hasCatalog();
/* Copies one app of that catalog into `out`; false when it has no app `id`. */
bool findCatalogApp(const std::string& id, CatalogApp& out);

/* The menu that is running. */
MenuRelease runningMenu();
/* True when that catalog announces a newer menu than this one (its "menu"), copied into
 * `latest`. The menu does not update itself: it is installed with M5Burner. */
bool menuUpdateAvailable(MenuRelease& latest);
/* Back to Idle after a Done or Failed job has been shown. */
void clearJob();

}  // namespace app_slots
