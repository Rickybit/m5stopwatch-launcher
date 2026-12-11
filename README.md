# m5stopwatch-launcher

[日本語](README.ja.md)

A launcher menu with an app store for the M5Stack StopWatch: install, update and delete apps over Wi-Fi. Unofficial, not made by M5Stack.

M5Stack StopWatch 用の非公式ランチャーとアプリストアです。Wi-Fi 経由でアプリを入れたり、更新したり、消したりできます。

> Work in progress. This repository has the menu and the store. The apps (a voice chat avatar and others) will be added later.

## How it works

```
 build machine                         Cloudflare Pages                      StopWatch
+------------------------+  export   +---------------------------+  HTTPS  +-------------------------+
| appstore/publish.py    | --------> | catalog.json + .sig       | <------ | menu (ota_0): Apps      |
|  --store: a git folder |  wrangler | apps/<id>/<version>.bin   |         | slots ota_1, ota_2,     |
|  (one commit/version)  |           | (static, signed catalog)  |         |       ota_3             |
+------------------------+           +---------------------------+         +-------------------------+
```

- The menu is M5Stack's StopWatch demo launcher with an **Apps** entry (the App Manager). It keeps up to three apps in the slots `ota_1` (4 MiB), `ota_2` and `ota_3` (2 MiB each), and adds a launcher entry for each.
- The store is a git repository with every published version (`appstore/server.py`). It can be served on the LAN, or exported as a static site to Cloudflare Pages.
- The watch checks the catalog's ECDSA signature with the public keys built into the menu (`appstore/store_keys.pem`), and every image's SHA-256 against the catalog.
- The menu itself is updated only over USB (M5Burner). The catalog can announce a new menu, which the App Manager shows, and a catalog signed with the spare key can revoke a leaked signing key (`server.py revoke-key`) without a USB update.

Details: [docs/spec/app-manager.md](docs/spec/app-manager.md).

## Requirements

- M5Stack StopWatch
- [PlatformIO](https://platformio.org/) (`pio`); the pioarduino platform and the menu's components are downloaded on the first build
- Python 3.10 or later and git, for the store
- For the public store: a Cloudflare account and [wrangler](https://developers.cloudflare.com/workers/wrangler/) (`npx wrangler`)

## Build and flash the menu

```sh
pio run -d menu -t upload --upload-port <PORT>
```

`<PORT>` is the watch's USB serial port, for example `/dev/cu.usbmodem1101`. This writes the bootloader, the partition table and the menu. The partition table differs from M5Stack's original firmware, so erase the slots and `storage` once before the first flash ([moving to this layout](docs/spec/app-manager.md#moving-an-existing-watch-to-this-layout)); M5Burner's **Erase whole flash** does the same.

On the watch, set Wi-Fi in the launcher's Wi-Fi setup page. The store URL goes in the same page, under **Advanced > Custom OTA URL**, or into `.env` (`APPSTORE_URL`) before building.

Builds for other people (the public store URL and keys built in, nothing from `.env`), for M5Burner:

```sh
python3 tools/public_build.py --store-url https://<project>.pages.dev
```

## Run a store

```sh
python3 appstore/server.py keygen ~/.config/m5-appstore/signing.pem > appstore/store_keys.pem   # once
python3 appstore/publish.py <app>/.pio/build/<env>/firmware.bin --id hello --name Hello --store ~/m5-appstore/apps
python3 appstore/server.py --store ~/m5-appstore/apps export ~/m5-appstore/site --key ~/.config/m5-appstore/signing.pem
npx wrangler pages deploy ~/m5-appstore/site --project-name <project>
```

A LAN store (`server.py serve`, for example on a home server) and the HTTP API: [store server](docs/spec/app-manager.md#store-server-appstoreserverpy). The public store: [Cloudflare Pages](docs/spec/app-manager.md#public-store-cloudflare-pages). Writing apps for the slots: [writing an app](docs/spec/app-manager.md#writing-an-app-for-a-slot).

## Credits and license

- `menu/` is [M5StopWatch-UserDemo](https://github.com/m5stack/M5StopWatch-UserDemo) by M5Stack (MIT, `menu/LICENSE`); the changes are listed in [menu/README.md](menu/README.md).
- Inspired by [n-yokomachi/m5-stopwatch-avatar](https://github.com/n-yokomachi/m5-stopwatch-avatar) (MIT), a voice chat avatar for the StopWatch; parts of its menu code are still in `menu/`.
- Everything else: MIT License (`LICENSE`). Components and fonts in the menu image: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
