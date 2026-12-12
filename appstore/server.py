"""App store for the StopWatch's App Manager (docs/spec/app-manager.md).

Runs on a machine in the watch's LAN, for example an Ubuntu server. Python 3.10 or
later and git; no other packages.

The store is a git repository (APPSTORE_DIR, default ~/m5-apps). Publishing a version
is a commit tagged <id>/<version>, and deleting one is another commit, so every version
that was ever published stays in the history and can be restored.

  <id>/app.json             {"name": ..., "icon": ..., "entries": [{"name", "mode", "icon"}]}
  <id>/<version>.bin        the firmware image
  <id>/<version>.json       size, sha256, digest, project, built, idf, source, notes, published
  menu.json                 {"version", "build"}: the newest menu release, announced to watches
  revoked_keys.json         {"revoked": [key id, ...]}: signing keys that watches stop trusting

HTTP. Reads need header X-Token = APPSTORE_TOKEN (or the admin token); writes need
X-Token = APPSTORE_ADMIN_TOKEN.
  GET    /catalog.json                       the catalog the watch reads (10 versions per app)
  GET    /catalog.sig                        its ECDSA P-256 signature (when APPSTORE_SIGNING_KEY is set)
  GET    /api/apps[?limit=N]                 catalog (newest version first, at most N per app)
  GET    /apps/<id>/<version>.bin            image
  PUT    /api/apps/<id>/<version>?name=&icon=&entries=&notes=&source=    body: image
  DELETE /api/apps/<id>/<version>
  POST   /api/apps/<id>/<version>/restore    bring a deleted version back from history

The public store is a static copy of the same files (`export`), served by Cloudflare
Pages: catalog.json, catalog.sig and apps/<id>/<version>.bin.

Commands:
  python3 server.py serve                    run the HTTP server
  python3 server.py list [--all]             apps and versions (--all: also deleted ones)
  python3 server.py log                      git history of the store
  python3 server.py delete ID VERSION
  python3 server.py restore ID VERSION
  python3 server.py export DIR               write the static store (catalog, signature, images) to DIR
  python3 server.py keygen KEY.pem           create a signing key and print its public key
  python3 server.py keys                     the keys in store_keys.pem, their ids and which are revoked
  python3 server.py revoke-key KEY           make watches stop trusting a key (PEM file or id)
  python3 server.py menu RELEASE.json        announce a menu release (tools/public_build.py writes the file)
"""

import argparse
import hmac
import html
import json
import os
import re
import shutil
import subprocess
import sys
import threading
from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, unquote, urlparse

import esp_image
import leak_check
import store_keys

HERE = Path(__file__).resolve().parent
KEYS_FILE = HERE / "store_keys.pem"  # the public keys built into the menu, in order
MENU_FILE = "menu.json"
REVOKED_FILE = "revoked_keys.json"

# The largest app slot on the watch (ota_1). ota_2 and ota_3 take images up to 2 MiB.
MAX_IMAGE = 0x400000
# \Z, not $: $ also matches before a newline at the end.
ID_RE = re.compile(r"^[a-z0-9][a-z0-9_-]{0,31}\Z")
VERSION_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._+-]{0,39}\Z")
ICON_RE = re.compile(r"^[a-z0-9_-]{0,16}$")
NAME_MAX = 32
MAX_ENTRIES = 4  # launcher entries per app (menu: app_slots::MaxEntries)
CATALOG_LIMIT = 10  # versions per app in catalog.json (the watch lists 10)
CATALOG_MAX = 256 * 1024  # the menu reads at most this much catalog
EXPORT_MARKER = ".m5-appstore-export"  # marks a folder that `export` may clean and rewrite
# Cloudflare Pages headers: the catalog is re-read on every load, images never change.
PAGES_HEADERS = """/catalog.*
  Cache-Control: no-cache
/apps/*
  Content-Type: application/octet-stream
  Cache-Control: public, max-age=31536000, immutable
"""


class StoreError(Exception):
    status = 400


class NotFound(StoreError):
    status = 404


class Conflict(StoreError):
    status = 409


class WriteFailed(StoreError):
    status = 500


def load_env(paths) -> None:
    """KEY=VALUE lines (the repository's .env format). Values already set in the environment win."""
    for path in paths:
        path = Path(path).expanduser()
        if not path.is_file():
            continue
        for line in path.read_text().splitlines():
            if "=" in line and not line.lstrip().startswith("#"):
                k, v = line.split("=", 1)
                v = v.strip()
                if len(v) >= 2 and v[0] == v[-1] and v[0] in "\"'":
                    v = v[1:-1]
                os.environ.setdefault(k.strip(), v)


def check_name(name: str) -> str:
    name = name.strip()
    if not name or len(name) > NAME_MAX or not all(32 <= ord(c) < 127 for c in name):
        # The launcher's fonts have ASCII only.
        raise StoreError(f"name must be 1-{NAME_MAX} printable ASCII characters")
    return name


