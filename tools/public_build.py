"""Builds the menu image that is handed to other people, with nothing personal in it.

  python3 tools/public_build.py --store-url https://<project>.pages.dev

The menu is built from an empty settings file instead of .env: no store token and no
LAN store address. It gets the public store URL and the store's public keys
(appstore/store_keys.pem); the watch takes Wi-Fi from its own setup page. Afterwards
every value of .env is searched for in the image, and the build fails if one is found.

Writes to dist/ (git-ignored):
  stopwatch-menu-<version>.bin   bootloader, partition table and menu, written at 0x0
                                 (M5Burner, or esptool write-flash 0x0)

  python3 tools/public_build.py --check FILE...   only search files for .env values

Builds with ~/.local/bin/pio (or $PIO). The build folder is shared with personal
builds; the next personal `pio run` rebuilds from .env again.
"""

import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MIN_SECRET = 6  # shorter values say nothing


def env_values(path: Path) -> dict:
    values = {}
    if path.is_file():
        for line in path.read_text().splitlines():
            if "=" in line and not line.lstrip().startswith("#"):
                k, v = line.split("=", 1)
                v = v.strip()
                if len(v) >= 2 and v[0] == v[-1] and v[0] in "\"'":
                    v = v[1:-1]
                if len(v) >= MIN_SECRET:
                    values[k.strip()] = v
    return values


def check(files, env_file: Path) -> bool:
    """True when no .env value occurs in the files. Prints key names only."""
    values = env_values(env_file)
    ok = True
    for f in files:
        data = Path(f).read_bytes()
        found = sorted(k for k, v in values.items() if v.encode() in data)
        print(f"  {f}: " + (f"CONTAINS {', '.join(found)}" if found else "no .env values"))
        ok = ok and not found
    if not values:
        print(f"  (no values in {env_file} to look for)")
    return ok


def git_version() -> str:
    r = subprocess.run(["git", "-C", str(ROOT), "describe", "--tags", "--always", "--dirty"], capture_output=True,
                       text=True)
    return (r.stdout.strip() or "dev").replace("/", "-")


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
        return 0 if check(args.check, env_file) else 1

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

    version = git_version()
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    menu = out / f"stopwatch-menu-{version}.bin"
    shutil.copyfile(ROOT / "menu/.pio/build/m5stack-stopwatch/firmware.factory.bin", menu)
    header = ROOT / "menu/main/apps/common/app_slots/appstore_config.h"

    print("searching the image for .env values:")
    if not check([menu, header], env_file):
        print("error: personal settings ended up in the public image; do not hand it out", file=sys.stderr)
        menu.unlink()
        return 1
    data = menu.read_bytes()
    print(f"{menu}: {len(data)} bytes, sha256 {hashlib.sha256(data).hexdigest()}")
    print("upload it to M5Burner (one file, written at 0x0)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
