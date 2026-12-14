/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <esp_http_server.h>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace badge::config_ap {

struct SlotState {
    std::size_t slot = 0;
    bool hasImage    = false;
    bool isActive    = false;
};

struct BadgeState {
    std::size_t slotCount  = 0;
    std::size_t activeSlot = 0;
    std::vector<SlotState> slots;
};

struct UploadRequest {
    std::size_t slot = 0;
    std::vector<uint8_t> data;
};

using UploadHandler    = std::function<bool(const UploadRequest&, std::string&)>;
using StateHandler     = std::function<BadgeState()>;
using ImageHandler     = std::function<bool(std::size_t, std::vector<uint8_t>&, std::string&)>;
using SetActiveHandler = std::function<bool(std::size_t, std::string&)>;
using DeleteHandler    = std::function<bool(std::size_t, std::string&)>;

struct Callbacks {
    UploadHandler onUpload;
    StateHandler onGetState;
    ImageHandler onGetImage;
    SetActiveHandler onSetActive;
    DeleteHandler onDelete;
    // the access point is up; the text of a QR code that joins it
    std::function<void(std::string_view)> onAccessPoint;
};

bool run(const std::function<void(std::string_view)>& onLog, const Callbacks& callbacks);

/* Another page on the same access point in place of the badge editor. A POST to /close ends it,
 * as on the badge page. */
struct Site {
    std::string_view html;             // answers "/"
    std::vector<httpd_uri_t> routes;   // the page's own; their handlers run in the server's task
    std::function<void(const std::string& ssid)> onAccessPoint;  // the access point is up
    std::function<bool()> onWait;      // called over and over until it returns false
};

bool run(const Site& site);

}  // namespace badge::config_ap
