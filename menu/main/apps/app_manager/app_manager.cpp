#include "app_manager.h"
#include <apps/app_slot/app_slot.h>
#include <assets/assets.h>
#include <hal/hal.h>
#include <mooncake_log.h>

using namespace mooncake;
using namespace uitk::lvgl_cpp;
using MenuSection = view::SelectMenuPage::MenuSection;
using MenuItem    = view::SelectMenuPage::MenuItem;

namespace {

constexpr const char* _tag     = "AppManager";
constexpr size_t _max_versions = 10;

std::string mb(uint32_t bytes)
{
    return fmt::format("{:.1f} MB", bytes / 1048576.0);
}

std::string slot_line(const app_slots::Slot& slot)
{
    if (!slot.hasImage) {
        return fmt::format("{}. Empty ({})", slot.index, mb(slot.capacity));
    }
    if (slot.hasMeta) {
        return fmt::format("{}. {} {}", slot.index, slot.displayName(), slot.meta.version);
    }
    return fmt::format("{}. {}", slot.index, slot.displayName());
}

}  // namespace

/* ------------------------------------------------------------- InfoPage ---- */
view::InfoPage::InfoPage(const std::string& title, const std::string& text, bool showBar)
{
    _panel = std::make_unique<Container>(lv_screen_active());
    _panel->setAlign(LV_ALIGN_CENTER);
    _panel->setSize(466, 466);
    _panel->setBgColor(lv_color_black());
    _panel->setBorderWidth(0);
    _panel->setRadius(0);
    _panel->setScrollbarMode(LV_SCROLLBAR_MODE_OFF);
    _panel->onClick().connect([this]() { _tapped = true; });

    _title = std::make_unique<Label>(_panel->get());
    _title->setTextFont(&MontserratSemiBold26);
    _title->setTextColor(lv_color_hex(0xFFFFFF));
    _title->setTextAlign(LV_TEXT_ALIGN_CENTER);
    _title->setWidth(340);
    _title->align(LV_ALIGN_TOP_MID, 0, 110);
    _title->setText(title);

    if (showBar) {
        _bar = std::make_unique<Bar>(_panel->get());
        _bar->setSize(300, 18);
        _bar->align(LV_ALIGN_CENTER, 0, -10);
        _bar->setRange(0, 100);
        _bar->setValue(0);
        _bar->setBgColor(lv_color_hex(0x333333));
        _bar->setBgColor(lv_color_hex(0x78AAFF), LV_PART_INDICATOR);
    }

    _text = std::make_unique<Label>(_panel->get());
    _text->setTextFont(&lv_font_montserrat_24);
    _text->setTextColor(lv_color_hex(0xBFBFBF));
    _text->setTextAlign(LV_TEXT_ALIGN_CENTER);
    _text->setWidth(340);
    _text->setText(text);
    if (_bar) {
        // Under the bar, top fixed: a second line of progress grows downwards, so the
        // first one does not jump when it is added.
        lv_obj_align_to(_text->get(), _bar->get(), LV_ALIGN_OUT_BOTTOM_MID, 0, 24);
    } else {
        _text->align(LV_ALIGN_CENTER, 0, 20);
    }
}

void view::InfoPage::setText(const std::string& text)
{
    _text->setText(text);
}

void view::InfoPage::setProgress(int percent)
{
    if (_bar) {
        _bar->setValue(percent);
    }
}

bool view::InfoPage::takeTap()
{
    bool tapped = _tapped;
    _tapped     = false;
    return tapped;
}

/* ----------------------------------------------------------- AppManager ---- */
AppManager::AppManager()
{
    setAppInfo().name = "Apps";
    setAppInfo().icon = (void*)&icon_app_manager;
}

void AppManager::onCreate()
{
    mclog::tagInfo(_tag, "on create");
}

void AppManager::onOpen()
{
    mclog::tagInfo(_tag, "on open");
    _keys = std::make_unique<input::KeyManager>();
    app_slots::clearJob();
    LvglLockGuard lock;
    show_home();
}

