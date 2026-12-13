/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include "app_badge.h"
#include <apps/common/pages/pages.h>
#include <icon_badge.h>
#include <hal/hal.h>
#include <mooncake.h>
#include <mooncake_log.h>
#include <memory>
#include <mutex>
#include <string>

AppBadge::AppBadge()
{
    setAppInfo().name = "Badge";
    setAppInfo().icon = const_cast<mcui::render::SurfaceView*>(&stopwatch_assets::icon_badge);
}

void AppBadge::onCreate()
{
    mclog::tagInfo(getAppInfo().name, "on create");
}

void AppBadge::onOpen()
{
    mclog::tagInfo(getAppInfo().name, "on open");
    _key_manager = std::make_unique<input::KeyManager>();
    _badge_view  = std::make_unique<view::BadgeView>();
    _badge_view->loadImage();
}

void AppBadge::onRunning()
{
    const auto event = _key_manager->update();
    if (event == input::KeyEvent::GoHome) {
        close();
        return;
    }

    if (event == input::KeyEvent::GoPrevious) {
        _badge_view->loadImage(-1);
    } else if (event == input::KeyEvent::GoNext) {
        _badge_view->loadImage(1);
    }

    if (_badge_view->update()) {
        mclog::info("start badge edit mode");
        {
            // The access point has a password: a QR code to join it, above the messages. They may
            // come from the HTTP server's task.
            view::QrPage page("Badge editor", {});
            std::mutex mutex;
            page.draw();
            GetHAL().startBadgeEditModeViaAp(
                [&](std::string_view message) {
                    std::lock_guard<std::mutex> lock(mutex);
                    page.setText(std::string(message));
                    page.draw();
                },
                [&](std::string_view qr) {
                    std::lock_guard<std::mutex> lock(mutex);
                    page.setQr(qr);
                });
        }
        GetHAL().invalidateMooncakeFrame();
        _badge_view->loadImage();
    }
}

void AppBadge::onClose()
{
    mclog::tagInfo(getAppInfo().name, "on close");
    _key_manager.reset();
    _badge_view.reset();
}
