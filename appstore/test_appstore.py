"""Self-checks for the app store (no watch needed): python3 -m unittest -v test_appstore (in appstore/)."""

import hashlib
import http.client
import io
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import unittest
import urllib.error
import urllib.request
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest import mock

import esp_image
import leak_check
import publish
import server

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import public_build  # noqa: E402


def make_image(project=b"probe", version=b"1.0", chip=esp_image.CHIP_ID_ESP32S3, payload=b"x" * 300) -> bytes:
    """A minimal ESP32-S3 app image: one segment that starts with esp_app_desc_t."""
    desc = struct.pack("<II8x", esp_image.APP_DESC_MAGIC, 0)
    desc += version.ljust(32, b"\0") + project.ljust(32, b"\0") + b"12:00:00".ljust(16, b"\0")
    desc += b"Nov 24 2026".ljust(16, b"\0") + b"v5.5.5".ljust(32, b"\0") + b"\0" * 32
    desc = desc.ljust(256, b"\0")
    segment = desc + payload
    header = bytearray(24)
    header[0] = esp_image.IMAGE_MAGIC
    header[1] = 1
    struct.pack_into("<H", header, 12, chip)
    header[23] = 1
    body = bytes(header) + struct.pack("<II", 0x3C000020, len(segment)) + segment
    end = (len(body) + 1 + 15) // 16 * 16
    body = body + b"\xef" + b"\0" * (end - len(body) - 1)
    return body + hashlib.sha256(body).digest()


class ImageTest(unittest.TestCase):
    def test_parse(self):
        data = make_image()
        img = esp_image.parse(data)
        self.assertEqual(img.project, "probe")
        self.assertEqual(img.version, "1.0")
        self.assertEqual(img.idf, "v5.5.5")
        self.assertEqual(img.size, len(data))
        self.assertEqual(img.digest, data[-32:].hex())
        self.assertEqual(img.sha256, hashlib.sha256(data).hexdigest())

    def test_rejects_bad_images(self):
        data = make_image()
        with self.assertRaises(esp_image.ImageError):
            esp_image.parse(b"\0" + data[1:])
        with self.assertRaises(esp_image.ImageError):
            esp_image.parse(data[:-1] + bytes([data[-1] ^ 1]))  # digest
        with self.assertRaises(esp_image.ImageError):
            esp_image.parse(data + b"\0" * 16)  # trailing bytes
        with self.assertRaises(esp_image.ImageError):
            esp_image.parse(make_image(chip=0))  # ESP32, not S3


class StoreTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.store = server.Store(Path(self.tmp.name) / "store")
        self.store.init()

    def tearDown(self):
        self.tmp.cleanup()

    def test_publish_delete_restore(self):
        a = make_image(payload=b"a" * 300)
        b = make_image(payload=b"b" * 300)
        self.store.publish("sensor", "1.0", a, name="Sensor", source="abc1234")
        self.store.publish("sensor", "1.1", b)
        app = self.store.catalog()["apps"][0]
        self.assertEqual((app["id"], app["name"], app["latest"]), ("sensor", "Sensor", "1.1"))
        self.assertEqual([v["version"] for v in app["versions"]], ["1.1", "1.0"])
        self.assertEqual(app["versions"][1]["source"], "abc1234")
        self.assertEqual(app["versions"][0]["url"], "/apps/sensor/1.1.bin")
        self.assertEqual([v["version"] for v in self.store.catalog(limit=1)["apps"][0]["versions"]], ["1.1"])

        with self.assertRaises(server.Conflict):
            self.store.publish("sensor", "1.1", b)

        self.store.delete("sensor", "1.1")
        self.assertEqual(self.store.catalog()["apps"][0]["latest"], "1.0")
        self.assertEqual(self.store.archived(), [("sensor", "1.1")])
        with self.assertRaises(server.Conflict):  # versions are never reused
            self.store.publish("sensor", "1.1", b)

        self.store.restore("sensor", "1.1")
        self.assertEqual(self.store.image_path("sensor", "1.1").read_bytes(), b)
        log = self.store.git("log", "--format=%s")
        self.assertIn("Restore sensor 1.1", log)
        self.assertIn("Delete sensor 1.1", log)
        self.assertIn("Publish sensor 1.0", log)
        self.assertEqual(sorted(self.store.git("tag", "-l").split()), ["sensor/1.0", "sensor/1.1"])

    def test_deleting_last_version_hides_app_and_restore_brings_it_back(self):
        self.store.publish("idea", "1", make_image(), name="Idea")
        self.store.delete("idea", "1")
        self.assertEqual(self.store.catalog()["apps"], [])
        self.store.restore("idea", "1")
        self.assertEqual(self.store.catalog()["apps"][0]["name"], "Idea")

    def test_failed_publish_leaves_the_store_unchanged(self):
        self.store.publish("sensor", "1.0", make_image(payload=b"a" * 300), name="Sensor")
        info = self.store.root / "sensor" / "app.json"

        def state():
            return (self.store.git("rev-parse", "HEAD"), self.store.git("status", "--porcelain"),
                    self.store.git("tag", "-l"), self.store.catalog(), info.read_bytes(),
                    sorted(p.name for p in self.store.root.iterdir()))

        before = state()
        image = make_image(payload=b"b" * 300)
        # git refuses this tag name, after the commit was already made.
        with self.assertRaises(server.WriteFailed):
            self.store.publish("sensor", "1..1", image, name="Renamed")
        self.assertEqual(state(), before)

        real_git = self.store.git

        def failing_commit(*args, **kwargs):
            if args[0] == "commit":
                raise RuntimeError("git commit failed: disk full")
            return real_git(*args, **kwargs)

        for app_id in ("sensor", "fresh"):  # an app that exists, and a first version
            with mock.patch.object(self.store, "git", failing_commit), self.assertRaises(server.WriteFailed):
                self.store.publish(app_id, "1.1", image, name="Renamed")
            self.assertEqual(state(), before)

        self.store.publish("sensor", "1.1", image)  # the same version can be published again
        self.assertEqual(self.store.catalog()["apps"][0]["latest"], "1.1")

    def test_entries(self):
        img = make_image()
        self.store.publish("v", "1", img, name="Voice", entries='[{"name": "Pad", "mode": 1}]')
        self.assertEqual(self.store.catalog()["apps"][0]["entries"], [{"name": "Pad", "mode": 1, "icon": ""}])
        self.store.publish("v", "2", make_image(payload=b"y" * 300))  # no entries given: kept
        self.assertEqual(len(self.store.catalog()["apps"][0]["entries"]), 1)
        for bad in ('[{"name": "x", "mode": 256}]', "[" + ",".join(['{"name": "x"}'] * 5) + "]", "nope"):
            with self.assertRaises(server.StoreError):
                self.store.publish("v", "3", make_image(payload=b"z" * 300), entries=bad)

    def test_catalog_json_is_stable_and_trimmed(self):
        for i in range(12):
            self.store.publish("many", f"1.{i}", make_image(payload=bytes([i]) * 300), name="Many")
        raw = self.store.catalog_json()
        self.assertEqual(raw, self.store.catalog_json())  # same bytes: a signature stays valid
        doc = json.loads(raw)
        self.assertEqual(doc["format"], 1)
        self.assertRegex(doc["generated"], r"^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ$")
        self.assertEqual(doc["serial"], int(self.store.git("log", "-1", "--format=%ct")))
        versions = doc["apps"][0]["versions"]
        self.assertEqual(len(versions), server.CATALOG_LIMIT)
        self.assertEqual(versions[0]["version"], "1.11")

    def test_serial_grows_and_export_refuses_an_older_store(self):
        def at(stamp):  # commits made at this time (git's own date format)
            return mock.patch.dict(os.environ, {"GIT_COMMITTER_DATE": f"{stamp} +0000"})

        with at(1800000000):
            self.store.publish("a", "1", make_image())
        self.assertEqual(json.loads(self.store.catalog_json())["serial"], 1800000000)
        site = Path(self.tmp.name) / "site"
        self.store.export(site)
        with at(1800000100):
            self.store.publish("a", "2", make_image(payload=b"y" * 300))
        self.store.export(site)  # a newer catalog replaces the older one
        self.assertEqual(json.loads((site / "catalog.json").read_bytes())["serial"], 1800000100)

        older = server.Store(Path(self.tmp.name) / "older")
        with at(1700000000):
            older.init()
        with self.assertRaises(server.StoreError):
            older.export(site)
        self.assertEqual(json.loads((site / "catalog.json").read_bytes())["serial"], 1800000100)  # untouched

    @unittest.skipUnless(shutil.which("openssl"), "needs openssl")
    def test_export_and_signature(self):
        a, b = make_image(payload=b"a" * 300), make_image(payload=b"b" * 300)
        self.store.publish("avatar", "1.0", a, name="Avatar")
        self.store.publish("avatar", "1.1", b)
        tmp = Path(self.tmp.name)
        key = tmp / "keys" / "signing.pem"
        public = server.keygen(key)
        self.assertIn("BEGIN PUBLIC KEY", public)
        self.assertEqual(key.stat().st_mode & 0o777, 0o600)
        (tmp / "public.pem").write_text(public)

        site = tmp / "site"
        r = self.store.export(site, key)
        self.assertEqual((r["apps"], r["images"], r["signed"]), (1, 2, True))
        self.assertEqual((site / "apps/avatar/1.1.bin").read_bytes(), b)
        self.assertIn("/apps/*", (site / "_headers").read_text())
        self.assertIn("Avatar", (site / "index.html").read_text())
        verify = subprocess.run(["openssl", "dgst", "-sha256", "-verify", str(tmp / "public.pem"), "-signature",
                                 str(site / "catalog.sig"), str(site / "catalog.json")], capture_output=True)
        self.assertEqual(verify.returncode, 0, verify.stdout + verify.stderr)

        self.store.delete("avatar", "1.0")
        self.store.export(site)  # no key: no signature, and the deleted image is gone
        self.assertFalse((site / "catalog.sig").exists())
        self.assertFalse((site / "apps/avatar/1.0.bin").exists())

        other = tmp / "other"
        other.mkdir()
        (other / "keep.txt").write_text("x")
        with self.assertRaises(server.StoreError):  # never cleans a folder it did not write
            self.store.export(other)

    def test_validation(self):
        img = make_image()
        for bad in (("Bad", "1"), ("ok", "../x"), ("ok", "")):
            with self.assertRaises(server.StoreError):
                self.store.publish(*bad, img)
        with self.assertRaises(server.StoreError):
            self.store.publish("ok", "1", img, name="センサー")  # launcher font is ASCII
        with self.assertRaises(server.StoreError):
            self.store.publish("ok", "1", b"\xe9" + b"\0" * 400)
        with self.assertRaises(server.NotFound):
            self.store.image_path("ok", "../../etc/passwd")


class HttpTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.store = server.Store(Path(self.tmp.name) / "store")
        self.store.init()
        self.httpd = server.make_server(self.store, "127.0.0.1", 0, "read-secret", "admin-secret")
        self.base = f"http://127.0.0.1:{self.httpd.server_address[1]}"
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def tearDown(self):
        self.httpd.shutdown()
        self.httpd.server_close()
        self.tmp.cleanup()

    def call(self, method, path, token=None, data=None):
        req = urllib.request.Request(self.base + path, data=data, method=method,
                                     headers={"X-Token": token} if token else {})
        try:
            with urllib.request.urlopen(req, timeout=10) as r:
                return r.status, r.read()
        except urllib.error.HTTPError as e:
            return e.code, e.read()

    def test_tokens_and_round_trip(self):
        img = make_image()
        self.assertEqual(self.call("GET", "/api/apps")[0], 401)
        self.assertEqual(self.call("PUT", "/api/apps/demo/1?name=Demo", "read-secret", img)[0], 401)
        status, body = self.call("PUT", "/api/apps/demo/1?name=Demo", "admin-secret", img)
        self.assertEqual(status, 201, body)

        status, body = self.call("GET", "/api/apps?limit=10", "read-secret")
        self.assertEqual(status, 200)
        catalog = json.loads(body)
        version = catalog["apps"][0]["versions"][0]
        self.assertEqual(version["sha256"], hashlib.sha256(img).hexdigest())

        status, body = self.call("GET", version["url"], "read-secret")
        self.assertEqual((status, body), (200, img))
        self.assertEqual(self.call("GET", "/apps/demo/2.bin", "read-secret")[0], 404)

        self.assertEqual(self.call("PUT", "/api/apps/demo/1", "admin-secret", img)[0], 409)
        self.assertEqual(self.call("DELETE", "/api/apps/demo/1", "admin-secret")[0], 200)
        self.assertEqual(self.call("POST", "/api/apps/demo/1/restore", "admin-secret")[0], 200)
        self.assertEqual(self.call("PUT", "/api/apps/demo/x", "admin-secret", b"\xe9junk" * 100)[0], 400)

        self.assertEqual(self.call("GET", "/catalog.json")[0], 401)
        status, body = self.call("GET", "/catalog.json", "read-secret")
        self.assertEqual((status, body), (200, self.store.catalog_json()))
        self.assertEqual(self.call("GET", "/catalog.sig", "read-secret")[0], 404)  # no signing key

    def test_bad_content_length(self):
        conn = http.client.HTTPConnection("127.0.0.1", self.httpd.server_address[1], timeout=10)
        try:
            conn.putrequest("PUT", "/api/apps/demo/1")
            conn.putheader("X-Token", "admin-secret")
            conn.putheader("Content-Length", "abc")
            conn.endheaders()
            response = conn.getresponse()
            self.assertEqual(response.status, 400)
            self.assertIn("error", json.loads(response.read()))
        finally:
            conn.close()

    @unittest.skipUnless(shutil.which("openssl"), "needs openssl")
    def test_signed_catalog(self):
        key = Path(self.tmp.name) / "signing.pem"
        public = Path(self.tmp.name) / "public.pem"
        public.write_text(server.keygen(key))
        httpd = server.make_server(self.store, "127.0.0.1", 0, "", "", str(key))
        threading.Thread(target=httpd.serve_forever, daemon=True).start()
        try:
            base = f"http://127.0.0.1:{httpd.server_address[1]}"
            with urllib.request.urlopen(base + "/catalog.json", timeout=10) as r:
                (Path(self.tmp.name) / "catalog.json").write_bytes(r.read())
            with urllib.request.urlopen(base + "/catalog.sig", timeout=10) as r:
                (Path(self.tmp.name) / "catalog.sig").write_bytes(r.read())
        finally:
            httpd.shutdown()
            httpd.server_close()
        verify = subprocess.run(["openssl", "dgst", "-sha256", "-verify", str(public), "-signature",
                                 str(Path(self.tmp.name) / "catalog.sig"), str(Path(self.tmp.name) / "catalog.json")],
                                capture_output=True)
        self.assertEqual(verify.returncode, 0, verify.stdout + verify.stderr)

    def test_publish_tool(self):
        with tempfile.TemporaryDirectory() as d:
            image = Path(d) / "firmware.bin"
            image.write_bytes(make_image(project=b"arduino-lib-builder"))
            env = Path(d) / ".env"
            env.write_text(f"APPSTORE_URL={self.base}\nAPPSTORE_ADMIN_TOKEN=admin-secret\n")
            with redirect_stdout(io.StringIO()):
                rc = publish.main([str(image), "--id", "probe", "--name", "Probe", "--version", "0.1",
                                   "--entry", "Probe=0:avatar", "--entry", "Mac Pad=1:mac_pad",
                                   "--env-file", str(env)])
            self.assertEqual(rc, 0)
            with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
                self.assertEqual(publish.main([str(image), "--id", "probe", "--version", "0.2", "--entry", "x",
                                               "--env-file", str(env)]), 1)
        app = self.store.catalog()["apps"][0]
        self.assertEqual((app["id"], app["name"], app["latest"]), ("probe", "Probe", "0.1"))
        self.assertEqual(app["entries"], [{"name": "Probe", "mode": 0, "icon": "avatar"},
                                          {"name": "Mac Pad", "mode": 1, "icon": "mac_pad"}])