def check_entries(raw) -> list:
    """Launcher entries: [{"name", "mode" 0-255, "icon"}], at most MAX_ENTRIES."""
    if isinstance(raw, str):
        try:
            raw = json.loads(raw)
        except ValueError:
            raise StoreError("entries must be a JSON list") from None
    if not isinstance(raw, list) or len(raw) > MAX_ENTRIES:
        raise StoreError(f"entries must be a list of at most {MAX_ENTRIES}")
    out = []
    for e in raw:
        if not isinstance(e, dict):
            raise StoreError("each entry needs name, mode and icon")
        mode = e.get("mode", 0)
        if not isinstance(mode, int) or not 0 <= mode <= 255:
            raise StoreError("entry mode must be 0-255")
        icon = e.get("icon", "")
        if not isinstance(icon, str) or not ICON_RE.match(icon):
            raise StoreError("entry icon must be up to 16 characters of a-z, 0-9, _ and -")
        out.append({"name": check_name(str(e.get("name", ""))), "mode": mode, "icon": icon})
    return out


def sign(data: bytes, key_path) -> bytes:
    """ECDSA P-256 / SHA-256 signature (DER) of `data`, made with openssl."""
    r = subprocess.run(["openssl", "dgst", "-sha256", "-sign", str(Path(key_path).expanduser())],
                       input=data, capture_output=True)
    if r.returncode != 0 or not r.stdout:
        raise StoreError(f"openssl could not sign with {key_path}: {r.stderr.decode(errors='replace').strip()}")
    return r.stdout


def keygen(key_path) -> str:
    """Creates an ECDSA P-256 private key (mode 600) and returns its public key (PEM)."""
    path = Path(key_path).expanduser()
    if path.exists():
        raise StoreError(f"{path} already exists")
    path.parent.mkdir(parents=True, exist_ok=True)
    old = os.umask(0o077)
    try:
        r = subprocess.run(["openssl", "ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", str(path)],
                           capture_output=True, text=True)
    finally:
        os.umask(old)
    if r.returncode != 0:
        raise StoreError(f"openssl could not create the key: {r.stderr.strip()}")
    r = subprocess.run(["openssl", "ec", "-in", str(path), "-pubout"], capture_output=True, text=True)
    if r.returncode != 0:
        raise StoreError(f"openssl could not read the key: {r.stderr.strip()}")
    return r.stdout


def public_key_of(key_path) -> str:
    """The public key (PEM) of a private signing key."""
    path = Path(key_path).expanduser()
    r = subprocess.run(["openssl", "pkey", "-in", str(path), "-pubout"], capture_output=True, text=True)
    if r.returncode != 0 or "BEGIN PUBLIC KEY" not in r.stdout:
        raise StoreError(f"openssl could not read the signing key {path}: {r.stderr.strip()}")
    return r.stdout


def read_key_ids(keys_file: Path) -> list[str]:
    """The ids of the keys in store_keys.pem, in order (empty when the file is missing)."""
    keys_file = Path(keys_file)
    if not keys_file.is_file():
        return []
    try:
        return [store_keys.key_id(p) for p in store_keys.parse(keys_file.read_text())]
    except ValueError as e:
        raise StoreError(f"{keys_file}: {e}") from None


def index_html(doc: dict) -> str:
    """A plain page listing the apps, for people who open the store in a browser."""
    rows = []
    for app in doc["apps"]:
        for v in app["versions"]:
            rows.append("<tr><td>{}</td><td>{}</td><td>{:.2f} MiB</td><td>{}</td><td><code>{}</code></td></tr>".format(
                html.escape(app["name"]), html.escape(v["version"]), v["size"] / 1048576,
                html.escape(v.get("published", "")[:10]), html.escape(v["sha256"][:16])))
    return ("<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'>"
            "<title>StopWatch app store</title>"
            "<style>body{font:15px system-ui;margin:2em auto;max-width:46em;padding:0 1em}"
            "td,th{padding:.3em .8em;text-align:left}code{font-size:12px}</style>"
            "<h1>StopWatch app store</h1>"
            "<p>Apps for the M5Stack StopWatch launcher. Install them from <b>Apps</b> on the watch. "
            "The watch checks <code>catalog.json</code> against <code>catalog.sig</code> and every image "
            "against its SHA-256.</p>"
            "<table><tr><th>App</th><th>Version</th><th>Size</th><th>Published</th><th>SHA-256</th></tr>"
            + "".join(rows) + "</table>\n")


