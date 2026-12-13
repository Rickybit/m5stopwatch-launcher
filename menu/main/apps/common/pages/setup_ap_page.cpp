#include "setup_ap_page.h"
#include <hal/hal.h>
#include <hal/utils/setup_ap/setup_ap.h>

namespace view {

SetupApPage::SetupApPage() : QrPage("Scan to set up", {"Off", "OK"})
{
}

void SetupApPage::update()
{
    const auto status = GetHAL().getWifiStatus();
    const bool open   = status.mode == Hal::WifiMode::ConfigAp && !status.apSsid.empty();
    if (open) {
        if (status.apSsid != _ssid) {
            _ssid = status.apSsid;
            setQr(setup_ap::qr_payload(_ssid));
            setText(_ssid + "\nPassword: " + setup_ap::password() + "\n192.168.4.1");
        }
    } else {
        _ssid.clear();
        setQr("");
        if (status.mode == Hal::WifiMode::Connected) {
            setText("\nConnected\n" + status.ssid);
        } else {
            setText(status.enabled ? "\n" + status.message : std::string("\nWi-Fi is off"));
        }
    }

    KitPage::update();

    switch (takeButton()) {
        case 0:
            GetHAL().setWifiEnabled(false, true);
            break;
        case 1:
            if (open) {
                GetHAL().stopWifiConfigAp();
            }
            _done = true;
            break;
        default:
            break;
    }
}

}  // namespace view
