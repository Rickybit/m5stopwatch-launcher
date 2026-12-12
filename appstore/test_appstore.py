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

    def test_percent_encoded_path(self):
        img = make_image()
        status, body = self.call("PUT", "/api/apps/demo/1.0.0%2Babc?name=Demo", "admin-secret", img)
        self.assertEqual(status, 201, body)
        self.assertEqual(json.loads(body)["version"], "1.0.0+abc")
        for path in ("/apps/demo/1.0.0+abc.bin", "/apps/demo/1.0.0%2Babc.bin"):
            self.assertEqual(self.call("GET", path, "read-secret"), (200, img))
        self.assertEqual(self.call("DELETE", "/api/apps/demo/1.0.0%2Babc", "admin-secret")[0], 200)
        self.assertEqual(self.call("POST", "/api/apps/demo/1.0.0%2Babc/restore", "admin-secret")[0], 200)
        # Decoding must not let anything through that the rules for ids and versions refuse.
        for bad in ("demo/..%2F..%2Fx", "demo/2%0A", "demo%0A/2", "%2E%2E/2", "demo/2%00"):
            self.assertEqual(self.call("PUT", f"/api/apps/{bad}?name=Demo", "admin-secret", img)[0], 400, bad)
            self.assertEqual(self.call("GET", f"/apps/{bad}.bin", "read-secret")[0], 404, bad)
        self.assertEqual(self.store.git("status", "--porcelain"), "")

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
            with redirect_stdout(io.StringIO()):
                self.assertEqual(publish.main([str(image), "--id", "probe", "--version", "0.2+g1a2b3c",
                                               "--env-file", str(env)]), 0)
        app = self.store.catalog()["apps"][0]
        self.assertEqual((app["id"], app["name"], app["latest"]), ("probe", "Probe", "0.2+g1a2b3c"))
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


