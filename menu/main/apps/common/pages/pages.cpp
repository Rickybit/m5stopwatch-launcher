#include "pages.h"
#include <LauncherTitleFont.h>
#include <hal/hal.h>
#include <lgfx/utility/lgfx_qrcode.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

using namespace mcui::core;
using namespace mcui::kit;
using namespace mcui::render;

constexpr auto Black     = Color::FromHex(0x000000);
constexpr auto White     = Color::FromHex(0xffffff);
constexpr auto TextGray  = Color::FromHex(0xbfbfbf);
constexpr auto Gray      = Color::FromHex(0x4c4c4c);
constexpr auto Green     = Color::FromHex(0x4ad78c);
constexpr auto DarkGreen = Color::FromHex(0x0f5831);
constexpr auto BarTrack  = Color::FromHex(0x333333);
constexpr auto BarFill   = Color::FromHex(0x78aaff);

constexpr int16_t ButtonWidth  = 374;
constexpr int16_t ButtonHeight = 119;
constexpr int16_t LabelWidth   = ButtonWidth - 56;
constexpr int16_t TextWidth    = 340;
constexpr int DragThreshold    = 10;
constexpr uint32_t FrameMs     = 16;
constexpr ScrollConfig MenuScroll{.deceleration = 6.0f, .min_velocity = 5.0f, .max_overscroll = 40.0f};

// The one font of the demo with all of ASCII: the others leave out ( ) , % > and more, which
// app names, sizes and messages use.
const BitmapFont& Font = LauncherTitleFont;

int text_width(std::string_view text)
{
    return Font.MeasureText(text.data(), text.size()).width;
}

/* Where the UTF-8 character at `pos` ends. */
std::size_t next_char(std::string_view text, std::size_t pos)
{
    do {
        ++pos;
    } while (pos < text.size() && (static_cast<uint8_t>(text[pos]) & 0xC0) == 0x80);
    return pos;
}

/* One line. A text command holds 23 bytes, so a longer line takes more than one. */
void draw_line(Canvas& canvas, uint32_t id, int x, int y, std::string_view text, Color color)
{
    constexpr std::size_t MaxBytes = sizeof(DrawCmd::payload.text.text) - 1;
    uint32_t part                  = 0;
    while (!text.empty()) {
        std::size_t length = 0;
        while (length < text.size() && next_char(text, length) <= MaxBytes) {
            length = next_char(text, length);
        }
        if (length == 0) {
            return;  // not UTF-8
        }
        const std::string piece(text.substr(0, length));
        canvas.Text(SubDrawId(id, 16 + part++), {int16_t(x), int16_t(y)}, piece.c_str(), Font, color);
        x += text_width(piece);
        text.remove_prefix(length);
    }
}

void draw_centered(Canvas& canvas, uint32_t id, const Rect& box, std::string_view text, Color color)
{
    draw_line(canvas, id, box.x + (box.width - text_width(text)) / 2, box.y + (box.height - Font.line_height) / 2,
              text, color);
}

/* `text`, cut with "..." when it is wider than `width`. */
std::string fit(std::string_view text, int width)
{
    if (text_width(text) <= width) {
        return std::string(text);
    }
    std::size_t end = 0;
    while (end < text.size() && text_width(std::string(text.substr(0, next_char(text, end))) + "...") <= width) {
        end = next_char(text, end);
    }
    return std::string(text.substr(0, end)) + "...";
}

/* Breaks at newlines and spaces, and inside a word that is wider than a line. */
std::vector<std::string> wrap(std::string_view text, int width)
{
    std::vector<std::string> lines;
    while (!text.empty()) {
        const auto paragraph = text.substr(0, text.find('\n'));
        std::size_t end = 0, space = 0;
        while (end < paragraph.size() && text_width(paragraph.substr(0, next_char(paragraph, end))) <= width) {
            if (paragraph[end] == ' ') {
                space = end;
            }
            end = next_char(paragraph, end);
        }
        if (end < paragraph.size() && paragraph[end] != ' ' && space > 0) {
            end = space;
        }
        if (end == 0 && !paragraph.empty()) {
            end = next_char(paragraph, 0);
        }
        lines.emplace_back(paragraph.substr(0, end));
        text.remove_prefix(end);
        if (!text.empty() && (text.front() == ' ' || text.front() == '\n')) {
            text.remove_prefix(1);
        }
    }
    return lines;
}