void AppManager::onRunning()
{
    auto event = _keys ? _keys->update() : input::KeyEvent::None;
    if (event == input::KeyEvent::GoHome) {
        auto job = app_slots::jobState();
        bool installing = job.kind == app_slots::JobState::Install && job.status == app_slots::JobState::Running;
        if (!installing) {
            if (!_back) {
                close();
                return;
            }
            _pending = _back;
        }
    }

    LvglLockGuard lock;
    if (_menu) {
        _menu->update();
    }
    if (_info && _info->takeTap() && _on_info_tap) {
        _pending = _on_info_tap;
    }
    if (_wifi_setup) {
        _wifi_setup->update();
        if (_wifi_setup->isDone()) {
            _pending = _on_wifi_setup;
        }
    }
    if (_watching_job) {
        watch_job();
    }
    if (_pending) {
        Action action = std::move(_pending);
        _pending      = nullptr;
        action();
    }
}

void AppManager::onClose()
{
    mclog::tagInfo(_tag, "on close");
    _keys.reset();
    {
        LvglLockGuard lock;
        clear_pages();
    }
    _pending       = nullptr;
    _back          = nullptr;
    _after_catalog = nullptr;
    _watching_job  = false;
    AppSlotEntry::refreshAll();
}

/* ---------------------------------------------------------------- Pages ---- */
MenuItem AppManager::item(std::string label, Action action)
{
    // The tap only queues the action; onRunning() runs it after _menu->update() returns.
    return {std::move(label), [this, action = std::move(action)]() { _pending = action; }};
}

void AppManager::clear_pages()
{
    _menu.reset();
    _info.reset();
    _wifi_setup.reset();
    _on_info_tap   = nullptr;
    _on_wifi_setup = nullptr;
}

void AppManager::show_menu(std::vector<MenuSection> sections, Action back)
{
    clear_pages();
    _menu = std::make_unique<view::SelectMenuPage>(std::move(sections));
    _back = std::move(back);
}

void AppManager::show_info(const std::string& title, const std::string& text, Action onTap)
{
    clear_pages();
    _info        = std::make_unique<view::InfoPage>(title, text, false);
    _on_info_tap = onTap;
    _back        = onTap;
}

void AppManager::show_home()
{
    std::vector<MenuItem> slot_items;
    for (const auto& slot : app_slots::list()) {
        int index = slot.index;
        slot_items.push_back(item(slot_line(slot), [this, index]() { show_slot(index); }));
    }

    std::vector<MenuItem> store_items;
    if (app_slots::isStoreConfigured()) {
        store_items.push_back(item("Browse apps", [this]() { show_store(0); }));
        // nullptr: force a reload, then come home
        store_items.push_back(item("Reload list", [this]() { with_catalog(nullptr); }));
    } else {
        store_items.push_back(item("Store not set", [this]() {
            show_info("No store", "Wi-Fi setup page > Advanced > Custom OTA URL: the store address.",
                      [this]() { show_home(); });
        }));
    }

    std::vector<MenuSection> sections;
    app_slots::MenuRelease latest;
    if (app_slots::menuUpdateAvailable(latest)) {
        auto open = [this, latest]() { show_menu_update(latest); };
        sections.push_back({"Menu", {item("Update to " + latest.version, open)}});
    }
    sections.push_back({"App slots", slot_items});
    sections.push_back({"Store", store_items});
    show_menu(std::move(sections), nullptr);
}

/* The menu does not update itself over Wi-Fi (docs/spec/app-manager.md): say how. */
void AppManager::show_menu_update(const app_slots::MenuRelease& latest)
{
    show_info("Menu update",
              fmt::format("Menu {} is out. This watch has {}.\nInstall it with M5Burner (burner.m5stack.com, "
                          "StopWatch) and turn Erase off: apps and settings stay.",
                          latest.version, app_slots::runningMenu().version),
              [this]() { show_home(); });
}

