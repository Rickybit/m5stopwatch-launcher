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
const std::string& password();

// The "WIFI:..." text a phone camera reads to join the network.
std::string qr_payload(const std::string& ssid);

// Makes an access point configuration require the password (WPA2).
void require_password(wifi_config_t& config);

// For an access point that is already running without one. Anyone who joined in between
// is disconnected.
esp_err_t protect_running_ap();

}  // namespace setup_ap
