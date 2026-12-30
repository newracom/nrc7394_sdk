"""P6: backup / restore (canopy/backup.py, GET /api/backup, POST /api/restore): what goes in, secrets masked, images
optional, the dry run against what is here, a chosen restore with the automatic backup first and the masked secrets
kept, the stores read again, a zip that is not ours, entries outside the layout, an admin kept with login on.

    python3 -m unittest discover tools
"""
import io
import json
import os
import shutil
import sys
import tempfile
import threading
import unittest
import urllib.error
import urllib.request
import zipfile

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import paths  # noqa: E402

M1 = "02:ca:10:00:00:01"
PNG = b"\x89PNG\r\n\x1a\n" + b"\x00" * 32


class BackupTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.api import Api
        from canopy.model import Canopy
        self.conf = os.path.join(self.tmp, "test.conf")
        with open(self.conf, "w") as f:
            f.write("[root]\nssid = x\npassword = rootpw123\n[canopy]\npsk = sekrit\n")
        self.c = Canopy(period=15.0, record=False)
        self.api = Api(self.c, {"config_path": self.conf})
        self.api.label_post(M1, {"label": "east-1", "groups": ["east"], "note": "n"})
        self.api.profile_post("p1", {"values": {"period": 120}})
        self.api.alerts.set_smtp({"host": "smtp.x", "port": 25, "user": "u", "password": "smtppw", "from": "a@x",
                                  "to": "b@x"})
        os.makedirs(paths.FLOORPLAN_DIR)
        with open(os.path.join(paths.FLOORPLAN_DIR, "f1.json"), "w") as f:
            json.dump({"name": "f1", "type": "png", "nodes": {M1: [0.5, 0.5]}}, f)
        with open(os.path.join(paths.FLOORPLAN_DIR, "f1.png"), "wb") as f:
            f.write(PNG)
        self.api.auth.users.set("admin", "admin", "admin-pass-1")

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def zipnames(self, data):
        return sorted(zipfile.ZipFile(io.BytesIO(data)).namelist())

    def test_build(self):
        code, data, name = self.api.backup_get({})
        self.assertEqual(code, 200)
        self.assertTrue(name.startswith("canopy-backup-") and name.endswith(".zip"))
        names = self.zipnames(data)
        for n in ("manifest.json", "config/nrc-canopy.conf", "data/labels.json", "data/profiles/p1.json",
                  "data/alerts.json", "data/floorplan/f1.json", "data/floorplan/f1.png", "data/users.json"):
            self.assertIn(n, names)
        z = zipfile.ZipFile(io.BytesIO(data))
        conf = z.read("config/nrc-canopy.conf").decode()
        self.assertIn("password = ****", conf)
        self.assertIn("psk = ****", conf)
        self.assertIn("ssid = x", conf)
        self.assertEqual(json.loads(z.read("data/alerts.json"))["smtp"]["password"], "****")
        self.assertNotIn(b"admin-pass-1", z.read("data/users.json"))
        man = json.loads(z.read("manifest.json"))
        self.assertEqual((man["format"], man["masked"], man["items"]["floorplans"]), ("canopy-backup", True, 2))
        code, data, _ = self.api.backup_get({"mask": ["0"], "images": ["0"]})
        z = zipfile.ZipFile(io.BytesIO(data))
        self.assertIn("password = rootpw123", z.read("config/nrc-canopy.conf").decode())
        self.assertNotIn("data/floorplan/f1.png", z.namelist())

    def test_sites_in_config_masked(self):
        """[sites] name = URL [token]: the token after the URL and URL credentials are masked too."""
        from canopy import backup
        text = ("[server]\nport = 8090\n[sites]\neast = http://192.168.1.51:8090 cnp_secrettoken\n"
                "west = http://admin:pw123@10.0.0.2:8090\nnorth = https://n.example:8090 ops:hunter22\n"
                "south = http://10.0.0.4:8090\n#demo = http://x cnp_example\n[root]\npassword = rootpw\n")
        out = backup._mask_conf(text)
        for secret in ("cnp_secrettoken", "pw123", "hunter22", "rootpw"):
            self.assertNotIn(secret, out)
        self.assertIn("east = http://192.168.1.51:8090 ****", out)
        self.assertIn("west = http://****@10.0.0.2:8090", out)
        self.assertIn("south = http://10.0.0.4:8090", out)
        self.assertIn("port = 8090", out)
        self.assertIn("#demo = http://x cnp_example", out)

    def test_restore(self):
        code, data, _ = self.api.backup_get({})
        # things change after the backup
        self.api.label_post(M1, {"label": "renamed"})
        self.api.label_post("02:ca:10:00:00:02", {"label": "new-one"})
        self.api.profile_post("p1", {"action": "delete"})
        self.api.alerts.set_smtp({"host": "smtp.y", "port": 25, "user": "u", "password": "newer-pw", "from": "a@x",
                                  "to": "b@x"})
        code, j = self.api.restore_post(data, dry_run=True)
        self.assertEqual(code, 200)
        st = {e["item"]: e for e in j["items"]}
        self.assertEqual(st["labels"]["state"], "differs")
        self.assertEqual(st["profiles"]["state"], "new")
        self.assertEqual(st["floorplans"]["state"], "same")
        self.assertEqual((st["config"]["state"], st["config"]["restorable"]), ("read_only", False))
        self.assertEqual(self.api.c.labels.get(M1)["label"], "renamed")          # the dry run wrote nothing
        code, j = self.api.restore_post(data, select=["config"])
        self.assertEqual((code, j["code"]), (400, "INVALID"))
        code, j = self.api.restore_post(data, select=["labels", "profiles", "alerts"])
        self.assertEqual((code, j["restored"]), (200, ["alerts", "labels", "profiles"]))
        self.assertTrue(os.path.isfile(os.path.join(self.tmp, "backups", j["auto_backup"])))
        self.assertEqual(self.api.c.labels.get(M1)["label"], "east-1")            # read again
        self.assertIsNone(self.api.c.labels.get("02:ca:10:00:00:02"))
        self.assertEqual(self.api.profile_get("p1")[0], 200)
        self.assertEqual(self.api.alerts.smtp["host"], "smtp.x")
        self.assertEqual(self.api.alerts.smtp["password"], "newer-pw")           # masked in the backup: kept
        # the automatic backup holds the state before (the new label)
        with open(os.path.join(self.tmp, "backups", j["auto_backup"]), "rb") as f:
            auto = f.read()
        self.assertIn(b"new-one", zipfile.ZipFile(io.BytesIO(auto)).read("data/labels.json"))

    def test_refused(self):
        code, j = self.api.restore_post(b"not a zip", dry_run=True)
        self.assertEqual((code, j["code"]), (400, "INVALID"))
        buf = io.BytesIO()
        with zipfile.ZipFile(buf, "w") as z:
            z.writestr("labels.json", "{}")
        code, j = self.api.restore_post(buf.getvalue(), dry_run=True)
        self.assertEqual((code, j["code"]), (400, "INVALID"))                     # no manifest
        buf = io.BytesIO()
        with zipfile.ZipFile(buf, "w") as z:
            z.writestr("manifest.json", json.dumps({"format": "canopy-backup", "version": 1}))
            z.writestr("data/../../etc/passwd", "x")
            z.writestr("data/profiles/../../x.json", "{}")
            z.writestr("data/profiles/ok.json", "{\"values\": {}}")
            z.writestr("data/snapshots/bad.json", "not json")
        code, j = self.api.restore_post(buf.getvalue(), dry_run=True)
        self.assertEqual(sorted(j["skipped"]), ["data/../../etc/passwd", "data/profiles/../../x.json"])
        st = {e["item"]: e for e in j["items"]}
        self.assertFalse(st["snapshots"]["restorable"])
        code, j = self.api.restore_post(buf.getvalue())
        self.assertEqual(j["restored"], ["profiles"])
        self.assertFalse(os.path.exists(os.path.join(self.tmp, "x.json")))
        # login on: a users.json without an admin is refused
        self.api.auth.mode = "basic"
        buf = io.BytesIO()
        with zipfile.ZipFile(buf, "w") as z:
            z.writestr("manifest.json", json.dumps({"format": "canopy-backup", "version": 1}))
            z.writestr("data/users.json", json.dumps({"users": {"v": {"role": "viewer", "hash": "x", "salt": "00"}}}))
        code, j = self.api.restore_post(buf.getvalue(), select=["users"])
        self.assertEqual((code, j["code"]), (409, "LAST_ADMIN"))
        self.assertEqual(self.api.auth.users.admins(), ["admin"])

    def test_damaged_entry(self):
        """A zip whose entry does not inflate (CRC, deflate stream): 400 INVALID, not a 500."""
        buf = io.BytesIO()
        with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr("manifest.json", json.dumps({"format": "canopy-backup", "version": 1}))
            z.writestr("data/labels.json", json.dumps({"labels": {M1: {"label": "x" * 2000}}}))
        data = bytearray(buf.getvalue())
        info = zipfile.ZipFile(io.BytesIO(bytes(data))).getinfo("data/labels.json")
        start = info.header_offset + 30 + len(info.filename.encode()) + len(info.extra)
        for k in range(start + 2, start + info.compress_size - 2):
            data[k] ^= 0x5A
        for dry in (True, False):
            code, j = self.api.restore_post(bytes(data), dry_run=dry)
            self.assertEqual((code, j["code"]), (400, "INVALID"), j)

    def test_partial_write_reloads_and_busy(self):
        """A write failing half way: what was written is read again all the same; one restore at a time."""
        from unittest import mock
        from canopy import backup
        code, data, _ = self.api.backup_get({})
        self.api.label_post(M1, {"label": "renamed"})
        real = backup._write

        def failing(rel, b):
            if rel.startswith("profiles/"):
                raise OSError(28, "No space left on device")
            return real(rel, b)
        with mock.patch.object(backup, "_write", side_effect=failing):
            code, j = self.api.restore_post(data, select=["labels", "profiles"])
        self.assertEqual((code, j["code"]), (500, "WRITE_FAILED"))
        self.assertEqual(j["restored"], ["labels", "profiles"])
        self.assertEqual(self.api.c.labels.get(M1)["label"], "east-1")             # read again despite the failure
        self.assertFalse(self.api.restore_lock.locked())
        with self.api.restore_lock:
            code, j = self.api.restore_post(data, select=["labels"])
        self.assertEqual((code, j["code"]), (409, "BUSY"))
        self.assertEqual(self.api.restore_post(data, dry_run=True)[0], 200)        # a dry run is not held back

    def test_auto_backup_too_large_or_skipped(self):
        """A state too large for the automatic backup: the restore goes on with a warning; skip_auto_backup: none."""
        from unittest import mock
        from canopy import backup
        code, data, _ = self.api.backup_get({})
        too = backup.BackupError("TOO_LARGE", "over", 413)
        with mock.patch.object(backup, "auto_backup", side_effect=[too, "auto-x.zip"]):
            code, j = self.api.restore_post(data, select=["labels"])
        self.assertEqual((code, j["auto_backup"], j["auto_backup_note"]), (200, "auto-x.zip", "images"))
        with mock.patch.object(backup, "auto_backup", side_effect=[too, too]):
            code, j = self.api.restore_post(data, select=["labels"])
        self.assertEqual((code, j["auto_backup"], j["auto_backup_note"]), (200, None, "too_large"))
        self.assertTrue(j["warnings"])
        code, j = self.api.restore_post(data, select=["labels"], skip_auto_backup=True)
        self.assertEqual((code, j["auto_backup"], j["auto_backup_note"]), (200, None, "skipped"))
        code, j = self.api.restore_post(data, select=["labels"])
        names = os.listdir(os.path.join(self.tmp, "backups"))
        self.assertIn(j["auto_backup"], names)
        self.assertFalse([n for n in names if n.endswith(".tmp")])                # written, then renamed
        code, j2 = self.api.restore_post(data, select=["labels"])                  # the same second: both kept
        self.assertNotEqual(j["auto_backup"], j2["auto_backup"])


class BackupHttpTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from http.server import ThreadingHTTPServer
        from canopy.api import Api
        from canopy.httpd import make_handler
        from canopy.model import Canopy

        class Args(object):
            verbose = False
            theme = "dark"
        self.c = Canopy(period=15.0, record=False)
        self.api = Api(self.c)
        self.srv = ThreadingHTTPServer(("127.0.0.1", 0), make_handler(self.c, Args(), self.api))
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        self.base = "http://127.0.0.1:%d" % self.srv.server_address[1]

    def tearDown(self):
        self.srv.shutdown()
        self.srv.server_close()
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_http(self):
        self.api.label_post(M1, {"label": "east-1"})
        with urllib.request.urlopen(self.base + "/api/backup", timeout=10) as r:
            data = r.read()
            self.assertEqual(r.headers["Content-Type"], "application/zip")
            self.assertIn("attachment", r.headers["Content-Disposition"])
        self.api.label_post(M1, {"label": "changed"})
        req = urllib.request.Request(self.base + "/api/restore?dry_run=1", data=data, method="POST",
                                     headers={"Content-Type": "application/zip"})
        with urllib.request.urlopen(req, timeout=10) as r:
            j = json.loads(r.read().decode())
        self.assertEqual([e["item"] for e in j["items"]], ["labels"])
        req = urllib.request.Request(self.base + "/api/restore?select=labels", data=data, method="POST",
                                     headers={"Content-Type": "application/zip"})
        with urllib.request.urlopen(req, timeout=10) as r:
            j = json.loads(r.read().decode())
        self.assertEqual(j["restored"], ["labels"])
        self.assertEqual(self.c.labels.get(M1)["label"], "east-1")
        code, j = self.api.audit_get({})
        acts = [r["action"] for r in j["records"]]
        self.assertEqual(acts[:2], ["backup.restore", "backup.download"])        # the dry run is not written


if __name__ == "__main__":
    unittest.main()
