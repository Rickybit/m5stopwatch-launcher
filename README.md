# m5stopwatch-launcher

[日本語](README.ja.md)

A launcher and app store for putting your own firmware on the M5Stack StopWatch without a USB cable. A program you write with ESP-IDF or Arduino becomes an app for the watch once it follows a few rules. The watch keeps up to three apps, and you switch between them from the launcher.

Not an official M5Stack project.

> Work in progress. This repository has the launcher and the store. An AI agent app is being developed in a separate repository; it will go on the public store once it is released.

## What it does

- Install, update and delete your own firmware from the watch's screen over Wi-Fi, once it is published to a store. No need to plug the watch in over USB after every build.
- Keep up to three apps and switch between them. Next to the launcher there is one 4 MiB slot and two 2 MiB slots. Installed apps appear in the launcher's list; choosing one restarts the watch into that app.
- Run your own store. The store needs only Python and git. It runs on a server on your home LAN or on Cloudflare Pages (free), and the watch's settings choose which one to use.
- Use any picture from your phone as an app's icon in the launcher.
- Get back when something goes wrong.
  - If a download or a check fails, the app already in the slot stays.
  - Hold button A (yellow) for 3 seconds while powering on to get back to the launcher from any app.
  - The watch checks the store's signature and each app's hash before it writes anything.
  - After the first install, update the launcher through M5Burner with **Erase whole flash** turned off, and your Wi-Fi settings and installed apps stay.

## Guides

| I want to | Read |
|---|---|
| Put the launcher on the watch and install apps | [Install and use](docs/install.md) |
| Turn my own firmware into an app and publish it | [Turn your firmware into an app](docs/make-apps.md) |
| Run my own store (on the LAN or on Cloudflare Pages) | [Run your own store](docs/self-host.md) |
| Learn how slots, signing and the HTTP API work | [App Manager and app store reference](docs/spec/app-manager.md) |

## How it works

```
 build machine                  store                                 StopWatch
+---------------------+       +------------------------------+      +------------------------------+
| pio run / idf.py    | ----> | LAN: appstore/server.py      | <--- | launcher (ota_0): Apps       |
| appstore/publish.py |       |  or                          | Wi-Fi| slots: ota_1 4 MiB           |
+---------------------+       | Cloudflare Pages (signed,    |      |        ota_2 2 MiB           |
                              |  static copy of the store)   |      |        ota_3 2 MiB           |
                              +------------------------------+      +------------------------------+
```

- The launcher (`ota_0`) is M5Stack's StopWatch demo ([M5StopWatch-UserDemo](https://github.com/m5stack/M5StopWatch-UserDemo)) with an **Apps** entry (the App Manager) that manages the apps.
- The store keeps every published version of every app in a git repository. Cloudflare Pages serves a signed static site exported from that repository.
- The watch downloads an app into PSRAM first, checks the catalog's signature and the app's SHA-256, and only then writes it to a slot.
- The launcher itself is updated only over USB (M5Burner). The catalog can announce a new launcher, which the App Manager shows, and a catalog signed with the spare key can revoke a leaked signing key (`server.py revoke-key`). Both reach the watch without a USB update.

## Terms

| Term | Meaning |
|---|---|
| Launcher | The menu in `ota_0`. It shows the watch's own features (clock, stopwatch, settings and so on) and the list of apps |
| Apps (App Manager) | The screen in the launcher that installs and deletes apps |
| Slot | A place for an app: `ota_1` (4 MiB), `ota_2` (2 MiB) and `ota_3` (2 MiB) |
| App | ESP32-S3 firmware that goes in a slot |
| Store | Where apps come from: a LAN store (`appstore/server.py`) or the public store (Cloudflare Pages) |

## Current limits

- An app can be up to 4 MiB. An app over 2 MiB fits only in `ota_1`.
- App names are ASCII only. An app cannot bring its own icon: the store picks one of three built-in icons. On the watch you can replace any icon with a picture from your phone.
- The launcher cannot update itself over Wi-Fi. Update it with M5Burner or over USB.
- More limits: [Limits](docs/spec/app-manager.md#limits) in the reference.

## Build the launcher

For developers. The build uses [PlatformIO](https://platformio.org/) (`pio`). The first build downloads the pioarduino platform and the components the menu uses.

```sh
pio run -d menu -t upload --upload-port <PORT>
```

This writes the bootloader, the partition table and the launcher. Before the first flash on a watch that still has M5Stack's firmware, erase the slots and the rest first: see [Install and use](docs/install.md#write-it-over-usb).

If a `.env` file (see [`.env.example`](.env.example)) is in the repository root at build time, the store URL and token in it are built into the launcher. Images for M5Burner are made with `tools/public_build.py` ([Run your own store](docs/self-host.md#build-a-launcher-for-m5burner)).

## Credits and license

- `menu/` is based on M5Stack's [M5StopWatch-UserDemo](https://github.com/m5stack/M5StopWatch-UserDemo) (MIT, `menu/LICENSE`). The changes are listed in [menu/README.md](menu/README.md).
- Inspired by [n-yokomachi/m5-stopwatch-avatar](https://github.com/n-yokomachi/m5-stopwatch-avatar) (MIT), a voice chat avatar for the StopWatch; parts of its code are still in `menu/`.
- Everything else is under the MIT License (`LICENSE`). Components and fonts in the launcher image are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
