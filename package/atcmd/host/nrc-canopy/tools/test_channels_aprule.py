"""Settings -> Root AP's channel list (canopy/data/s1g_channels.json from the firmware's umac/umac_s1g_channel.c,
tools/gen_channels.py) and Settings -> Relay MAC (canopy/aprule.py: a relay's SoftAP MAC -> its STA MAC, applied
where the tree resolves a parent).

    python3 -m unittest discover tools
"""
import json
import os
import shutil
import sys
import tempfile
import unittest

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, TOP)
sys.path.insert(0, os.path.join(TOP, "tools"))

from canopy import aprule, paths, rootap  # noqa: E402

FW_SRC = os.path.normpath(os.path.join(TOP, "..", "..", "..", "..", ".."))
ROOT = "1c:e8:9e:cd:4e:67"          # the root's SoftAP; 4e:68 its other vif
RELAY = "1c:e8:9e:cd:cf:75"         # a relay's STA; its SoftAP cf:74
RELAY_AP = "1c:e8:9e:cd:cf:74"
CHILD = "1c:e8:9e:aa:00:01"
ORPHAN = "1c:e8:9e:aa:00:02"        # reports d3:6c, and no d3:6d node is known


class ChannelPlanTest(unittest.TestCase):
    def test_plan(self):
        doc = rootap.channel_plan()
        ccs = [c["cc"] for c in doc["countries"]]
        for cc in ("US", "JP", "K1", "K2", "EU", "NZ", "AU", "TW", "SG"):
            self.assertIn(cc, ccs)
        for dead in ("CN", "T8", "S8", "S9", "T9"):            # deprecated: an empty table
            self.assertNotIn(dead, ccs)
        us = {c["freq"]: c for c in rootap.country_channels("US")}
        self.assertEqual((us["918.0@4"]["ch"], us["918.0@4"]["bw"], us["918.0@4"]["op"]), (32, 4, 3))
        self.assertEqual((us["902.5@1"]["ch"], us["903.0@2"]["ch"]), (1, 2))
        self.assertTrue(us["906.0@2"].get("ext"))               # op class 35
        self.assertFalse(us["906.0@4"].get("ext"))
        self.assertEqual(len(us), 63)
        k2 = [c["freq"] for c in rootap.country_channels("KR")]  # KR is K2
        self.assertEqual(k2, [c["freq"] for c in rootap.country_channels("K2")])
        self.assertNotIn("931.5@1", k2)                         # wifi_api_get_supported_channels() leaves it out
        self.assertIn("927.0@2", k2)
        self.assertIsNone(rootap.country_channels("ZZ"))

    def test_check_channel(self):
        self.assertIsNone(rootap.check_channel("US", "918.0@4"))
        self.assertIn("not a channel of US", rootap.check_channel("US", "918.0@1"))
        self.assertIn("not a channel of EU", rootap.check_channel("EU", "918.0@4"))
        self.assertIsNone(rootap.check_channel("ZZ", "918.0@4"))         # a country the plan does not know

    @unittest.skipUnless(os.path.isfile(os.path.join(FW_SRC, "umac", "umac_s1g_channel.c")), "no firmware tree")
    def test_generated_from_this_tree(self):
        import gen_channels
        self.assertEqual(gen_channels.build(FW_SRC), rootap.channel_plan()["countries"])


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.model import Canopy
        self.c = Canopy(period=60.0, record=False)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def api(self, root=None):
        from canopy.api import Api
        return Api(self.c, {"interface": {}, "root": root or {"country": "US", "freq": "918.0@4", "ssid": "t",
                                                             "security": "open"}})


class RootApChannelTest(Base):
    def test_post_checks_the_channel(self):
        api = self.api()
        code, out = api.root_settings_post({"changes": {"freq": "918.0@1"}, "dry_run": True})
        self.assertEqual((code, list(out["errors"])), (400, ["freq"]))
        self.assertEqual(api.root_settings_post({"changes": {"freq": "924.0@2"}, "dry_run": True})[0], 200)
        # a country of another plan: the frequency in force (the config's 918.0@4) is not one of its channels
        code, out = api.root_settings_post({"changes": {"country": "EU"}, "dry_run": True})
        self.assertEqual((code, list(out["errors"])), (400, ["freq"]))
        self.assertEqual(api.root_settings_post({"changes": {"country": "EU", "freq": "866.0@2"},
                                                 "dry_run": True})[0], 200)
        self.assertEqual(api.root_settings_post({"changes": {"country": "kr", "freq": "927.0@2"},
                                                 "dry_run": True})[1]["plan"][0]["value"], "K2")
        self.assertEqual(api.root_channels()[1]["aliases"], {"KR": "K2"})

    def test_custom_value_kept(self):
        # a frequency from before the plan (the config's), sent back unchanged: not refused
        api = self.api({"country": "US", "freq": "918.5@4", "ssid": "t", "security": "open"})
        self.assertEqual(api.root_settings_post({"changes": {"freq": "918.5@4"}, "dry_run": True})[0], 200)
        self.assertEqual(api.root_settings_post({"changes": {"freq": "918.5@2"}, "dry_run": True})[0], 400)