void AppManager::show_slot(int index)
{
    app_slots::Slot slot;
    if (!app_slots::get(index, slot)) {
        show_home();
        return;
    }

    std::vector<MenuItem> items;
    if (slot.hasImage) {
        for (const auto& entry : slot.launchEntries()) {
            uint8_t mode = entry.mode;
            items.push_back(item("Open " + entry.name, [this, index, mode]() {
                std::string error;
                app_slots::launch(index, mode, error);  // restarts on success
                show_info("Cannot open", error, [this, index]() { show_slot(index); });
            }));
        }
        if (slot.hasMeta) {
            app_slots::CatalogApp app;
            if (app_slots::findCatalogApp(slot.meta.id, app) && app.latest != slot.meta.version) {
                std::string id = app.id, latest = app.latest;
                items.push_back(
                    item("Update to " + latest, [this, id, latest, index]() { start_install(id, latest, index); }));
            }
            std::string name = slot.displayName();
            items.push_back(item("Reinstall " + slot.meta.version, [this, index, name]() {
                if (!require_wifi([this, index]() { show_slot(index); })) {
                    return;
                }
                if (!app_slots::startReinstallJob(index)) {
                    show_info("Busy", "Another download is running.", [this, index]() { show_slot(index); });
                    return;
                }
                watch_install("Installing " + name);
            }));
            std::string id = slot.meta.id;
            items.push_back(item("Other versions", [this, id, index]() {
                with_catalog([this, id, index]() { show_app(id, index); });
            }));
        }
        items.push_back(item("Delete", [this, index]() { confirm_delete(index); }));
    } else {
        items.push_back(item("Install an app", [this, index]() { show_store(index); }));
    }
    items.push_back(item("Back", [this]() { show_home(); }));

    show_menu({{fmt::format("Slot {} - {}", index, mb(slot.capacity)), items}}, [this]() { show_home(); });
}

void AppManager::show_store(int targetSlot)
{
    with_catalog([this, targetSlot]() {
        auto apps = app_slots::catalog();
        if (apps.empty()) {
            show_info("No apps", "The store has no apps yet. Publish one with appstore/publish.py.",
                      [this]() { show_home(); });
            return;
        }
        std::vector<MenuItem> items;
        for (const auto& app : apps) {
            std::string id = app.id;
            items.push_back(item(fmt::format("{} {}", app.name, app.latest),
                                 [this, id, targetSlot]() { show_app(id, targetSlot); }));
        }
        Action back = [this, targetSlot]() {
            if (targetSlot > 0) {
                show_slot(targetSlot);
            } else {
                show_home();
            }
        };
        items.push_back(item("Back", back));
        std::string title = targetSlot > 0 ? fmt::format("Install in slot {}", targetSlot) : "Store";
        show_menu({{title, items}}, back);
    });
}

void AppManager::show_app(const std::string& appId, int targetSlot)
{
    app_slots::CatalogApp app;
    if (!app_slots::findCatalogApp(appId, app)) {
        show_info("Not on the store", appId + " is no longer on the store.", [this]() { show_home(); });
        return;
    }
    auto slots = app_slots::list();

    std::vector<MenuItem> items;
    for (size_t i = 0; i < app.versions.size() && i < _max_versions; ++i) {
        const auto& ver   = app.versions[i];
        std::string label = fmt::format("{} - {}", ver.version, mb(ver.size));
        for (const auto& slot : slots) {
            if (slot.hasMeta && slot.meta.id == app.id && slot.meta.version == ver.version) {
                label += fmt::format(" (in {})", slot.index);
            }
        }
        std::string version = ver.version;
        items.push_back(item(label, [this, appId, version, targetSlot]() {
            if (targetSlot > 0) {
                confirm_install(appId, version, targetSlot, targetSlot);
            } else {
                show_choose_slot(appId, version);
            }
        }));
    }
    items.push_back(item("Back", [this, targetSlot]() { show_store(targetSlot); }));
    show_menu({{app.name, items}}, [this, targetSlot]() { show_store(targetSlot); });
}

void AppManager::show_choose_slot(const std::string& appId, const std::string& version)
{
    app_slots::CatalogApp app;
    if (!app_slots::findCatalogApp(appId, app) || app.find(version) == nullptr) {
        show_home();
        return;
    }
    uint32_t size = app.find(version)->size;
    auto slots    = app_slots::list();
    int slot      = app_slots::pickSlot(slots, app, size);
    if (slot > 0) {
        confirm_install(appId, version, slot, 0);
        return;
    }

    std::vector<MenuItem> items;
    for (const auto& s : slots) {
        if (size > s.capacity) {
            continue;
        }
        int index = s.index;
        items.push_back(
            item(slot_line(s), [this, appId, version, index]() { confirm_install(appId, version, index, 0); }));
    }
    if (items.empty()) {
        show_info("Too big", fmt::format("{} {} needs {}; no slot is that large.", app.name, version, mb(size)),
                  [this, appId]() { show_app(appId, 0); });
        return;
    }
    items.push_back(item("Cancel", [this, appId]() { show_app(appId, 0); }));
    show_menu({{"Replace which app?", items}}, [this, appId]() { show_app(appId, 0); });
}

