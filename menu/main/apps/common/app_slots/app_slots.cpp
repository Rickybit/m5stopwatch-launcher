/*
 * App slots: what is in each slot, starting one, and emptying one. The store client is
 * in the other app_slots_*.cpp files. See app_slots.h and docs/spec/app-manager.md.
 */
#include "app_slots_internal.h"

#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_system.h>
#include <mooncake_log.h>
#include <nvs.h>

#include <algorithm>
#include <cstdint>

namespace app_slots {

using namespace detail;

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

namespace {

/* u8, as the voice app reads it with Preferences::getUChar(). Apps take a missing key as mode
 * 0, so that mode can be set even when an app has filled NVS: erasing a key needs no room. */
esp_err_t write_launch_mode(uint8_t mode)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(LaunchNvsNamespace, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        // No room to create the namespace: it does not exist, and neither does the key.
        return err == ESP_ERR_NVS_NOT_ENOUGH_SPACE && mode == 0 ? ESP_OK : err;
    }
    err = nvs_set_u8(nvs, LaunchNvsKey, mode);
    if (err == ESP_ERR_NVS_NOT_ENOUGH_SPACE && mode == 0) {
        err = nvs_erase_key(nvs, LaunchNvsKey);
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            err = ESP_OK;
        }
    }
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return err;
}

}  // namespace

bool launch(int index, uint8_t mode, std::string& error)
{
    Slot slot;
    if (!get(index, slot) || !slot.hasImage) {
        error = "This slot is empty";
        return false;
    }
    esp_err_t err = write_launch_mode(mode);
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
    mclog::tagInfo(Tag, "starting {} ({}, mode {})", name, slot.label, mode);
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
    if (is_installing(index)) {
        error = "This slot is being installed";
        return false;
    }
    esp_err_t err = esp_partition_erase_range(slot.partition, 0, 0x1000);
    if (err != ESP_OK) {
        error = std::string("Erase failed (") + esp_err_to_name(err) + ")";
        return false;
    }
    erase_meta(slot.label);
    mclog::tagInfo(Tag, "removed {} from {}", slot.displayName(), slot.label);
    return true;
}

}  // namespace app_slots
