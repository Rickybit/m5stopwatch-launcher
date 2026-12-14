/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include "app_setup.h"
#include "icons/icon_editor.h"
#include <hal/hal.h>
#include <icon_setup.h>
#include <mooncake_log.h>

AppSetup::AppSetup()
{
    setAppInfo().name = "Settings";
    setAppInfo().icon = const_cast<mcui::render::SurfaceView*>(&stopwatch_assets::icon_setup);
}

void AppSetup::onCreate()
{
    mclog::tagInfo(getAppInfo().name, "on create");
}

void AppSetup::onOpen()
{
    mclog::tagInfo(getAppInfo().name, "on open");
    _key_manager = std::make_unique<input::KeyManager>();
    _magic_count = 0;
    _view        = std::make_unique<view::SettingsView>();
}

void AppSetup::onRunning()
{
    using Action   = view::SettingsView::Action;
    const auto key = _key_manager->update();
    if (updateOverlay(key)) {
        return;
    }
    if (key == input::KeyEvent::GoHome) {
        close();
        return;
    }
    if (key == input::KeyEvent::GoPrevious) _view->back();

    const auto action = _view->update();
    if (action == Action::Version) {
        if (++_magic_count == 10) {
            _magic_count = 0;
            _view->openAbout();
        }
    } else if (action == Action::Timezone) {
        _timezone = std::make_unique<view::TimezonePage>();
    } else if (action == Action::SetupAp) {
        GetHAL().startWifiConfigAp();
        _setup_ap = std::make_unique<view::SetupApPage>();
    } else if (action == Action::Icons) {
        icon_editor::run();
        GetHAL().invalidateMooncakeFrame();
    } else if (action != Action::None) {
        _view->openDateTime(action);
    }
}

void AppSetup::onClose()
{
    mclog::tagInfo(getAppInfo().name, "on close");
    _key_manager.reset();
    _setup_ap.reset();
    _timezone.reset();
    _view.reset();
}

/* Runs the page over the settings menu, if there is one. */
bool AppSetup::updateOverlay(input::KeyEvent key)
{
    // Turning Wi-Fi on without a saved network opens the setup access point, which needs the
    // password that only this page shows.
    if (!_setup_ap && _view->isWifiPage() && GetHAL().getWifiStatus().mode == Hal::WifiMode::ConfigAp) {
        _setup_ap = std::make_unique<view::SetupApPage>();
    }
    if (!_setup_ap && !_timezone) {
        return false;
    }

    const bool leave = key == input::KeyEvent::GoHome || key == input::KeyEvent::GoPrevious;
    if (_setup_ap) {
        _setup_ap->update();
        if (leave && !_setup_ap->isDone()) {
            GetHAL().stopWifiConfigAp();
        }
    } else {
        _timezone->update();
    }
    if (leave || (_setup_ap && _setup_ap->isDone()) || (_timezone && _timezone->isDone())) {
        _setup_ap.reset();
        _timezone.reset();
        _view->back();
        GetHAL().invalidateMooncakeFrame();
    }
    return true;
}
