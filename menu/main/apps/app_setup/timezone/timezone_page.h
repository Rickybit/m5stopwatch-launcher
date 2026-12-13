/*
 * Settings > Time & Date > Timezone: the zone the clocks show. The RTC and the system
 * clock hold UTC (SNTP sets them), so changing it changes only what is shown, at once:
 * Hal::setTimezone() sets TZ and saves it in NVS ("system" / "tz", default "JST-9").
 */
#pragma once

#include <apps/common/pages/pages.h>

namespace view {

class TimezonePage {
public:
    TimezonePage();
    void update();
    bool isDone() const
    {
        return _done;
    }

private:
    static constexpr int None = -1;  // nothing tapped yet
    static constexpr int Keep = -2;  // Back, or the zone already set

    SelectMenuPage _page;
    int _chosen = None;  // index of the tapped zone
    bool _done  = false;

    std::vector<SelectMenuPage::MenuSection> sections();
};

}  // namespace view
