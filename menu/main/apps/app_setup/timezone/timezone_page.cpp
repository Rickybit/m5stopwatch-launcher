#include "timezone_page.h"
#include <hal/hal.h>
#include <string>

namespace {

struct TimezonePreset {
    const char* name;
    const char* tz;  // POSIX TZ; the zones with summer time give its rules
};

// Without rules, newlib would apply the US summer time dates to every zone with one.
constexpr TimezonePreset _presets[] = {
    {"UTC", "UTC0"},
    {"Japan (JST)", "JST-9"},
    {"Korea (KST)", "KST-9"},
    {"China (CST)", "CST-8"},
    {"Singapore (SGT)", "SGT-8"},
    {"Sydney (AEST)", "AEST-10AEDT,M10.1.0,M4.1.0/3"},
    {"Central Europe", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"London (GMT)", "GMT0BST,M3.5.0/1,M10.5.0"},
    {"US Eastern", "EST5EDT,M3.2.0,M11.1.0"},
    {"US Central", "CST6CDT,M3.2.0,M11.1.0"},
    {"US Mountain", "MST7MDT,M3.2.0,M11.1.0"},
    {"US Pacific", "PST8PDT,M3.2.0,M11.1.0"},
};
constexpr int _preset_count = sizeof(_presets) / sizeof(_presets[0]);

std::string marked(const std::string& label, bool active)
{
    return active ? "* " + label : label;
}

}  // namespace

namespace view {

TimezonePage::TimezonePage() : _page(sections())
{
}

std::vector<SelectMenuPage::MenuSection> TimezonePage::sections()
{
    const std::string current = GetHAL().getTimezone();
    std::vector<SelectMenuPage::MenuItem> items;
    bool known = false;
    for (int i = 0; i < _preset_count; ++i) {
        const bool active = current == _presets[i].tz;
        known             = known || active;
        items.push_back({marked(_presets[i].name, active), [this, i]() { _chosen = i; }});
    }
    if (!known) {
        // A zone set some other way: shown first, as it is, and kept when tapped.
        items.insert(items.begin(), {marked(current, true), [this]() { _chosen = Keep; }});
    }
    items.push_back({"Back", [this]() { _chosen = Keep; }});
    return {{"Timezone", std::move(items)}};
}

void TimezonePage::update()
{
    _page.update();
    if (_chosen == None) {
        return;
    }
    if (_chosen >= 0 && _chosen < _preset_count) {
        // Applies at once (setenv + tzset): the clocks show the new zone on their next tick.
        GetHAL().setTimezone(_presets[_chosen].tz);
    }
    _done = true;
}

}  // namespace view
