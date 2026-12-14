#include "app_slot.h"
#include <apps/common/app_icons/app_icons.h>
#include <icon_app_slot.h>
#include <icon_avatar.h>
#include <icon_mac_pad.h>
#include <mooncake_log.h>
#include <algorithm>

std::vector<AppSlotEntry*> AppSlotEntry::_entries;

namespace {

/* Built-in entry icons by key (catalog "icon", publish.py --entry NAME=MODE:ICON). */
struct BuiltinIcon {
    const char* key;
    const void* image;
};

const BuiltinIcon _builtin_icons[] = {
    {"avatar", &stopwatch_assets::icon_avatar},
    {"mac_pad", &stopwatch_assets::icon_mac_pad},
};

}  // namespace

const void* AppSlotEntry::iconFor(const std::string& key)
{
    for (const auto& icon : _builtin_icons) {
        if (key == icon.key) {
            return icon.image;
        }
    }
    return &stopwatch_assets::icon_app_slot;
}

AppSlotEntry::AppSlotEntry(const app_slots::Slot& slot, int entryIndex)
    : _slot_index(slot.index), _entry_index(entryIndex)
{
    _entries.push_back(this);
    setAppInfo().userData = &_icon_key;
    apply(&slot);
}

AppSlotEntry::~AppSlotEntry()
{
    _entries.erase(std::remove(_entries.begin(), _entries.end(), this), _entries.end());
}

void AppSlotEntry::apply(const app_slots::Slot* slot)
{
    std::vector<app_slots::Entry> entries;
    if (slot != nullptr) {
        entries = slot->launchEntries();
    }
    if (_entry_index < static_cast<int>(entries.size())) {
        const auto& entry = entries[_entry_index];
        setAppInfo().name = entry.name;
        setAppInfo().icon = const_cast<void*>(iconFor(entry.icon));
        _mode             = entry.mode;
        _icon_key         = app_icons::slotKey(*slot, entry);
    } else {
        // The launcher leaves out entries without a name.
        setAppInfo().name.clear();
        setAppInfo().icon = nullptr;
        _mode             = 0;
        _icon_key.clear();
    }
}

void AppSlotEntry::refresh()
{
    app_slots::Slot slot;
    apply(app_slots::get(_slot_index, slot) ? &slot : nullptr);
}

void AppSlotEntry::refreshAll()
{
    // One read of the slots (partitions and NVS records) for all entries, not one per entry.
    const auto slots = app_slots::list();
    for (auto* entry : _entries) {
        auto it = std::find_if(slots.begin(), slots.end(),
                               [entry](const app_slots::Slot& s) { return s.index == entry->_slot_index; });
        entry->apply(it != slots.end() ? &*it : nullptr);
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
