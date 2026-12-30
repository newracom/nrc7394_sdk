"""P4: Diagnose (GET /api/node/<mac>/diag: path, link history, why it dropped), Health (GET /api/health) and what the
Diagnose ping takes from a send (ack_wait_s, rtt_ms).

    python3 -m unittest discover tools
"""
import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import paths  # noqa: E402

ROOT_AP = "8a:57:1d:f1:e1:76"


def mac(i):
    return "02:ca:10:00:00:%02x" % i


def ap(i):
    return "02:ca:20:00:00:%02x" % i


class DiagTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.api import Api
        from canopy.model import Canopy
        self.c = Canopy(period=60.0, record=False)
        self.api = Api(self.c)

    def tearDown(self):
        self.c.set_source(None, {"type": "none", "connected": False})
        shutil.rmtree(self.tmp, ignore_errors=True)

    def rep(self, i, hop=1, par=None, rssi=-60, relay=False):
        self.c.ingest_event({"t": "rep", "mac": mac(i), "hop": hop, "bssid": ap(par) if par else ROOT_AP, "rssi": rssi,
                             "snr": 20, "macs": "%s|%s|%s" % (mac(i), ap(i) if relay else "00:00:00:00:00:00", mac(i))})

    def ev(self, i, ev, **kw):
        d = {"t": "ev", "mac": mac(i), "ev": ev, "hop": 2, "bssid": ap(1), "rssi": -61}
        d.update(kw)
        self.c.ingest_event(d)

    def test_node_diag_and_health(self):
        self.rep(1, relay=True, rssi=-55)
        for r in (-70, -72, -68):
            self.rep(2, hop=2, par=1, rssi=r)
        self.ev(2, "join", reason=3, rssi=-80)
        self.ev(2, "reboot", reason=1)
        self.ev(2, "reboot", reason=1)
        code, d = self.api.node_diag(mac(2), 10)
        self.assertEqual(code, 200)
        self.assertEqual([h["mac"] for h in d["path"]][:2], [mac(2), mac(1)])
        self.assertTrue(d["path"][-1]["placeholder"])
        self.assertEqual(d["link"]["rssi"]["min"], -80)
        self.assertEqual(d["link"]["rssi"]["n"], 6)
        self.assertEqual([w["kind"] for w in d["why"]], ["reboot", "reboot", "join"])
        self.assertEqual(d["why"][-1]["parent_label"], self.c.snapshot()["nodes"][mac(1)]["label"])
        self.assertEqual(self.api.node_diag("02:00:00:00:00:99")[0], 404)
        code, h = self.api.health()
        self.assertEqual(h["reboots"][0], dict(h["reboots"][0], mac=mac(2), count=2))
        self.assertEqual(h["weak_links"][0]["mac"], mac(2))

    def test_send_ack_wait_and_rtt(self):
        import time
        from canopy.sources.atsim import AtSimSource
        sim = AtSimSource(self.c, {"sim_nodes": 4, "period": 2, "seed": 1, "node_poll_delay_s": 1, "tree_poll_s": 2})
        self.c.set_source(sim, sim.source_info())
        t = sim.tree
        live = [m.lower() for m in t.order if not t.nodes[m]["dead"] and t.nodes[m]["stop_after"] is None]
        deadline = time.time() + 15
        while time.time() < deadline and not (sim.ready and any(
                (self.c.snapshot()["nodes"].get(m) or {}).get("status") == "online" for m in live)):
            time.sleep(0.1)
        target = [m for m in live if (self.c.snapshot()["nodes"].get(m) or {}).get("status") == "online"][0]
        self.assertEqual(self.api.send_post({"action": "ping", "targets": [target], "ack_wait_s": 99})[1]["code"],
                         "INVALID")
        code, p = self.api.send_post({"action": "ping", "targets": [target], "ack_wait_s": 2, "dry_run": True})
        self.assertEqual((code, p["ack_wait_s"]), (200, 2.0))
        # an AT root's ping: the node's SDK node info is its answer
        code, r = self.api.send_post({"action": "ping", "targets": [target], "mode": "unicast", "ack_wait_s": 2})
        self.assertEqual(code, 200)
        self.api.ctl.thread.join(10)
        row = self.api.send_get()[1]["job"]["rows"][0]
        if row["status"] == "ok":                    # the sim loses an answer now and then
            self.assertIsInstance(row["rtt_ms"], int)
            self.assertGreaterEqual(row["rtt_ms"], 0)
        else:
            self.assertEqual(row["status"], "no_ack")


if __name__ == "__main__":
    unittest.main()
