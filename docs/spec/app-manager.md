# App Manager and app store

[日本語](app-manager.ja.md)

> This is the reference for how it works. For step-by-step guides, see [Install and use](../install.md), [Turn your firmware into an app](../make-apps.md) and [Run your own store](../self-host.md).

The watch keeps up to three separately built programs next to the launcher menu. The launcher's **Apps** entry (the App Manager) installs them over Wi-Fi from an app store, updates and reinstalls them, and deletes them. The store keeps every version ever published in a git repository on the LAN (`appstore/server.py`); the public store is a signed static copy of it on Cloudflare Pages ([Public store](#public-store-cloudflare-pages)).

```
 build machine (Mac)                    store (Ubuntu, LAN)                    StopWatch
+---------------------+   HTTP PUT    +------------------------+   HTTP GET   +-----------------------+
| pio run             | ------------> | appstore/server.py     | <----------- | menu (ota_0): Apps    |
| appstore/publish.py |  admin token  | git repo: one commit   |  read token  | ota_1 4 MiB           |
+---------------------+               | and tag per version    |              | ota_2 2 MiB           |
                                      +------------------------+              | ota_3 2 MiB           |
                                                                              +-----------------------+
```

## Slots

| Slot | Partition | Offset | Size | Takes |
|---|---|---|---|---|
| (menu) | `ota_0` | `0x20000` | 5 MiB | the launcher menu |
| 1 | `ota_1` | `0x520000` | 4 MiB | any app up to 4 MiB |
| 2 | `ota_2` | `0x920000` | 2 MiB | apps up to 2 MiB |
| 3 | `ota_3` | `0xb20000` | 2 MiB | apps up to 2 MiB |

The full table is [`menu/partitions.csv`](../../menu/partitions.csv): `otadata` at `0xd000`, `phy_init` at `0xf000`, the four app partitions above, `nvs` (64 KiB) at `0xd20000`, `storage` (FAT, 2.75 MiB) at `0xd30000` and `coredump` at `0xff0000`. An ESP32 app image runs from any OTA partition, so the slot is chosen when the app is installed, not when it is built.

`nvs` is shared by the menu and every app: the menu's Wi-Fi settings and slot records, and whatever the apps save. It lies after the slots so that a menu update through M5Burner, which writes everything from `0x0` to the end of the menu, does not erase it (M5Stack's table has it at `0x9000`, 16 KiB). 64 KiB is about 1,900 entries of 32 bytes; a fresh watch uses about 180.

When no slot is chosen, the App Manager installs into:

1. the slot that already holds the same app (an update replaces it), else
2. the smallest empty slot that fits the image, else
3. a slot the user picks from the ones that fit (the app in it is replaced after a confirmation).

The record of what is in a slot is kept in NVS, namespace `appslots`, key = partition label (`ota_1` ...), as JSON: `id`, `name`, `version`, `icon`, `url`, `sha256`, `size` and `entries`. A slot written over USB has no record; it is listed as `App N`, or by the image's project name when that is not the Arduino core's `arduino-lib-builder`. When the app list is loaded and such a slot's image (its appended SHA-256) matches a version on the store, the record is filled in from the store.

## Launcher

| Entry | What it does |
|---|---|
| one per launch entry of each installed app | Opening it writes the entry's mode to NVS (namespace `launch`, key `mode`, u8), checks the image, sets the slot as the boot partition and restarts. |
| `Apps` | The App Manager |

An app has one launch entry (its name, mode 0) unless it was published with `--entry`; it can have up to four. For example, an app published with `--entry Avatar=0:avatar --entry "Mac Pad=1:mac_pad"` gets two: `Avatar` (mode 0) and `Mac Pad` (mode 1). The menu creates four entry slots per app slot at boot and hides the unused ones and those of empty slots.

Entry icons are built in: `avatar` (the eyes), `mac_pad`, and a tile with a down arrow for anything else.

### Changing icons

**Settings > Launcher > Icons** opens a page on the same access point as the badge editor (WPA2, joined with a QR code). The phone's browser crops and converts the picture; the watch stores what it receives on `storage`. The launcher shows a stored icon in place of the original.

| | |
|---|---|
| File | `/spiflash/icons/<key>.565`: 200 x 200 pixels of RGB565, high byte first, and nothing else (80,000 bytes) |
| Key of an app from the store | `app-<id>-<mode>`. It does not name the slot, so the icon stays through updates and in another slot |
| Key of a slot without a record | `usb-<name shown>`. When loading the app list fills in the record, the key becomes `app-…` and the original icon is back |
| Key of the menu's own apps | `sys-<name>` |

