/*
 * The icons the user chose for apps in the launcher (Settings > Launcher > Icons).
 *
 * Each is a file in the "storage" partition, /spiflash/icons/<key>.565: 200 x 200 pixels of
 * RGB565, high byte first, as the panel takes them, and nothing else. A file that is missing or
 * has another size counts as no choice: the app keeps its original icon. Every app in the slots
 * can write to that partition, so this must never be an error.
 *
 * Keys name the app, not the slot it is in, so an icon stays through updates:
 *   sys-<name>       a program of the menu itself
 *   app-<id>-<mode>  a launch entry of an app from the store
 *   usb-<name>       a program without a record, written over USB
 */
#pragma once
#include <apps/common/app_slots/app_slots.h>
#include <mooncake.h>
#include <mooncake_ui/render/surface.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace app_icons {

constexpr int16_t Size     = 200;
constexpr size_t FileBytes = size_t(Size) * Size * 2;

std::string slotKey(const app_slots::Slot& slot, const app_slots::Entry& entry);
/* The key of an installed app: the one its userData points to (AppSlotEntry), else sys-<name>. */
std::string keyOf(const mooncake::AppAbility::AppInfo_t& info);

/* The chosen icon, or nullptr. Read from storage once and then kept in PSRAM (80 KB each) until
 * release(), which makes every pointer returned here invalid. Main loop only. */
const mcui::render::SurfaceView* find(const std::string& key);
void release();

/* These work on the files alone, from any task; call release() before the launcher opens again. */
bool exists(const std::string& key);
bool read(const std::string& key, std::vector<uint8_t>& pixels);
bool save(const std::string& key, const std::vector<uint8_t>& pixels, std::string& error);
bool remove(const std::string& key);

/* Deletes the icons of apps that are in no slot any more. */
void removeUnused();

}  // namespace app_icons
