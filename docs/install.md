# Install and use

[日本語](install.ja.md)

How to write the launcher to the watch, connect it to Wi-Fi and install apps from a store.

## Before you start

- The launcher uses a different partition layout from M5Stack's stock firmware. The first install erases part of the watch's flash, so Wi-Fi settings, Bluetooth pairings and badge images are lost.
- You can go back to the stock firmware at any time ([Go back to the stock firmware](#go-back-to-the-stock-firmware)).

## 1. Write the launcher

### Write it with M5Burner

The launcher is being prepared for M5Burner. Once it is listed, the steps are:

1. Open the [web version of M5Burner](https://burner.m5stack.com) in Chrome or Edge and choose StopWatch as the device.
2. Choose **m5stopwatch-launcher**.
3. For the first install, turn on **Erase whole flash before burning** and write it.

When you update the launcher later, turn that option off. Your installed apps, Wi-Fi settings and the settings apps saved stay.

### Write it over USB

You need [PlatformIO](https://platformio.org/) (`pio`) and [uv](https://docs.astral.sh/uv/) (`uvx`) to run esptool. `<PORT>` is the watch's USB serial port (on macOS, something like `/dev/cu.usbmodem1101`).

```sh
# optional: back up the whole flash first
uvx esptool --chip esp32s3 --port <PORT> read-flash 0 0x1000000 backup.bin
# first time only: erase the slots, NVS and storage (0x520000 to 0xff0000)
uvx esptool --chip esp32s3 --port <PORT> erase-region 0x520000 0xad0000
# write the bootloader, the partition table and the launcher
pio run -d menu -t upload --upload-port <PORT>
```

After the first time, run only the last command, `pio run`. The apps in the slots and your settings stay.

If the watch has an older launcher (one with NVS at `0x9000`), see [Moving an existing watch to this layout](spec/app-manager.md#moving-an-existing-watch-to-this-layout) in the reference.

## 2. Connect to Wi-Fi

1. Open **Apps** in the launcher, choose **Browse apps**, then **Set up Wi-Fi**. The watch opens a setup access point and shows a QR code, a password and `192.168.4.1`.
2. Scan the QR code with your phone's camera to join the access point.
3. Open `192.168.4.1` in a browser, choose your Wi-Fi network and save.
4. Tap **OK** on the watch. The access point closes and the watch connects to the saved Wi-Fi. Wait a few seconds and tap the screen to see the app list.

**Settings > Device > Setup AP** opens the same access point. Use it to change the settings later, or when **Apps** shows `Store not set`.

## 3. Install apps

In the launcher, button A (yellow) moves to the previous item, button B (blue) to the next one, and a tap opens the item. To get back to the launcher from the watch's screens, hold A and B together.

1. Open **Apps** in the launcher.
2. Choose **Browse apps** under **Store** to see the store's apps.
3. Choose an app and then a version, and the install starts. If no slot is free, choose which app to replace.
4. When the install finishes, the app appears in the launcher's list. Choosing it restarts the watch into that app.

In the App Manager, holding A and B together goes back one screen.

### Update and delete

Choose a slot under **Apps > App slots** to see these items:

| Item | What it does |
|---|---|
| `Open <name>` | Starts the app |
| `Update to <version>` | Updates to a newer version in the store. It appears after the store's list has been loaded with **Browse apps** or **Reload list** |
| `Reinstall <version>` | Installs the same version again |
| `Other versions` | Installs another version you choose |
| `Delete` | Deletes the app from the slot. The store is not changed |

### Get back to the launcher from an app

- If the app has a way back to the launcher, use it. How it works depends on the app.
- From an app without one, or one that has stopped responding, hold button A for 3 seconds while powering on or resetting the watch. Only the record of what to start is erased, and the launcher starts. Your apps and settings stay.

## Change the icons

Any app in the launcher can have a picture from your phone as its icon: the apps you installed, and the ones that come with the launcher.

1. Open **Settings > Launcher > Icons** on the watch. The watch opens an access point and shows a QR code, a password and `192.168.4.1`.
2. Scan the QR code with your phone's camera to join it, and open `192.168.4.1` in a browser.
3. Choose an app, then a picture. Drag the picture to place it and pinch to zoom. **Shape** is a circle, a rounded square or a square.
4. **Save icon** stores it on the watch. **Back to the original icon** undoes the change.
5. When you are finished, tap **Done** on the phone or the watch. The watch connects to your Wi-Fi again.

Icons stay when you update the app or the launcher. Deleting an app under **Apps**, or replacing it with another one, deletes its icon too.

## Update the launcher

When a new launcher is released, `Update to <version>` appears under **Menu** on the **Apps** home screen once the store's list has been loaded. Choosing it shows how to write it with M5Burner.

The launcher itself is not updated over Wi-Fi. Write it with M5Burner with **Erase whole flash before burning** turned off. Your apps and settings stay.

## Switch stores

At first the watch uses the store built into the launcher (for the M5Burner version, the public store `https://m5stopwatch-launcher.pages.dev`). To use your own store, open **Settings > Device > Setup AP** on the watch, enter the store's URL in **Advanced > Custom OTA URL** on the setup page and save.

```
http://192.168.1.20:8770?token=<APPSTORE_TOKEN>    a LAN store
https://<project>.pages.dev                          a public store
```

Clear the field to go back to the store built into the launcher. To set up a store, see [Run your own store](self-host.md).

## Go back to the stock firmware

In M5Burner, choose the StopWatch stock firmware, turn on **Erase whole flash before burning** and write it (M5Stack's [StopWatch restore guide](https://docs.m5stack.com/en/guide/restore_factory/stopwatch)). If you made a backup before the first install, `uvx esptool --chip esp32s3 --port <PORT> write-flash 0 backup.bin` puts the watch back as it was.

## Troubleshooting

| Message or symptom | Cause and fix |
|---|---|
| `Set up Wi-Fi` | The watch is not connected. Choose the item to open the setup access point ([Connect to Wi-Fi](#2-connect-to-wi-fi)) |
| `Turn on Wi-Fi` | A network is saved but Wi-Fi is off. Choose the item to turn it on |
| `Store not set` | No store URL is set. Set **Custom OTA URL** |
| `The store's catalog is not signed` or another signature error | A store on the internet must be signed with a key built into the launcher. See [Run your own store](self-host.md#public-store-cloudflare-pages) |
| `The store's catalog is signed with a key this watch no longer trusts` | The store signed its catalog with a key this watch has recorded as revoked. The store has to sign it again with a valid key |
| `The store sent an older app list than this watch has already seen` | The store returned an older list than one the watch has already read. Check the store's export |
| After an install, `its name and version could not be saved` | An app has filled the settings storage (NVS) that all apps share. The new app can be opened, but its slot shows no version and no `Update to`. Once NVS has room again, **Reload list** fills them in |
| The watch cannot reach the store | The watch cannot look up host names (mDNS and so on). Give the store's URL as an IP address |
| An app has no way back | Hold button A for 3 seconds while powering on |

All errors are listed under [Loading the app list](spec/app-manager.md#loading-the-app-list) and [Install](spec/app-manager.md#install) in the reference.