/* Lines centered on the screen from `y` down. */
void draw_lines(Canvas& canvas, uint32_t id, const Rect& screen, int y, const std::vector<std::string>& lines,
                Color color)
{
    for (std::size_t i = 0; i < lines.size(); ++i) {
        draw_centered(canvas, SubDrawId(id, 1000 + i), {screen.x, int16_t(y), screen.width, Font.line_height},
                      lines[i], color);
        y += Font.line_height;
    }
}

void style_label(Canvas& canvas, WidgetId id, const Rect& rect, const LabelProps& props, const Theme&, void*)
{
    draw_centered(canvas, id, rect, fit(props.text, TextWidth), White);
}

void style_button(Canvas& canvas, WidgetId id, const Rect& rect, const ButtonProps& props,
                  const ClickableResult& state, const Theme&, void*)
{
    const bool primary = props.variant == ButtonVariant::kPrimary;
    const auto shade   = [&state](Color color) {
        const int scale = state.pressed ? 220 : 255;
        return Color::FromRgb(color.r * scale / 255, color.g * scale / 255, color.b * scale / 255);
    };
    canvas.RoundRect(SubDrawId(id, 0), rect, rect.height / 2, shade(primary ? Green : Gray));
    draw_centered(canvas, id, rect, fit(props.label, std::max(rect.width - 56, 60)), shade(primary ? DarkGreen : White));
}

}  // namespace

