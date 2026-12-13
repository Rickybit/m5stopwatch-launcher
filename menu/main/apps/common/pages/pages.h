/*
 * Full-screen pages of the launcher's own screens (App Manager, Setup AP, Timezone), drawn
 * with MooncakeUI in the style of the demo's Settings: a scrolling menu of buttons, a text
 * page with an optional progress bar, and the page that shows how to join an access point.
 *
 * A page belongs to the app that is open. Call update() from the app's onRunning().
 */
#pragma once

#include <apps/common/round_scroll_indicator.h>
#include <mooncake_ui/kit/builder.h>
#include <mooncake_ui/render/compositor.h>
#include <mooncake_ui/render/software_rasterizer.h>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace view {

/* Touch, redraw and the MooncakeUI state that every page needs. */
class KitPage {
public:
    virtual ~KitPage()                 = default;
    KitPage(const KitPage&)            = delete;
    KitPage& operator=(const KitPage&) = delete;

    /* Reads the touch panel and draws a frame when something changed. */
    void update();
    /* Draws now, for a caller that blocks the main loop. */
    void draw();

protected:
    /* widgets: the most buttons on the page; commands: the most draw commands in a frame. */
    KitPage(std::size_t widgets, std::size_t commands);

    virtual void build(mcui::kit::PageBuilder& page, mcui::render::Canvas& canvas) = 0;

    void redraw()
    {
        _needs_frame = true;
    }
    bool takeTap();
    const mcui::render::Rect& screen() const
    {
        return _screen;
    }

    static constexpr mcui::core::WidgetId ScrollId = mcui::core::HashId("launcher-page-scroll");

private:
    static constexpr int16_t StripRows = 16;

    void render(const mcui::core::InputEvent* input, const mcui::core::GestureEvent* gesture, uint32_t dt);

    const mcui::render::DisplayCaps _caps;
    const mcui::render::Rect _screen;
    mcui::core::GestureRecognizer _gesture;
    mcui::render::Point _position{};
    bool _touch_down       = false;
    bool _wait_for_release = true;  // a finger still down from the page before presses nothing here
    bool _tapped           = false;
    bool _needs_frame      = true;
    uint32_t _last_frame   = 0;
    uint32_t _frame        = 0;
    RoundScrollIndicator _scroll_indicator;

    std::vector<mcui::core::WidgetStateSlot> _slots;
    mcui::core::UiStateStore _state;
    std::vector<mcui::core::HitEntry> _hit_storage[2];
    mcui::core::HitRegistry _hits[2];
    unsigned _active_hits = 0;

    std::vector<uint16_t> _strip;
    std::vector<mcui::render::DrawCmd> _commands;
    std::vector<mcui::render::DrawCmd> _previous;
    mcui::render::DisplayList _list;
    mcui::render::SoftwareRasterizer _rasterizer;
    mcui::render::Compositor _compositor;
};

/* Titles with buttons under them. */
class SelectMenuPage : public KitPage {
public:
    struct MenuItem {
        std::string label;
        std::function<void()> onClick;
    };
    struct MenuSection {
        std::string title;
        std::vector<MenuItem> items;
    };

    explicit SelectMenuPage(std::vector<MenuSection> sections);

    /* Runs the tapped item's onClick after the frame is drawn. */
    void update();

private:
    void build(mcui::kit::PageBuilder& page, mcui::render::Canvas& canvas) override;

    std::vector<MenuSection> _sections;
    const MenuItem* _clicked = nullptr;
};

/* Title, wrapped text and an optional progress bar. */
class InfoPage : public KitPage {
public:
    InfoPage(std::string title, std::string text, bool showBar);
    void setText(const std::string& text);
    void setProgress(int percent);
    using KitPage::takeTap;

private:
    void build(mcui::kit::PageBuilder& page, mcui::render::Canvas& canvas) override;

    std::string _title;
    std::string _text;
    bool _show_bar;
    int _percent = 0;
};

/* A QR code with text under it, and up to two buttons. */
class QrPage : public KitPage {
public:
    QrPage(std::string title, std::vector<std::string> buttons);
    void setQr(std::string_view data);
    void setText(const std::string& text);
    /* The button tapped since the last call, or -1. */
    int takeButton();

private:
    void build(mcui::kit::PageBuilder& page, mcui::render::Canvas& canvas) override;

    std::string _title;
    std::string _text;
    std::vector<std::string> _buttons;
    std::string _qr_data;
    std::vector<uint8_t> _qr;  // 8-bit coverage of the dark modules
    int16_t _qr_size     = 0;
    int16_t _module_size = 0;
    uint32_t _qr_id      = 0;
    int _button          = -1;
};

}  // namespace view
