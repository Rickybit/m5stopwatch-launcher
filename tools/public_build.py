"""Builds the menu image that is handed to other people, with nothing personal in it.

  python3 tools/public_build.py --store-url https://<project>.pages.dev

The menu is built from an empty settings file instead of .env: no store token and no
LAN store address. It gets the public store URL and the store's public keys
(appstore/store_keys.pem); the watch takes Wi-Fi from its own setup page. Afterwards
every value of .env is searched for in the image, and the build fails if one is found.

Writes to dist/ (git-ignored):
  stopwatch-menu-<version>.bin   bootloader, partition table and menu, written at 0x0
                                 (M5Burner, or esptool write-flash 0x0)
  stopwatch-menu-<version>.json  the release (version, build, size, sha256), for
                                 `appstore/server.py menu`: watches with an older menu
                                 then show the update

<version> is the repository's `git describe` and build the commit time of its source,
both compiled into the menu (MENU_VERSION, MENU_BUILD); a public build needs a git
checkout.

  python3 tools/public_build.py --check FILE...   only search files for .env values

Builds with ~/.local/bin/pio (or $PIO). The build folder is shared with personal
builds; the next personal `pio run` rebuilds from .env again.
"""

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OTA_1_OFFSET = 0x520000  # factory image written at 0x0 must end before ota_1
sys.path.insert(0, str(ROOT / "appstore"))
import leak_check  # noqa: E402


def env_values(path: Path) -> dict:
    return leak_check.env_values(path)


def verify_public_outputs(menu_bin: Path, header: Path, store_url: str, min_keys: int = 1) -> list[str]:
    """Post-build invariants for a release image uploaded to M5Burner."""
    errors: list[str] = []
    expected_url = store_url.rstrip("/")
    header_text = header.read_text(encoding="utf-8", errors="replace") if header.is_file() else ""
    if f"#define APPSTORE_URL {json.dumps(expected_url)}" not in header_text:
        errors.append(f"{header} does not set APPSTORE_URL to {expected_url!r}")
    if '#define APPSTORE_TOKEN ""' not in header_text:
        errors.append(f"{header} has a non-empty APPSTORE_TOKEN")
    key_count = header_text.count("-----BEGIN PUBLIC KEY-----")
    if key_count < min_keys:
        errors.append(f"{header} has {key_count} public key(s); expected at least {min_keys}")
    id_count = len(re.findall(r'^\s*"[0-9a-f]{64}",$', header_text, re.M))
    if id_count != key_count:
        errors.append(f"{header} has {id_count} key id(s) for {key_count} key(s)")
    version, build = menu_release(header_text)
    if not version or not build:
        errors.append(f"{header} has no MENU_VERSION / MENU_BUILD (the menu was not built from a git checkout)")
    size = menu_bin.stat().st_size if menu_bin.is_file() else 0
    if size == 0:
        errors.append(f"{menu_bin} is missing or empty")
    elif size > OTA_1_OFFSET:
        errors.append(f"{menu_bin} is {size} bytes (> 0x{OTA_1_OFFSET:x}), would overlap ota_1")
    return errors


def check(files, env_file: Path, store_url: str = "") -> bool:
    """True when no .env value, home path or secret occurs in the files. Prints key names only.
    `store_url` is the public store built into them: the same URL in .env is no finding."""
    values = env_values(env_file)
    ok = True
    for f in files:
        data = Path(f).read_bytes()
        findings = leak_check.scan_bytes(data, env_file=env_file, public_url=store_url)
        print(f"  {f}: " + (f"CONTAINS {', '.join(findings)}" if findings else "clean"))
        ok = ok and not findings
    if not values:
        print(f"  (no values in {env_file} to look for; still checked home paths and secrets)")
    return ok


def menu_release(header_text: str) -> tuple[str, int]:
    """MENU_VERSION and MENU_BUILD from the generated appstore_config.h ("", 0 when missing)."""
    v = re.search(r'^#define MENU_VERSION "([^"]*)"$', header_text, re.M)
    b = re.search(r"^#define MENU_BUILD (\d+)u$", header_text, re.M)
    return (v.group(1) if v else ""), (int(b.group(1)) if b else 0)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--store-url", help="the public app store, https://...")
    ap.add_argument("--out", default=str(ROOT / "dist"))
    ap.add_argument("--env-file", default=str(ROOT / ".env"), help="personal settings to search the image for")
    ap.add_argument("--keys", default=str(ROOT / "appstore" / "store_keys.pem"), help="the store's public keys")
    ap.add_argument("--check", nargs="+", metavar="FILE", help="only search these files for .env values")
    args = ap.parse_args(argv)
    env_file = Path(args.env_file)

    if args.check:
        return 0 if check(args.check, env_file, args.store_url or "") else 1

    if not args.store_url or not args.store_url.startswith("https://"):
        print("error: --store-url https://... is required (the public store)", file=sys.stderr)
        return 1
    keys = Path(args.keys)
    if "BEGIN PUBLIC KEY" not in (keys.read_text() if keys.is_file() else ""):
        print(f"error: {keys} has no public key; create one with appstore/server.py keygen", file=sys.stderr)
        return 1
    pio = os.environ.get("PIO") or str(Path.home() / ".local/bin/pio")

    with tempfile.TemporaryDirectory() as tmp:
        empty = Path(tmp) / "public.env"
        empty.write_text("# public build: nothing personal\n")
        env = {k: v for k, v in os.environ.items() if not k.startswith("APPSTORE_")}
        env.update({"M5_ENV_FILE": str(empty), "APPSTORE_URL": args.store_url.rstrip("/"),
                    "APPSTORE_PUBLIC_KEYS": str(keys)})
        print("building menu ...", flush=True)
        r = subprocess.run([pio, "run", "-d", str(ROOT / "menu")], env=env, capture_output=True, text=True)
        if r.returncode != 0:
            print(r.stdout[-4000:] + r.stderr[-4000:], file=sys.stderr)
            print("error: the menu did not build", file=sys.stderr)
            return 1

    header = ROOT / "menu/main/apps/common/app_slots/appstore_config.h"
    version, build = menu_release(header.read_text() if header.is_file() else "")
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    menu = out / f"stopwatch-menu-{version or 'dev'}.bin"
    shutil.copyfile(ROOT / "menu/.pio/build/m5stack-stopwatch/firmware.factory.bin", menu)

    print("checking the image for .env values, home paths and secrets:")
    if not check([menu, header], env_file, args.store_url):
        print("error: personal settings or paths ended up in the public image; do not hand it out", file=sys.stderr)
        menu.unlink()
        return 1
    expected_keys = keys.read_text().count("-----BEGIN PUBLIC KEY-----")
    problems = verify_public_outputs(menu, header, args.store_url, min_keys=max(1, expected_keys))
    if problems:
        for p in problems:
            print(f"error: {p}", file=sys.stderr)
        menu.unlink()
        return 1
    data = menu.read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    release = menu.with_suffix(".json")
    release.write_text(json.dumps({"version": version, "build": build, "file": menu.name, "size": len(data),
                                   "sha256": digest}, indent=2) + "\n")
    print(f"{menu}: {len(data)} bytes (0x{len(data):x} / 0x{OTA_1_OFFSET:x}), sha256 {digest}")
    print("upload it to M5Burner (one file, written at 0x0)")
    if version.endswith("-dirty"):
        print("note: built with uncommitted changes; commit and tag before a release", file=sys.stderr)
    print(f"once it is public on M5Burner, announce it to watches: python3 appstore/server.py menu {release}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
