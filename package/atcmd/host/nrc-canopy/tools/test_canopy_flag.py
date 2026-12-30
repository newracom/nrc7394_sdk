"""P4: the Canopy flag (model.canopy_flag, labels canopy_override) and what monitor-only nodes are kept out of: the
targets and sends (rows "skipped").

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


class CanopyFlagTest(unittest.TestCase):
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

    def rep(self, i, hop=1, par=None, relay=False, **extra):
        d = {"t": "rep", "mac": mac(i), "hop": hop, "bssid": ap(par) if par else ROOT_AP, "rssi": -60,
             "macs": "%s|%s|%s" % (mac(i), ap(i) if relay else "00:00:00:00:00:00", mac(i))}
        d.update(extra)
        self.c.ingest_event(d)

    def nodes(self):
        return self.c.snapshot()["nodes"]

    def test_rule_order(self):
        from canopy.model import canopy_flag
        self.assertEqual(canopy_flag(None, None, True), (True, "report"))
        self.assertEqual(canopy_flag(None, None, False), (None, None))
        self.assertEqual(canopy_flag(None, False, True), (False, "override"))
        self.assertEqual(canopy_flag(0, True, True), (False, "fw"))          # the firmware's flag wins
        self.assertEqual(canopy_flag("1", False, False), (True, "fw"))
        self.assertEqual(canopy_flag("maybe", None, True), (True, "report"))

    def test_snapshot(self):
        self.rep(1, relay=True)
        self.rep(2, hop=2, par=1, canopy=0)                                 # a report carrying the FW flag
        self.c.ingest_event({"t": "tree", "mac": mac(3), "hop": 2, "bssid": ap(1), "rssi": -70})
        self.c.ingest_event({"t": "tree", "mac": mac(4), "hop": 2, "bssid": ap(1), "rssi": -70, "canopy": 0})
        n = self.nodes()
        self.assertEqual((n[mac(1)]["canopy"], n[mac(1)]["canopy_from"], n[mac(1)]["monitor_only"]), (True, "report", False))
        self.assertEqual((n[mac(2)]["canopy"], n[mac(2)]["canopy_from"]), (False, "fw"))
        self.assertEqual((n[mac(3)]["status"], n[mac(3)]["canopy"]), ("online", None))     # table only: listed = online, Canopy flag unknown
        self.assertEqual((n[mac(4)]["canopy"], n[mac(4)]["monitor_only"]), (False, True))
        code, out = self.api.label_post(mac(3), {"canopy_override": False})
        self.assertEqual(code, 200)
        n = self.nodes()
        self.assertEqual((n[mac(3)]["canopy"], n[mac(3)]["canopy_from"], n[mac(3)]["monitor_only"]),
                         (False, "override", True))
        self.assertEqual(self.c.snapshot()["summary"]["counts"]["monitor_only"], 3)
        # a label edit without the field keeps the override; null clears it (and an empty record goes)
        self.api.label_post(mac(3), {"label": "x"})
        self.assertFalse(self.nodes()[mac(3)]["canopy"] is None)
        self.assertEqual(self.api.label_post(mac(3), {"label": "", "canopy_override": None})[1]["result"], "removed")
        self.assertIsNone(self.nodes()[mac(3)]["canopy"])
        self.assertEqual(self.api.label_post(mac(3), {"canopy_override": "perhaps"})[1]["code"], "INVALID")

    def test_sdk_info_caps(self):
        """The SDK node info every firmware answers is no evidence of Canopy by itself (an older node: unknown);
        its caps decide when present, over an application's report."""
        self.rep(5, src="sdk", via="sdk")                                   # an older firmware: no caps
        self.rep(6, src="sdk", via="sdk", canopy=False, fota_rx=False)      # built without the Canopy module
        self.rep(7, src="sdk", via="sdk", canopy=True, fota_rx=False)       # the module, no FOTA receiver
        self.rep(8)                                                         # an application's report
        self.rep(8, src="sdk", via="sdk", canopy=False)
        n = self.nodes()
        self.assertEqual((n[mac(5)]["canopy"], n[mac(5)]["monitor_only"]), (None, False))
        self.assertEqual((n[mac(6)]["canopy"], n[mac(6)]["canopy_from"], n[mac(6)]["monitor_only"]),
                         (False, "fw", True))
        self.assertEqual((n[mac(7)]["canopy"], n[mac(7)]["ext"]["fota_rx"]), (True, False))
        self.assertEqual((n[mac(8)]["canopy"], n[mac(8)]["canopy_from"]), (False, "fw"))

    def test_flag_follows_the_running_image(self):
        """An identity answer without caps (an older image after a FOTA / reflash) clears the flag an earlier image
        left (bench 11-05: a Canopy-OFF node reflashed to an older image stayed monitor-only until a restart)."""
        self.rep(9, src="sdk", via="sdk", canopy=False, fota_rx=False)
        self.assertTrue(self.nodes()[mac(9)]["monitor_only"])
        self.rep(9, src="sdk", via="sdk", canopy=None, fota_rx=None)
        n = self.nodes()[mac(9)]
        self.assertEqual((n["canopy"], n["monitor_only"]), (None, False))

    def test_labels_csv(self):
        from canopy.labels import Labels
        l = self.c.labels
        l.set(mac(1), "a", [], "", False)
        l.set(mac(2), "b")
        text = l.export_csv()
        self.assertIn("mac,label,groups,note,canopy", text)
        self.assertIn("%s,a,,,no" % mac(1), text)
        other = Labels(os.path.join(self.tmp, "o.json"))
        other.import_csv(text)
        self.assertIs(other.get(mac(1))["canopy_override"], False)
        # a 4-column row keeps the override; an empty 5th column clears it
        other.import_csv("%s,a2,,\n" % mac(1))
        self.assertIs(other.get(mac(1))["canopy_override"], False)
        other.import_csv("%s,a2,,,\n" % mac(1))
        self.assertNotIn("canopy_override", other.get(mac(1)))
        self.assertTrue(other.import_csv("%s,a,,,sometimes\n" % mac(1))["errors"])

    def test_targets_and_send_skip_monitor_only(self):
        from canopy.sources.atsim import AtSimSource
        from canopy.targets import resolve
        sim = AtSimSource(self.c, {"sim_nodes": 2, "seed": 1})
        self.c.source = sim                    # its dialect and caps, not started: no tree of its own
        self.rep(1)
        self.rep(2)
        self.c.labels.set(mac(2), canopy_override=False)
        tg = resolve(self.c, "all")
        self.assertEqual(tg["macs"], [mac(1)])
        self.assertEqual(tg["skipped"], [{"mac": mac(2), "reason": "monitor_only"}])
        self.assertEqual(resolve(self.c, {"kind": "all", "include_monitor_only": True})["count"], 2)
        code, p = self.api.send_post({"action": "ping", "targets": [mac(1), mac(2)], "mode": "unicast", "dry_run": True})
        self.assertEqual((code, p["targets"]["count"], p["targets"]["skipped"][0]["mac"]), (200, 1, mac(2)))
        code, p = self.api.send_post({"action": "ping", "targets": [mac(2)], "dry_run": True})
        self.assertEqual((code, p["code"]), (400, "NO_TARGET"))
        from canopy import control
        control.ACK_WAIT_S = 0.3
        try:
            code, r = self.api.send_post({"action": "ping", "targets": [mac(1), mac(2)], "mode": "unicast"})
            self.assertEqual(code, 200)
            self.api.ctl.thread.join(20)
        finally:
            control.ACK_WAIT_S = 10.0
        rows = {x["mac"]: x for x in self.api.send_get()[1]["job"]["rows"]}
        self.assertEqual((rows[mac(2)]["status"], rows[mac(2)]["detail"]), ("skipped", "monitor_only"))


if __name__ == "__main__":
    unittest.main()
