#include "icon_editor.h"

#include <apps/common/app_icons/app_icons.h>
#include <apps/common/key_manager/key_manager.h>
#include <apps/common/pages/pages.h>
#include <hal/hal.h>
#include <hal/utils/config_ap/config_ap.h>
#include <hal/utils/setup_ap/setup_ap.h>

#include <ArduinoJson.h>
#include <esp_http_server.h>
#include <mooncake.h>
#include <mooncake_log.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

extern const char icon_editor_html_start[] asm("_binary_icon_editor_html_start");
extern const char icon_editor_html_end[] asm("_binary_icon_editor_html_end");

namespace icon_editor {

namespace {

constexpr const char* _tag = "IconEditor";

struct App {
    std::string key;
    std::string name;
    const mcui::render::SurfaceView* original;
};
using Apps = std::vector<App>;

/* The apps in the launcher, in its order. */
Apps installed_apps()
{
    Apps apps;
    for (const auto& props : mooncake::GetMooncake().getAllAppProps()) {
        const auto& info = props.info;
        if (info.name.empty() || info.icon == nullptr) {
            continue;  // the launcher itself and the entries of empty slots
        }
        auto key = app_icons::keyOf(info);
        // The same app in two slots has one icon.
        if (std::none_of(apps.begin(), apps.end(), [&](const App& app) { return app.key == key; })) {
            apps.push_back({std::move(key), info.name, static_cast<const mcui::render::SurfaceView*>(info.icon)});
        }
    }
    return apps;
}

/* ---------------------------------- Requests, in the HTTP server's task ---- */
/* The app named by "?key=". Answers the request itself when there is none. */
const App* app_of(httpd_req_t* req)
{
    char query[80] = {}, key[64] = {};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
        httpd_query_key_value(query, "key", key, sizeof(key)) == ESP_OK) {
        for (const auto& app : *static_cast<const Apps*>(req->user_ctx)) {
            if (app.key == key) {
                return &app;
            }
        }
    }
    httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "no such app");
    return nullptr;
}

esp_err_t send_ok(httpd_req_t* req)
{
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{}");
}

esp_err_t get_apps(httpd_req_t* req)
{
    JsonDocument doc;
    auto list = doc["apps"].to<JsonArray>();
    for (const auto& app : *static_cast<const Apps*>(req->user_ctx)) {
        auto item      = list.add<JsonObject>();
        item["key"]    = app.key;
        item["name"]   = app.name;
        item["custom"] = app_icons::exists(app.key);
    }
    std::string body;
    serializeJson(doc, body);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, body.data(), body.size());
}

/* The icon the launcher shows, in the format of the files. */
esp_err_t get_icon(httpd_req_t* req)
{
    const App* app = app_of(req);
    if (app == nullptr) {
        return ESP_FAIL;
    }
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    std::vector<uint8_t> pixels;
    if (app_icons::read(app->key, pixels)) {
        return httpd_resp_send(req, reinterpret_cast<const char*>(pixels.data()), pixels.size());
    }
    // Baked by tools/asset_baker in the panel's format, which is also that of the files.
    const auto& icon = *app->original;
    if (icon.width != app_icons::Size || icon.height != app_icons::Size || icon.stride_bytes != app_icons::Size * 2 ||
        icon.format != mcui::render::PixelFormat::kRgb565Swapped) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "icon format");
        return ESP_FAIL;
    }
    return httpd_resp_send(req, static_cast<const char*>(icon.data), app_icons::FileBytes);
}

esp_err_t set_icon(httpd_req_t* req)
{
    const App* app = app_of(req);
    if (app == nullptr) {
        return ESP_FAIL;
    }
    if (req->content_len != app_icons::FileBytes) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "not a 200 x 200 icon");
        return ESP_FAIL;
    }
    std::vector<uint8_t> pixels(req->content_len);
    for (size_t done = 0; done < pixels.size();) {
        const int got = httpd_req_recv(req, reinterpret_cast<char*>(pixels.data()) + done, pixels.size() - done);
        if (got <= 0) {
            mclog::tagWarn(_tag, "upload broke off after {} bytes", done);
            return ESP_FAIL;
        }
        done += got;
    }
    std::string error;
    if (!app_icons::save(app->key, pixels, error)) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, error.c_str());
        return ESP_FAIL;
    }
    return send_ok(req);
}

esp_err_t reset_icon(httpd_req_t* req)
{
    const App* app = app_of(req);
    if (app == nullptr) {
        return ESP_FAIL;
    }
    if (!app_icons::remove(app->key)) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "cannot write to storage");
        return ESP_FAIL;
    }
    return send_ok(req);
}

}  // namespace

void run()
{
    Apps apps = installed_apps();
    const auto route = [&apps](const char* uri, httpd_method_t method, esp_err_t (*handler)(httpd_req_t*)) {
        httpd_uri_t out{};
        out.uri      = uri;
        out.method   = method;
        out.handler  = handler;
        out.user_ctx = &apps;
        return out;
    };

    view::QrPage page("Scan to set icons", {"Done"});
    page.setText("\nStarting Wi-Fi");
    page.draw();

    input::KeyManager keys;
    badge::config_ap::Site site;
    // EMBED_TXTFILES puts a NUL after the text.
    site.html   = {icon_editor_html_start, size_t(icon_editor_html_end - icon_editor_html_start - 1)};
    site.routes = {
        route("/icons", HTTP_GET, get_apps),
        route("/icon", HTTP_GET, get_icon),
        route("/icon", HTTP_POST, set_icon),
        route("/icon", HTTP_DELETE, reset_icon),
    };
    site.onAccessPoint = [&page](const std::string& ssid) {
        page.setQr(setup_ap::qr_payload(ssid));
        page.setText(ssid + "\nPassword: " + setup_ap::password() + "\n192.168.4.1");
    };
    site.onWait = [&page, &keys]() {
        GetHAL().feedTheDog();
        const auto key = keys.update();
        page.update();
        return page.takeButton() < 0 && key != input::KeyEvent::GoHome && key != input::KeyEvent::GoPrevious;
    };

    if (!GetHAL().runPhonePage(site)) {
        page.setQr("");
        page.setText("\nCannot start Wi-Fi");
        while (site.onWait()) {
        }
    }
    app_icons::release();  // the launcher reads the files again
}

}  // namespace icon_editor