class Store:
    def __init__(self, root: Path):
        self.root = Path(root).expanduser()
        self.lock = threading.Lock()

    # ------------------------------------------------------------------ git
    def git(self, *args: str, check: bool = True) -> str:
        cmd = ["git", "-C", str(self.root), "-c", "user.name=m5-appstore", "-c", "user.email=appstore@localhost",
               "-c", "commit.gpgsign=false", "-c", "tag.gpgsign=false", *args]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if check and r.returncode != 0:
            raise RuntimeError(f"git {' '.join(args)} failed: {r.stderr.strip()}")
        return r.stdout

    def init(self) -> None:
        self.root.mkdir(parents=True, exist_ok=True)
        if not (self.root / ".git").exists():
            self.git("init", "-q")
            (self.root / "README.md").write_text(
                "StopWatch app store. Managed by appstore/server.py; every publish is a commit tagged <id>/<version>.\n")
            self.git("add", "README.md")
            self.git("commit", "-q", "-m", "Create the app store")

    def tag_exists(self, app_id: str, version: str) -> bool:
        return self.git("rev-parse", "-q", "--verify", f"refs/tags/{app_id}/{version}", check=False).strip() != ""

    def _tag_count(self, app_id: str) -> int:
        return len(self.git("tag", "-l", f"{app_id}/*").split())

    # ---------------------------------------------------------------- reads
    def image_path(self, app_id: str, version: str) -> Path:
        if not ID_RE.match(app_id) or not VERSION_RE.match(version):
            raise NotFound("no such image")
        path = self.root / app_id / f"{version}.bin"
        if not path.is_file():
            raise NotFound("no such image")
        return path

    def catalog(self, limit: int = 0) -> dict:
        """Every app with its versions, newest first; `limit` > 0 keeps that many versions per app."""
        apps = []
        for app_dir in sorted(p for p in self.root.iterdir() if p.is_dir() and ID_RE.match(p.name)):
            info_path = app_dir / "app.json"
            if not info_path.is_file():
                continue
            info = json.loads(info_path.read_text())
            versions = []
            for meta_path in app_dir.glob("*.json"):
                if meta_path.name == "app.json" or not (app_dir / f"{meta_path.stem}.bin").is_file():
                    continue
                meta = json.loads(meta_path.read_text())
                meta["url"] = f"/apps/{app_dir.name}/{meta['version']}.bin"
                versions.append(meta)
            if not versions:
                continue
            versions.sort(key=lambda m: m.get("seq", 0), reverse=True)
            if limit > 0:
                versions = versions[:limit]
            apps.append({"id": app_dir.name, "name": info.get("name", app_dir.name), "icon": info.get("icon", ""),
                         "entries": info.get("entries", []), "latest": versions[0]["version"], "versions": versions})
        return {"apps": apps}

    def menu_release(self) -> dict | None:
        """The menu release the store announces ({"version", "build"}), or None."""
        path = self.root / MENU_FILE
        if not path.is_file():
            return None
        try:
            doc = json.loads(path.read_text())
            version, build = doc["version"], doc["build"]
        except (OSError, ValueError, TypeError, KeyError) as e:
            raise StoreError(f"{path} cannot be read: {e}") from None
        if not isinstance(version, str) or not VERSION_RE.match(version) or type(build) is not int or build <= 0:
            raise StoreError(f"{path} has no valid version and build; announce the menu again with `menu`")
        return {"version": version, "build": build}

    def revoked_keys(self) -> list[str]:
        """Ids of the signing keys this store has revoked, in the order they were revoked."""
        path = self.root / REVOKED_FILE
        if not path.is_file():
            return []
        try:
            ids = json.loads(path.read_text())["revoked"]
        except (OSError, ValueError, TypeError, KeyError) as e:
            raise StoreError(f"{path} cannot be read: {e}") from None
        if not isinstance(ids, list) or not all(isinstance(k, str) and store_keys.ID_RE.match(k) for k in ids):
            # Never drop an id silently: watches would keep trusting that key.
            raise StoreError(f"{path}: \"revoked\" must be a list of key ids (64 lowercase hex digits)")
        return ids

    def catalog_json(self, limit: int = CATALOG_LIMIT) -> bytes:
        """catalog.json: the same bytes for the same store state, so that a signature made
        once stays valid. `generated` is the time of the store's last change, and `serial`
        the same time in seconds: a watch refuses a signed catalog with a lower serial than
        one it has already read from that store (an old catalog sent again).

        `menu` (when announced) is the newest menu release, which watches with an older menu
        show as an update to install with M5Burner. `revoked_keys` (when there are any) are
        the ids of signing keys that watches stop trusting. Menus that know neither field
        ignore them, so the format stays 1."""
        stamp = self.git("log", "-1", "--format=%ct", check=False).strip()
        serial = int(stamp) if stamp.isdigit() else 0
        generated = datetime.fromtimestamp(serial, timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ") if serial else ""
        doc = {"format": 1, "generated": generated, "serial": serial}
        menu = self.menu_release()
        if menu:
            doc["menu"] = menu
        revoked = self.revoked_keys()
        if revoked:
            doc["revoked_keys"] = revoked
        doc["apps"] = self.catalog(limit)["apps"]
        raw = json.dumps(doc, separators=(",", ":")).encode()
        if len(raw) > CATALOG_MAX:
            raise StoreError(f"catalog.json is {len(raw)} bytes; the watch reads at most {CATALOG_MAX}")
        return raw

    def export(self, out, key_path=None, limit: int = CATALOG_LIMIT, env_files: list[Path] | None = None,
               keys_file: Path = KEYS_FILE) -> dict:
        """Writes the static store to `out`: catalog.json, catalog.sig (with a key),
        apps/<id>/<version>.bin, _headers and index.html. Files of an earlier export that
        are no longer in the catalog are removed. Refuses to sign with a key this store has
        revoked; `warnings` in the result say what watches built from `keys_file` will ignore."""
        out = Path(out).expanduser()
        if out.exists() and any(out.iterdir()) and not (out / EXPORT_MARKER).exists():
            raise StoreError(f"{out} is not empty and was not written by export; use an empty folder")
        warnings = self.check_signing_key(key_path, keys_file)[1] if key_path else []
        raw = self.catalog_json(limit)
        doc = json.loads(raw)
        old_serial = 0
        try:
            old_serial = int(json.loads((out / "catalog.json").read_bytes()).get("serial", 0))
        except (OSError, ValueError, TypeError, AttributeError):
            pass
        if doc["serial"] < old_serial:
            raise StoreError(f"{out} has a newer catalog (serial {old_serial}) than this store ({doc['serial']}); "
                             "watches that read it would refuse this one. Export from the store it came from.")

        # Re-check every exported image before touching `out` so a LAN dev build pushed with
        # --allow-leaks cannot slip into the public static site.
        for app in doc["apps"]:
            for v in app["versions"]:
                img_path = self.image_path(app["id"], v["version"])
                findings = leak_check.scan_bytes(img_path.read_bytes(), env_files=env_files)
                if findings:
                    raise StoreError(
                        f"refusing to export {app['id']} {v['version']}: image contains {', '.join(findings)}"
                    )

        sig = sign(raw, key_path) if key_path else None

        out.mkdir(parents=True, exist_ok=True)
        (out / EXPORT_MARKER).write_text("Written by appstore/server.py export; rewritten on every export.\n")
        shutil.rmtree(out / "apps", ignore_errors=True)
        for name in ("catalog.json", "catalog.sig", "_headers", "index.html"):
            (out / name).unlink(missing_ok=True)
        images = 0
        for app in doc["apps"]:
            for v in app["versions"]:
                dst = out / v["url"].lstrip("/")
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(self.image_path(app["id"], v["version"]), dst)
                images += 1
        (out / "catalog.json").write_bytes(raw)
        if sig is not None:
            (out / "catalog.sig").write_bytes(sig)
        (out / "_headers").write_text(PAGES_HEADERS)
        (out / "index.html").write_text(index_html(doc))
        return {"apps": len(doc["apps"]), "images": images, "catalog": len(raw), "signed": sig is not None,
                "warnings": warnings}

    def archived(self) -> list:
        """Versions that were published and later deleted: (id, version) from the tags."""
        out = []
        for tag in self.git("tag", "-l").split():
            if "/" not in tag:
                continue
            app_id, version = tag.split("/", 1)
            if not (self.root / app_id / f"{version}.bin").is_file():
                out.append((app_id, version))
        return out

    # --------------------------------------------------------------- writes
    def publish(self, app_id: str, version: str, data: bytes, name: str = "", icon: str = "",
                notes: str = "", source: str = "", entries=None) -> dict:
        if not ID_RE.match(app_id):
            raise StoreError("id must be 1-32 characters of a-z, 0-9, _ and -, starting with a letter or digit")
        if not VERSION_RE.match(version):
            raise StoreError("version must be 1-40 characters of A-Z, a-z, 0-9, ., _, + and -")
        if not ICON_RE.match(icon):
            raise StoreError("icon must be up to 16 characters of a-z, 0-9, _ and -")
        if len(data) > MAX_IMAGE:
            raise StoreError(f"image is {len(data)} bytes; the largest slot holds {MAX_IMAGE}")
        try:
            image = esp_image.parse(data)
        except esp_image.ImageError as e:
            raise StoreError(str(e)) from None
        if entries is not None and entries != "":
            entries = check_entries(entries)
        else:
            entries = None
        notes = notes.strip()[:200]
        source = source.strip()[:64]

        with self.lock:
            app_dir = self.root / app_id
            if (app_dir / f"{version}.bin").exists():
                raise Conflict(f"{app_id} {version} is already published")
            if self.tag_exists(app_id, version):
                raise Conflict(f"{app_id} {version} was published before and deleted; restore it instead")

            info_path = app_dir / "app.json"
            info = json.loads(info_path.read_text()) if info_path.is_file() else {"name": app_id, "icon": ""}
            if name:
                info["name"] = check_name(name)
            if icon:
                info["icon"] = icon
            if entries is not None:
                info["entries"] = entries
            check_name(info["name"])

            # seq orders the versions of an app (newest = highest). A restored version keeps its own.
            seq = 1 + max((json.loads(p.read_text()).get("seq", 0) for p in app_dir.glob("*.json")
                           if p.name != "app.json"), default=0) if app_dir.is_dir() else 1
            seq = max(seq, self._tag_count(app_id) + 1)
            meta = {
                "version": version,
                "seq": seq,
                "size": image.size,
                "sha256": image.sha256,
                "digest": image.digest,
                "project": image.project,
                "built": image.built,
                "idf": image.idf,
                "source": source,
                "notes": notes,
                "published": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
            }
            files = [f"{app_id}/app.json", f"{app_id}/{version}.bin", f"{app_id}/{version}.json"]
            head = self.git("rev-parse", "HEAD").strip()
            old_info = info_path.read_bytes() if info_path.is_file() else None
            try:
                app_dir.mkdir(exist_ok=True)
                (app_dir / f"{version}.bin").write_bytes(data)
                (app_dir / f"{version}.json").write_text(json.dumps(meta, indent=2) + "\n")
                info_path.write_text(json.dumps(info, indent=2) + "\n")
                self.git("add", "--", *files)
                message = f"Publish {app_id} {version}" + (f"\n\n{notes}" if notes else "")
                self.git("commit", "-q", "-m", message)
                self.git("tag", f"{app_id}/{version}")
            except (OSError, RuntimeError) as e:
                self._undo_publish(head, files, old_info)
                raise WriteFailed(f"{app_id} {version} was not published: {e}") from None
            return meta

    def _undo_publish(self, head: str, files: list, old_info) -> None:
        """Puts the store back as it was before a publish that failed partway, so that the
        catalog does not list the version and the same version can be published again.
        `files` is app.json, the image and its record; `old_info` is app.json's old content."""
        if self.git("rev-parse", "HEAD").strip() != head:  # committed, but not tagged
            self.git("reset", "-q", "--soft", head, check=False)
        self.git("reset", "-q", head, "--", *files, check=False)
        info_path, *version_files = (self.root / f for f in files)
        for path in version_files:
            path.unlink(missing_ok=True)
        if old_info is not None:
            info_path.write_bytes(old_info)
            return
        info_path.unlink(missing_ok=True)
        if info_path.parent.is_dir() and not any(info_path.parent.iterdir()):
            info_path.parent.rmdir()

    def delete(self, app_id: str, version: str) -> None:
        with self.lock:
            self.image_path(app_id, version)
            files = [f"{app_id}/{version}.bin", f"{app_id}/{version}.json"]
            remaining = [p for p in (self.root / app_id).glob("*.bin") if p.stem != version]
            if not remaining:
                files.append(f"{app_id}/app.json")
            self.git("rm", "-q", "--", *files)
            self.git("commit", "-q", "-m", f"Delete {app_id} {version}")

    def restore(self, app_id: str, version: str) -> dict:
        with self.lock:
            if not ID_RE.match(app_id) or not VERSION_RE.match(version) or not self.tag_exists(app_id, version):
                raise NotFound(f"{app_id} {version} was never published")
            if (self.root / app_id / f"{version}.bin").exists():
                raise Conflict(f"{app_id} {version} is already in the store")
            tag = f"{app_id}/{version}"
            files = [f"{app_id}/{version}.bin", f"{app_id}/{version}.json"]
            if not (self.root / app_id / "app.json").exists():
                files.append(f"{app_id}/app.json")
            self.git("checkout", tag, "--", *files)
            self.git("commit", "-q", "-m", f"Restore {app_id} {version}")
            return json.loads((self.root / app_id / f"{version}.json").read_text())

    # ------------------------------------------------------- menu and keys
    def _commit_file(self, name: str, doc: dict, message: str) -> None:
        """Writes `name` (JSON) in the store's folder and commits it, unless that only brings
        back what was committed last. When it fails, the file and the index are put back as
        they were."""
        path = self.root / name
        old = path.read_bytes() if path.exists() else None
        head = self.git("rev-parse", "HEAD").strip()
        try:
            path.write_text(json.dumps(doc, indent=2) + "\n")
            self.git("add", "--", name)
            if self.git("status", "--porcelain", "--", name):
                self.git("commit", "-q", "-m", message)
        except (OSError, RuntimeError) as e:
            self.git("reset", "-q", head, "--", name, check=False)
            if old is None:
                path.unlink(missing_ok=True)
            else:
                path.write_bytes(old)
            raise WriteFailed(f"could not commit {name}: {e}") from e

    def set_menu_release(self, version: str, build) -> dict:
        """Announces a menu release. `build` is the commit time of the menu's source in
        seconds (MENU_BUILD in the menu); a watch whose menu has a lower build shows it as an
        update to install with M5Burner."""
        if not isinstance(version, str) or not VERSION_RE.match(version):
            raise StoreError("menu version: 1-40 characters of A-Z a-z 0-9 . _ + -, starting with a letter or digit")
        if isinstance(build, bool) or not isinstance(build, int) or not 0 < build < 2**32:
            raise StoreError("menu build: the commit time of the menu's source in seconds (MENU_BUILD)")
        release = {"version": version, "build": build}
        with self.lock:
            try:
                old = self.menu_release()
            except StoreError:
                old = None  # unreadable: announcing the menu again is how to repair it
            if old == release:
                return release
            if old and build < old["build"]:
                raise Conflict(f"the store already announces menu {old['version']} (build {old['build']}), "
                               "which is newer")
            self._commit_file(MENU_FILE, release, f"Announce menu {version}")
        return release

    def revoke_keys(self, ids: list[str]) -> list[str]:
        """Adds key ids to revoked_keys.json. Returns the ones that were not revoked yet. A
        revocation is never taken back: watches remember it."""
        for kid in ids:
            if not isinstance(kid, str) or not store_keys.ID_RE.match(kid):
                raise StoreError(f"not a key id (64 hex digits): {kid}")
        with self.lock:
            current = self.revoked_keys()
            new = [k for k in dict.fromkeys(ids) if k not in current]
            if new:
                self._commit_file(REVOKED_FILE, {"revoked": current + new},
                                  "Revoke store key " + ", ".join(store_keys.short(k) for k in new))
        return new

    def check_signing_key(self, key_path, keys_file: Path = KEYS_FILE) -> tuple[str, list[str]]:
        """The id of the signing key's public key, and warnings about how watches built from
        `keys_file` (store_keys.pem) will take this store's catalog. Raises StoreError when
        this store has revoked the signing key itself: watches would refuse every catalog."""
        signer = store_keys.key_id(public_key_of(key_path))
        revoked = self.revoked_keys()
        if signer in revoked:
            raise StoreError(f"the signing key {store_keys.short(signer)} is revoked in this store; sign with a key "
                             f"listed after it in {Path(keys_file).name}")
        ids = read_key_ids(keys_file)
        warnings = []
        if not ids:
            return signer, warnings
        if signer not in ids:
            warnings.append(f"the signing key {store_keys.short(signer)} is not in {keys_file}: watches built "
                            "from that file refuse this catalog")
            return signer, warnings
        rank = ids.index(signer)
        for kid in revoked:
            if kid not in ids:
                warnings.append(f"revoked key {store_keys.short(kid)} is not in {keys_file}; "
                                "watches built from that file ignore its revocation")
            elif ids.index(kid) > rank:
                warnings.append(f"watches ignore the revocation of key {store_keys.short(kid)}: only a key listed "
                                f"after it in {Path(keys_file).name} can revoke it, and the signing key "
                                f"{store_keys.short(signer)} is listed before it")
        return signer, warnings


# ------------------------------------------------------------------------ HTTP
class Handler(BaseHTTPRequestHandler):
    server_version = "m5-appstore"
    store: Store
    read_token = ""
    admin_token = ""
    signing_key = ""
    signing_key_id = ""

    def _token_ok(self, admin: bool) -> bool:
        given = self.headers.get("X-Token", "")
        if admin:
            return bool(self.admin_token) and hmac.compare_digest(given, self.admin_token)
        if not self.read_token:
            return True
        return hmac.compare_digest(given, self.read_token) or (
            bool(self.admin_token) and hmac.compare_digest(given, self.admin_token))

    def _json(self, status: int, body) -> None:
        self._bytes(status, json.dumps(body).encode(), "application/json")

    def _bytes(self, status: int, raw: bytes, content_type: str) -> None:
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def _error(self, status: int, message: str) -> None:
        self._json(status, {"error": message})

    def _route(self):
        url = urlparse(self.path)
        # Decoded after the split: an encoded slash stays inside its part, where the rules for
        # ids and versions refuse it.
        parts = [unquote(p) for p in url.path.split("/") if p]
        return url, parts

    def _guard(self, admin: bool) -> bool:
        if self._token_ok(admin):
            return True
        if admin and not self.admin_token:
            self._error(403, "writes are disabled: APPSTORE_ADMIN_TOKEN is not set on the server")
        else:
            self._error(401, "bad or missing X-Token")
        return False

    def _run(self, fn, *args, status: int = 200):
        try:
            result = fn(*args)
        except StoreError as e:
            self._error(e.status, str(e))
            return
        self._json(status, result if result is not None else {"ok": True})

    def do_GET(self):
        url, parts = self._route()
        if not parts:
            body = b"m5 appstore ok\n"
            self.send_response(200)
            self.send_header("Content-Type", "text/plain")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if not self._guard(admin=False):
            return
        if parts in (["catalog.json"], ["catalog.sig"]):
            try:
                raw = self.store.catalog_json()
                if parts == ["catalog.sig"]:
                    if not self.signing_key:
                        raise NotFound("this store does not sign its catalog (APPSTORE_SIGNING_KEY)")
                    if self.signing_key_id in self.store.revoked_keys():
                        raise Conflict("the signing key is revoked in this store (APPSTORE_SIGNING_KEY)")
                    raw = sign(raw, self.signing_key)
            except StoreError as e:
                self._error(e.status, str(e))
                return
            self._bytes(200, raw, "application/json" if parts == ["catalog.json"] else "application/octet-stream")
            return
        if parts == ["api", "apps"]:
            limit = parse_qs(url.query).get("limit", ["0"])[0]
            self._json(200, self.store.catalog(int(limit) if limit.isdigit() else 0))
            return
        if len(parts) == 3 and parts[0] == "apps" and parts[2].endswith(".bin"):
            try:
                path = self.store.image_path(parts[1], parts[2][:-4])
            except StoreError as e:
                self._error(e.status, str(e))
                return
            size = path.stat().st_size
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(size))
            self.end_headers()
            with path.open("rb") as f:
                while chunk := f.read(64 * 1024):
                    self.wfile.write(chunk)
            return
        self._error(404, "not found")

    def do_PUT(self):
        url, parts = self._route()
        if not (len(parts) == 4 and parts[:2] == ["api", "apps"]):
            self._error(404, "not found")
            return
        if not self._guard(admin=True):
            return
        try:
            length = int(self.headers.get("Content-Length") or 0)
        except ValueError:
            length = 0
        if length <= 0 or length > MAX_IMAGE:
            self._error(400 if length <= 0 else 413, "body must be an image of at most 4 MiB")
            return
        data = self.rfile.read(length)
        q = {k: v[0] for k, v in parse_qs(url.query).items()}
        self._run(self.store.publish, parts[2], parts[3], data, q.get("name", ""), q.get("icon", ""),
                  q.get("notes", ""), q.get("source", ""), q.get("entries"), status=201)

    def do_DELETE(self):
        url, parts = self._route()
        if not (len(parts) == 4 and parts[:2] == ["api", "apps"]):
            self._error(404, "not found")
            return
        if self._guard(admin=True):
            self._run(self.store.delete, parts[2], parts[3])

    def do_POST(self):
        url, parts = self._route()
        if not (len(parts) == 5 and parts[:2] == ["api", "apps"] and parts[4] == "restore"):
            self._error(404, "not found")
            return
        if self._guard(admin=True):
            self._run(self.store.restore, parts[2], parts[3])


