/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include <lvgl.h>
#include <cstdint>
#include <smooth_lvgl.hpp>
#include <uitk/short_namespace.hpp>

namespace view {

class LoadingPage {
public:
    LoadingPage(uint32_t bgColor = 0x000000, uint32_t textColor = 0xFFFFFF)
    {
        _panel = std::make_unique<uitk::lvgl_cpp::Container>(lv_screen_active());
        _panel->setBgColor(lv_color_hex(bgColor));
        _panel->align(LV_ALIGN_CENTER, 0, 0);
        _panel->setSize(466, 466);
        _panel->setBorderWidth(0);
        _panel->setRadius(0);

        _msg = std::make_unique<uitk::lvgl_cpp::Label>(_panel->get());
        _msg->setTextFont(&lv_font_montserrat_24);
        _msg->setTextColor(lv_color_hex(textColor));
        _msg->setTextAlign(LV_TEXT_ALIGN_CENTER);
        _msg->align(LV_ALIGN_CENTER, 0, 0);
        _msg->setText("");
        _msg->setWidth(320);
    }

    void setMessage(std::string_view msg)
    {
        _msg->setText(msg);
    }

    // A QR code above the message, which moves down to make room.
    void showQrCode(std::string_view data)
    {
        if (_qr == nullptr) {
            _qr = lv_qrcode_create(_panel->get());  // deleted with the panel
            lv_qrcode_set_size(_qr, 200);
            lv_qrcode_set_dark_color(_qr, lv_color_black());
            lv_qrcode_set_light_color(_qr, lv_color_white());
            lv_qrcode_set_quiet_zone(_qr, true);
            lv_obj_align(_qr, LV_ALIGN_CENTER, 0, -70);
            _msg->setTextFont(&lv_font_montserrat_20);
            _msg->align(LV_ALIGN_CENTER, 0, 105);
        }
        lv_qrcode_update(_qr, data.data(), data.size());
    }

private:
    std::unique_ptr<uitk::lvgl_cpp::Container> _panel;
    std::unique_ptr<uitk::lvgl_cpp::Label> _msg;
    lv_obj_t* _qr = nullptr;
};

}  // namespace view
