/*
 * SPDX-License-Identifier: MIT
 */
// The access points the watch opens for a phone: the Wi-Fi setup (opened by the
// esp-wifi-connect library) and the badge editor. Both came without a password, so
// anyone nearby could read what the phone sent, the home Wi-Fi password included.
#pragma once

#include <esp_err.h>
#include <esp_wifi_types.h>
#include <string>

namespace setup_ap {

// Random, made once per boot: a phone that has joined can rejoin until the watch restarts.
// Drawn from esp_random() on the first call, which is true hardware randomness only while
// the radio runs: call it first with Wi-Fi started, or after draw_password().
const std::string& password();

// Draws the password now, if it is not drawn yet, with the radio running: Wi-Fi is started
// in station mode for a moment (it neither scans nor connects) and stopped again. Call it
// with Wi-Fi initialised and stopped, before an access point is configured.
esp_err_t draw_password();

// The "WIFI:..." text a phone camera reads to join the network.
std::string qr_payload(const std::string& ssid);

// Makes an access point configuration require the password (WPA2).
void require_password(wifi_config_t& config);

// For an access point that is already running without one. Anyone who joined in between
// is disconnected.
esp_err_t protect_running_ap();

}  // namespace setup_ap
