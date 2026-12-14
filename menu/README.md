## Changes in this repository

[日本語](README.ja.md)

This folder is the upstream [M5StopWatch-UserDemo](https://github.com/m5stack/M5StopWatch-UserDemo) (MIT, see `LICENSE`) V1.0 with these changes. The upstream README follows below.

- Removed `.github/` (upstream's own workflows).
- Changed `partitions.csv`: `ota_0` 5 MiB (this menu), app slots `ota_1` 4 MiB, `ota_2` and `ota_3` 2 MiB, `nvs` 64 KiB at `0xd20000` (upstream: 16 KiB at `0x9000`, which a menu update through M5Burner erases), `storage` 2.75 MiB at `0xd30000` (see `../docs/spec/app-manager.md`).
- Enabled bootloader menu recovery (`CONFIG_BOOTLOADER_FACTORY_RESET` on Button A / `GPIO2`, 3 s hold at boot, `CONFIG_BOOTLOADER_OTA_DATA_ERASE=y`, `CONFIG_BOOTLOADER_DATA_FACTORY_RESET=""`): holding Button A for 3 seconds on boot clears only `otadata` and returns to `ota_0` without erasing NVS or installed apps.
- Added the App Manager (`main/apps/app_manager/`, launcher entry `Apps`) and the slot code `main/apps/common/app_slots/` (`app_slots.h` is its interface; the code is split into slots, store and NVS records, HTTP, catalog and install): installs, updates, reinstalls and deletes apps in the slots from the app store (`../appstore/`). An image is downloaded into PSRAM and checked before the slot is written, so a failed download keeps the installed app. See `../docs/spec/app-manager.md`.
- Added launcher entries for the apps in the slots (`main/apps/app_slot/`), installed in `main/main.cpp`: up to four per slot, one per launch entry of the app. Opening one writes the mode to NVS (namespace `launch`, key `mode`) and boots the slot. `main/apps/app_launcher/app_launcher.cpp` leaves out entries without a name (empty slots, unused entries).
- Added `scripts/env_config.py`, a PlatformIO pre-script that writes `main/apps/common/app_slots/appstore_config.h` from `APPSTORE_URL` and `APPSTORE_TOKEN` in the repository's `.env`, the store's public keys (`../appstore/store_keys.pem`) and their ids, and the menu's version (`MENU_VERSION`, `git describe`) and build (`MENU_BUILD`, the commit time).
- The App Manager reads the public store over HTTPS (`CONFIG_ESP_HTTP_CLIENT_ENABLE_HTTPS`, full certificate bundle; with the catalog signature check about 76 KB) and checks the catalog's ECDSA signature, and refuses a signed catalog older than one it has already read from that store (NVS `appslots` / `cat…`). The store URL can be changed on the watch in the Wi-Fi setup page (Advanced > Custom OTA URL, NVS `wifi` / `ota_url`).
- A signed catalog can revoke store keys listed before its own signing key in `store_keys.pem` (NVS `appslots` / `rk…`); the App Manager then refuses catalogs signed with them. When the catalog announces a newer menu, Home shows `Menu` > `Update to <version>` with how to install it with M5Burner (the menu still does not update itself over Wi-Fi).
- The screens added here (App Manager, Setup AP, Timezone, the badge's QR code) are MooncakeUI pages in `main/apps/common/pages/` and `main/apps/app_setup/timezone/`.
- Added **Settings > Launcher > Icons** (`main/apps/app_setup/icons/`), which changes the launcher's icons from a phone, and the code that stores and loads them (`main/apps/common/app_icons/`). The badge editor's access point (`main/hal/utils/config_ap/`) can now serve another page for it.
- Added `tools/make_app_icons.py`, which generates the icons `main/assets/images/icon_app_manager.pam` and `icon_app_slot.pam`.
- Added `tools/make_icon.py`, which generates the built-in entry icons `main/assets/images/icon_avatar.pam` and `icon_mac_pad.pam`, shown for launch entries with icon `avatar` and `mac_pad`.
- Both write PAM files through `tools/pam_icon.py`. The four icons are listed in `tools/asset_baker/assets.cmake`, which converts them for the display at build time.
- The access points the watch opens (Wi-Fi setup and badge editing) need a password (WPA2, random each boot, `main/hal/utils/setup_ap/`); upstream leaves them open. The watch shows a QR code that joins them. **Settings > Device > Setup AP** reopens the Wi-Fi setup AP after Wi-Fi is already configured (tapping **OK** reconnects to saved Wi-Fi), and the App Manager opens the same page when the watch is not connected.
- A setting that cannot be written to NVS is logged and reported to the caller (`main/hal/utils/settings/`); upstream restarts the watch. Apps in the slots share NVS and can fill it.
- The clock is set by SNTP (`pool.ntp.org`) once Wi-Fi is connected, and copied to the RTC (`main/hal/hal_network.cpp`).
- The default time zone is `JST-9` instead of `GMT0` (`main/hal/hal_rtc.cpp`), since the clock is now set to UTC by SNTP. It can be changed in **Settings > Time & Date > Timezone** (`main/apps/app_setup/timezone/`: UTC, Japan, Korea, China, Singapore, Sydney, Central Europe, London and the four US zones, with their summer time rules), saved in NVS (`system` / `tz`).
- `PROJECT_VER` is set to `m5stopwatch-launcher` in `CMakeLists.txt`. **Settings > Firmware** shows the upstream version from `version.txt`.
- `upload_port` is removed from `platformio.ini`. Pass the port on the command line: `pio run -t upload --upload-port <PORT>`.

---

# M5StopWatch-UserDemo
M5Stack StopWatch user demo for hardware evaluation. The same firmware supports the C152 and C152-V11 touch controllers, with a multitouch test under **Settings → Diagnostics** on the V11.

## Build

### Fetch Dependencies

```bash
python3 ./fetch_repos.py
```

### Tool Chains

[ESP-IDF v5.5.5](https://docs.espressif.com/projects/esp-idf/en/v5.5.5/esp32s3/index.html)

### Build

```bash
idf.py -DIDF_TARGET=esp32s3 build
```

### Flash

```bash
idf.py flash
```

## FluidBox Integration
With genuine thanks to [omiya-bonsai](https://github.com/omiya-bonsai) for the open-source "FluidBox" fluid simulation demo for the M5Stack Stopwatch.
Incorporated into the *M5StopWatch-UserDemo* project by [Simon J. Stuart](https://github.com/LK-Simon)

## Power LED Off while Display On
Incorporated into the *M5StopWatch-UserDemo* project by [Simon J. Stuart](https://github.com/LK-Simon) the green power indicator LED will now switch off when the AMOLED display is on. This will save a small amount of power, but also eliminate the distracting green LED when it is not necessary.

## PlatformIO/PIOArduino build support
Incorporated into the *M5StopWatch-UserDemo* project by [Simon J. Stuart](https://github.com/LK-Simon) you can now load the repository folder in Visual Studio Code with either PlatformIO or PIOArduino installed, and build/upload the demo directly to your M5Stack StopWatch device.

The pinned platform requires Core 6.2 or newer. The command below uses [PIOArduino Core 6.2.0](https://pypi.org/project/pioarduino/6.2.0/).

```bash
pio run -e m5stack-stopwatch
```

See [the SDL simulator instructions](simu/README.md) for desktop builds.
