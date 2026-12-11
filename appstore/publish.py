"""Publishes a built firmware image to the app store so the watch can install it.

  python3 appstore/publish.py <app>/.pio/build/<env>/firmware.bin --id hello --name Hello
  python3 appstore/publish.py ... --store ~/m5-appstore/apps    # into a store folder, no server

Without --store the image is uploaded to a running server.py; APPSTORE_URL and
APPSTORE_ADMIN_TOKEN come from the repository's .env (or the environment, or
--server / --token). With --store it is committed straight into that store folder
(the same git repository server.py serves), for example before `server.py export`
for Cloudflare Pages. The version defaults to `git describe --tags --always --dirty`
of the repository that contains the image; a build from a dirty tree also gets the
time appended, because a version can be published only once.
Python 3.10 or later, standard library only.
"""

import argparse
import json
import os
import subprocess
import sys
import urllib.error
import urllib.request
from datetime import datetime
from pathlib import Path
from urllib.parse import quote, urlencode

sys.path.insert(0, str(Path(__file__).resolve().parent))
import esp_image  # noqa: E402
import leak_check  # noqa: E402
from server import (ICON_RE, ID_RE, MAX_IMAGE, VERSION_RE, Store, StoreError, check_entries,  # noqa: E402
                    check_name, load_env)

HERE = Path(__file__).resolve().parent
SMALL_SLOT = 0x200000


def git(cwd: Path, *args: str) -> str:
    r = subprocess.run(["git", "-C", str(cwd), *args], capture_output=True, text=True)
    return r.stdout.strip() if r.returncode == 0 else ""


