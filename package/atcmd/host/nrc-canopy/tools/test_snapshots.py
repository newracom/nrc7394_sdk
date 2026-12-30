"""P5: saved snapshots (canopy/snapshots.py) and GET /api/snapshot/diff: the diff of two states (added, removed,
parent, hop, status, RSSI over a threshold), the references (now, ago:N, t:<epoch>, snap:<name>), CSV, the codes.

    python3 -m unittest discover tools
"""
import os
import shutil
import sys
import tempfile
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import history, paths  # noqa: E402

ROOT_AP = "8a:57:1d:f1:e1:76"


def mac(i):
    return "02:ca:10:00:00:%02x" % i


def ap(i):
    return "02:ca:20:00:00:%02x" % i


class DiffUnitTest(unittest.TestCase):
    def test_diff_states(self):
        lab = history.Labeler({"nodes": {}}, {}, {mac(1): "one"})
        a = {mac(1): ["online", "ph:x", 1, -50], mac(2): ["online", mac(1), 2, -60], mac(3): ["online", mac(1), 2, -70],
             mac(4): ["online", "ph:x", 1, -55]}
        b = {mac(1): ["online", "ph:x", 1, -52], mac(2): ["online", "ph:x", 1, -75], mac(3): ["gone", mac(1), 2, -70],
             mac(5): ["online", mac(1), 2, -66]}
        d = history.diff_states(a, b, lab, rssi_db=10)
        self.assertEqual([r["mac"] for r in d["added"]], [mac(5)])
        self.assertEqual([r["mac"] for r in d["removed"]], [mac(4)])
        self.assertEqual((d["parent"][0]["mac"], d["parent"][0]["from_label"]), (mac(2), "one"))
        self.assertEqual((d["hop"][0]["from"], d["hop"][0]["to"], d["hop"][0]["delta"]), (2, 1, -1))
        self.assertEqual((d["status"][0]["mac"], d["status"][0]["to"]), (mac(3), "gone"))
        self.assertEqual([(r["mac"], r["delta"]) for r in d["rssi"]], [(mac(2), -15)])     # -2 dB is under 10
        self.assertEqual(d["counts"], {"added": 1, "removed": 1, "parent": 1, "hop": 1, "status": 1, "rssi": 1})


class SnapshotApiTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.api import Api
        from canopy.model import Canopy
        self.c = Canopy(period=60.0, record=False)
        self.c.source_info["connected"] = True
        self.api = Api(self.c)
        self.t0 = time.time() - 700

    def tearDown(self):
        self.c.set_source(None, {"type": "none", "connected": False})
        shutil.rmtree(self.tmp, ignore_errors=True)

    def rep(self, i, ts, hop=1, par=None, rssi=-60, relay=False):
        self.c.ingest_event({"t": "rep", "mac": mac(i), "hop": hop, "bssid": ap(par) if par else ROOT_AP,
                             "rssi": rssi, "snr": 20,
                             "macs": "%s|%s|%s" % (mac(i), ap(i) if relay else "00:00:00:00:00:00", mac(i))}, ts=ts)

    def tick(self, ts):
        self.api.evc.tick(self.c.snapshot(now=ts))

    def test_save_list_diff_csv_delete(self):
        t0 = self.t0
        self.rep(1, t0, relay=True, rssi=-50)
        self.rep(2, t0, hop=2, par=1, rssi=-70)
        self.tick(t0 + 1)
        code, r = self.api.snapshot_save({"name": "before", "note": "base", "at": t0 + 2})
        self.assertEqual((code, r["count"], r["snapshot"]["source"]), (200, 2, "history"))
        # 10 minutes later: node 2 under the root, much weaker; node 3 new
        t1 = t0 + 600
        self.rep(1, t1, relay=True, rssi=-50)
        self.rep(2, t1, hop=1, rssi=-85)
        self.rep(3, t1, hop=2, par=1, rssi=-65)
        self.tick(t1 + 1)
        code, r = self.api.snapshot_save({"name": "after"})
        self.assertEqual((code, r["snapshot"]["source"], r["count"]), (200, "live", 3))
        self.assertEqual(self.api.snapshot_save({"name": "after", "overwrite": False})[1]["code"], "EXISTS")
        self.assertEqual(self.api.snapshot_save({"name": "../x"})[1]["code"], "INVALID")
        code, l = self.api.snapshots_list()
        self.assertEqual([s["name"] for s in l["snapshots"]], ["after", "before"])
        code, d = self.api.snapshot_diff({"a": ["snap:before"], "b": ["now"], "rssi_db": ["10"]})
        self.assertEqual(code, 200, d)
        self.assertEqual(d["counts"], {"added": 1, "removed": 0, "parent": 1, "hop": 1, "status": 0, "rssi": 1})
        self.assertEqual(d["a"]["kind"], "snapshot")
        self.assertIn(mac(3), d["states"]["b"])
        self.assertEqual(d["labels"][mac(1)], self.c.snapshot()["nodes"][mac(1)]["label"])
        # the history as a side: t:<epoch> and ago:<minutes> give the same
        code, d2 = self.api.snapshot_diff({"a": ["t:%s" % (t0 + 2)], "b": ["now"]})
        self.assertEqual(d2["counts"], d["counts"])
        code, d3 = self.api.snapshot_diff({"a": ["ago:%s" % ((time.time() - t0 - 2) / 60.0)], "b": ["now"]})
        self.assertEqual(d3["counts"]["added"], 1)
        code, d4 = self.api.snapshot_diff({"a": ["ago:30"], "b": ["now"]})        # before the first record
        self.assertTrue(d4["a"]["partial"])
        self.assertEqual(d4["counts"]["added"], 3)
        from canopy.snapshots import diff_csv
        text = diff_csv(d)
        self.assertIn("added,%s" % mac(3), text)
        self.assertIn("rssi,%s" % mac(2), text)
        for bad in ({"a": ["snap:nope"]}, {"a": ["ago:0"]}, {"a": ["x"]}, {"rssi_db": ["0"]}):
            code, e = self.api.snapshot_diff(bad)
            self.assertIn(code, (400, 404), bad)
        self.assertEqual(self.api.snapshot_delete("before")[0], 200)
        self.assertEqual(self.api.snapshot_delete("before")[1]["code"], "NOT_FOUND")
        self.assertEqual(self.api.snapshot_saved("before")[0], 404)


if __name__ == "__main__":
    unittest.main()
