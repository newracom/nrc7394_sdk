"""The tree map draws the nodes the root's latest node table read lists (canopy/model.py snapshot(): in_table,
summary.unlisted): the root's table holds the nodes whose word reached it since its boot; a node Canopy remembers
but the table no longer lists (a root reboot, a node powered off) stays in `nodes` and is counted offline, not drawn.

    python3 -m unittest discover tools
"""
import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import paths  # noqa: E402

ROOT_AP = "02:ca:00:00:00:01"


def sta(i):
    return "02:ca:10:00:00:%02x" % i


def ap(i):
    return "02:ca:20:00:00:%02x" % i


# A, B under the root, C under A (a relay), D under C
ROWS = [(sta(1), 1, ROOT_AP), (sta(2), 1, ROOT_AP), (sta(3), 2, ap(1)), (sta(4), 3, ap(3))]


class Src(object):
    """The current source, as far as the model asks."""

    def start(self):
        pass

    def stop(self):
        pass


class TreeTableTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.model import Canopy
        self.c = Canopy(period=60.0, record=False)
        self.c.ap_hint.update({sta(1): ap(1), sta(3): ap(3)})
        self.src = Src()
        self.c.source = self.src

    def tearDown(self):
        self.c.source = None
        shutil.rmtree(self.tmp, ignore_errors=True)

    def read(self, ts, rows, truncated=False, src=None):
        """One AT+WSIOTREE? read: its rows as the AT adapters parse them, then the read's set."""
        from canopy.adapters.wsio_app import parse_at_urc
        for mac, hop, par in rows:
            ev = parse_at_urc('+WSIOTREE:"%s",%d,"%s",1200,-60,0' % (mac.upper(), hop, par.upper()))[0]
            self.c.ingest_event(ev, ts=ts)
        self.c.note_table_read(self.src if src is None else src, [r[0] for r in rows], truncated, ts=ts)

    @staticmethod
    def drawn(snap):
        out = []

        def walk(t):
            for ch in t.get("children", []):
                out.append(ch["mac"])
                walk(ch)
        walk(snap["tree"])
        return out

    def test_only_listed_nodes_are_drawn(self):
        t0 = 1000.0
        self.read(t0, ROWS)
        snap = self.c.snapshot(now=t0 + 1)
        self.assertEqual(sorted(m for m in self.drawn(snap) if not m.startswith("ph:")), sorted(r[0] for r in ROWS))
        self.assertEqual(snap["summary"]["unlisted"], [])
        self.assertEqual(snap["table"]["rows"], 4)
        self.assertTrue(all(snap["nodes"][r[0]]["in_table"] for r in ROWS))
        # a node of its own word (a report) the table does not list: remembered, not drawn
        self.c.ingest_event({"t": "rep", "mac": sta(9), "hop": 1, "bssid": ROOT_AP, "rssi": -50}, ts=t0 + 2)
        # the root rebooted: its table lists A and C (whose reports came in) - B and D are offline now
        self.read(t0 + 20, [ROWS[0], ROWS[2]])
        snap = self.c.snapshot(now=t0 + 21)
        drawn = self.drawn(snap)
        self.assertEqual(sorted(m for m in drawn if not m.startswith("ph:")), [sta(1), sta(3)])
        self.assertEqual(snap["summary"]["unlisted"], sorted([sta(2), sta(4), sta(9)]))
        self.assertEqual(snap["summary"]["counts"]["unlisted"], 3)
        for m in (sta(2), sta(4), sta(9)):
            self.assertIs(snap["nodes"][m]["in_table"], False)          # still in the node list
        self.assertIn(sta(3), snap["nodes"][sta(1)]["children"])
        # the root placeholder stays (A and C hang under it); no placeholder only an unlisted node needed
        self.assertTrue(any(m.startswith("ph:") for m in drawn))
        # D came back: drawn again, under C
        self.read(t0 + 40, [ROWS[0], ROWS[2], ROWS[3]])
        snap = self.c.snapshot(now=t0 + 41)
        self.assertIn(sta(4), self.drawn(snap))
        self.assertEqual(snap["nodes"][sta(4)]["parent"], sta(3))

    def test_listed_child_of_unlisted_relay_still_drawn(self):
        t0 = 2000.0
        self.read(t0, ROWS)
        self.read(t0 + 10, [ROWS[0], ROWS[1], ROWS[3]])                 # C (relay) not listed, D is
        snap = self.c.snapshot(now=t0 + 11)
        drawn = self.drawn(snap)
        self.assertNotIn(sta(3), drawn)
        self.assertIn(sta(4), drawn)

    def test_truncated_read_drops_nothing(self):
        t0 = 3000.0
        self.read(t0, ROWS)
        self.read(t0 + 10, ROWS[:2], truncated=True)                    # the table shrank while read: a row skipped?
        snap = self.c.snapshot(now=t0 + 11)
        self.assertEqual(snap["summary"]["unlisted"], [])
        self.assertTrue(snap["table"]["truncated"])

    def test_no_table_read_no_filter(self):
        t0 = 4000.0
        from canopy.adapters.wsio_app import parse_at_urc
        for mac, hop, par in ROWS:          # rows from a CLI root's `wsio tree` / a replay: no AT read
            self.c.ingest_event(parse_at_urc('+WSIOTREE:"%s",%d,"%s",1200,-60,0' % (mac.upper(), hop, par.upper()))[0],
                                ts=t0)
        snap = self.c.snapshot(now=t0 + 1)
        self.assertIsNone(snap["table"])
        self.assertEqual(sorted(m for m in self.drawn(snap) if not m.startswith("ph:")), sorted(r[0] for r in ROWS))
        self.assertIsNone(snap["nodes"][sta(1)]["in_table"])

    def test_other_source_ignored_and_swap_resets(self):
        t0 = 5000.0
        self.read(t0, ROWS)
        self.read(t0 + 5, ROWS[:1], src=Src())                          # a replaced adapter's last read
        self.assertEqual(self.c.snapshot(now=t0 + 6)["table"]["rows"], 4)
        self.c.swap_source(Src(), {"type": "none", "connected": False})
        self.assertIsNone(self.c.snapshot(now=t0 + 7)["table"])


if __name__ == "__main__":
    unittest.main()
