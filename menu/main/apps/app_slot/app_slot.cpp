#include "app_slot.h"
#include <assets/assets.h>
#include <mooncake_log.h>
#include <algorithm>

std::vector<AppSlotEntry*> AppSlotEntry::_entries;

const void* AppSlotEntry::iconFor(const std::string& key)
{
    if (key == "avatar") {
        return &icon_avatar;
    }
    if (key == "mac_pad") {
        return &icon_mac_pad;
    }
    return &icon_app_slot;
}

AppSlotEntry::AppSlotEntry(int slotIndex, int entryIndex) : _slot_index(slotIndex), _entry_index(entryIndex)
{
    _entries.push_back(this);
    refresh();
}

AppSlotEntry::~AppSlotEntry()
{
    _entries.erase(std::remove(_entries.begin(), _entries.end(), this), _entries.end());
}

void AppSlotEntry::refresh()
{
    app_slots::Slot slot;
    std::vector<app_slots::Entry> entries;
    if (app_slots::get(_slot_index, slot)) {
        entries = slot.launchEntries();
    }
    if (_entry_index < static_cast<int>(entries.size())) {
        const auto& entry = entries[_entry_index];
        setAppInfo().name = entry.name;
        setAppInfo().icon = const_cast<void*>(iconFor(entry.icon));
        _mode             = entry.mode;
    } else {
        // The launcher leaves out entries without a name.
        setAppInfo().name.clear();
        setAppInfo().icon = nullptr;
        _mode             = 0;
    }
}

void AppSlotEntry::refreshAll()
{
    for (auto* entry : _entries) {
        entry->refresh();
    }
}

void AppSlotEntry::onCreate()
{
    if (!getAppInfo().name.empty()) {
        mclog::tagInfo("AppSlot", "ota_{} entry {}: {} (mode {})", _slot_index, _entry_index, getAppInfo().name,
                       _mode);
    }
}

void AppSlotEntry::onOpen()
{
    std::string error;
    app_slots::launch(_slot_index, _mode, error);  // restarts on success
    mclog::tagError("AppSlot", "ota_{}: {}", _slot_index, error);
    refresh();
    close();
}
