"""The Planner's timeline (canopy/plantime.py): each formula pinned to the firmware's numbers, the three cases, and the
timing inputs in POST /api/planner (canopy/planner.py).

    python3 -m unittest discover tools
"""
import os
import sys
import unittest

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, TOP)

from canopy import cfgkeys, planner, plantime  # noqa: E402


class FormulaTest(unittest.TestCase):
    def test_beacon_loss(self):
        # BI 4096 TU = 4195 ms, the longest period BI + (BI - 1) = 8388 ms; 96 s -> 23 beacons
        self.assertEqual(plantime.beacon_loss(4096, 4096, 65535, 96000),
                         {"beacons": 23, "ms": 23 * 4195, "bi_ms": 4195, "period_max_ms": 8388})
        # no floor of its own: 4 of the longest periods (8 beacons) beats the 3 s / 6 beacon floors
        self.assertEqual(plantime.beacon_loss(4096, 4096, 65535, 0)["beacons"], 8)
        # no stretch: 4 periods = 4 beacons, the 6-beacon floor wins
        self.assertEqual(plantime.beacon_loss(4096, 0, 0, 0)["beacons"], 6)
        # a relay BI longer than the tree's: its period counts
        self.assertEqual(plantime.beacon_loss(1000, 8000, 0, 0)["period_max_ms"], plantime.bi_ms(8000))
        self.assertEqual(plantime.beacon_loss(16, 16, 0, 600000)["beacons"], 255)          # a u8

    def test_keepalive(self):
        self.assertEqual(plantime.keepalive_s(300, 90), 90.0)
        self.assertEqual(plantime.keepalive_s(300, 0), 305.7)               # 300 x 1.024 s - 1.5 s
        self.assertEqual(plantime.keepalive_s(1, 0), 0.7)                   # under 1.5 s: 300 ms early
        self.assertIsNone(plantime.keepalive_s(0, 90))

    def test_idle_expiry_and_table(self):
        self.assertEqual(plantime.idle_expiry_s(300, 3), 905)
        self.assertEqual(plantime.idle_expiry_s(120, 3), 365)
        self.assertEqual(plantime.idle_expiry_s(300, 1), 305)
        self.assertIsNone(plantime.idle_expiry_s(0, 3))
        self.assertEqual(plantime.table_age_s(300, 3, 600), 1800)          # docs/atcmd_wsio.md: 2 x 900 s
        self.assertEqual(plantime.table_age_s(0, 3, 600), 1260)            # at least 2.1 x heartbeat
        self.assertEqual(plantime.table_age_s(100, 1, 600), 1260)

    def test_acked(self):
        self.assertEqual(plantime.acked_resends(100), [10, 30, 70])
        r = plantime.acked_resends(4000)
        self.assertEqual(r[:7], [10, 30, 70, 150, 310, 630, 1230])        # doubling, then 600 s apart
        self.assertEqual(r[7] - r[6], 600)
        self.assertEqual(plantime.acked_dead_s(3), (70.0, 60.0, 84.0))      # 10 + 20 + 40, +-20 %; 60 s floor
        self.assertEqual(plantime.acked_dead_s(1), (60.0, 60.0, 60.0))
        self.assertEqual(plantime.acked_dead_s(5), (310.0, 248.0, 372.0))
        self.assertIsNone(plantime.acked_dead_s(0))


class TimelineTest(unittest.TestCase):
    def lane(self, r, lane):
        return {e["key"]: e for e in r["timing"]["events"] if e["lane"] == lane}

    def test_short_outage_kept(self):
        r = planner.plan({"outage_s": 60})
        d = r["timing"]["derived"]
        self.assertEqual((d["root_up_s"], d["beacon_loss_s"], d["nodes_kept"], d["worst_report_s"]),
                         (65, 96.5, True, None))
        ev = self.lane(r, "restart")
        self.assertIn("route_refresh", ev)
        self.assertNotIn("rejoin", ev)
        self.assertNotIn("dead", ev)                    # 70 s: the root is back at 65 s
        self.assertEqual(ev["resends"]["times"], [10, 30])
        self.assertTrue(ev["root_up"]["est"])

    def test_long_outage(self):
        r = planner.plan({"outage_s": 300, "max_hop": 3, "rejoin_s": 18, "report_spread_ms": 10000})
        d = r["timing"]["derived"]
        self.assertFalse(d["nodes_kept"])
        self.assertEqual(d["worst_report_s"], 305 + 3 * 18 + 12.5)
        rej = [e for e in r["timing"]["events"] if e["key"] == "rejoin"]
        self.assertEqual([(e["hop"], e["t"]) for e in rej], [(1, 323), (2, 341), (3, 359)])
        ev = self.lane(r, "restart")
        self.assertEqual((ev["dead"]["t"], ev["dead"]["cond"]), (70, "associated"))   # before the beacon loss
        self.assertNotIn("tree_lost", ev)               # 96.5 + 300 s is after the rejoin
        r = planner.plan({"outage_s": 600})
        self.assertEqual(self.lane(r, "restart")["tree_lost"]["t"], 396.5)

    def test_loss_and_silent(self):
        r = planner.plan({})
        loss, silent = self.lane(r, "loss"), self.lane(r, "silent")
        self.assertEqual((loss["beacon_loss"]["t"], loss["tree_lost"]["t"]), (96.5, 396.5))
        self.assertEqual((silent["expire_relay"]["t"], silent["expire_root"]["t"], silent["table_age"]["t"]),
                         (365, 905, 1800))
        r = planner.plan({"tree_lost_s": 0, "root_idle_s": 0})
        self.assertNotIn("tree_lost", self.lane(r, "loss"))
        self.assertNotIn("expire_root", self.lane(r, "silent"))
        self.assertIsNone(r["timing"]["derived"]["keepalive_root_s"])

    def test_dead_off(self):
        r = planner.plan({"outage_s": 300, "dead_copies": 0})
        self.assertNotIn("dead", self.lane(r, "restart"))
        self.assertIsNone(r["timing"]["derived"]["dead_s"])


class InputsTest(unittest.TestCase):
    def test_describe(self):
        d = planner.describe()
        ins = {i["key"]: i for i in d["inputs"]}
        for k in plantime.TIMING_ORDER:
            self.assertIn(k, ins)
            self.assertEqual(d["defaults"][k], ins[k]["default"])
        # a settings key's default is its table's; a node's is marked as such
        for k in ("report_spread_ms", "keep_alive_max_s", "beacon_loss_min_ms", "tree_lost_s", "bss_max_idle_relay_s",
                  "relay_beacon_interval_tu"):
            self.assertEqual(ins[k]["default"], cfgkeys.meta(k)["default"], k)
            self.assertEqual((ins[k]["scope"], ins[k]["group"]), ("node", "node"))
        self.assertTrue(ins["root_boot_s"]["estimate"] and ins["rejoin_s"]["estimate"])
        self.assertEqual(ins["root_idle_s"]["group"], "root")
        self.assertEqual(d["groups"], ["tree", "recovery", "scenario", "root", "node", "fota"])
        self.assertEqual(planner.plan({})["inputs"], d["defaults"])
        self.assertEqual(ins["outage_s"]["default"], 0)          # the root-only case: a reset

    def test_bad_timing_input(self):
        with self.assertRaises(planner.PlanError) as cm:
            planner.plan({"outage_s": -1, "tree_lost_s": "x"})
        self.assertEqual(set(cm.exception.errors), {"outage_s", "tree_lost_s"})


if __name__ == "__main__":
    unittest.main()
