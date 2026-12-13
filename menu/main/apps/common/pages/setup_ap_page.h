/*
 * Shows how a phone joins the Wi-Fi setup access point: a QR code, and the name and password to
 * type instead. Hal::startWifiConfigAp() opens the access point; OK closes it.
 */
#pragma once

#include "pages.h"
#include <string>

namespace view {

class SetupApPage : public QrPage {
public:
    SetupApPage();
    void update();
    bool isDone() const
    {
        return _done;
    }

private:
    std::string _ssid;
    bool _done = false;
};

}  // namespace view
