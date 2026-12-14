/*
 * Launcher entry for an app in a slot (ota_1, ota_2, ...).
 *
 * Each slot gets MaxEntries of these at boot. Entry N shows the app's N-th launch
 * entry (for the voice app: "Avatar" with mode 0 and "Mac Pad" with mode 1) and is
 * hidden when the app has fewer entries or the slot is empty. Opening it writes the
 * mode to NVS, sets the slot as the boot partition and restarts; the program goes
 * back to this menu by setting ota_0 the same way.
 */
#pragma once
#include <apps/common/app_slots/app_slots.h>
#include <mooncake.h>
#include <string>
#include <vector>

class AppSlotEntry : public mooncake::AppAbility {
public:
    static constexpr int MaxEntries = app_slots::MaxEntries;

    /* `slot` is the slot as read at boot (app_slots::list()), so that building the
     * entries reads each slot once. */
    AppSlotEntry(const app_slots::Slot& slot, int entryIndex);
    ~AppSlotEntry() override;

    void onCreate() override;
    void onOpen() override;

    /* Re-reads this entry's slot. */
    void refresh();
    /* Re-reads all slots once and updates every entry (after an install or delete). */
    static void refreshAll();

    /* Launcher icon for an entry's icon key. */
    static const void* iconFor(const std::string& key);

private:
    int _slot_index;
    int _entry_index;
    uint8_t _mode = 0;
    std::string _icon_key;  // app_icons::keyOf() finds it through userData
    static std::vector<AppSlotEntry*> _entries;

    /* Shows the entry's launch entry of `slot`, or hides it (nullptr: no such slot). */
    void apply(const app_slots::Slot* slot);
};
