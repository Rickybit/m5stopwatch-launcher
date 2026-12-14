/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include "app_launcher.h"

#include <apps/common/app_icons/app_icons.h>
#include <hal/hal.h>
#include <mooncake_log.h>
#include <utility>
#include <vector>

void AppLauncher::onLauncherCreate()
{
    mclog::tagInfo(getAppInfo().name, "on create");
    open();
}

void AppLauncher::onLauncherOpen()
{
    mclog::tagInfo(getAppInfo().name, "on open");

    auto& hal = GetHAL();

#ifndef STOPWATCH_LAUNCHER_PROFILE
    const bool needs_guide = _is_first_open && hal.shouldShowGuide();
    const bool show_guide  = needs_guide && view::draw_launcher_guide();
    if (needs_guide && !show_guide) {
        mclog::tagError(getAppInfo().name, "guide rendering failed");
    }
    if (_is_first_open) {
        hal.playBootSfx();
    }
    if (show_guide) {
        input::KeyManager keys;
        while (keys.update() != input::KeyEvent::GoHome) {
            hal.feedTheDog();
            hal.delay(50);
        }
    }
#endif
}

void AppLauncher::onLauncherRunning()
{
    if (!_view) {
        // Mooncake opens the launcher during installation, before the other apps are installed.
        // App slot entries have no name while their slot is empty: leave them out.
        auto props = getAppProps();
        std::erase_if(props, [](const auto& app) { return app.info.name.empty(); });
        for (auto& app : props) {
            if (const auto* icon = app_icons::find(app_icons::keyOf(app.info))) {
                app.info.icon = const_cast<mcui::render::SurfaceView*>(icon);
            }
        }
        _view          = std::make_unique<view::LauncherView>(std::move(props), _last_app_id, _is_first_open);
        _is_first_open = false;
    }

    const int app_id = _view->update();
    if (app_id >= 0 && openApp(app_id)) {
        _last_app_id = app_id;
        mclog::tagInfo(getAppInfo().name, "opening app {}", app_id);
    }
}

void AppLauncher::onLauncherClose()
{
    mclog::tagInfo(getAppInfo().name, "on close");
    _view.reset();
}

void AppLauncher::onLauncherDestroy()
{
    mclog::tagInfo(getAppInfo().name, "on destroy");
}
