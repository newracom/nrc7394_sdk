"""Node name and place (labels.json room / row / col, the names CSV mac,name,room,row,col) and GET /api/data/usage.

    python3 -m unittest discover tools
"""
import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import paths  # noqa: E402

M1, M2 = "02:ca:10:00:00:01", "02:ca:10:00:00:02"


class NamesTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.labels import Labels
        self.Labels = Labels
        self.l = Labels()

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_place_kept_and_persisted(self):
        self.l.set(M1, "pump", ["east"], "n", room="Room 101", row="1", col="3")
        self.assertEqual(self.Labels().get(M1)["room"], "Room 101")
        # a label save without the place fields keeps them (the old editor, an API client)
        rec, how = self.l.set(M1, "pump2", ["east"], "n")
        self.assertEqual((how, rec["room"], rec["row"], rec["col"]), ("updated", "Room 101", "1", "3"))
        # a place alone keeps the record; cleared, the record goes
        self.assertEqual(self.l.set(M1, "", [], "", room="R")[1], "updated")
        self.assertEqual(self.l.set(M1, "", [], "", room="", row="", col="")[1], "removed")
        with self.assertRaises(ValueError):
            self.l.set(M2, "x", room="r" * 33)

    def test_records_without_place_unchanged(self):
        rec, _ = self.l.set(M1, "pump")
        self.assertNotIn("room", rec)              # labels.json keeps its shape for a record without a place

    def test_names_csv_round_trip(self):
        self.l.set(M1, "old", ["g1"], "keep me")
        text = "mac,name,room,row,col\n%s,Pump A,Room 101,1,3\n%s,Fan,,,\n" % (M1.upper().replace(":", ""),
                                                                                 M2.upper().replace(":", "-"))
        s = self.l.import_csv(text, dry_run=True)
        self.assertEqual((s["ok"], s["added"], s["updated"], s["applied"]), (True, 1, 1, False))
        s = self.l.import_csv(text, mode="replace")         # a names CSV is always a merge
        self.assertTrue(s["applied"])
        r1 = self.l.get(M1)
        self.assertEqual((r1["label"], r1["groups"], r1["note"], r1["room"], r1["row"], r1["col"]),
                         ("Pump A", ["g1"], "keep me", "Room 101", "1", "3"))
        self.assertEqual(self.l.get(M2)["label"], "Fan")
        out = self.l.export_names_csv().splitlines()
        self.assertEqual(out[0], "mac,name,room,row,col")
        self.assertIn("%s,Pump A,Room 101,1,3" % M1, out)
        # a column left out is kept; the label CSV still works and keeps the place
        self.l.import_csv("mac,room\n%s,Room 2\n" % M1)
        self.assertEqual((self.l.get(M1)["label"], self.l.get(M1)["room"]), ("Pump A", "Room 2"))
        self.l.import_csv("%s,renamed,g1,keep me\n" % M1)
        self.assertEqual((self.l.get(M1)["label"], self.l.get(M1)["room"]), ("renamed", "Room 2"))

    def test_bad_row_writes_nothing(self):
        s = self.l.import_csv("mac,name,room\n%s,a,b\nnot-a-mac,x,y\n" % M1)
        self.assertFalse(s["ok"])
        self.assertIsNone(self.l.get(M1))


class DataUsageTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.api import Api
        from canopy.model import Canopy
        self.api = Api(Canopy(period=15.0, record=False))

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_usage(self):
        os.makedirs(paths.SESSION_DIR, exist_ok=True)
        with open(os.path.join(paths.SESSION_DIR, "a.jsonl"), "w") as f:
            f.write("x" * 100)
        code, j = self.api.data_usage()
        self.assertEqual(code, 200)
        self.assertEqual(j["data_dir"], paths.DATA_DIR)
        self.assertEqual((j["dirs"]["sessions"]["files"], j["dirs"]["sessions"]["bytes"]), (1, 100))
        for k in ("history", "audit", "snapshots", "fw", "floorplan"):
            self.assertIn(k, j["dirs"])
        for k in ("keep_days", "max_mb", "min_free_mb"):
            self.assertIn(k, j["record"])
        self.assertIn("keep_months", j["audit"])

    def test_route_is_viewer(self):
        from canopy import auth
        self.assertEqual(auth.need("GET", "/api/data/usage"), "viewer")


if __name__ == "__main__":
    unittest.main()
