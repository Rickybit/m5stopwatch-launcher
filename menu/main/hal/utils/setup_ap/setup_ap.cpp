/*
 * SPDX-License-Identifier: MIT
 */
#include "setup_ap.h"

#include <esp_random.h>
#include <esp_wifi.h>
#include <cstring>

namespace setup_ap {

const std::string& password()
{
    static const std::string value = [] {
        // no 0/o or 1/i/l: the password may be typed from the watch's screen
        static constexpr char chars[] = "abcdefghjkmnpqrstuvwxyz23456789";
        std::string text(10, ' ');
        for (char& c : text) {
            c = chars[esp_random() % (sizeof(chars) - 1)];
        }
        return text;
    }();
    return value;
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
