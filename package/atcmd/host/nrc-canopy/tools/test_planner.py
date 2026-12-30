"""P6: the Planner (canopy/planner.py, /api/planner): the models pinned to their numbers, the two FOTA references, the
recommended settings valid for the key table, input checks.

    python3 -m unittest discover tools
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import cfgkeys, planner  # noqa: E402


class PlannerTest(unittest.TestCase):
    def test_defaults(self):
        r = planner.plan({})
        o = r["outputs"]
        self.assertEqual(r["inputs"], planner.describe()["defaults"])
        self.assertEqual(o["chunks"], 1193)                       # 1193 x 1024 B, chunk 1031 B on air
        self.assertEqual(o["chunk_payload"], 1024)
        self.assertEqual(o["report_latency_ms"], 3 * 50)          # hop x W
        self.assertEqual(o["report_slots"]["slot_total_ms"], 200 * 50)
        self.assertEqual(o["report_slots"]["occupancy_pct"], round(100.0 * 10000 / 60000, 2))
        self.assertEqual(o["report_slots"]["spread_ms"], 10000)
        self.assertEqual(o["keepalive_s"], 60)                    # min(90, period 60)
        self.assertEqual(o["bss_max_idle_s"], 180)                # 3 x 60
        self.assertEqual(o["beacon_loss_ms"], 96000)              # 20 x 4194 ms = 83.9 s < 96 s
        self.assertEqual(o["tree_lost_s"], 300)                   # 2 x 96 + 3 x 30 = 282 -> at least 300
        self.assertEqual(o["rekey_s"], 10.0)                      # 200 x 50 ms

    def test_fota_references(self):
        # relay slots: (106 + 7) x 20 ms x 1.15 = 2599 ms a chunk, the field's measured value
        r = planner.plan({"relays": 106, "nodes": 200})
        self.assertEqual(r["outputs"]["fota"]["relay"]["ms_per_chunk"], 2599.0)
        self.assertAlmostEqual(r["outputs"]["fota"]["relay"]["ms_per_chunk"],
                               planner.REFERENCES["relay"]["ms_per_chunk"], delta=1.0)
        # level slots: (depth 2 + 1) x 50 ms x 1.15 = 172.5 ms a chunk; the bench measured 211 s / 1193 = 176.9
        r = planner.plan({"max_hop": 2, "slot_ms": 50})
        lv = r["outputs"]["fota"]["level"]
        self.assertEqual(lv["ms_per_chunk"], 172.5)
        self.assertEqual(lv["pass_s"], round(1193 * 172.5 / 1000, 1))
        self.assertEqual(lv["total_s"], round(2 * 1193 * 172.5 / 1000, 1))
        ref = planner.REFERENCES["level"]
        self.assertLess(abs(lv["pass_s"] - ref["pass_s"]) / ref["pass_s"], 0.05)
        self.assertEqual(r["outputs"]["fota_best"], "level")      # 30 relays: 851 ms a chunk
        self.assertEqual(planner.plan({"relays": 0, "max_hop": 8, "slot_ms": 100})["outputs"]["fota_best"], "relay")

    def test_long_beacons_and_deep_tree(self):
        o = planner.plan({"beacon_tu": 10000, "max_hop": 6, "report_s": 300})["outputs"]
        self.assertEqual(o["beacon_loss_ms"], 205000)             # 20 x 10.24 s = 204.8 s, up to the second
        self.assertEqual(o["tree_lost_s"], 590)                   # 2 x 205 + 6 x 30
        self.assertEqual(o["keepalive_s"], 90)
        self.assertEqual(o["bss_max_idle_s"], 270)

    def test_warnings(self):
        codes = lambda r: [w["code"] for w in r["warnings"]]    # noqa: E731
        r = planner.plan({"nodes": 1500, "report_s": 60, "slot_ms": 50})
        self.assertIn("PLAN_OCCUPANCY", codes(r))                  # 75 s of slots in a 60 s period
        self.assertIn("PLAN_SPREAD_CAP", codes(r))
        self.assertEqual(r["outputs"]["report_slots"]["spread_ms"], 60000)
        w = [x for x in r["warnings"] if x["code"] == "PLAN_OCCUPANCY"][0]
        self.assertEqual(w["period_s"], 150)                      # the period that brings it to 50 %
        self.assertIn("PLAN_RELAYS", codes(planner.plan({"nodes": 10, "relays": 11})))
        self.assertIn("PLAN_NO_RELAYS", codes(planner.plan({"relays": 0, "max_hop": 2})))
        self.assertIn("PLAN_TOO_MANY_CHUNKS", codes(planner.plan({"image_bytes": 2048 * 1024, "chunk_bytes": 1000})))
        self.assertEqual(codes(planner.plan({})), [])

    def test_recommend_is_valid(self):
        for inp in ({}, {"nodes": 2000, "max_hop": 8, "beacon_tu": 65535, "report_s": 65535},
                    {"nodes": 1, "max_hop": 1, "beacon_tu": 16, "report_s": 1, "slot_ms": 1}):
            rec = planner.plan(inp)["recommend"]
            # the root's keys go through Settings; a node's is refused there (no remote cfg), only its range checked
            mine = {k: v for k, v in rec.items() if not cfgkeys.node_key(cfgkeys.meta(k))}
            norm, errs = cfgkeys.validate(mine)
            self.assertEqual(errs, {}, (inp, rec))
            self.assertEqual(set(norm), set(mine))
            for k in set(rec) - set(mine):
                cfgkeys.coerce(cfgkeys.meta(k), rec[k])
                self.assertEqual(cfgkeys.validate({k: rec[k]})[1], {k: cfgkeys.NODE_KEY_ERROR})

    def test_input_checks(self):
        for bad, field in (({"nodes": 0}, "nodes"), ({"max_hop": 9}, "max_hop"), ({"slot_ms": "x"}, "slot_ms"),
                           ({"passes": 1.5}, "passes"), ({"nope": 1}, "nope"), ({"chunk_bytes": 7}, "chunk_bytes")):
            with self.assertRaises(planner.PlanError) as cm:
                planner.plan(bad)
            self.assertIn(field, cm.exception.errors)
        self.assertEqual(planner.clean({"nodes": "12", "relays": 3.0})["nodes"], 12)


class RecoveryTest(unittest.TestCase):
    """The recovery scenarios: steps in order, totals, the step that takes longest, the measured calibration."""

    def sc(self, r, key):
        return {s["key"]: s for s in r["scenarios"]}[key]

    def steps(self, sc):
        return {s["key"]: s for s in sc["steps"]}

    def test_defaults(self):
        r = planner.plan({})
        self.assertEqual([s["key"] for s in r["scenarios"]], list(planner.SCENARIOS))
        b = r["basis"]
        self.assertEqual((b["beacon_loss_s"], b["dwell_s"], b["find_s"], b["dac_wait_s"], b["spread_s"]),
                         (96.5, 8.59, 51.5, 16.5, 22.5))
        # first join: the root's SAE queue (its 160 children, 3 s each) - the relays' queues run alongside
        j = self.sc(r, "join")
        sae = self.steps(j)["sae"]
        self.assertEqual((sae["dur"], sae["params"]["root_s"], sae["params"]["relay_s"]), (160 * 3, 480, (2 + 10) * 3))
        self.assertEqual(j["total_s"], 5 + 51.5 + 16.5 + 480 + 22.5)
        self.assertEqual(j["tree_s"], j["total_s"] - 22.5)
        self.assertEqual((j["lo_s"], j["hi_s"]), (j["total_s"] - 16.5, j["total_s"] + 16.5))
        self.assertEqual((j["dominant"], j["dominant_drivers"]), ("sae", ["root_kids", "relay_kids_max", "sae_s"]))
        m = planner.MEASURED["join_field"]
        self.assertTrue(m["lo"] <= j["total_s"] <= m["hi"])                # the field's ~10 min for 200
        # power back: the first hop's FC rejoin, a few s a further hop (the relays' SoftAPs come back on their own)
        pw = self.sc(r, "power")
        self.assertEqual(pw["total_s"], round(5 + 3.6 + 18 + 2 * 3 + 22.5, 1))
        self.assertEqual(pw["tree_s"], round(5 + 3.6 + 18 + 2 * 3, 1))
        m = planner.MEASURED["fc_tree_back"]
        self.assertTrue(m["lo"] - 3 <= pw["tree_s"] <= m["hi"] + 3)
        self.assertEqual(pw["dominant"], "fc_hops")
        self.assertIn("power_field", pw["measured"])
        # root reset (off 0): back before the beacon loss, the nodes kept
        rt = self.sc(r, "root")
        self.assertEqual((rt["cond"], [s["key"] for s in rt["steps"]]), ("kept", ["root_boot", "link_check", "report"]))
        self.assertEqual(rt["off_s"], 0)
        # relays off 120 s: past the children's beacon loss, not past the root's idle expiry (905 s)
        rl = self.sc(r, "relay")
        st = self.steps(rl)
        self.assertEqual(rl["cond"], "detached")
        self.assertIn("relay_rejoin", st)
        self.assertTrue(st["beacon_loss"]["side"] and st["relay_off"]["cause"])
        self.assertEqual(st["child_hops"]["start"], 125 + 18 + 16.5)
        self.assertEqual(rl["off_s"], 120)
        self.assertEqual(rl["after_back_s"], round(rl["total_s"] - 120, 1))
        self.assertNotEqual(rl["dominant"], "relay_off")         # the time off is no setting
        # tree lost: beacon loss + tree_lost_s + the round + one search + SAE + report
        lo = self.sc(r, "lost")
        self.assertEqual(lo["dominant"], "tree_lost_wait")
        self.assertEqual(self.steps(lo)["tree_lost_wait"]["start"], 96.5)

    def test_cases(self):
        r = planner.plan({"outage_s": 200})
        rt = self.sc(r, "root")
        st = self.steps(rt)
        self.assertEqual(rt["cond"], "detached")
        self.assertEqual(st["dac_wait"]["start"], 205)            # the later of the root back and the beacon loss
        self.assertEqual(rt["total_s"], 205 + 16.5 + 3 * 18 + 22.5)
        r = planner.plan({"relay_outage_s": 1000})
        self.assertIn("relay_sae", self.steps(self.sc(r, "relay")))  # past the parent's idle expiry: SAE again
        r = planner.plan({"relay_outage_s": 30})
        self.assertEqual(self.sc(r, "relay")["cond"], "kept")
        r = planner.plan({"dac": 0})
        self.assertNotIn("dac_wait", self.steps(self.sc(r, "join")))
        self.assertEqual(self.sc(r, "join")["lo_s"], self.sc(r, "join")["hi_s"])
        r = planner.plan({"tree_lost_s": 0})
        self.assertEqual(self.sc(r, "lost")["cond"], "off")
        r = planner.plan({"nodes": 10, "sae_s": 20})
        self.assertEqual(self.steps(self.sc(r, "join"))["sae"]["params"]["rate"], 3.0)
        self.assertEqual(r["inputs"]["root_kids"], 10)                      # no more than the nodes
        # the field's tree (200 nodes, 158 the root's, hop 2): the root's queue; a deep relay chain wins over it
        j = self.sc(planner.plan({"nodes": 200, "max_hop": 2, "root_kids": 158, "relay_kids_max": 12}), "join")
        self.assertEqual(self.steps(j)["sae"]["dur"], 158 * 3)
        j = self.sc(planner.plan({"nodes": 200, "max_hop": 4, "root_kids": 20, "relay_kids_max": 60}), "join")
        self.assertEqual(self.steps(j)["sae"]["dur"], (3 + 60) * 3)
        with self.assertRaises(planner.PlanError) as cm:
            planner.plan({"dac": 2, "sae_s": 0})
        self.assertEqual(set(cm.exception.errors), {"dac", "sae_s"})
        self.assertEqual(planner.clean({"dac": False})["dac"], 0)

    def test_measured_table(self):
        d = planner.describe()
        self.assertEqual(set(d["measured"]), set(planner.MEASURED_ORDER))
        for k, m in planner.MEASURED.items():
            self.assertTrue(m["src"] and m["lo"] <= m["hi"], k)
        for sc, keys in planner.MEASURED_FOR.items():
            self.assertIn(sc, planner.SCENARIOS)
            self.assertTrue(set(keys) <= set(planner.MEASURED))


class PlannerApiTest(unittest.TestCase):
    def test_api(self):
        import tempfile
        import shutil
        from canopy import paths
        tmp = tempfile.mkdtemp(prefix="canopy-test-")
        try:
            paths.configure(tmp)
            from canopy.api import Api
            from canopy.model import Canopy
            api = Api(Canopy(period=15.0, record=False))
            code, d = api.planner_get()
            self.assertEqual((code, [i["key"] for i in d["inputs"]][:2]), (200, ["nodes", "max_hop"]))
            code, d = api.planner_post({"inputs": {"nodes": 50}})
            self.assertEqual((code, d["inputs"]["nodes"]), (200, 50))
            code, d = api.planner_post({"nodes": -1})
            self.assertEqual((code, d["code"], list(d["errors"])), (400, "INVALID", ["nodes"]))
        finally:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