void AppManager::confirm_install(const std::string& appId, const std::string& version, int slotIndex, int targetSlot)
{
    app_slots::CatalogApp app;
    app_slots::Slot slot;
    if (!app_slots::findCatalogApp(appId, app) || app.find(version) == nullptr || !app_slots::get(slotIndex, slot)) {
        show_home();
        return;
    }
    if (app.find(version)->size > slot.capacity) {
        show_info("Too big",
                  fmt::format("{} {} needs {}; slot {} holds {}.", app.name, version, mb(app.find(version)->size),
                              slotIndex, mb(slot.capacity)),
                  [this, appId, targetSlot]() { show_app(appId, targetSlot); });
        return;
    }
    bool replaces_other = slot.hasImage && !(slot.hasMeta && slot.meta.id == appId);
    if (!replaces_other) {
        start_install(appId, version, slotIndex);
        return;
    }
    std::vector<MenuItem> items = {
        item(fmt::format("Replace with {} {}", app.name, version),
             [this, appId, version, slotIndex]() { start_install(appId, version, slotIndex); }),
        // Back to the versions of the store page it came from (targetSlot kept).
        item("Cancel", [this, appId, targetSlot]() { show_app(appId, targetSlot); }),
    };
    show_menu({{fmt::format("Replace {}?", slot.displayName()), items}},
              [this, appId, targetSlot]() { show_app(appId, targetSlot); });
}

void AppManager::confirm_delete(int index)
{
    app_slots::Slot slot;
    if (!app_slots::get(index, slot) || !slot.hasImage) {
        show_slot(index);
        return;
    }
    std::vector<MenuItem> items = {
        item(fmt::format("Delete from slot {}", index),
             [this, index]() {
                 std::string error;
                 if (!app_slots::remove(index, error)) {
                     show_info("Cannot delete", error, [this, index]() { show_slot(index); });
                     return;
                 }
                 AppSlotEntry::refreshAll();
                 show_home();
             }),
        item("Cancel", [this, index]() { show_slot(index); }),
    };
    show_menu({{fmt::format("Delete {}?", slot.displayName()), items}}, [this, index]() { show_slot(index); });
}

/* ----------------------------------------------------------------- Jobs ---- */
bool AppManager::require_wifi(Action retry)
{
    auto status = GetHAL().getWifiStatus();
    if (status.connected) {
        return true;
    }
    std::vector<MenuItem> items;
    if (GetHAL().hasSavedWifi()) {
        if (!status.enabled) {
            items.push_back(item("Turn on Wi-Fi", [this, retry]() {
                GetHAL().setWifiEnabled(true, true);
                show_info("Wi-Fi", "Connecting. Tap to try again.", retry);
            }));
        }
        items.push_back(item("Try again", retry));
    }
    items.push_back(item("Set up Wi-Fi", [this, retry]() { show_wifi_setup(retry); }));
    items.push_back(item("Back", [this]() { show_home(); }));
    std::string title = status.enabled ? "Wi-Fi: " + (status.message.empty() ? "not connected" : status.message)
                                       : std::string("Wi-Fi is off");
    show_menu({{title, items}}, [this]() { show_home(); });
    return false;
}

/* Opens the setup access point and the Wi-Fi page of Settings, which shows the QR code and the
 * password a phone needs to join it. */
void AppManager::show_wifi_setup(Action retry)
{
    GetHAL().startWifiConfigAp();
    clear_pages();
    _wifi_setup    = std::make_unique<setup_workers::WifiWorker>();
    _on_wifi_setup = [this, retry]() {
        // OK has closed the access point; the watch is now connecting if a network was saved.
        auto status = GetHAL().getWifiStatus();
        if (status.enabled && !status.connected && GetHAL().hasSavedWifi()) {
            show_info("Wi-Fi", "Connecting. Tap to try again.", retry);
        } else {
            retry();
        }
    };
    _back = [this]() {
        GetHAL().stopWifiConfigAp();
        show_home();
    };
}