namespace view {

/* -------------------------------------------------------------- KitPage ---- */
KitPage::KitPage(std::size_t widgets, std::size_t commands)
    : _caps(GetHAL().getMooncakeDisplay().Caps()),
      _screen{0, 0, _caps.width, _caps.height},
      _gesture({_caps.width, _caps.height}, {.drag_threshold_px = DragThreshold}),
      _slots(widgets + 1),  // + the scroll view
      _state(_slots.data(), _slots.size()),
      _hit_storage{std::vector<HitEntry>(widgets + 1), std::vector<HitEntry>(widgets + 1)},
      _hits{HitRegistry(_hit_storage[0].data(), _hit_storage[0].size()),
            HitRegistry(_hit_storage[1].data(), _hit_storage[1].size())},
      _strip(_caps.width * StripRows),
      _commands(commands),
      _previous(commands),
      _list(_commands.data(), _commands.size()),
      _compositor(GetHAL().getMooncakeDisplay(), _rasterizer,
                  {.mode              = RenderMode::kPartialStrip,
                   .primary_surface   = {_strip.data(), _caps.width, StripRows, _caps.width, _caps.format},
                   .prev_cmd_storage  = _previous.data(),
                   .prev_cmd_capacity = _previous.size(),
                   .dirty_config      = {.full_frame_threshold_percent = 95}})
{
    _compositor.InvalidateAll();
}

bool KitPage::takeTap()
{
    const bool tapped = _tapped;
    _tapped           = false;
    return tapped;
}

void KitPage::draw()
{
    _needs_frame = false;
    render(nullptr, nullptr, 0);
}

void KitPage::update()
{
    auto& hal      = GetHAL();
    const auto now = hal.millis();
    if (hal.refreshMooncakeFrameIfNeeded(_compositor)) {
        // Something else drew on the screen: draw all of it again and drop the touch.
        _wait_for_release = true;
        _gesture.Reset();
        _scroll_indicator.reset();
        for (auto& slot : _slots) {
            slot.pressed      = false;
            slot.press_source = PressSource::kNone;
        }
        _needs_frame = true;
    }

    const auto touch = hal.getTouchPoint();
    if (touch.num == 0) {
        _wait_for_release = false;
    }
    const bool down      = touch.num > 0 && !_wait_for_release;
    const Point position = down ? Point{int16_t(touch.x), int16_t(touch.y)} : _position;
    const bool changed =
        down != _touch_down || (down && (position.x != _position.x || position.y != _position.y));
    const uint32_t elapsed = now - _last_frame;
    const bool animating   = _state.HasActiveAnimations() || _scroll_indicator.needsFrame(now);
    if (!changed && !_needs_frame && (!animating || elapsed < FrameMs)) {
        return;
    }

    const InputEvent input{
        down ? (_touch_down ? InputEventType::kPointerMove : InputEventType::kPointerDown) : InputEventType::kPointerUp,
        now, position};
    GestureEvent gestures[2]{};
    const std::size_t count = changed ? _gesture.ProcessPointer(input, gestures, std::size(gestures)) : 0;
    const bool tap          = count > 0 && gestures[0].type == GestureType::kTap;
    _tapped |= tap;
    _touch_down  = down;
    _position    = position;
    _last_frame  = now;
    _needs_frame = false;
    // Buttons take the tap from the pointer events; only scrolling needs the gesture.
    render(changed ? &input : nullptr, count > 0 && !tap ? &gestures[0] : nullptr, std::min<uint32_t>(elapsed, 40));
}

void KitPage::render(const InputEvent* input, const GestureEvent* gesture, uint32_t dt)
{
    const Theme theme{.bg = Black, .gap = 0, .animate_widgets = true};
    const StyleHooks styles{.draw_label = style_label, .draw_button = style_button};

    _list.Clear();
    Canvas canvas(_list, _screen);
    _state.BeginFrame(++_frame);
    const bool was_animating = _state.HasActiveAnimations();
    _state.StepAll(dt, theme.motion_spring, MenuScroll);
    auto& next_hits = _hits[1 - _active_hits];
    next_hits.Clear();
    PageBuilder page({.canvas      = &canvas,
                      .viewport    = _screen,
                      .state_store = &_state,
                      .prev_hits   = &_hits[_active_hits],
                      .next_hits   = &next_hits,
                      .input       = input,
                      .gesture     = gesture,
                      .dt_ms       = dt,
                      .theme       = &theme,
                      .styles      = &styles});
    page.ClearBackground();
    build(page, canvas);
    if (const auto* slot = _state.Find(ScrollId)) {
        _scroll_indicator.draw(_list, _screen, ScrollId, &slot->scroll, _last_frame);
    }
    _active_hits = 1 - _active_hits;
    if (was_animating && !_state.HasActiveAnimations()) {
        _needs_frame = true;  // the scroll range is final only after this pass
    }
    _compositor.RenderFrame(_list);
}

/* ------------------------------------------------------- SelectMenuPage ---- */
namespace {

std::size_t count_items(const std::vector<SelectMenuPage::MenuSection>& sections)
{
    std::size_t count = 0;
    for (const auto& section : sections) {
        count += section.items.size();
    }
    return count;
}

}  // namespace

SelectMenuPage::SelectMenuPage(std::vector<MenuSection> sections)
    : KitPage(count_items(sections), 64), _sections(std::move(sections))
{
}

void SelectMenuPage::update()
{
    _clicked = nullptr;
    KitPage::update();
    if (_clicked && _clicked->onClick) {
        _clicked->onClick();
    }
}

void SelectMenuPage::build(PageBuilder& page, Canvas&)
{
    page.ScrollView({.id = ScrollId, .gap = 0, .show_scrollbar = false, .scroll_config = MenuScroll}, [&] {
        page.Spacer(36);
        int id = 0;
        for (const auto& section : _sections) {
            page.Label({.text = section.title.c_str(), .role = TextRole::kTitle, .height = 28});
            page.Spacer(24);
            for (const auto& item : section.items) {
                page.HStack({.gap = 0, .height = ButtonHeight}, [&] {
                    page.Spacer((screen().width - ButtonWidth) / 2);
                    if (page.Button({.id     = WidgetId(10 + id),
                                     .label  = item.label.c_str(),
                                     .width  = ButtonWidth,
                                     .height = ButtonHeight})
                            .clicked) {
                        _clicked = &item;
                    }
                });
                page.Spacer(21);
                ++id;
            }
            page.Spacer(5);
        }
        page.Spacer(46);
    });
}

/* ------------------------------------------------------------- InfoPage ---- */
InfoPage::InfoPage(std::string title, std::string text, bool showBar)
    : KitPage(0, 48), _title(std::move(title)), _text(std::move(text)), _show_bar(showBar)
{
}

void InfoPage::setText(const std::string& text)
{
    if (text != _text) {
        _text = text;
        redraw();
    }
}

void InfoPage::setProgress(int percent)
{
    if (percent != _percent) {
        _percent = std::clamp(percent, 0, 100);
        redraw();
    }
}

void InfoPage::build(PageBuilder&, Canvas& canvas)
{
    const auto title = wrap(_title, TextWidth);
    const auto text  = wrap(_text, TextWidth);
    const int middle = screen().height / 2;

    if (_show_bar) {
        constexpr int16_t Width = 300, Height = 18;
        const Rect track{int16_t((screen().width - Width) / 2), int16_t(middle - 10 - Height / 2), Width, Height};
        draw_lines(canvas, 1, screen(), track.y - 40 - int(title.size()) * Font.line_height, title, White);
        canvas.RoundRect(2, track, Height / 2, BarTrack);
        if (_percent > 0) {
            const int16_t fill = std::max<int>(Height, Width * _percent / 100);
            canvas.RoundRect(3, {track.x, track.y, fill, Height}, Height / 2, BarFill);
        }
        // From a fixed top: a second line of progress does not move the first one.
        draw_lines(canvas, 4, screen(), track.Bottom() + 24, text, TextGray);
        return;
    }

    constexpr int Gap = 24;
    const int height  = (title.size() + text.size()) * Font.line_height + Gap;
    const int top     = middle - height / 2;
    draw_lines(canvas, 1, screen(), top, title, White);
    draw_lines(canvas, 4, screen(), top + int(title.size()) * Font.line_height + Gap, text, TextGray);
}

/* --------------------------------------------------------------- QrPage ---- */
QrPage::QrPage(std::string title, std::vector<std::string> buttons)
    : KitPage(buttons.size(), 48), _title(std::move(title)), _buttons(std::move(buttons))
{
}

void QrPage::setQr(std::string_view data)
{
    if (data == _qr_data) {
        return;
    }
    _qr_data = data;
    _qr.clear();
    _qr_size = 0;
    ++_qr_id;
    redraw();
    if (_qr_data.empty()) {
        return;
    }

    constexpr int MaxSize = 168;  // with the quiet zone of 4 modules on each side: 200
    QRCode code{};
    std::vector<uint8_t> modules;
    // Version 10 holds 271 bytes, more than any text shown here.
    for (uint8_t version = 2; version <= 10; ++version) {
        modules.assign(lgfx_qrcode_getBufferSize(version), 0);
        if (lgfx_qrcode_initText(&code, modules.data(), version, ECC_LOW, _qr_data.c_str()) != 0) {
            continue;
        }
        _module_size = std::max(1, MaxSize / code.size);
        _qr_size     = code.size * _module_size;
        _qr.resize(_qr_size * _qr_size);
        for (int y = 0; y < _qr_size; ++y) {
            for (int x = 0; x < _qr_size; ++x) {
                const bool dark = lgfx_qrcode_getModule(&code, x / _module_size, y / _module_size);
                _qr[y * _qr_size + x] = dark ? 0xff : 0;
            }
        }
        return;
    }
}

void QrPage::setText(const std::string& text)
{
    if (text != _text) {
        _text = text;
        redraw();
    }
}

int QrPage::takeButton()
{
    const int button = _button;
    _button          = -1;
    return button;
}

void QrPage::build(PageBuilder& page, Canvas& canvas)
{
    constexpr int16_t RowHeight = 56, SmallButton = 130, Gap = 12;
    const int16_t center = screen().width / 2;
    draw_centered(canvas, 1, {0, 26, screen().width, Font.line_height}, _title, White);

    int y = 60;
    if (_qr_size > 0) {
        const int16_t quiet = 4 * _module_size;
        const int16_t size  = _qr_size + 2 * quiet;
        const Rect card{int16_t(center - size / 2), int16_t(y), size, size};
        canvas.FillRect(2, card, White);
        // The id changes with the code, so a new code is drawn even where its size is the same.
        canvas.AlphaMask(SubDrawId(3, _qr_id), {int16_t(card.x + quiet), int16_t(card.y + quiet)}, _qr.data(), _qr_size,
                         _qr_size, _qr_size, 8, Black);
        y = card.Bottom() + Gap;
    }
    draw_lines(canvas, 4, screen(), y, wrap(_text, TextWidth), TextGray);

    if (_buttons.empty()) {
        return;
    }
    const int16_t row = _buttons.size() * SmallButton + (_buttons.size() - 1) * Gap;
    page.Spacer(368);
    page.HStack({.gap = 0, .height = RowHeight}, [&] {
        page.Spacer(center - row / 2);
        for (std::size_t i = 0; i < _buttons.size(); ++i) {
            if (i > 0) {
                page.Spacer(Gap);
            }
            const bool last = i + 1 == _buttons.size();
            if (page.Button({.id      = WidgetId(10 + i),
                             .label   = _buttons[i].c_str(),
                             .width   = SmallButton,
                             .height  = RowHeight,
                             .variant = last ? ButtonVariant::kPrimary : ButtonVariant::kSecondary})
                    .clicked) {
                _button = i;
            }
        }
    });
}

}  // namespace view
