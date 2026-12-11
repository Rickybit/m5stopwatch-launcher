# Run your own store

[日本語](self-host.ja.md)

A store can run in two ways. Either way, what you manage is the same git store folder.

| | LAN store | Public store (Cloudflare Pages) |
|---|---|---|
| What runs | `appstore/server.py` (only Python 3.10 or later and git) | Static files written by `server.py export` |
| Watch connection | HTTP or HTTPS | HTTPS only |
| Catalog signature | Optional | Required |
| Read access | Can be limited with a token (`APPSTORE_TOKEN`) | Anyone can read it |
| Good for | Your own watch, trying builds while developing | Giving apps to other people |

## LAN store

Run `server.py` on a home server or a computer that stays on. No other packages are needed.

1. Copy the repository's `appstore/` to `~/m5-appstore/` on the server.
2. Next to `appstore/`, create `.env` with the tokens and the location of the store folder.

   ```sh
   cd ~/m5-appstore
   umask 077
   cat > .env <<EOF
   APPSTORE_TOKEN=$(python3 -c 'import secrets; print(secrets.token_urlsafe(24))')
   APPSTORE_ADMIN_TOKEN=$(python3 -c 'import secrets; print(secrets.token_urlsafe(24))')
   APPSTORE_DIR=$HOME/m5-appstore/apps
   EOF
   ```

3. Start the server. It listens on port 8770 by default.

   ```sh
   python3 appstore/server.py serve
   ```

   To keep it running (a systemd user service) and to open the firewall, see [Running it on Ubuntu](spec/app-manager.md#running-it-on-ubuntu) in the reference.

4. In the `.env` on your build machine, write `APPSTORE_URL=http://<server IP address>:8770` and copy the two tokens from the server's `.env`. `publish.py` can then publish to this store.
5. On the watch, enter `http://<server IP address>:8770?token=<APPSTORE_TOKEN>` in **Custom OTA URL** ([Switch stores](install.md#switch-stores)).

### Notes

- Without `APPSTORE_TOKEN`, anyone on the same network can download the app images.
- The watch cannot resolve names with mDNS or similar, so give the store's URL as an IP address, not a host name.
- Only for LAN addresses (private IPv4 such as `192.168.x.x`) does the watch accept plain HTTP and unsigned catalogs.

## Public store (Cloudflare Pages)

The store goes on the free plan of Cloudflare Pages as a static site. No domain of your own is needed. You need a Cloudflare account and [wrangler](https://developers.cloudflare.com/workers/wrangler/) (`npx wrangler`).

1. The first time only, make a signing key. Keep the private key outside the repository; commit the public key, `appstore/store_keys.pem`, so it is built into the launcher.

   ```sh
   python3 appstore/server.py keygen ~/.config/m5-appstore/signing.pem > appstore/store_keys.pem
   ```

   Make a spare key the same way: append its public key to the end of `store_keys.pem` and keep its private key offline. If the first key leaks, a catalog signed with the spare key can revoke it. Do not reorder the keys in `store_keys.pem`.

   ```sh
   python3 appstore/server.py keygen <offline location>/spare.pem >> appstore/store_keys.pem
   ```

2. Publish the app to the store folder, export the store as a signed static site and deploy it.

   ```sh
   python3 appstore/publish.py <image> --id hello --store ~/m5-appstore/apps
   python3 appstore/server.py --store ~/m5-appstore/apps export ~/m5-appstore/site --key ~/.config/m5-appstore/signing.pem
   npx wrangler pages deploy ~/m5-appstore/site --project-name <project>
   ```

3. The watch checks the catalog's signature with the public key built into the launcher. To use a public store signed with your own key, build a launcher with that public key, with `public_build.py` (next section) or a USB build that uses `.env`, and write it to the watch.

The details of the export (rejecting older catalogs, the leak check and so on) are in [Public store](spec/app-manager.md#public-store-cloudflare-pages) in the reference, and how to replace a leaked key is in [Replacing a leaked key](spec/app-manager.md#replacing-a-leaked-key).

## Build a launcher for M5Burner

For people who distribute the launcher through M5Burner.

```sh
python3 tools/public_build.py --store-url https://<project>.pages.dev
```

This command ignores the personal settings in `.env` and writes an image with only the public store's URL and `appstore/store_keys.pem` built in, to `dist/stopwatch-menu-<version>.bin`, and the release information to `dist/stopwatch-menu-<version>.json`. After the build it also checks that no `.env` values, home directory paths, private keys or tokens got into the image.

`<version>` comes from `git describe` and the build number is the commit time of the source, so build from a git checkout and tag the commit before a release (for example `git tag v0.3.0`).

The `.bin` is a single image written from `0x0`, and it ends before `ota_1`. Versions uploaded to M5Burner are reviewed by M5Stack before they are published.

Once it is out on M5Burner, announce the release in the store. Watches with an older launcher then show the update in **Apps**.

```sh
python3 appstore/server.py --store ~/m5-appstore/apps menu dist/stopwatch-menu-<version>.json
```

Then export the public store and deploy it. See [Public builds and M5Burner](spec/app-manager.md#public-builds-and-m5burner) in the reference.
