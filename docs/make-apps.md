# Turn your firmware into an app

[日本語](make-apps.ja.md)

A program you write for the StopWatch with ESP-IDF or Arduino (PlatformIO) can go in a slot if it follows a few rules. Publish it to a store, and you can install and update it from the watch without plugging it in over USB.

## Steps

1. Build as usual (`pio run` or `idf.py build`).
2. Publish it to a store with `appstore/publish.py`.
3. Install it from **Apps** on the watch. Later builds are installed with **Update to**.

## Rules

### 1. Provide a way back to the launcher

Without one, the app keeps starting. Holding button A for 3 seconds while powering on gets you back, but doing that every time is tedious. Call this function from a button or similar:

```cpp
#include <stdio.h>
#include <esp_ota_ops.h>
#include <esp_system.h>

// Restarts into the menu. Returns only when that is not possible, with the reason to show.
const char* returnToMenu() {
    const esp_partition_t* menu =
        esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, nullptr);
    if (menu == nullptr) return "No menu in ota_0";
    esp_err_t err = esp_ota_set_boot_partition(menu);  // verifies the image in ota_0
    if (err != ESP_OK) {
        printf("menu: ota_0 not bootable: %s\n", esp_err_to_name(err));
        return "The menu is broken: flash it again over USB";
    }
    esp_restart();
}
```

If the launcher image fails verification, `esp_ota_set_boot_partition` refuses to switch. Show the reason on screen and stay in the app: restarting anyway starts the same app again.

### 2. Do not update yourself over the air

Arduino's `Update` and `ArduinoOTA`, and ESP-IDF's `esp_ota_get_next_update_partition(NULL)` and `esp_https_ota`, write to the "next" OTA partition. From `ota_3` the next one is `ota_0`, so they overwrite the launcher. Leave updates to the App Manager.

### 3. Over USB, write to a slot's address

`pio run -t upload` and `idf.py flash` write the bootloader and the partition table, and write the app to the first app partition (`ota_0`), so the launcher is gone. To try an app over USB, write it to a slot's address with esptool ([Try it quickly while developing](#try-it-quickly-while-developing)).

### 4. Use the same partition table

- Use a copy of `menu/partitions.csv`: in PlatformIO as `board_build.partitions`, in ESP-IDF as `CONFIG_PARTITION_TABLE_CUSTOM_FILENAME`. Code that looks up NVS or the FAT `storage` partition by name expects this table. `storage` is shared by every app.
- In ESP-IDF, leave `CONFIG_PARTITION_TABLE_OFFSET` at its default, `0x8000`. The app reads the partition table from that offset at run time, so with another offset it cannot find NVS and the rest when it runs from a slot.

### 5. Keep only settings in NVS

NVS (64 KiB) is shared by the launcher and every app. If an app fills it, the launcher can no longer save Wi-Fi settings or slot records.

- Use a namespace of your own, at most 15 characters long.
- Keep data that keeps growing, such as logs and histories, in files on `storage`. Use a folder of your own, and leave `icons` and `badge` alone: they hold the launcher's icons and badge images.

### Optional: several launcher entries

An app can have up to four launcher entries. For example, publishing it with `--entry Avatar=0:avatar --entry "Mac Pad=1:mac_pad"` puts **Avatar** and **Mac Pad** in the launcher. At startup the app reads NVS namespace `launch`, key `mode` (u8), to tell which entry started it. A missing key means mode 0.

## Sizes

| Slot | Fits |
|---|---|
| `ota_1` | up to 4 MiB |
| `ota_2`, `ota_3` | up to 2 MiB |

Image sizes measured with pioarduino 55.03.312, Arduino, M5Unified and ArduinoJson:

| Contents | Image size |
|---|---|
| Display, IMU, JSON | 0.64 MiB |
| + Wi-Fi, HTTP | 1.24 MiB |
| + BLE | 1.46 MiB |
| + one size of Japanese font (M5GFX `lgfxJapanGothic_24`) | 1.73 MiB |
| A voice chat app with a 1.9 MiB Japanese font (Noto Sans JP) | 3.68 MiB |

PlatformIO checks the size against the first app partition (5 MiB), so it does not warn about an image over 2 MiB. `publish.py` shows which slots an image fits.

## Publish

```sh
# publish to a LAN server.py (uses APPSTORE_URL and APPSTORE_ADMIN_TOKEN from .env)
python3 appstore/publish.py <app>/.pio/build/<env>/firmware.bin --id hello --name Hello

# add it straight to a store folder, without a server
python3 appstore/publish.py <image> --id hello --name Hello --store ~/m5-appstore/apps
```

- In an ESP-IDF project the image is `build/<project name>.bin`.
- The version comes from `git describe` in the app's repository. For a readable version, tag it, for example `git tag v1.0.0`.
- With `--dry-run`, `publish.py` checks the image and shows what it would send, without publishing.
- To put the app on the public store (Cloudflare Pages), export the store and deploy it afterwards ([Run your own store](self-host.md#public-store-cloudflare-pages)).

All options: [Publishing](spec/app-manager.md#publishing-appstorepublishpy) in the reference.

## Try it quickly while developing

- Over Wi-Fi: publish to a LAN store with `publish.py`, run **Reload list** in **Apps** on the watch, then choose **Update to** on the slot.
- Over USB: write the image straight to a slot's address with esptool.

  ```sh
  uvx esptool --chip esp32s3 --port <PORT> write-flash 0x520000 <app>/.pio/build/<env>/firmware.bin   # ota_1
  ```

  `ota_2` is at `0x920000` and `ota_3` at `0xb20000`. An app written this way appears in the launcher under a name like **App 1**. Once it matches a version published to the store, it switches to the published name.

## Checklist before publishing

- [ ] There is a way back to the launcher
- [ ] No `Update`, `ArduinoOTA`, `esp_ota_get_next_update_partition(NULL)` or `esp_https_ota`
- [ ] Uses `menu/partitions.csv`, with the partition table at `0x8000`
- [ ] NVS holds only settings, in a namespace of its own of at most 15 characters
- [ ] Checked which slots it fits with `publish.py --dry-run`