class PublishToFolderTest(unittest.TestCase):
    def test_publish_into_store_folder(self):
        with tempfile.TemporaryDirectory() as d:
            image = Path(d) / "firmware.bin"
            image.write_bytes(make_image())
            folder = Path(d) / "apps"
            empty_env = Path(d) / "empty.env"
            empty_env.write_text("")
            with redirect_stdout(io.StringIO()):
                rc = publish.main([str(image), "--id", "hello", "--name", "Hello", "--version", "1.0",
                                   "--store", str(folder), "--env-file", str(empty_env)])
            self.assertEqual(rc, 0)
            store = server.Store(folder)
            app = store.catalog()["apps"][0]
            self.assertEqual((app["id"], app["name"], app["latest"]), ("hello", "Hello", "1.0"))
            self.assertTrue(store.tag_exists("hello", "1.0"))
            with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
                self.assertEqual(publish.main([str(image), "--id", "hello", "--version", "1.0",
                                               "--store", str(folder), "--env-file", str(empty_env)]), 1)


class LeakCheckTest(unittest.TestCase):
    def test_scan_bytes_catches_paths_env_and_secrets(self):
        # Public keys, mbedtls's null-terminated parser strings, and URL paths must not false-positive.
        clean = make_image(
            payload=(
                b"-----BEGIN PUBLIC KEY-----\nMFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAE\n-----END PUBLIC KEY-----\n"
                b"-----BEGIN RSA PRIVATE KEY-----\0-----BEGIN EC PRIVATE KEY-----\0"
                b"https://example.com/home/page"
            )
        )
        self.assertEqual(leak_check.scan_bytes(clean), [])

        with tempfile.TemporaryDirectory() as d:
            env = Path(d) / ".env"
            env.write_text("APPSTORE_TOKEN=super-secret-token\nSHORT=abc\n")
            leaked_env = make_image(payload=b"prefix super-secret-token suffix")
            findings = leak_check.scan_bytes(leaked_env, env_file=env)
            self.assertEqual(findings, [".env:APPSTORE_TOKEN"])
            # Never echo the secret value itself in the report.
            self.assertNotIn("super-secret-token", " ".join(findings))

        for sample, expected in (
            (b"assert at /Users/alice/project/main.cpp:12", "home path (/Users/...)"),
            (b"assert at /home/bob/project/main.cpp:12", "home path (/home/...)"),
            (rb"assert at C:\Users\carol\src\main.cpp", "home path (Windows Users)"),
            (b"-----BEGIN EC PRIVATE KEY-----\nMHcCAQEEIA0123456789abcdef0123456789\n", "private key PEM"),
            (b"key=sk-ant-api03-1234567890abcdef", "Anthropic API key"),
            (b"key=sk-proj-1234567890abcdef", "OpenAI API key"),
            (b"tok=ghp_1234567890abcdefghij123456", "GitHub token"),
            (b"tok=tskey-auth-1234567890abcdef", "Tailscale key"),
        ):
            findings = leak_check.scan_bytes(make_image(payload=sample))
            self.assertIn(expected, findings, f"failed to detect {expected}")

    def test_publish_refuses_leaks_unless_allowed(self):
        with tempfile.TemporaryDirectory() as d:
            folder = Path(d) / "apps"
            empty_env = Path(d) / "empty.env"
            empty_env.write_text("")
            bad_image = Path(d) / "leaked.bin"
            bad_image.write_bytes(make_image(payload=b"/Users/alice/arduino/sketch.ino"))

            err = io.StringIO()
            with redirect_stdout(io.StringIO()), redirect_stderr(err):
                rc = publish.main([str(bad_image), "--id", "hello", "--name", "Hello", "--version", "1.0",
                                   "--store", str(folder), "--env-file", str(empty_env)])
            self.assertEqual(rc, 1)
            self.assertIn("home path (/Users/...)", err.getvalue())
            self.assertIn("-fmacro-prefix-map", err.getvalue())
            self.assertFalse(folder.exists())

            with redirect_stdout(io.StringIO()):
                rc = publish.main([str(bad_image), "--id", "hello", "--name", "Hello", "--version", "1.0",
                                   "--store", str(folder), "--env-file", str(empty_env), "--allow-leaks"])
            self.assertEqual(rc, 0)

    def test_public_build_check_catches_home_path_and_env(self):
        with tempfile.TemporaryDirectory() as d:
            env = Path(d) / ".env"
            env.write_text("APPSTORE_TOKEN=secret-123456\n")
            ok_file = Path(d) / "clean.bin"
            ok_file.write_bytes(make_image())
            bad_path = Path(d) / "bad_path.bin"
            bad_path.write_bytes(make_image(payload=b"/Users/alice/menu/main.cpp"))
            bad_env = Path(d) / "bad_env.bin"
            bad_env.write_bytes(make_image(payload=b"secret-123456"))

            with redirect_stdout(io.StringIO()):
                self.assertEqual(public_build.main(["--env-file", str(env), "--check", str(ok_file)]), 0)
                self.assertEqual(public_build.main(["--env-file", str(env), "--check", str(bad_path)]), 1)
                self.assertEqual(public_build.main(["--env-file", str(env), "--check", str(bad_env)]), 1)

    def test_publish_checks_app_repo_env_and_export_rescan_refuses_leaks(self):
        with tempfile.TemporaryDirectory() as d:
            tmp = Path(d)
            app_repo = tmp / "voice-app"
            build_dir = app_repo / ".pio" / "build" / "env"
            build_dir.mkdir(parents=True)
            subprocess.run(["git", "-C", str(app_repo), "init", "-q"], check=True)
            (app_repo / ".env").write_text("WIFI_PASSWORD=my-home-wifi-pass\n")
            image = build_dir / "firmware.bin"
            image.write_bytes(make_image(payload=b"wifi=my-home-wifi-pass"))

            store_dir = tmp / "store"
            empty_env = tmp / "launcher.env"
            empty_env.write_text("")

            err = io.StringIO()
            with redirect_stdout(io.StringIO()), redirect_stderr(err):
                rc = publish.main([str(image), "--id", "voice", "--name", "Voice", "--version", "1.0",
                                   "--store", str(store_dir), "--env-file", str(empty_env)])
            self.assertEqual(rc, 1)
            self.assertIn(".env:WIFI_PASSWORD", err.getvalue())
            self.assertNotIn("my-home-wifi-pass", err.getvalue())

            # Even if published to a LAN store with --allow-leaks, export refuses it.
            leaked_home = build_dir / "firmware-home.bin"
            leaked_home.write_bytes(make_image(payload=b"/Users/alice/voice/main.cpp"))
            with redirect_stdout(io.StringIO()):
                rc = publish.main([str(leaked_home), "--id", "voice", "--name", "Voice", "--version", "1.0",
                                   "--store", str(store_dir), "--env-file", str(empty_env), "--allow-leaks"])
            self.assertEqual(rc, 0)
            site = tmp / "site"
            store = server.Store(store_dir)
            with self.assertRaises(server.StoreError) as ctx:
                store.export(site)
            self.assertIn("home path (/Users/...)", str(ctx.exception))
            self.assertFalse(site.exists())

    def test_public_build_post_assertions(self):
        with tempfile.TemporaryDirectory() as d:
            tmp = Path(d)
            good_bin = tmp / "menu.bin"
            good_bin.write_bytes(b"\xe9" + b"\0" * 1024)
            good_hdr = tmp / "appstore_config.h"
            good_hdr.write_text(
                '#define APPSTORE_URL "https://example.pages.dev"\n'
                '#define APPSTORE_TOKEN ""\n'
                '"-----BEGIN PUBLIC KEY-----\\nAAA\\n-----END PUBLIC KEY-----\\n"\n'
                '"-----BEGIN PUBLIC KEY-----\\nBBB\\n-----END PUBLIC KEY-----\\n"\n'
            )
            self.assertEqual(
                public_build.verify_public_outputs(good_bin, good_hdr, "https://example.pages.dev/", min_keys=2),
                [],
            )

            bad_hdr = tmp / "bad.h"
            bad_hdr.write_text('#define APPSTORE_URL "http://192.168.1.2:8770"\n#define APPSTORE_TOKEN "tok"\n')
            errs = public_build.verify_public_outputs(good_bin, bad_hdr, "https://example.pages.dev", min_keys=1)
            self.assertEqual(len(errs), 3)

            huge_bin = tmp / "huge.bin"
            with huge_bin.open("wb") as f:
                f.seek(public_build.OTA_1_OFFSET)
                f.write(b"\0")
            errs = public_build.verify_public_outputs(huge_bin, good_hdr, "https://example.pages.dev", min_keys=1)
            self.assertEqual(len(errs), 1)
            self.assertIn("ota_1", errs[0])


if __name__ == "__main__":
    unittest.main()