def make_server(store: Store, host: str, port: int, read_token: str, admin_token: str,
                signing_key: str = "") -> ThreadingHTTPServer:
    signing_key_id = store_keys.key_id(public_key_of(signing_key)) if signing_key else ""
    handler = type("BoundHandler", (Handler,), {"store": store, "read_token": read_token, "admin_token": admin_token,
                                                "signing_key": signing_key, "signing_key_id": signing_key_id})
    server = ThreadingHTTPServer((host, port), handler)
    server.daemon_threads = True
    return server


def resolve_key(arg: str, keys_file: Path) -> str:
    """A key id from a PEM file (one public or private key) or from an id, which may be
    shortened to 6 or more hex digits when it names one key of `keys_file`."""
    path = Path(arg).expanduser()
    if path.is_file():
        text = path.read_text()
        pems = store_keys.parse(text)
        if not pems and "PRIVATE KEY" in text:
            pems = [public_key_of(path)]
        if len(pems) != 1:
            raise StoreError(f"{path} has {len(pems)} public keys; give a file with one key, or its id")
        try:
            return store_keys.key_id(pems[0])
        except ValueError as e:
            raise StoreError(f"{path}: {e}") from None
    kid = arg.strip().lower()
    if store_keys.ID_RE.match(kid):
        return kid
    if re.fullmatch(r"[0-9a-f]{6,63}", kid):
        matches = [k for k in read_key_ids(keys_file) if k.startswith(kid)]
        if len(matches) == 1:
            return matches[0]
        raise StoreError(f"{kid} names {len(matches)} keys of {keys_file}; give the whole id or a PEM file")
    raise StoreError(f"{arg} is neither a file nor a key id")


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="StopWatch app store")
    ap.add_argument("--env-file", action="append", default=[],
                    help="KEY=VALUE file to read settings from (default: the repository's .env)")
    ap.add_argument("--store", help="store directory (APPSTORE_DIR, default ~/m5-apps)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    serve = sub.add_parser("serve", help="run the HTTP server")
    serve.add_argument("--host", help="address to listen on (APPSTORE_HOST, default 0.0.0.0)")
    serve.add_argument("--port", type=int, help="port (APPSTORE_PORT, default 8770)")
    ls = sub.add_parser("list", help="apps and versions")
    ls.add_argument("--all", action="store_true", help="also list deleted versions")
    sub.add_parser("log", help="git history of the store")
    for name in ("delete", "restore"):
        p = sub.add_parser(name)
        p.add_argument("id")
        p.add_argument("version")
    exp = sub.add_parser("export", help="write the static store (for Cloudflare Pages) to a folder")
    exp.add_argument("dir", help="output folder (empty, or written by an earlier export)")
    exp.add_argument("--key", help="signing key (APPSTORE_SIGNING_KEY); without one catalog.sig is not written")
    exp.add_argument("--limit", type=int, default=CATALOG_LIMIT, help="versions per app (default 10)")
    kg = sub.add_parser("keygen", help="create an ECDSA P-256 signing key and print its public key")
    kg.add_argument("key", help="where to write the private key (mode 600); keep it out of the repository")
    ks = sub.add_parser("keys", help="the keys in store_keys.pem, their ids and which ones this store revoked")
    rk = sub.add_parser("revoke-key", help="make watches stop trusting a signing key (from the next export)")
    rk.add_argument("key", help="the key: a PEM file (its public or private key) or its id (6 or more hex digits)")
    for p in (ks, rk):
        p.add_argument("--keys", default=str(KEYS_FILE), help="the menu's public keys (default appstore/store_keys.pem)")
    mn = sub.add_parser("menu", help="announce a menu release to watches (from the next export)")
    mn.add_argument("release", help="the stopwatch-menu-<version>.json that tools/public_build.py wrote")
    args = ap.parse_args(argv)

    if args.cmd == "keygen":
        try:
            public = keygen(args.key)
        except StoreError as e:
            print(f"error: {e}", file=sys.stderr)
            return 1
        print(f"private key: {Path(args.key).expanduser()} (keep it secret; set APPSTORE_SIGNING_KEY to this path)",
              file=sys.stderr)
        print("public key (add it to appstore/store_keys.pem, which the menu build reads):", file=sys.stderr)
        print(public, end="")
        return 0

    load_env(args.env_file or [HERE.parent / ".env"])
    store = Store(args.store or os.environ.get("APPSTORE_DIR", "~/m5-apps"))
    store.init()

    try:
        if args.cmd == "serve":
            host = args.host or os.environ.get("APPSTORE_HOST", "0.0.0.0")
            port = args.port or int(os.environ.get("APPSTORE_PORT", "8770"))
            read_token = os.environ.get("APPSTORE_TOKEN", "")
            admin_token = os.environ.get("APPSTORE_ADMIN_TOKEN", "")
            if not read_token:
                print("warning: APPSTORE_TOKEN is not set; anyone in the network can download images, "
                      "which contain the Wi-Fi password and tokens compiled into them", file=sys.stderr)
            if not admin_token:
                print("warning: APPSTORE_ADMIN_TOKEN is not set; publishing over HTTP is disabled", file=sys.stderr)
            signing_key = os.environ.get("APPSTORE_SIGNING_KEY", "")
            if signing_key and not Path(signing_key).expanduser().is_file():
                print(f"error: APPSTORE_SIGNING_KEY {signing_key} is not a file", file=sys.stderr)
                return 1
            if signing_key:
                for w in store.check_signing_key(signing_key)[1]:
                    print(f"warning: {w}", file=sys.stderr)
            server = make_server(store, host, port, read_token, admin_token, signing_key)
            print(f"app store {store.root} on http://{host}:{port}", flush=True)
            try:
                server.serve_forever()
            except KeyboardInterrupt:
                pass
        elif args.cmd == "list":
            for app in store.catalog()["apps"]:
                print(f"{app['id']}  ({app['name']})")
                for v in app["versions"]:
                    print(f"  {v['version']:<24} {v['size'] / 1048576:5.2f} MiB  {v['published']}  {v['source']}")
            if args.all:
                for app_id, version in store.archived():
                    print(f"deleted: {app_id} {version}  (restore with: server.py restore {app_id} {version})")
        elif args.cmd == "log":
            print(store.git("log", "--date=iso", "--format=%h %ad %s"), end="")
        elif args.cmd == "delete":
            store.delete(args.id, args.version)
            print(f"deleted {args.id} {args.version} (kept in git history)")
        elif args.cmd == "restore":
            store.restore(args.id, args.version)
            print(f"restored {args.id} {args.version}")
        elif args.cmd == "export":
            key = args.key or os.environ.get("APPSTORE_SIGNING_KEY", "")
            env_paths = [Path(p) for p in (args.env_file or [HERE.parent / ".env"])]
            r = store.export(args.dir, key or None, args.limit, env_files=env_paths)
            for w in r["warnings"]:
                print(f"warning: {w}", file=sys.stderr)
            print(f"exported {r['apps']} apps, {r['images']} images, catalog {r['catalog']} bytes, "
                  + ("signed" if r["signed"] else "NOT signed (no APPSTORE_SIGNING_KEY): the watch refuses "
                     "an unsigned catalog from the Internet") + f" -> {Path(args.dir).expanduser()}")
        elif args.cmd == "keys":
            keys_file = Path(args.keys)
            ids = read_key_ids(keys_file)
            revoked = store.revoked_keys()
            signing_key = os.environ.get("APPSTORE_SIGNING_KEY", "")
            signer = ""
            if signing_key and Path(signing_key).expanduser().is_file():
                signer = store_keys.key_id(public_key_of(signing_key))
            print(f"{keys_file} ({len(ids)} keys; a key can revoke only the keys listed before it):")
            for i, kid in enumerate(ids, 1):
                state = "revoked" if kid in revoked else "trusted"
                print(f"  {i}. {store_keys.short(kid)}  {state}" + ("  (APPSTORE_SIGNING_KEY)" if kid == signer else ""))
            for kid in revoked:
                if kid not in ids:
                    print(f"     {store_keys.short(kid)}  revoked, not in {keys_file.name}")
        elif args.cmd == "revoke-key":
            keys_file = Path(args.keys)
            kid = resolve_key(args.key, keys_file)
            ids = read_key_ids(keys_file)
            if store.revoke_keys([kid]):
                print(f"revoked key {store_keys.short(kid)} in this store")
            else:
                print(f"key {store_keys.short(kid)} was already revoked in this store")
            if kid not in ids:
                print(f"warning: {store_keys.short(kid)} is not in {keys_file}; watches built from it ignore "
                      "this revocation", file=sys.stderr)
            elif ids.index(kid) == len(ids) - 1:
                print(f"warning: no key is listed after {store_keys.short(kid)} in {keys_file.name}, so no catalog "
                      "can revoke it: watches keep trusting it until their menu is updated", file=sys.stderr)
            print("Watches stop trusting it once they read a catalog signed with a key listed after it: set "
                  "APPSTORE_SIGNING_KEY to that key, then export and deploy the store.")
        elif args.cmd == "menu":
            try:
                info = json.loads(Path(args.release).expanduser().read_text())
            except (OSError, ValueError) as e:
                print(f"error: cannot read {args.release}: {e}", file=sys.stderr)
                return 1
            if not isinstance(info, dict):
                print(f"error: {args.release} is not a menu release file", file=sys.stderr)
                return 1
            r = store.set_menu_release(info.get("version"), info.get("build"))
            print(f"the store announces menu {r['version']} (build {r['build']}); export and deploy it so that "
                  "watches with an older menu show the update")
    except StoreError as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