class RuleFormsTest(unittest.TestCase):
    def test_forms(self):
        off = {"kind": "offset", "value": 1}
        self.assertEqual(aprule.sta_of(off, RELAY_AP), RELAY)
        self.assertEqual(aprule.sta_of(off, "1c:e8:9e:cd:d3:6c"), "1c:e8:9e:cd:d3:6d")
        self.assertEqual(aprule.sta_of(off, "1c:e8:9e:cd:cf:ff"), "1c:e8:9e:cd:cf:00")   # the last byte wraps
        self.assertEqual(aprule.sta_of({"kind": "offset", "value": -1}, RELAY), RELAY_AP)
        xor = {"kind": "xor", "value": 1}
        self.assertEqual(aprule.sta_of(xor, RELAY_AP), RELAY)
        self.assertEqual(aprule.sta_of(xor, RELAY), RELAY_AP)
        la = {"kind": "la", "value": None}
        self.assertEqual(aprule.sta_of(la, "8a:57:1d:f1:e0:f1"), "88:57:1d:f1:e0:f1")
        self.assertIsNone(aprule.sta_of(la, "88:57:1d:f1:e0:f1"))   # no LA bit: no STA behind it
        self.assertIsNone(aprule.sta_of({"kind": "none", "value": None}, RELAY_AP))
        self.assertIsNone(aprule.sta_of(off, "not a mac"))

    def test_validate(self):
        self.assertEqual(aprule.validate({"kind": "offset", "value": "+1"}), {"kind": "offset", "value": 1})
        self.assertEqual(aprule.validate({"kind": "XOR", "value": "0x01"}), {"kind": "xor", "value": 1})
        self.assertEqual(aprule.validate({"kind": "la", "value": 9}), {"kind": "la", "value": None})
        for bad in ({"kind": "offset", "value": 0}, {"kind": "offset", "value": 200}, {"kind": "xor", "value": 0},
                    {"kind": "xor", "value": "x"}, {"kind": "nope"}, "offset", {"kind": "offset", "value": True}):
            with self.assertRaises(aprule.RuleError):
                aprule.validate(bad)
        self.assertEqual(aprule.describe(aprule.DEFAULT), "STA = SoftAP +1 (last octet)")


