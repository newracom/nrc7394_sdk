"""Labels / groups (canopy/labels.py) and their API, the connection fields and the codes (canopy/api.py).

    python3 -m unittest discover tools
"""
import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import paths  # noqa: E402

M1, M2, M3 = "02:ca:10:00:00:01", "02:ca:10:00:00:02", "02:ca:10:00:00:03"


class LabelsTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.labels import Labels
        self.Labels = Labels
        self.l = Labels()

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_set_get_persist(self):
        rec, how = self.l.set(M1.upper().replace(":", "-"), " pump ", "east; relay;east", "2F")
        self.assertEqual(how, "added")
        self.assertEqual(rec["groups"], ["east", "relay"])
        self.assertEqual(self.l.get(M1)["label"], "pump")
        self.assertEqual(self.l.set(M1, "pump", ["east", "relay"], "2F")[1], "unchanged")
        self.assertEqual(self.l.set(M1, "pump2", ["east", "relay"], "2F")[1], "updated")
        self.assertEqual(self.Labels().get(M1)["label"], "pump2")          # read back from labels.json
        self.assertEqual(self.l.set(M1, "", [], "")[1], "removed")
        self.assertIsNone(self.Labels().get(M1))

    def test_validation(self):
        for args in (("zz", "x"), (M1, "x" * 65), (M1, "a\nb"), (M1, "", ["a,b"]), (M1, "", ["g%d" % i for i in range(17)]),
                     (M1, "", [], "n" * 501)):
            with self.assertRaises(ValueError):
                self.l.set(*args)

    def test_groups(self):
        self.l.set(M1, "a", ["east", "relay"])
        self.l.set(M2, "b", ["east"])
        self.assertEqual(self.l.groups(), {"east": [M1, M2], "relay": [M1]})

    def test_csv_round_trip(self):
        self.l.set(M1, "펌프실", ["east", "relay"], "note, with comma")
        self.l.set(M2, "gate", ["north"])
        text = self.l.export_csv()
        other = self.Labels(os.path.join(self.tmp, "other.json"))
        s = other.import_csv("﻿" + text)
        self.assertTrue(s["applied"], s)
        self.assertEqual(s["added"], 2)
        self.assertEqual(other.all()[M1]["note"], "note, with comma")
        self.assertEqual(other.all()[M1]["groups"], ["east", "relay"])

    def test_import_errors_write_nothing(self):
        self.l.set(M1, "keep")
        s = self.l.import_csv("mac,label,groups,note\n%s,new,,\nnot-a-mac,x,,\n%s,dup,,\n%s,dup2,,\n" % (M1, M2, M2))
        self.assertFalse(s["applied"])
        self.assertEqual([e["line"] for e in s["errors"]], [3, 5])
        self.assertEqual(self.l.get(M1)["label"], "keep")

    def test_import_merge_replace(self):
        self.l.set(M1, "one")
        self.l.set(M2, "two")
        s = self.l.import_csv("%s,uno,,\n%s,,,\n%s,three,g,\n" % (M1, M2, M3))
        self.assertEqual((s["updated"], s["removed"], s["added"]), (1, 1, 1))
        self.assertEqual(sorted(self.l.all()), [M1, M3])
        s = self.l.import_csv("%s,two,,\n" % M2, mode="replace", dry_run=True)
        self.assertEqual((s["added"], s["removed"], s["applied"]), (1, 2, False))
        self.assertEqual(sorted(self.l.all()), [M1, M3])
        self.l.import_csv("%s,two,,\n" % M2, mode="replace")
        self.assertEqual(sorted(self.l.all()), [M2])


