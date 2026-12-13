/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include <mooncake_log.h>
#include <mooncake.h>
#include <apps/apps.h>
#include <hal/hal.h>
#include <apps/common/app_slots/app_slots.h>
#include <sdkconfig.h>

using namespace mooncake;

extern "C" void app_main(void)
{
    // Setup logger
    mclog::set_level(mclog::level_info);
    mclog::set_time_format(mclog::time_format_unix_milliseconds);

#ifdef CONFIG_STOPWATCH_DISPLAY_PROBE
    GetHAL().runDisplayProbe();
    return;
#endif

    // HAL init
    GetHAL().init();

    // Install apps
    GetMooncake().installApp(std::make_unique<AppLauncher>());
    // Entries for the apps in the slots (ota_1, ota_2, ...): up to AppSlotEntry::MaxEntries
    // per slot, one per launch entry of the app. Entries without an app are hidden.
    for (const auto& slot : app_slots::list()) {
        for (int entry = 0; entry < AppSlotEntry::MaxEntries; ++entry) {
            GetMooncake().installApp(std::make_unique<AppSlotEntry>(slot, entry));
        }
    }
    GetMooncake().installApp(std::make_unique<AppManager>());
    GetMooncake().installApp(std::make_unique<AppAlarmClock>());
    GetMooncake().installApp(std::make_unique<AppWatchFace>());
    GetMooncake().installApp(std::make_unique<AppStopWatch>());
    GetMooncake().installApp(std::make_unique<AppBadge>());
    GetMooncake().installApp(std::make_unique<AppImu>());
    GetMooncake().installApp(std::make_unique<AppFft>());
    GetMooncake().installApp(std::make_unique<AppLuckyWheel>());
    GetMooncake().installApp(std::make_unique<AppSetup>());
    GetMooncake().installApp(std::make_unique<AppFluidBox>());

    // Main loop
    while (1) {
        GetHAL().feedTheDog();
        GetMooncake().update();
    }
}
