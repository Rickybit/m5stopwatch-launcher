/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include "timezone/timezone_page.h"
#include "view/view.h"
#include <apps/common/key_manager/key_manager.h>
#include <apps/common/pages/setup_ap_page.h>
#include <mooncake.h>
#include <cstdint>
#include <memory>

/**
 * @brief Derived App
 *
 */
class AppSetup : public mooncake::AppAbility {
public:
    AppSetup();

    // Override lifecycle callbacks
    void onCreate() override;
    void onOpen() override;
    void onRunning() override;
    void onClose() override;

private:
    std::unique_ptr<view::SettingsView> _view;
    std::unique_ptr<input::KeyManager> _key_manager;
    // Pages over the settings menu, which stays behind them.
    std::unique_ptr<view::SetupApPage> _setup_ap;
    std::unique_ptr<view::TimezonePage> _timezone;

    bool updateOverlay(input::KeyEvent key);

    int _magic_count = 0;
};