class DamagedFileTest(unittest.TestCase):
    """A labels.json / root_conf.json that does not parse is set aside, never overwritten by the next save."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def corrupt_copies(self, name):
        return sorted(f for f in os.listdir(self.tmp) if f.startswith(name + ".corrupt-"))

    def test_labels_not_json(self):
        from canopy.labels import Labels
        bad = '{"02:ca:10:00:00:01": {"label": "pump"'          # cut short
        with open(paths.LABELS_FILE, "w", encoding="utf-8") as f:
            f.write(bad)
        l = Labels()
        self.assertEqual(l.all(), {})
        kept = self.corrupt_copies("labels.json")
        self.assertEqual(len(kept), 1)
        self.assertFalse(os.path.exists(paths.LABELS_FILE))
        l.set(M1, "new")                                         # the next save writes a fresh file ...
        self.assertEqual(Labels().get(M1)["label"], "new")
        with open(os.path.join(self.tmp, kept[0]), encoding="utf-8") as f:
            self.assertEqual(f.read(), bad)                      # ... and the damaged one is still there
        Labels()                                                 # a good file is not set aside again
        self.assertEqual(self.corrupt_copies("labels.json"), kept)

    def test_labels_not_an_object_and_bad_records(self):
        from canopy.labels import Labels
        with open(paths.LABELS_FILE, "w", encoding="utf-8") as f:
            f.write("[1, 2]")
        self.assertEqual(Labels().all(), {})
        self.assertEqual(len(self.corrupt_copies("labels.json")), 1)
        with open(paths.LABELS_FILE, "w", encoding="utf-8") as f:
            f.write('{"%s": {"label": "ok"}, "not-a-mac": {"label": "x"}}' % M1)
        l = Labels()
        self.assertEqual(list(l.all()), [M1])
        self.assertEqual(len(self.corrupt_copies("labels.json")), 2)   # a copy with the left-out record
        self.assertTrue(os.path.exists(paths.LABELS_FILE))

    def test_labels_not_saved_when_it_cannot_be_set_aside(self):
        from canopy import labels as labels_mod
        from canopy.labels import Labels
        with open(paths.LABELS_FILE, "w", encoding="utf-8") as f:
            f.write("{oops")
        orig = labels_mod.paths.set_aside
        labels_mod.paths.set_aside = lambda *a, **k: None       # e.g. a read-only data_dir
        try:
            l = Labels()
        finally:
            labels_mod.paths.set_aside = orig
        with self.assertRaises(OSError):
            l.set(M1, "x")
        self.assertEqual(l.all(), {})
        with open(paths.LABELS_FILE, encoding="utf-8") as f:
            self.assertEqual(f.read(), "{oops")

    def test_root_conf_not_json(self):
        from canopy.api import Api
        from canopy.model import Canopy
        with open(paths.ROOT_CONF_FILE, "w", encoding="utf-8") as f:
            f.write("{bad")
        c = Canopy(period=15.0, record=False)
        api = Api(c)
        self.assertIsNone(api.get_connection()[1]["root_conf"])
        self.assertEqual(len(self.corrupt_copies("root_conf.json")), 1)
        api.save_root_conf({"freq": "918.0@4", "ssid": "t", "security": "open", "country": "US"}, "at_uart")
        self.assertEqual(Api(c).get_connection()[1]["root_conf"]["ssid"], "t")
        self.assertEqual(len(self.corrupt_copies("root_conf.json")), 1)


class ApiTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.api import Api
        from canopy.model import Canopy
        self.c = Canopy(period=15.0, record=False)
        self.api = Api(self.c)

    def tearDown(self):
        self.c.set_source(None, {"type": "none", "connected": False})
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_labels_api_and_state(self):
        self.c.ingest('@C {"t":"rep","mac":"%s","hop":1,"bssid":"8a:57:1d:f1:e1:76","rssi":-50}' % M1)
        code, out = self.api.label_post(M1, {"label": "pump", "groups": ["east"], "note": "n"})
        self.assertEqual((code, out["result"]), (200, "added"))
        n = self.c.snapshot()["nodes"][M1]
        self.assertEqual((n["label"], n["user_label"], n["groups"], n["note"], n["labeled"]), ("pump", "pump", ["east"], "n", True))
        self.assertEqual(self.api.groups_get()[1], {"groups": {"east": 1}})
        self.assertEqual(self.api.groups_get(True)[1]["members"], {"east": [M1]})
        self.assertEqual(self.api.label_post("bad", {"label": "x"})[1]["code"], "INVALID")
        self.assertEqual(self.api.label_delete(M2)[1]["code"], "NOT_FOUND")
        self.assertEqual(self.api.label_delete(M1)[0], 200)
        self.assertEqual(self.c.snapshot()["nodes"][M1]["groups"], [])

    def test_connection_and_codes(self):
        code, conn = self.api.get_connection()
        for k in ("ts", "since", "root_conf"):
            self.assertIn(k, conn)
        self.assertEqual(self.api.root("start", {})[1]["code"], "NO_SOURCE")
        self.assertEqual(self.api.console({"line": "x"})[1]["code"], "NO_SOURCE")
        code, out = self.api.settings_post({"changes": {"presp_always": 0, "dac_adapt": 1}, "dry_run": True})
        self.assertEqual(len(out["codes"]), len(out["warnings"]))
        self.assertEqual({c["code"] for c in out["codes"]}, {"NEXT_START", "NOT_SAVED"})
        self.assertEqual(self.api.settings_post({"changes": {"dac_adapt": 0}})[1]["code"], "NO_SOURCE")
        # a node's key: refused, with its own code, dry run or not
        code, out = self.api.settings_post({"changes": {"rp": 0, "disc_mode": 1}, "dry_run": True})
        self.assertEqual((code, out["code"], out["node_keys"]), (400, "NODE_KEY", ["disc_mode", "rp"]))

    def test_root_conf_persists(self):
        self.api.save_root_conf({"freq": "918.0@4", "ssid": "t", "security": "open", "country": "US",
                                 "password": "never"}, "at_uart")
        from canopy.api import Api
        rc = Api(self.c).get_connection()[1]["root_conf"]
        self.assertEqual((rc["ssid"], rc["adapter"]), ("t", "at_uart"))
        self.assertNotIn("password", rc)


if __name__ == "__main__":
    unittest.main()
