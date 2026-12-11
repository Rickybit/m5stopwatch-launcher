/*
 * SPDX-License-Identifier: MIT
 */
#include "setup_ap.h"

#include <esp_random.h>
#include <esp_wifi.h>
#include <atomic>
#include <cstring>

namespace setup_ap {

namespace {
std::atomic<bool> _drawn{false};
}

const std::string& password()
{
    // ESP-IDF: esp_random() returns true random numbers while Wi-Fi or Bluetooth is
    // enabled, and only pseudo-random ones otherwise. Every caller runs with the radio on:
    // after the AP has started, or through draw_password().
    static const std::string value = [] {
        // no 0/o or 1/i/l: the password may be typed from the watch's screen
        static constexpr char chars[] = "abcdefghjkmnpqrstuvwxyz23456789";
        std::string text(10, ' ');
        for (char& c : text) {
            c = chars[esp_random() % (sizeof(chars) - 1)];
        }
        _drawn = true;
        return text;
    }();
    return value;
}

esp_err_t draw_password()
{
    // Not bootloader_random_enable(): it takes over the SAR ADC, which the Wi-Fi PHY also
    // uses, and bootloader_random_disable() then powers the ADC down and holds it in reset
    // behind the drivers' backs. Starting Wi-Fi uses only the public API.
    if (_drawn) {
        return ESP_OK;
    }
    esp_err_t ret = esp_wifi_set_mode(WIFI_MODE_STA);
    if (ret == ESP_OK) {
        ret = esp_wifi_start();
    }
    if (ret == ESP_OK) {
        password();
        ret = esp_wifi_stop();
    }
    return ret;
}

std::string qr_payload(const std::string& ssid)
{
    // neither the SSID (M5StopWatch-XXXX) nor the password needs escaping
    return "WIFI:T:WPA;S:" + ssid + ";P:" + password() + ";;";
}

void require_password(wifi_config_t& config)
{
    strlcpy(reinterpret_cast<char*>(config.ap.password), password().c_str(), sizeof(config.ap.password));
    config.ap.authmode        = WIFI_AUTH_WPA2_PSK;
    config.ap.pairwise_cipher = WIFI_CIPHER_TYPE_CCMP;
}

esp_err_t protect_running_ap()
{
    wifi_config_t config = {};
    esp_err_t ret        = esp_wifi_get_config(WIFI_IF_AP, &config);
    if (ret != ESP_OK) {
        return ret;
    }
    if (config.ap.authmode == WIFI_AUTH_WPA2_PSK &&
        password() == reinterpret_cast<const char*>(config.ap.password)) {
        return ESP_OK;
    }
    require_password(config);
    ret = esp_wifi_set_config(WIFI_IF_AP, &config);
    if (ret == ESP_OK) {
        esp_wifi_deauth_sta(0);  // 0: every station
    }
    return ret;
}

}  // namespace setup_ap
