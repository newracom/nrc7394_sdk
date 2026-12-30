"""A node's word at the root (canopy/model.py): the age of its row in the root's latest AT+WSIOTREE? read.

- GET /api/state nodes[mac].root_age_s = row age_ms / 1000 + (now - the read's time), root_row_ts = the read's time;
  both null when the latest read has no row of the node (never an older read's)
- the status counts from the root's word (heard_ts), not from the time the row was read: a node switched off stays
  in the root's table, its row ages, it goes stale / disconnected; it is online again once it reports
- a root restart (ROOT_UP, +BOOT) empties the table Canopy draws: nodes come back read by read
- the event center: quiet (online -> stale), back (stale / disconnected -> online); no per-node quiet for a restart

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
A, B = "02:ca:10:00:00:01", "02:ca:10:00:00:02"


class Src(object):
    def start(self):
        pass

    def stop(self):
        pass


class RootAgeTest(unittest.TestCase):
    PERIOD = 60.0           # stale after 180 s, disconnected after 360 s

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.model import Canopy
        self.c = Canopy(period=self.PERIOD, record=False)
        self.src = Src()
        self.c.source = self.src

    def tearDown(self):
        self.c.source = None
        shutil.rmtree(self.tmp, ignore_errors=True)

    def read(self, ts, rows):
        """rows: [(mac, age_ms)], as the AT adapters parse and note them"""
        from canopy.adapters.wsio_app import parse_at_urc
        for mac, age in rows:
            ev = parse_at_urc('+WSIOTREE:"%s",1,"%s",%d,-60,0' % (mac.upper(), ROOT_AP.upper(), age))[0]
            self.c.ingest_event(ev, ts=ts)
        self.c.note_table_read(self.src, [m for m, _ in rows], False, ts=ts, ages=dict(rows))

    def test_contract_fields(self):
        t0 = 1000.0
        self.read(t0, [(A, 1500), (B, 120000)])
        s = self.c.snapshot(now=t0 + 10)
        self.assertEqual(s["nodes"][A]["root_age_s"], 11.5)
        self.assertEqual(s["nodes"][A]["root_row_ts"], t0)
        self.assertEqual(s["nodes"][B]["root_age_s"], 130.0)
        self.assertEqual(s["nodes"][A]["status"], "online")
        # B left the table: null, not the older read's
        self.read(t0 + 20, [(A, 300)])
        s = self.c.snapshot(now=t0 + 21)
        self.assertIsNone(s["nodes"][B]["root_age_s"])
        self.assertIsNone(s["nodes"][B]["root_row_ts"])
        self.assertEqual(s["nodes"][A]["root_row_ts"], t0 + 20)
        self.assertEqual(s["nodes"][B]["status"], "stale")       # not listed: at best stale
        self.assertAlmostEqual(s["nodes"][B]["heard_ts"], t0 - 120.0)

    def test_status_follows_the_row_age(self):
        t0 = 2000.0
        self.read(t0, [(A, 1000)])
        self.assertEqual(self.c.snapshot(now=t0 + 1)["nodes"][A]["status"], "online")
        # switched off: still listed every read, its row ages (the root keeps it up to its age limit)
        self.read(t0 + 200, [(A, 201000)])
        s = self.c.snapshot(now=t0 + 201)
        self.assertEqual(s["nodes"][A]["status"], "stale")
        self.assertTrue(s["nodes"][A]["in_table"])
        self.read(t0 + 400, [(A, 401000)])
        self.assertEqual(self.c.snapshot(now=t0 + 401)["nodes"][A]["status"], "disconnected")
        # it reports again
        self.read(t0 + 410, [(A, 500)])
        s = self.c.snapshot(now=t0 + 411)
        self.assertEqual(s["nodes"][A]["status"], "online")
        self.assertEqual(s["nodes"][A]["root_age_s"], 1.5)

    def test_own_line_counts_too(self):
        t0 = 3000.0
        self.read(t0, [(A, 1000)])
        self.read(t0 + 200, [(A, 201000)])
        # the node's own answer (an SDK node info) after the read: online by it
        self.c.ingest_event({"t": "rep", "mac": A, "hop": 1, "bssid": ROOT_AP, "rssi": -50}, ts=t0 + 205)
        self.assertEqual(self.c.snapshot(now=t0 + 206)["nodes"][A]["status"], "online")

    def test_root_restart_empties_the_table(self):
        t0 = 4000.0
        self.read(t0, [(A, 1000), (B, 2000)])
        self.c.note_table_reset(self.src, "up", ts=t0 + 5)
        s = self.c.snapshot(now=t0 + 6)
        self.assertEqual(s["table"]["rows"], 0)
        self.assertEqual(s["table"]["reset"], "up")
        for m in (A, B):
            self.assertIs(s["nodes"][m]["in_table"], False)
            self.assertIsNone(s["nodes"][m]["root_age_s"])
            self.assertEqual(s["nodes"][m]["status"], "stale")
        drawn = [c["mac"] for c in s["tree"]["children"]]
        self.assertEqual([m for m in drawn if not m.startswith("ph:")], [])
        # A reports to the restarted root: drawn again, B not yet
        self.read(t0 + 15, [(A, 800)])
        s = self.c.snapshot(now=t0 + 16)
        self.assertTrue(s["nodes"][A]["in_table"])
        self.assertEqual(s["nodes"][A]["status"], "online")
        self.assertIs(s["nodes"][B]["in_table"], False)
        self.assertEqual(s["table"]["reset_ts"], t0 + 5)

    def test_reset_from_the_adapter(self):
        from canopy.adapters.at_uart import AtUartAdapter
        ad = AtUartAdapter(self.c, {"port": "/dev/null"})
        self.c.source = ad
        t0 = 5000.0
        self.c.note_table_read(ad, [A], ts=t0, ages={A: 100})
        ad.tree_rows = [(A, 1)]
        ad.handle_events([{"t": "root", "state": "up", "mac": ROOT_AP, "restored": True}])
        self.assertEqual(self.c.table_read["macs"], set())
        self.assertEqual(self.c.table_read["reset"], "up")
        self.assertEqual(ad.tree_rows, [])
        self.c.note_table_read(ad, [A], ts=t0 + 10, ages={A: 100})
        ad.handle_events([{"t": "_boot", "reason": "1"}])
        self.assertEqual(self.c.table_read["reset"], "boot")
        self.c.source = self.src

    def test_events_quiet_and_back(self):
        from canopy.evcenter import EventCenter
        evc = EventCenter(self.c)
        t0 = 6000.0
        self.read(t0, [(A, 1000), (B, 1000)])
        evc.tick(self.c.snapshot(now=t0 + 1))
        self.read(t0 + 200, [(A, 201000), (B, 2000)])
        evc.tick(self.c.snapshot(now=t0 + 201))
        kinds = [(e["kind"], e["mac"]) for e in evc.events]
        self.assertIn(("quiet", A), kinds)
        self.assertNotIn(("quiet", B), kinds)
        self.read(t0 + 210, [(A, 300), (B, 2000)])
        evc.tick(self.c.snapshot(now=t0 + 211))
        self.assertIn(("back", A), [(e["kind"], e["mac"]) for e in evc.events])
        # a root restart: every node stale at once - no quiet per node, no back when they return
        n = len(evc.events)
        self.c.note_table_reset(self.src, "boot", ts=t0 + 220)
        evc.tick(self.c.snapshot(now=t0 + 221))
        self.read(t0 + 230, [(A, 500), (B, 500)])
        evc.tick(self.c.snapshot(now=t0 + 231))
        self.assertEqual([e["kind"] for e in list(evc.events)[n:]], [])


if __name__ == "__main__":
    unittest.main()