def default_version(source: Path) -> tuple[str, str]:
    """(version, source commit) from the source repository."""
    commit = git(source, "rev-parse", "--short", "HEAD")
    described = git(source, "describe", "--tags", "--always", "--dirty")
    if not described:
        return datetime.now().strftime("%Y%m%d.%H%M%S"), ""
    if described.endswith("-dirty"):
        described += "." + datetime.now().strftime("%Y%m%d%H%M%S")
        commit += "-dirty"
    return described.replace("/", "-"), commit


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Publish a firmware image to the StopWatch app store")
    ap.add_argument("image", type=Path, help="firmware.bin built by PlatformIO or idf.py")
    ap.add_argument("--id", required=True, help="app id, for example avatar (a-z, 0-9, _ and -)")
    ap.add_argument("--name", default="", help="name in the launcher (ASCII); needed the first time")
    ap.add_argument("--icon", default="", help="built-in launcher icon: avatar, or empty for the generic one")
    ap.add_argument("--entry", action="append", default=[], metavar="NAME=MODE[:ICON]",
                    help="launcher entry (repeat for each); the menu writes MODE to NVS launch/mode "
                         "before starting the app. Replaces the stored entries. Default: one entry, mode 0")
    ap.add_argument("--version", default="", help="default: git describe of the image's repository")
    ap.add_argument("--notes", default="", help="short note stored with the version and in the commit")
    ap.add_argument("--store", default="", help="publish into this store folder instead of uploading to a server")
    ap.add_argument("--server", default="", help="store URL (APPSTORE_URL)")
    ap.add_argument("--token", default="", help="admin token (APPSTORE_ADMIN_TOKEN)")
    ap.add_argument("--env-file", default=str(HERE.parent / ".env"))
    ap.add_argument("--allow-leaks", action="store_true",
                    help="skip the personal-path and secret check (for local LAN dev builds only)")
    ap.add_argument("--dry-run", action="store_true", help="check the image and print what would be sent")
    args = ap.parse_args(argv)

    load_env([args.env_file])
    server = (args.server or os.environ.get("APPSTORE_URL", "")).rstrip("/")
    token = args.token or os.environ.get("APPSTORE_ADMIN_TOKEN", "")

    data = args.image.read_bytes()
    try:
        image = esp_image.parse(data)
        if not ID_RE.match(args.id):
            raise StoreError("--id must be 1-32 characters of a-z, 0-9, _ and -")
        if args.name:
            check_name(args.name)
        if not ICON_RE.match(args.icon):
            raise StoreError("--icon must be up to 16 characters of a-z, 0-9, _ and -")
        entries = None
        if args.entry:
            entries = []
            for spec in args.entry:
                name, sep, rest = spec.rpartition("=")
                mode, _, icon = rest.partition(":")
                if not sep or not mode.isdigit():
                    raise StoreError(f"--entry {spec!r}: use NAME=MODE or NAME=MODE:ICON")
                entries.append({"name": name, "mode": int(mode), "icon": icon})
            entries = check_entries(entries)
    except (esp_image.ImageError, StoreError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    if image.size > MAX_IMAGE:
        print(f"error: {image.size} bytes; the largest slot (ota_1) holds {MAX_IMAGE}", file=sys.stderr)
        return 1

    source_dir = args.image.resolve().parent
    if not args.allow_leaks:
        env_files = [Path(args.env_file)]
        app_root = git(source_dir, "rev-parse", "--show-toplevel")
        if app_root:
            env_files.append(Path(app_root) / ".env")
        else:
            env_files.append(source_dir / ".env")
        findings = leak_check.scan_bytes(data, env_files=env_files)
        if findings:
            print(f"error: image contains personal paths or secrets: {', '.join(findings)}", file=sys.stderr)
            if any(f.startswith("home path") for f in findings):
                print("hint: strip build paths with -fmacro-prefix-map=$PROJECT_DIR=. (or pass --allow-leaks for local LAN testing)",
                      file=sys.stderr)
            return 1

    version, commit = default_version(source_dir)
    version = args.version or version
    if not VERSION_RE.match(version):
        print(f"error: version {version!r} must be 1-40 characters of A-Z, a-z, 0-9, ., _, + and -",
              file=sys.stderr)
        return 1

    slots = "ota_1 only (4 MiB)" if image.size > SMALL_SLOT else "any slot"
    print(f"{args.image}: {image.size / 1048576:.2f} MiB, fits {slots}")
    print(f"  project {image.project}, built {image.built}, IDF {image.idf}")
    print(f"  publishing {args.id} {version}" + (f" from {commit}" if commit else ""))
    if entries:
        print("  entries: " + ", ".join(f"{e['name']} (mode {e['mode']})" for e in entries))
    if args.dry_run:
        return 0
    if args.store:
        try:
            store = Store(args.store)
            store.init()
            meta = store.publish(args.id, version, data, name=args.name, icon=args.icon, notes=args.notes,
                                 source=commit, entries=entries)
        except StoreError as e:
            print(f"error: {e}", file=sys.stderr)
            return 1
        print(f"published {args.id} {meta['version']} into {store.root} (sha256 {meta['sha256'][:12]}...)")
        return 0
    if not server:
        print("error: set APPSTORE_URL in .env or pass --server", file=sys.stderr)
        return 1
    if not token:
        print("error: set APPSTORE_ADMIN_TOKEN in .env or pass --token", file=sys.stderr)
        return 1

    params = {"name": args.name, "icon": args.icon, "notes": args.notes, "source": commit,
              "entries": json.dumps(entries) if entries else ""}
    query = urlencode({k: v for k, v in params.items() if v})
    url = f"{server}/api/apps/{quote(args.id)}/{quote(version)}" + (f"?{query}" if query else "")
    req = urllib.request.Request(url, data=data, method="PUT", headers={
        "X-Token": token, "Content-Type": "application/octet-stream"})
    try:
        with urllib.request.urlopen(req, timeout=60) as resp:
            meta = json.loads(resp.read())
    except urllib.error.HTTPError as e:
        try:
            message = json.loads(e.read()).get("error", "")
        except ValueError:
            message = ""
        print(f"error: {e.code} {message or e.reason}", file=sys.stderr)
        return 1
    except urllib.error.URLError as e:
        print(f"error: cannot reach {server}: {e.reason}", file=sys.stderr)
        return 1
    print(f"published {args.id} {meta['version']} (sha256 {meta['sha256'][:12]}...)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