- A file that is missing or is not 80,000 bytes long leaves the original icon. `storage` is shared by every app, and the menu keeps working when one of them deletes these files.
- After a delete and after an install, the App Manager removes the icons of apps that are in no slot any more.
- Loaded icons take 80 KB of PSRAM each. Opening the App Manager frees them; the launcher loads them again.

## App Manager screens

| Screen | Contents |
|---|---|
| Home | `Menu`: `Update to <version>`, only when the app list announces a newer menu (see [Menu updates](#menu-updates)). `App slots`: one line per slot (`1. Avatar 0.3.0`, `2. Empty (2.0 MB)`). `Store`: `Browse apps`, `Reload list` |
| Menu update | `Menu <latest> is out. This watch has <running>.` and how to install it with M5Burner with Erase off; tapping goes back |
| Slot | `Open <entry>` for each launch entry, `Update to <latest>` (when the store has a newer version), `Reinstall <version>`, `Other versions`, `Delete`; an empty slot shows `Install an app` |
| Store | one line per app with its latest version |
| App | its versions (newest first, at most 10) with size; `(in N)` marks the version installed in slot N |
| Installing | `Connecting`, then `Downloading` and `Writing ota_1`, each with a progress bar and `<done> / <total> KB` under its name (`Writing ota_1` alone when the image is streamed); going back does nothing until it ends |

Holding both keys (yellow and blue) goes back one screen, and leaves the App Manager from Home, as in the other menu apps. Going back while the app list loads leaves it loading in the background; opening a store page again waits for it. The app list is loaded once per boot (and again with `Reload list`), so `Update to` (of a slot or of the menu) shows only after a store page or `Reload list` has loaded it. Store and Wi-Fi errors are shown on screen; tapping goes back.

The App Manager needs Wi-Fi. When the watch is not connected it offers `Set up Wi-Fi`, which opens the setup access point and shows its QR code and password, as Settings > Device > Setup AP does. When a network is saved it also offers `Try again`, and `Turn on Wi-Fi` (the same setting as Settings > Wi-Fi) if Wi-Fi is off. Wi-Fi is off on a new watch until one of these turns it on.

### Which store

The store URL set on the watch wins: **Settings > Device > Setup AP** opens the Wi-Fi setup page (so does turning Wi-Fi on with no network saved), where **Advanced > Custom OTA URL** sets it (NVS `wifi` / `ota_url`). Tapping **OK** on the Setup AP screen closes the AP and reconnects to saved Wi-Fi. For a LAN store with a read token, append it: `http://192.168.1.20:8770?token=<APPSTORE_TOKEN>`. Without a URL there, the store built in from `.env` (`APPSTORE_URL`, `APPSTORE_TOKEN`) is used. A URL without a scheme gets `https://`.

| | Internet store | LAN store (an IPv4 address in 10/8, 172.16/12, 192.168/16, 127/8, 169.254/16) |
|---|---|---|
| Transport | HTTPS only (the full certificate bundle) | HTTP or HTTPS |
| `catalog.json` | must be signed (`catalog.sig`) by a key in `appstore/store_keys.pem` | checked if `catalog.sig` exists; may be unsigned |
| Older `server.py` without `/catalog.json` | — | `/api/apps?limit=10` |
| `X-Token` | sent only to the store's own host, never to a host a redirect points at | |

Redirects (301, 302, 303, 307, 308) are followed up to five times; an https URL may not redirect to plain http.

### Loading the app list

1. `GET <store>/catalog.json` (at most 256 KB). A `format` higher than 1 is refused (`The store's catalog is newer than this menu`). Because M5Burner releases are not updated over Wi-Fi, public stores must stay compatible with `format: 1`.
2. `GET <store>/catalog.sig`: an ECDSA P-256 / SHA-256 signature (DER) of the exact bytes of `catalog.json`. It must verify with one of the public keys built into the menu. Errors: `The store's catalog is not signed`, `The catalog's signature does not match this menu's store key`, `This menu was built without the store's key`.
3. The catalog's SHA-256 values then vouch for the images: a signed catalog makes the host (and anyone between it and the watch) unable to swap an image unnoticed.
4. A signature never expires, so a host could send an old signed catalog again, for example to bring back a version the store has deleted. The catalog's `serial` (the time of the store's last change, in seconds) guards against this: the watch keeps the highest serial it has read from each store (NVS `appslots` / `cat<8 hex digits of the SHA-256 of the store URL>`, one entry per store) and refuses a signed catalog with a lower one (`The store sent an older app list than this watch has already seen`). It also keeps which key signed that catalog (`cak<same 8 hex digits>`, the key's [short id](#signing-keys-and-revocation)). A catalog without `serial` counts as 0, so it is accepted only until the watch has read one with a serial. Unsigned LAN catalogs are not checked. A host can still keep sending the newest catalog the watch has seen, which hides later changes; only an expiry date would catch that, and it would mean re-signing on a schedule.
5. A signed catalog may revoke signing keys (`revoked_keys`), and the watch refuses a catalog signed with a key it has seen revoked (`The store's catalog is signed with a key this watch no longer trusts`). See [Signing keys and revocation](#signing-keys-and-revocation).
6. A signed or unsigned catalog may announce the newest menu (`menu`); see [Menu updates](#menu-updates).

Fields of `catalog.json` that a menu does not know are ignored, so `menu` and `revoked_keys` were added without changing `format`: older menus read the same catalog and skip them.

### Menu updates

The menu does not update itself over Wi-Fi: a menu update is written with M5Burner (or esptool) over USB, which also keeps the recovery path (Button A at power-on boots `ota_0`) working whatever an app did. The App Manager only tells the user that there is one.

Each menu build has a version and a build number, compiled in by `menu/scripts/env_config.py`: `MENU_VERSION` is `git describe --tags --always --dirty` of the repository, `MENU_BUILD` the commit time of its source in seconds (`0` outside a git checkout). The store announces the newest public menu with the same two values:

```json
"menu": {"version": "v0.3.0", "build": 1800000000}
```

When `menu.build` is higher than the running menu's `MENU_BUILD`, Home shows `Menu` > `Update to <version>`. A menu with `MENU_BUILD` 0 (built without git) never shows it. A `version` that is not 1 to 40 printable ASCII characters, or a `build` of 0, is ignored. Because the notice changes nothing on the watch, it is read from unsigned LAN catalogs too.

### Signing keys and revocation

Each public key in `appstore/store_keys.pem` has an id: the SHA-256 of its DER `SubjectPublicKeyInfo` (the base64 body of the PEM), 64 hex digits; its first 12 are the short id that tools show and NVS uses. `env_config.py` compiles the keys and their ids into the menu in the order of the file (`appstore/store_keys.py` computes the ids).

A signed catalog can list ids that the watch must stop trusting:

```json
"revoked_keys": ["<64 hex digits>", ...]
```

The watch records each one it applies in NVS `appslots` / `rk<short id>` (a `u8` 1). This is permanent and shared by all stores: no catalog can take a revocation back, and a later menu update keeps it (NVS is not erased). The rules:

- A revocation counts only in a catalog whose signature verified with a key the watch still trusts. Unsigned catalogs cannot revoke.
- **A key can revoke only the keys listed before it in `store_keys.pem`.** A catalog signed with the second key can revoke the first; one signed with the first can revoke nothing. Revoking itself, a later key or an id not built into the menu is ignored (and logged). So whoever has a leaked key cannot revoke the keys meant to replace it, and the last key in the file can never be revoked.
- A catalog signed with a revoked key is refused.
- The highest serial stops counting when the catalog it came from was signed with a key revoked since (its `cak` entry), or when it was saved by an older menu that did not note the key and any key has been revoked. Whoever had the leaked key could have sent a serial far in the future to lock watches out of the real store's catalogs.

So `store_keys.pem` only grows at the end and is never reordered: the first key signs, the second is a spare that is kept offline. If the first leaks, sign with the spare and revoke the first ([Replacing a leaked key](#replacing-a-leaked-key)). Then add a new spare at the end of the file and ship a menu with it, so that there is again a key that can revoke the one now signing.

### Install

The image is downloaded into PSRAM and checked there before the slot is touched, so a failed download keeps the app that is in the slot. Only when PSRAM cannot hold it is the image written into the slot while it downloads (streaming), as older menus did.

1. `GET <store><url>` (with `X-Token` for the store's own host). The answer must be HTTP 200; with a `Content-Length`, it must equal the size in the catalog (an answer without one, chunked, is accepted, and the byte count and SHA-256 below decide). Nothing in the slot changes before this point.
2. **Staging.** The menu takes PSRAM for the whole image in 64 KB pieces (a free block of several MB is not needed), and only when at least 512 KB of PSRAM would be left for the rest of the menu. It downloads the image into it (`Downloading`), computing the SHA-256 on the way, then checks:
   - the byte count equals the catalog's size (more is refused too),
   - the SHA-256 equals the catalog's,
   - the image starts with an ESP-IDF app header (`0xE9`) for this chip (ESP32-S3).

   If step 1 fails, the download stops or a check fails, the PSRAM is freed and the error is shown; the slot and its record are not touched. When the slot held an app, the message ends in `The app already in the slot (<name>) was kept.` (also for an error in step 1 when the image would have been streamed).
3. **Writing.** The slot's record is erased, then the image is copied from PSRAM into the slot with `esp_ota_begin(OTA_WITH_SEQUENTIAL_WRITES)` / `esp_ota_write` (`Writing ota_N`) in 4 KB pieces through a buffer in internal RAM: writing flash turns the PSRAM cache off, so the flash never reads from PSRAM. The SHA-256 of the bytes written is checked again, against a PSRAM fault, and the PSRAM is freed.
4. If a flash write fails, that second SHA-256 differs, or `esp_ota_end` finds the image invalid, the first 4 KB of the slot are erased (the slot becomes empty) and the error is shown, ending in `The slot is now empty.`
5. Otherwise the record is saved. The boot partition is not changed: the menu stays the program that starts. If the record cannot be saved, because an app has filled NVS, the install still counts as done and the screen says so: the app can be opened, but the slot is listed without a record, as after a USB write, until a later app list fills it in.

**Streaming** (not enough PSRAM; logged as a warning with the free and largest PSRAM block): the slot's record is erased and the image is written with `esp_ota_write` in 4 KB pieces while it downloads (`Writing ota_N`), computing the SHA-256 on the way. If the download stops, the SHA-256 differs from the catalog, or `esp_ota_end` finds the image invalid, the first 4 KB of the slot are erased and the error ends in `The slot is now empty.` (the old app was already overwritten).

The serial log has `downloading <id> <version> (<KB> KB) into ota_N` (with `(staged in PSRAM)` when staged), the pace at 256 KB and then every MB, `downloaded and checked …` and `wrote … into ota_N` when staged, and `installed … (<ms> ms, <KB/s> KB/s)`. Every failed install or app list load is logged as `install failed: …` or `app list failed: …`.

`Delete` erases the first 4 KB of the slot (the image header) and the record. The store is not touched.

## Store server (`appstore/server.py`)

Python 3.10 or later and git, no other packages. It can run on any machine in the watch's LAN; it was written for an Ubuntu server.

### Settings

Read from the environment, or from a `KEY=VALUE` file given with `--env-file` (default: the repository's `.env`).

| Setting | Default | Meaning |
|---|---|---|
| `APPSTORE_DIR` | `~/m5-apps` | The store (a git repository, created on first start). The Ubuntu setup below sets it to `~/m5-appstore/apps`. |
| `APPSTORE_HOST` | `0.0.0.0` | Address to listen on |
| `APPSTORE_PORT` | `8770` | Port |
| `APPSTORE_TOKEN` | | Needed for every read (`X-Token`). Without it anyone in the network can download images; images built from `.env` contain the Wi-Fi password and tokens compiled into them (public builds do not). |
| `APPSTORE_ADMIN_TOKEN` | | Needed to publish, delete and restore over HTTP. Without it those requests are refused. It also works for reads. |
| `APPSTORE_SIGNING_KEY` | | Path of the ECDSA P-256 private key (`server.py keygen`). With it the server answers `/catalog.sig`, and `export` writes `catalog.sig`. |

### Running it on Ubuntu

Everything goes into one project folder, `~/m5-appstore`: the code, the settings, the store and the systemd unit. Nothing else is written to the home directory, and removing the folder (after `systemctl --user disable --now m5-appstore`) removes the store.

```
~/m5-appstore/
  appstore/            a copy of this repository's appstore/ (server.py, esp_image.py, publish.py)
  apps/                the store (APPSTORE_DIR, a git repository)
  .env                 APPSTORE_TOKEN, APPSTORE_ADMIN_TOKEN, APPSTORE_DIR (mode 600)
  m5-appstore.service  the systemd user unit
```

From the build machine:

```sh
ssh <server> mkdir -p m5-appstore
tar --exclude=__pycache__ -cf - appstore | ssh <server> tar -xf - -C m5-appstore
```

On the server:

```sh
cd ~/m5-appstore
umask 077
cat > .env <<EOF
APPSTORE_TOKEN=$(python3 -c 'import secrets; print(secrets.token_urlsafe(24))')
APPSTORE_ADMIN_TOKEN=$(python3 -c 'import secrets; print(secrets.token_urlsafe(24))')
APPSTORE_DIR=$HOME/m5-appstore/apps
EOF
python3 appstore/server.py serve      # reads ../.env next to appstore/, i.e. ~/m5-appstore/.env
```

As a systemd user service, with the unit kept in the folder (`~/m5-appstore/m5-appstore.service`):

```ini
[Unit]
Description=StopWatch app store

[Service]
ExecStart=/usr/bin/python3 %h/m5-appstore/appstore/server.py --env-file %h/m5-appstore/.env serve
WorkingDirectory=%h/m5-appstore
Restart=on-failure

[Install]
WantedBy=default.target
```

```sh
systemctl --user enable --now ~/m5-appstore/m5-appstore.service   # links it into ~/.config/systemd/user
loginctl enable-linger "$USER"   # keep it running without a login session
```

Copy `APPSTORE_TOKEN` and `APPSTORE_ADMIN_TOKEN` into the build machine's `.env` together with `APPSTORE_URL=http://<server's LAN address>:8770`. Use the address, not a host name: the watch has no mDNS or tailnet name resolution. To update the code later, copy `appstore/` again and `systemctl --user restart m5-appstore`.

If the firewall is on: `sudo ufw allow from 192.168.0.0/16 to any port 8770 proto tcp` (adjust to the LAN).

### Store layout and history

```
~/m5-appstore/apps/        (APPSTORE_DIR)
  README.md
  <id>/app.json             {"name": "Avatar", "icon": "avatar", "entries": [{"name", "mode", "icon"}]}
  <id>/<version>.bin
  <id>/<version>.json       {"version", "seq", "size", "sha256", "digest", "project", "built", "idf", "source", "notes", "published"}
  menu.json                 {"version", "build"}: the menu the catalog announces (server.py menu)
  revoked_keys.json         {"revoked": [<key id>, ...]}: the keys the catalog revokes (server.py revoke-key)
```

| Change | git |
|---|---|
| publish | commit `Publish <id> <version>` (the notes, if any, in the body) and tag `<id>/<version>` |
| delete | commit `Delete <id> <version>`; the tag stays |
| restore | commit `Restore <id> <version>` (files checked out from the tag) |
| `menu` | commit `Announce menu <version>` (writes `menu.json`) |
| `revoke-key` | commit `Revoke store key <short id>` (adds to `revoked_keys.json`) |

A version string can be published only once, also after it was deleted; a deleted version is brought back with `restore`. `seq` orders the versions of an app: the newest publish has the highest number, and the catalog's `latest` is the highest `seq` that is in the store.

`sha256` is of the whole file (the watch checks it while downloading). `digest` is the SHA-256 that ESP-IDF appends to the image, which `esp_partition_get_sha256()` returns for an installed app. `source` is the commit of the source repository the image was built from (`-dirty` when it had uncommitted changes).

### Commands

```sh
python3 server.py serve
python3 server.py list            # apps and versions
python3 server.py list --all      # also deleted versions
python3 server.py log             # git log of the store
python3 server.py delete <id> <version>
python3 server.py restore <id> <version>
python3 server.py export <dir>     # the static store for Cloudflare Pages
python3 server.py keygen <key.pem> # a signing key; prints the public key
python3 server.py keys             # the keys in store_keys.pem, their short ids, which are revoked
python3 server.py revoke-key <key> # a PEM file (public or private) or an id (12+ hex digits)
python3 server.py menu <release.json>  # announce a menu release (written by tools/public_build.py)
```

`keys` and `revoke-key` read `appstore/store_keys.pem` (`--keys FILE` for another). `revoke-key` warns when the key is not in that file, or is its last key (no catalog can revoke it). `menu` refuses a release with a lower build than the one announced; announcing the same one again changes nothing. Both take effect on watches from the next `export` (or at once from `serve`).

`--store DIR` and `--env-file FILE` go before the command. The store is an ordinary git repository, so `git -C ~/m5-appstore/apps log`, `git show <id>/<version>:<id>/<version>.bin > old.bin` and so on also work. Images are a few MB each; a store with a few hundred versions is around a GB.

### HTTP API

| Method | Path | Token | Answer |
|---|---|---|---|
| `GET` | `/` | none | `m5 appstore ok` |
| `GET` | `/catalog.json` | read | `{"format": 1, "generated", "serial", "menu", "revoked_keys", "apps": [...]}`: the catalog the watch reads, 10 versions per app, the same bytes until the store changes. `generated` and `serial` are the time of the last commit (ISO 8601 and seconds); `menu` and `revoked_keys` only when the store has them |
| `GET` | `/catalog.sig` | read | its signature (`404` without `APPSTORE_SIGNING_KEY`, `409` when the store has revoked that key) |
| `GET` | `/api/apps?limit=N` | read | `{"apps": [{"id", "name", "icon", "entries", "latest", "versions": [{..., "url"}]}]}`, newest version first, at most `N` per app (all without `limit`). The watch asks for 10. |
| `GET` | `/apps/<id>/<version>.bin` | read | the image |
| `PUT` | `/api/apps/<id>/<version>?name=&icon=&entries=&notes=&source=` | admin | body: the image. `201` with the version's record |
| `DELETE` | `/api/apps/<id>/<version>` | admin | `{"ok": true}` |
| `POST` | `/api/apps/<id>/<version>/restore` | admin | the version's record |

Errors are `{"error": "..."}` with `400` (bad id, version, name or image), `401` (token), `403` (no admin token configured), `404`, `409` (version already published or present) or `413` (body over 4 MiB).

| Field | Rule |
|---|---|
| `id` | 1-32 characters of `a-z 0-9 _ -`, starting with a letter or digit |
| `version` | 1-40 characters of `A-Z a-z 0-9 . _ + -` |
| `name` | 1-32 printable ASCII characters (the launcher font has no other characters); defaults to the id |
| `icon` | up to 16 characters of `a-z 0-9 _ -`; `avatar` and `mac_pad` select built-in icons, anything else the generic icon |
| `entries` | JSON list of at most 4 `{"name", "mode" (0-255), "icon"}`; replaces the stored list when given |
| image | an ESP32-S3 app image (magic `0xE9`, chip id 9) with a valid appended SHA-256, at most 4 MiB |

## Publishing (`appstore/publish.py`)

```sh
pio run -d <app>
python3 appstore/publish.py <app>/.pio/build/<env>/firmware.bin --id hello --name Hello
python3 appstore/publish.py <image> --id hello --store ~/m5-appstore/apps   # into a store folder, no server
```

| Option | Default | Meaning |
|---|---|---|
| `--id` | (required) | app id on the store |
| `--name` | the stored name, or the id for a new app | launcher name |
| `--icon` | stored icon | `avatar`, `mac_pad` or empty |
| `--entry NAME=MODE[:ICON]` | stored entries; one entry (name, mode 0) for a new app | a launcher entry; repeat for each. Replaces the stored list. |
| `--version` | `git describe --tags --always --dirty` of the repository that contains the image | A dirty build gets `.<YYYYMMDDHHMMSS>` appended, because a version is published only once. Tag the source repository (`git tag v1.0.0`) for readable versions. |
| `--notes` | | stored with the version and in the commit message |
| `--store DIR` | | commit the version straight into this store folder instead of uploading it (no server needed) |
| `--server`, `--token` | `APPSTORE_URL`, `APPSTORE_ADMIN_TOKEN` from `.env` | for uploading to a running `server.py` |
| `--dry-run` | | check the image and print what would be sent |

It refuses images that are not ESP32-S3 app images, have a broken SHA-256 or are larger than 4 MiB, and says whether the image fits every slot or only `ota_1`.

## Public store (Cloudflare Pages)

The public store is a static folder on Cloudflare Pages (`<project>.pages.dev`): free, no own domain needed, HTTPS, no redirects, static requests and bandwidth not limited on the Free plan, files up to 25 MiB. It is written from a store folder (the git repository above), which stays the one place where versions are published, deleted and restored. The folder can live on the build machine (`publish.py --store`) or behind a LAN `server.py`.

```
<dir>/
  catalog.json             the same as GET /catalog.json
  catalog.sig              its signature (with a signing key)
  apps/<id>/<version>.bin  the images in the catalog (10 newest per app)
  _headers                 catalog no-cache, images immutable
  index.html               a list of the apps for people
```

### Signing key (once)

```sh
python3 appstore/server.py keygen ~/.config/m5-appstore/signing.pem > appstore/store_keys.pem
```

The private key never goes into the repository; set `APPSTORE_SIGNING_KEY` to its path where `export` runs. `appstore/store_keys.pem` (public) is committed and built into the menu. Make a second key the same way, append its public key to `store_keys.pem` (`>>`), and keep its private key offline: it is the spare that can [revoke](#signing-keys-and-revocation) the first. Never reorder the file. To add a key later, append it, ship a menu with it, and only then sign with it: the menu cannot update itself over the air.

### Replacing a leaked key

If the signing key (the first in `store_keys.pem`) leaks:

```sh
python3 appstore/server.py --store ~/m5-appstore/apps revoke-key <leaked key or its id>
APPSTORE_SIGNING_KEY=<spare key> python3 appstore/server.py --store ~/m5-appstore/apps export ~/m5-appstore/site
npx wrangler pages deploy ~/m5-appstore/site --project-name <project>
```

Each watch stops trusting the leaked key once it reads this catalog. `export` refuses to sign with a key the store has revoked, and warns when watches built from `store_keys.pem` would ignore a revocation (a revoked key listed after the signing key, or not in the file) or the whole catalog (a signing key not in the file). Then make a new spare, append it to `store_keys.pem`, and publish a menu with it. A watch that never reads the store until the leaked key is used against it still trusts that key: revocation only reaches watches that read the catalog.

### Publishing

```sh
python3 appstore/publish.py <image> --id hello --store ~/m5-appstore/apps
python3 appstore/server.py --store ~/m5-appstore/apps export ~/m5-appstore/site   # needs the signing key
npx wrangler pages deploy ~/m5-appstore/site --project-name <project>
```

`export` refuses a folder it did not write, a signing key the store has revoked, a store whose catalog is older (lower `serial`) than the one already in the folder (watches that read the newer one would refuse it), and any image that fails `leak_check.scan_bytes` (so a LAN build published with `--allow-leaks` cannot slip into the public site). Always export the public store from the same store folder. Wrangler needs a Cloudflare account (`npx wrangler login`, or `CLOUDFLARE_API_TOKEN` with the Pages Edit permission); a deploy replaces the whole site and uploads only files that changed.

### Public builds and M5Burner

```sh
python3 tools/public_build.py --store-url https://<project>.pages.dev
```

builds the menu from an empty settings file (no store token or LAN address; the public store URL and `appstore/store_keys.pem` built in), checks the image for `.env` values, home directory paths and private keys/tokens (`appstore/leak_check.py`, also run by `appstore/publish.py`), and writes to `dist/`. Not counted as leaks are `APPSTORE_PUBLIC_KEYS`, the addresses `0.0.0.0`, `127.0.0.1` and `localhost`, and an `APPSTORE_URL` that is the public store URL itself:

| File | Goes to |
|---|---|
| `stopwatch-menu-<version>.bin` | M5Burner (web: https://burner.m5stack.com, device StopWatch). One file written at `0x0`: bootloader, partition table and menu (`firmware.factory.bin`), ending before `ota_1`. |
| `stopwatch-menu-<version>.json` | `{"version", "build", "file", "size", "sha256"}`: once the version is public on M5Burner, `python3 appstore/server.py menu dist/stopwatch-menu-<version>.json`, export and deploy, and watches with an older menu show [the update](#menu-updates). |

`<version>` is `git describe` and the build the commit time of the source, so a public build needs a git checkout (it fails with `MENU_BUILD` 0); tag the commit before a release (`git tag v0.3.0`) so that the version is readable.

M5Burner's browser flashing (Chrome or Edge) writes the file at `0x0` and offers **Erase whole flash before burning**: keep it on for the first install. For a later menu update turn it off: the file ends before `ota_1`, so the apps in the slots, NVS (Wi-Fi settings, slot records and what the apps saved) and `storage` stay. Each version uploaded to M5Burner is reviewed by M5Stack before it is public.

A new user then: writes the menu with M5Burner, sets Wi-Fi in the launcher's setup page, and installs apps from **Apps**.

## Writing an app for a slot

An app is any ESP-IDF or Arduino-ESP32 program for the StopWatch. Three things matter:

- **Going back to the menu.** The app must offer a way back; otherwise the watch keeps starting it until recovered. As a bootloader safety net (`CONFIG_BOOTLOADER_FACTORY_RESET` on Button A / `GPIO2`), holding **Button A (yellow)** for 3 seconds at power-on or reset erases only `otadata` and boots back into `ota_0` (the menu) without erasing NVS or installed apps. M5Burner's non-erase re-flash also resets `otadata`.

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

  `esp_ota_set_boot_partition` refuses a broken menu image, for example after a USB flash that was cut off. The boot partition then stays the app's own slot, so restarting would only start the app again: show the reason on the screen and stay in the app.
- **Modes (optional).** An app with several launch entries reads NVS namespace `launch`, key `mode` (u8) at boot; a missing key means mode 0.
- **Do not upload it with `pio run -t upload`.** That writes the bootloader, the partition table and the app at the first app partition, which is `ota_0`: the menu is overwritten. Publish it and install it from the watch, or write it to a slot's offset with esptool.
- **Do not use Arduino `Update` / `ArduinoOTA` or `esp_ota_get_next_update_partition(NULL)`.** Those write to the "next" OTA partition; from `ota_3` the next partition is `ota_0`, which overwrites the launcher menu. Let the menu's App Manager handle updates instead.
- **Use the same partition table** (`board_build.partitions` = a copy of `menu/partitions.csv`). Programs read the table from flash at run time, so a different table in the build does not break the slot, but code that looks up partitions by name (FAT `storage`, NVS) expects these ones. The `storage` FAT partition is shared by every program. In an ESP-IDF program, leave `CONFIG_PARTITION_TABLE_OFFSET` at its default, `0x8000`: the program reads the table from that offset at run time, so with another offset it finds no partitions when it runs from a slot.
- **NVS is for settings.** It is shared with the menu and the other apps (64 KiB in all), and an app that fills it stops the menu from saving Wi-Fi settings and slot records (the menu keeps running and logs each write that fails). Keep logs, histories and other data that grows in files on `storage`, and use a namespace of your own (at most 15 characters).

Sizes measured with the same platform (pioarduino 55.03.312, Arduino, M5Unified, ArduinoJson):

| Contents | Image |
|---|---|
| display, IMU, JSON | 0.64 MiB |
| + Wi-Fi and HTTP | 1.24 MiB |
| + BLE | 1.46 MiB |
| + one Japanese font size (M5GFX `lgfxJapanGothic_24`) | 1.73 MiB |
| a voice chat app with a 1.9 MiB Japanese font (Noto Sans JP) | 3.68 MiB |

PlatformIO's size check uses the first app partition (5 MiB), so it does not warn about the 2 MiB slots; `publish.py` says which slots an image fits.

## Moving an existing watch to this layout

The partition table changes, so this is done once over USB. NVS moves, so the Wi-Fi settings, BLE bonds and everything else saved in it start empty (set Wi-Fi again in the setup page); the `storage` FAT partition moves and is formatted again (badge images are lost).

```sh
# optional: back up the whole flash first
uvx esptool --chip esp32s3 --port <PORT> read-flash 0 0x1000000 backup.bin
# erase the slots, nvs and storage (0x520000 to 0xff0000)
uvx esptool --chip esp32s3 --port <PORT> erase-region 0x520000 0xad0000
# bootloader, partition table, otadata (boot = ota_0) and the menu
pio run -d menu -t upload --upload-port <PORT>
```

A watch that already has the slots of this layout but NVS at `0x9000` (menus before NVS moved) keeps its apps: erase only the new NVS and `storage` (`erase-region 0xd20000 0x2d0000`) before the upload. The slot records come back when the app list is loaded.

Then install apps from **Apps**, or write one to `ota_1` directly:

```sh
uvx esptool --chip esp32s3 --port <PORT> write-flash 0x520000 <app>/.pio/build/<env>/firmware.bin
```

An app written this way is listed as one entry, `App 1` (mode 0), until the app list is loaded and its image matches a published version; then it gets its published name and entries.

## Limits

- HTTPS with the full certificate bundle and the signature check add about 76 KB to the menu (ota_0 88.8 % used). The bundle is not checked for expiry dates (no clock needed); the catalog signature covers integrity.
- The catalog the watch reads may be up to 256 KB of JSON (about 600 versions at 10 per app).
- Names are ASCII. Apps have no icons of their own yet; entries use the built-in icons (`avatar`, `mac_pad`) or the generic one. The user can replace any of them on the watch ([Changing icons](#changing-icons)).
- One download at a time.
- A staged install holds the whole image in PSRAM (up to 4 MB for `ota_1`) until it is written.