void AppManager::with_catalog(Action then)
{
    bool force = !then;
    if (!force && app_slots::hasCatalog()) {
        then();
        return;
    }
    Action retry = [this, then]() { with_catalog(then); };
    if (!require_wifi(retry)) {
        return;
    }
    if (!app_slots::startCatalogJob()) {
        auto job = app_slots::jobState();
        bool loading = job.status == app_slots::JobState::Running && job.kind == app_slots::JobState::Catalog;
        if (!loading) {
            if (job.status == app_slots::JobState::Running) {
                show_info("Busy", "Another download is running.", [this]() { show_home(); });
            } else {
                show_info("No store", job.message, [this]() { show_home(); });
            }
            return;
        }
        // The list is still loading from an earlier visit that was left: wait for it again.
    }
    _after_catalog = force ? Action([this]() { show_home(); }) : then;
    clear_pages();
    _info = std::make_unique<view::InfoPage>("Loading", app_slots::storeUrl(), false);
    // Leaving lets the download finish in the background without opening its page later.
    _back = [this]() {
        _watching_job  = false;
        _after_catalog = nullptr;
        show_home();
    };
    _watching_job = true;
}

void AppManager::start_install(const std::string& appId, const std::string& version, int slot)
{
    if (!require_wifi([this, appId, version, slot]() { start_install(appId, version, slot); })) {
        return;
    }
    app_slots::CatalogApp app;
    const app_slots::CatalogVersion* ver = nullptr;
    if (!app_slots::findCatalogApp(appId, app) || (ver = app.find(version)) == nullptr) {
        show_home();
        return;
    }
    if (!app_slots::startInstallJob(slot, app, *ver)) {
        show_info("Busy", "Another download is running.", [this]() { show_home(); });
        return;
    }
    watch_install(fmt::format("Installing {} {}", app.name, version));
}

/* The install page: no way back while the slot is being written. */
void AppManager::watch_install(const std::string& title)
{
    clear_pages();
    _info           = std::make_unique<view::InfoPage>(title, "Connecting", true);
    _shown_progress = "Connecting";
    _back           = nullptr;
    _watching_job   = true;
}

void AppManager::watch_job()
{
    auto job = app_slots::jobState();
    if (job.status == app_slots::JobState::Running) {
        if (job.kind == app_slots::JobState::Install && _info && job.total > 0) {
            // "Connecting", then "Downloading" and "Writing ota_1" (or "Writing ota_1" alone
            // when the image is streamed), each with the kilobytes of that step under it.
            // The step's name, its bytes and the bar come from the same snapshot, so a new
            // step never shows the old step's count.
            bool counting    = job.step != app_slots::JobState::Connecting;
            std::string text = counting ? fmt::format("{}\n{} / {} KB", job.message, job.done / 1024, job.total / 1024)
                                        : job.message;
            if (text != _shown_progress) {
                _shown_progress = text;
                _info->setProgress(counting ? static_cast<int>(static_cast<uint64_t>(job.done) * 100 / job.total) : 0);
                _info->setText(text);
            }
        }
        return;
    }
    finish_job();
}

void AppManager::finish_job()
{
    _watching_job = false;
    auto job      = app_slots::jobState();
    app_slots::clearJob();
    AppSlotEntry::refreshAll();

    if (job.kind == app_slots::JobState::Catalog) {
        Action then    = std::move(_after_catalog);
        _after_catalog = nullptr;
        if (job.status == app_slots::JobState::Failed) {
            show_info("Cannot load apps", job.message, [this]() { show_home(); });
        } else if (then) {
            then();
        } else {
            show_home();
        }
        return;
    }

    int index = job.slot;
    if (job.status == app_slots::JobState::Failed) {
        show_info("Install failed", job.message, [this]() { show_home(); });
        return;
    }
    app_slots::Slot slot;
    app_slots::get(index, slot);
    std::vector<MenuItem> items;
    for (const auto& entry : slot.launchEntries()) {
        uint8_t mode = entry.mode;
        items.push_back(item("Open " + entry.name, [this, index, mode]() {
            std::string error;
            app_slots::launch(index, mode, error);  // restarts on success
            show_info("Cannot open", error, [this]() { show_home(); });
        }));
    }
    items.push_back(item("Done", [this]() { show_home(); }));
    std::string title = fmt::format("Installed in slot {}", index);
    Action show       = [this, title, items]() { show_menu({{title, items}}, [this]() { show_home(); }); };
    if (job.warning.empty()) {
        show();
    } else {
        show_info(title, job.warning, show);
    }
}
