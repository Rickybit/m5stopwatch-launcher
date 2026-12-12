/*
 * App Manager: installs, updates, reinstalls and deletes the programs in the app
 * slots (ota_1 ... ota_3) from the app store on the LAN. docs/spec/app-manager.md
 */
#pragma once
#include <apps/app_setup/view/view.h>
#include <apps/app_setup/workers/workers.h>
#include <apps/common/app_slots/app_slots.h>
#include <apps/common/key_manager/key_manager.h>
#include <mooncake.h>
#include <smooth_lvgl.hpp>
#include <uitk/short_namespace.hpp>
#include <functional>
#include <memory>
#include <string>

namespace view {

/* Title, wrapped text and an optional progress bar. Tapping it calls onTap. */
class InfoPage {
public:
    InfoPage(const std::string& title, const std::string& text, bool showBar);
    void setText(const std::string& text);
    void setProgress(int percent);
    bool takeTap();

private:
    std::unique_ptr<uitk::lvgl_cpp::Container> _panel;
    std::unique_ptr<uitk::lvgl_cpp::Label> _title;
    std::unique_ptr<uitk::lvgl_cpp::Label> _text;
    std::unique_ptr<uitk::lvgl_cpp::Bar> _bar;
    bool _tapped = false;
};

}  // namespace view

class AppManager : public mooncake::AppAbility {
public:
    AppManager();

    void onCreate() override;
    void onOpen() override;
    void onRunning() override;
    void onClose() override;

private:
    using Action = std::function<void()>;

    std::unique_ptr<input::KeyManager> _keys;
    std::unique_ptr<view::SelectMenuPage> _menu;
    std::unique_ptr<view::InfoPage> _info;
    std::unique_ptr<setup_workers::WifiWorker> _wifi_setup;  // the Wi-Fi page of Settings
    Action _pending;           // set by a tap, run after the page's update
    Action _back;              // holding both keys; empty = leave the App Manager
    Action _on_info_tap;       // tapping an info page
    Action _on_wifi_setup;     // OK on the Wi-Fi page
    Action _after_catalog;     // page to open once the app list is loaded
    bool _watching_job = false;
    std::string _shown_progress;  // install text on screen, so it is redrawn only when it changes

    /* A menu item whose action runs after the menu's update(), as the action may replace
     * the menu: _menu must not be destroyed inside _menu->update(). */
    view::SelectMenuPage::MenuItem item(std::string label, Action action);
    void clear_pages();
    void show_menu(std::vector<view::SelectMenuPage::MenuSection> sections, Action back);
    void show_info(const std::string& title, const std::string& text, Action onTap);

    void show_home();
    void show_menu_update(const app_slots::MenuRelease& latest);
    void show_slot(int index);
    void show_store(int targetSlot);
    void show_app(const std::string& appId, int targetSlot);
    void show_choose_slot(const std::string& appId, const std::string& version);
    /* targetSlot is the slot the store was opened for (0: none); Cancel goes back with it. */
    void confirm_install(const std::string& appId, const std::string& version, int slot, int targetSlot);
    void confirm_delete(int index);
    void with_catalog(Action then);
    bool require_wifi(Action retry);
    void show_wifi_setup(Action retry);
    void start_install(const std::string& appId, const std::string& version, int slot);
    void watch_install(const std::string& title);
    void watch_job();
    void finish_job();
};