class MenuAndKeysTest(unittest.TestCase):
    """The menu release and key revocations that catalog.json carries to watches."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)
        self.store = server.Store(self.dir / "store")
        self.store.init()
        self.empty_env = self.dir / "empty.env"
        self.empty_env.write_text("")

    def tearDown(self):
        self.tmp.cleanup()

    def commits(self) -> int:
        return int(self.store.git("rev-list", "--count", "HEAD").strip())

    def keygen(self, name: str) -> tuple[Path, str]:
        key = self.dir / "keys" / f"{name}.pem"
        public = server.keygen(key)
        return key, server.store_keys.key_id(public)

    def cli(self, *args: str) -> tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.dict(os.environ, {"APPSTORE_SIGNING_KEY": ""}), redirect_stdout(out), redirect_stderr(err):
            rc = server.main(["--env-file", str(self.empty_env), "--store", str(self.store.root), *args])
        return rc, out.getvalue(), err.getvalue()

    def test_repository_keys(self):
        """store_keys.pem parses into distinct ids, the same ones the menu build compiles in."""
        text = (Path(__file__).parent / "store_keys.pem").read_text()
        pems = server.store_keys.parse(text)
        self.assertGreaterEqual(len(pems), 2)
        ids = [server.store_keys.key_id(p) for p in pems]
        self.assertEqual(len(set(ids)), len(ids))
        self.assertTrue(all(server.store_keys.ID_RE.match(k) for k in ids))
        self.assertEqual(server.read_key_ids(Path(__file__).parent / "store_keys.pem"), ids)
        with self.assertRaises(ValueError):
            server.store_keys.key_id("-----BEGIN PUBLIC KEY-----\n@@@\n-----END PUBLIC KEY-----")

    @unittest.skipUnless(shutil.which("openssl"), "needs openssl")
    def test_key_id_is_sha256_of_der(self):
        key, kid = self.keygen("main")
        der = subprocess.run(["openssl", "pkey", "-in", str(key), "-pubout", "-outform", "DER"],
                             capture_output=True, check=True).stdout
        self.assertEqual(kid, hashlib.sha256(der).hexdigest())
        self.assertEqual(server.store_keys.key_id(server.public_key_of(key)), kid)

    def test_catalog_fields(self):
        doc = json.loads(self.store.catalog_json())
        self.assertNotIn("menu", doc)  # old watches never see fields a store does not use
        self.assertNotIn("revoked_keys", doc)

        before = self.commits()
        self.assertEqual(self.store.set_menu_release("v0.3.0", 1800000000), {"version": "v0.3.0", "build": 1800000000})
        self.assertEqual(self.commits(), before + 1)
        self.store.set_menu_release("v0.3.0", 1800000000)  # unchanged: no commit
        self.assertEqual(self.commits(), before + 1)
        with self.assertRaises(server.Conflict):  # never announces an older menu
            self.store.set_menu_release("v0.2.9", 1700000000)
        for bad in (("", 1), ("v 1", 1), ("x" * 41, 1), ("v1", 0), ("v1", True), ("v1", "1800000000"), ("v1", 2**32)):
            with self.assertRaises(server.StoreError):
                self.store.set_menu_release(*bad)
        self.store.set_menu_release("v0.4.0", 1800000500)

        a, b = "a" * 64, "b" * 64
        with self.assertRaises(server.StoreError):
            self.store.revoke_keys(["A" * 64])
        self.assertEqual(self.store.revoke_keys([a]), [a])
        self.assertEqual(self.store.revoke_keys([a, b, b]), [b])
        self.assertEqual(self.store.revoke_keys([a]), [])  # already revoked: no commit
        doc = json.loads(self.store.catalog_json())
        self.assertEqual(list(doc)[:3], ["format", "generated", "serial"])
        self.assertEqual(doc["menu"], {"version": "v0.4.0", "build": 1800000500})
        self.assertEqual(doc["revoked_keys"], [a, b])
        self.assertEqual(doc["format"], 1)  # old menus ignore the new fields
        self.assertEqual(self.store.git("log", "-1", "--format=%s").strip(), f"Revoke store key {b[:12]}")

        # A file edited by hand into something unreadable stops the catalog instead of dropping it.
        (self.store.root / "revoked_keys.json").write_text('{"revoked": ["not-an-id"]}')
        with self.assertRaises(server.StoreError):
            self.store.catalog_json()
        (self.store.root / "revoked_keys.json").write_text(json.dumps({"revoked": [a, b]}))
        (self.store.root / "menu.json").write_text("{")
        with self.assertRaises(server.StoreError):
            self.store.catalog_json()

    def test_menu_command(self):
        release = self.dir / "stopwatch-menu-v0.3.0.json"
        release.write_text(json.dumps({"version": "v0.3.0", "build": 1800000000, "file": "x.bin", "size": 1,
                                       "sha256": "0" * 64}))
        rc, out, _ = self.cli("menu", str(release))
        self.assertEqual(rc, 0)
        self.assertIn("v0.3.0", out)
        self.assertEqual(self.store.menu_release(), {"version": "v0.3.0", "build": 1800000000})
        release.write_text(json.dumps({"version": "v0.2.0", "build": 1700000000}))
        rc, _, err = self.cli("menu", str(release))
        self.assertEqual(rc, 1)
        self.assertIn("newer", err)
        release.write_text("[]")
        self.assertEqual(self.cli("menu", str(release))[0], 1)

    def test_menu_command_repairs_an_unreadable_menu_file(self):
        release = self.dir / "stopwatch-menu-v0.3.0.json"
        path = self.store.root / "menu.json"
        for build, broken in ((1800000000, "{"), (1800000000, '{"version": "v0.3.0"}'), (1800000100, "[]")):
            release.write_text(json.dumps({"version": "v0.3.0", "build": build}))
            self.assertEqual(self.cli("menu", str(release))[0], 0)
            path.write_text(broken)
            with self.assertRaises(server.StoreError):
                self.store.catalog_json()
            # The same release again: nothing to commit, but the file has to be written.
            rc, _, err = self.cli("menu", str(release))
            self.assertEqual(rc, 0, err)
            self.assertEqual(json.loads(self.store.catalog_json())["menu"], {"version": "v0.3.0", "build": build})
            self.assertEqual(self.store.git("status", "--porcelain"), "")

        path.write_text("{")  # broken, and the break was committed
        self.store.git("commit", "-q", "-am", "Edit by hand")
        self.assertEqual(self.cli("menu", str(release))[0], 0)
        self.assertEqual(self.store.menu_release(), {"version": "v0.3.0", "build": 1800000100})
        self.assertEqual(self.store.git("status", "--porcelain"), "")

    @unittest.skipUnless(shutil.which("openssl"), "needs openssl")
    def test_signing_key_checks(self):
        main, main_id = self.keygen("main")
        spare, spare_id = self.keygen("spare")
        stray, stray_id = self.keygen("stray")
        keys_file = self.dir / "store_keys.pem"
        keys_file.write_text(server.public_key_of(main) + server.public_key_of(spare))
        self.store.publish("avatar", "1.0", make_image())

        self.assertEqual(self.store.check_signing_key(spare, keys_file), (spare_id, []))
        self.store.revoke_keys([main_id])
        self.assertEqual(self.store.check_signing_key(spare, keys_file)[1], [])  # the spare can revoke the main key
        with self.assertRaises(server.StoreError):  # watches would refuse every catalog
            self.store.check_signing_key(main, keys_file)
        r = self.store.export(self.dir / "site", spare, keys_file=keys_file)
        self.assertEqual((r["signed"], r["warnings"]), (True, []))
        with self.assertRaises(server.StoreError):
            self.store.export(self.dir / "site", main, keys_file=keys_file)

        other = server.Store(self.dir / "other")
        other.init()
        other.revoke_keys([spare_id, "c" * 64])
        warnings = other.check_signing_key(main, keys_file)[1]
        self.assertEqual(len(warnings), 2)  # the main key cannot revoke the spare; "ccc..." is no key of the menu
        self.assertIn("listed before it", warnings[0])
        self.assertIn("not in", warnings[1])
        warnings = other.check_signing_key(stray, keys_file)[1]
        self.assertEqual(len(warnings), 1)
        self.assertIn("refuse this catalog", warnings[0])
        self.assertEqual(other.check_signing_key(stray, self.dir / "missing.pem"), (stray_id, []))

    @unittest.skipUnless(shutil.which("openssl"), "needs openssl")
    def test_revoked_key_stops_signing_on_http(self):
        key, kid = self.keygen("main")
        httpd = server.make_server(self.store, "127.0.0.1", 0, "", "", str(key))
        threading.Thread(target=httpd.serve_forever, daemon=True).start()
        base = f"http://127.0.0.1:{httpd.server_address[1]}"
        try:
            with urllib.request.urlopen(base + "/catalog.sig", timeout=10) as r:
                self.assertEqual(r.status, 200)
            self.store.revoke_keys([kid])
            with self.assertRaises(urllib.error.HTTPError) as e:
                urllib.request.urlopen(base + "/catalog.sig", timeout=10)
            self.assertEqual(e.exception.code, 409)
            e.exception.close()
            with urllib.request.urlopen(base + "/catalog.json", timeout=10) as r:
                self.assertEqual(json.loads(r.read())["revoked_keys"], [kid])
        finally:
            httpd.shutdown()
            httpd.server_close()

    @unittest.skipUnless(shutil.which("openssl"), "needs openssl")
    def test_keys_and_revoke_commands(self):
        main, main_id = self.keygen("main")
        spare, spare_id = self.keygen("spare")
        keys_file = self.dir / "store_keys.pem"
        keys_file.write_text(server.public_key_of(main) + server.public_key_of(spare))
        public = self.dir / "main.pub.pem"
        public.write_text(server.public_key_of(main))

        self.assertEqual(server.resolve_key(str(public), keys_file), main_id)
        self.assertEqual(server.resolve_key(str(main), keys_file), main_id)  # its private key
        self.assertEqual(server.resolve_key(main_id.upper(), keys_file), main_id)
        self.assertEqual(server.resolve_key(main_id[:12], keys_file), main_id)
        for bad in (str(keys_file), "abc", "0" * 12 if not main_id.startswith("0" * 12) else "f" * 12,
                    str(self.dir / "nothing")):
            with self.assertRaises(server.StoreError):
                server.resolve_key(bad, keys_file)

        rc, out, err = self.cli("revoke-key", main_id[:12], "--keys", str(keys_file))
        self.assertEqual((rc, err), (0, ""))
        self.assertIn(f"revoked key {main_id[:12]}", out)
        self.assertEqual(self.store.revoked_keys(), [main_id])
        rc, out, _ = self.cli("revoke-key", str(public), "--keys", str(keys_file))
        self.assertEqual(rc, 0)
        self.assertIn("already revoked", out)
        rc, _, err = self.cli("revoke-key", spare_id, "--keys", str(keys_file))  # the last key
        self.assertEqual(rc, 0)
        self.assertIn("no catalog can revoke it", err)

        rc, out, _ = self.cli("keys", "--keys", str(keys_file))
        self.assertEqual(rc, 0)
        self.assertIn(f"1. {main_id[:12]}  revoked", out)
        self.assertIn(f"2. {spare_id[:12]}  revoked", out)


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

    def test_settings_that_are_no_secret_are_not_searched_for(self):
        with tempfile.TemporaryDirectory() as d:
            env = Path(d) / ".env"
            env.write_text("APPSTORE_PUBLIC_KEYS=appstore/store_keys.pem\nAPPSTORE_HOST=0.0.0.0\n")
            data = make_image(payload=b"// appstore/store_keys.pem 0.0.0.0 ")
            self.assertEqual(leak_check.scan_bytes(data, env_file=env), [])
            # An address of the LAN is still looked for, whatever it is set for.
            env.write_text("APPSTORE_HOST=192.168.1.20\n")
            self.assertEqual(leak_check.scan_bytes(make_image(payload=b"http://192.168.1.20:8770"), env_file=env),
                             [".env:APPSTORE_HOST"])

    def test_public_build_check_allows_the_public_store_url(self):
        with tempfile.TemporaryDirectory() as d:
            env = Path(d) / ".env"
            image = Path(d) / "menu.bin"
            image.write_bytes(make_image(payload=b"https://example.pages.dev"))

            def check(*args):
                with redirect_stdout(io.StringIO()) as out:
                    return public_build.main(["--env-file", str(env), "--check", str(image), *args]), out.getvalue()

            for value in ("https://example.pages.dev", "https://example.pages.dev/"):
                env.write_text(f"APPSTORE_URL={value}\n")
                self.assertEqual(check("--store-url", "https://example.pages.dev/")[0], 0)
            # A URL in .env that is not the one built in is still a finding.
            env.write_text("APPSTORE_URL=https://example.pages.dev\n")
            rc, out = check("--store-url", "https://other.pages.dev")
            self.assertEqual(rc, 1)
            self.assertIn(".env:APPSTORE_URL", out)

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
                '#define MENU_VERSION "v0.3.0"\n'
                "#define MENU_BUILD 1800000000u\n"
                '    "-----BEGIN PUBLIC KEY-----\\nAAA\\n-----END PUBLIC KEY-----\\n",\n'
                '    "-----BEGIN PUBLIC KEY-----\\nBBB\\n-----END PUBLIC KEY-----\\n",\n'
                f'    "{"a" * 64}",\n'
                f'    "{"b" * 64}",\n'
            )
            self.assertEqual(
                public_build.verify_public_outputs(good_bin, good_hdr, "https://example.pages.dev/", min_keys=2),
                [],
            )
            self.assertEqual(public_build.menu_release(good_hdr.read_text()), ("v0.3.0", 1800000000))

            bad_hdr = tmp / "bad.h"  # LAN URL, token, no key, no menu version
            bad_hdr.write_text('#define APPSTORE_URL "http://192.168.1.2:8770"\n#define APPSTORE_TOKEN "tok"\n')
            errs = public_build.verify_public_outputs(good_bin, bad_hdr, "https://example.pages.dev", min_keys=1)
            self.assertEqual(len(errs), 4)

            no_ids = tmp / "no_ids.h"  # keys without their ids
            no_ids.write_text("\n".join(line for line in good_hdr.read_text().splitlines() if "aaaa" not in line))
            errs = public_build.verify_public_outputs(good_bin, no_ids, "https://example.pages.dev", min_keys=1)
            self.assertEqual(len(errs), 1)
            self.assertIn("key id", errs[0])

            huge_bin = tmp / "huge.bin"
            with huge_bin.open("wb") as f:
                f.seek(public_build.OTA_1_OFFSET)
                f.write(b"\0")
            errs = public_build.verify_public_outputs(huge_bin, good_hdr, "https://example.pages.dev", min_keys=1)
            self.assertEqual(len(errs), 1)
            self.assertIn("ota_1", errs[0])


if __name__ == "__main__":
    unittest.main()