class TreeMergeTest(Base):
    def feed(self):
        c = self.c
        c.root_bssid = ROOT
        for mac, hop, bssid in ((RELAY, 1, ROOT), (CHILD, 2, RELAY_AP), (ORPHAN, 2, "1c:e8:9e:cd:d3:6c"),
                                ("1c:e8:9e:cd:4e:69", 1, ROOT)):
            c.ingest('@C {"t":"rep","mac":"%s","hop":%d,"bssid":"%s","rssi":-50}' % (mac, hop, bssid))

    def test_default_offset_merges_known_only(self):
        self.feed()
        snap = self.c.snapshot()
        n = snap["nodes"]
        self.assertEqual(n[CHILD]["parent"], RELAY)                     # under the relay, not "? cf:74"
        self.assertIn(CHILD, n[RELAY]["children"])
        self.assertEqual((n[RELAY]["macs"]["ap"], n[RELAY]["ap_from"]), (RELAY_AP, "rule"))
        self.assertNotIn("ph:" + RELAY_AP, n)
        # the mapped STA (d3:6d) is no node here: the placeholder stays, it says what the rule named
        self.assertEqual(n[ORPHAN]["parent"], "ph:1c:e8:9e:cd:d3:6c")
        self.assertEqual(n["ph:1c:e8:9e:cd:d3:6c"]["rule_sta"], "1c:e8:9e:cd:d3:6d")
        self.assertEqual(snap["ap_rule"]["merged"], [RELAY_AP])

    def test_root_not_merged(self):
        self.feed()
        # a node whose MAC is the root's SoftAP + 1 (4e:68): hop-1 nodes stay under the root placeholder
        self.c.ingest('@C {"t":"rep","mac":"1c:e8:9e:cd:4e:68","hop":2,"bssid":"%s","rssi":-50}' % RELAY_AP)
        n = self.c.snapshot()["nodes"]
        self.assertEqual(n[RELAY]["parent"], "ph:" + ROOT)
        self.assertTrue(n["ph:" + ROOT]["is_root"])
        self.assertNotEqual(n["1c:e8:9e:cd:4e:69"]["parent"], "1c:e8:9e:cd:4e:68")
        # a non-hop-1 report naming the root's SoftAP is not mapped either
        self.c.ingest('@C {"t":"rep","mac":"1c:e8:9e:aa:00:03","bssid":"%s","rssi":-50}' % ROOT)
        self.assertEqual(self.c.snapshot()["nodes"]["1c:e8:9e:aa:00:03"]["parent"], "ph:" + ROOT)

    def test_other_forms_and_none(self):
        self.feed()
        self.c.ap_rule = {"kind": "xor", "value": 1}
        self.assertEqual(self.c.snapshot()["nodes"][CHILD]["parent"], RELAY)
        self.c.ap_rule = {"kind": "none", "value": None}
        n = self.c.snapshot()["nodes"]
        self.assertEqual(n[CHILD]["parent"], "ph:" + RELAY_AP)
        self.assertIsNone(n[RELAY]["macs"]["ap"])
        self.c.ap_rule = {"kind": "la", "value": None}
        self.c.ingest('@C {"t":"rep","mac":"88:57:1d:f1:e0:f1","hop":1,"bssid":"%s","rssi":-50}' % ROOT)
        self.c.ingest('@C {"t":"rep","mac":"88:57:1d:f1:e0:99","hop":2,"bssid":"8a:57:1d:f1:e0:f1","rssi":-50}')
        self.assertEqual(self.c.snapshot()["nodes"]["88:57:1d:f1:e0:99"]["parent"], "88:57:1d:f1:e0:f1")

    def test_report_ap_wins_and_no_self_parent(self):
        self.feed()
        # a node that reports its own SoftAP: that, not the rule
        self.c.ingest('@C {"t":"rep","mac":"1c:e8:9e:aa:00:04","hop":1,"bssid":"%s","rssi":-50,'
                      '"macs":"1c:e8:9e:aa:00:04|%s"}' % (ROOT, RELAY_AP))
        self.assertEqual(self.c.snapshot()["nodes"][CHILD]["parent"], "1c:e8:9e:aa:00:04")
        # a node is never its own parent by the rule (bssid + 1 = itself)
        self.c.ingest('@C {"t":"rep","mac":"1c:e8:9e:bb:00:02","hop":2,"bssid":"1c:e8:9e:bb:00:01","rssi":-50}')
        self.assertEqual(self.c.snapshot()["nodes"]["1c:e8:9e:bb:00:02"]["parent"], "ph:1c:e8:9e:bb:00:01")


class ApRuleApiTest(Base):
    def test_get_preview_save_reload_reset(self):
        TreeMergeTest.feed(self)
        api = self.api()
        code, d = api.aprule_get()
        self.assertEqual((d["rule"], d["saved"], [m["sta"] for m in d["merged"]]), (aprule.DEFAULT, False, [RELAY]))
        self.assertEqual([m["ap"] for m in d["unknown"]], ["1c:e8:9e:cd:d3:6c"])
        # the preview of another rule changes nothing
        code, p = api.aprule_post({"rule": {"kind": "none"}, "dry_run": True})
        self.assertEqual((code, p["merged"], len(p["unknown"])), (200, [], 2))
        self.assertEqual(self.c.ap_rule, aprule.DEFAULT)
        self.assertFalse(os.path.exists(paths.AP_RULE_FILE))
        self.assertEqual(api.aprule_post({"rule": {"kind": "offset", "value": 0}})[1]["code"], "INVALID")
        code, out = api.aprule_post({"rule": {"kind": "xor", "value": "0x01"}})
        self.assertEqual((code, self.c.ap_rule), (200, {"kind": "xor", "value": 1}))
        with open(paths.AP_RULE_FILE, encoding="utf-8") as f:
            self.assertEqual(json.load(f)["rule"], {"kind": "xor", "value": 1})
        from canopy.model import Canopy
        self.assertEqual(Canopy(period=60.0, record=False).ap_rule, {"kind": "xor", "value": 1})   # a restart
        code, out = api.aprule_post({"reset": True})
        self.assertEqual((code, self.c.ap_rule, os.path.exists(paths.AP_RULE_FILE)), (200, aprule.DEFAULT, False))

    def test_role_and_audit(self):
        from canopy import audit, auth
        self.assertEqual(auth.need("POST", "/api/aprule", lambda: {"rule": {}, "dry_run": True}), "operator")
        self.assertEqual(auth.need("POST", "/api/aprule", lambda: {"rule": {}}), "admin")
        self.assertEqual(audit.action_of("POST", "/api/aprule", {"rule": {"kind": "la"}}), ("aprule.set", "la"))

    def test_damaged_file(self):
        with open(paths.AP_RULE_FILE, "w") as f:
            f.write('{"rule": {"kind": "bogus"}}')
        r, saved = aprule.load()
        self.assertEqual((r, saved), (aprule.DEFAULT, False))


if __name__ == "__main__":
    unittest.main()
