/*
 * Settings > Time & Date > Timezone: the zone the clocks show. The RTC and the system
 * clock hold UTC (SNTP sets them), so changing it changes only what is shown, at once:
 * Hal::setTimezone() sets TZ and saves it in NVS ("system" / "tz", default "JST-9").
 */
#include "workers.h"
#include "../view/view.h"
#include <mooncake_log.h>
#include <string>
#include <vector>

using namespace setup_workers;

static const std::string_view _tag = "Setup-Timezone";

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
    return active ? std::string(LV_SYMBOL_OK " ") + label : label;
}

}  // namespace

TimezoneWorker::TimezoneWorker()
{
    const std::string current = GetHAL().getTimezone();
    mclog::tagInfo(_tag, "start timezone worker, current: {}", current);

    std::vector<view::SelectMenuPage::MenuItem> items;
    bool known = false;
    for (int i = 0; i < _preset_count; ++i) {
        bool active = current == _presets[i].tz;
        known       = known || active;
        // The tap only records the choice; update() acts on it after the page's update.
        items.push_back({marked(_presets[i].name, active), [this, i]() { _chosen = i; }});
    }
    if (!known) {
        // A zone set some other way: shown first, as it is, and kept when tapped.
        items.insert(items.begin(), {marked(current, true), [this]() { _chosen = _keep; }});
    }
    items.push_back({"Back", [this]() { _chosen = _keep; }});

    _page = std::make_unique<view::SelectMenuPage>(
        std::vector<view::SelectMenuPage::MenuSection>{{"Timezone", std::move(items)}});
}

TimezoneWorker::~TimezoneWorker()
{
}

void TimezoneWorker::update()
{
    if (_page) {
        _page->update();
    }
    if (_chosen == _none) {
        return;
    }
    if (_chosen >= 0 && _chosen < _preset_count) {
        // Applies at once (setenv + tzset): the clocks show the new zone on their next tick.
        GetHAL().setTimezone(_presets[_chosen].tz);
    }
    _is_done = true;  // AppSetup destroys the page, outside its update()
}
