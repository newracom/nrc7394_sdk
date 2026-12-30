"""A node's place and presence from the root's node table (AT+WSIOTREE? rows) next to its own lines
(canopy/model.py snapshot()): an ack / event-only node keeps the table's hop / parent / path; a node the root keeps
listing is online, one gone from its reads ages to stale / disconnected (field 11-05: a light_off to every node, then
every node's hop / parent null and the tree blank for good).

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
PERIOD = 60.0                   # stale after 3 x, disconnected after 6 x (protocol STALE_MULT / DISC_MULT)


def sta(i):
    return "02:ca:10:00:00:%02x" % i


def ap(i):
    return "02:ca:20:00:00:%02x" % i


# (mac, hop, parent bssid): A and B under the root, C under A, D under C
ROWS = [(sta(1), 1, ROOT_AP), (sta(2), 1, ROOT_AP), (sta(3), 2, ap(1)), (sta(4), 3, ap(3))]
PLACE = ("hop", "parent", "bssid", "rssi", "kids", "detached")


class TreePresenceTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.model import Canopy
        self.c = Canopy(period=PERIOD, record=False)
        # the relays' SoftAP MACs, as an adapter learns them (a node table row's "ap")
        self.c.ap_hint.update({sta(1): ap(1), sta(3): ap(3)})

    def tearDown(self):
        self.c.set_source(None, {"type": "none", "connected": False})
        shutil.rmtree(self.tmp, ignore_errors=True)

    def table(self, ts, rows=ROWS):
        """One AT+WSIOTREE? read: its rows as the AT adapters parse them."""
        from canopy.adapters.wsio_app import parse_at_urc
        for mac, hop, par in rows:
            evs = parse_at_urc('+WSIOTREE:"%s",%d,"%s",1200,-60,0' % (mac.upper(), hop, par.upper()))
            self.assertEqual(len(evs), 1)
            self.c.ingest_event(evs[0], ts=ts)

    def nodes(self, now):
        return self.c.snapshot(now=now)["nodes"]

    def test_ack_keeps_the_table_place(self):
        t0 = 1000.0
        self.table(t0)
        before = self.nodes(t0 + 1)
        for mac, hop, _ in ROWS:
            self.assertEqual((before[mac]["status"], before[mac]["hop"]), ("online", hop))
        self.assertEqual(before[sta(3)]["parent"], sta(1))
        self.assertEqual(before[sta(4)]["parent"], sta(3))
        # a send to every node: the app CTRL's ACK of each (an ack carries no place)
        for i, (mac, _, _) in enumerate(ROWS):
            self.c.ingest_event({"t": "ack", "mac": mac, "cmd": "app_ctrl", "aseq": 10 + i, "res": 0}, ts=t0 + 2)
        after = self.nodes(t0 + 3)
        for mac, _, _ in ROWS:
            d = after[mac]
            self.assertEqual({k: d[k] for k in PLACE}, {k: before[mac][k] for k in PLACE}, mac)
            self.assertEqual(d["status"], "online")
            self.assertEqual((d["tree_seen"], d["tree_src"]), (t0, "at-tree"))
        tree = self.c.snapshot(now=t0 + 3)["tree"]
        flat = []

        def walk(t, depth):
            for ch in t.get("children", []):
                flat.append((ch["mac"], depth))
                walk(ch, depth + 1)
        walk(tree, 0)
        depth = dict(flat)
        self.assertLess(depth[sta(1)], depth[sta(3)])
        self.assertLess(depth[sta(3)], depth[sta(4)])

    def test_report_wins_table_fills(self):
        """The node's own report keeps its fields (the AID path, which no table row has); what it lacks comes from
        the table (the SDK node info has no snr, a LINKSTAT no path)."""
        t0 = 1000.0
        self.table(t0)
        self.c.ingest_event({"t": "rep", "mac": sta(3), "via": "sdk", "src": "sdk", "hop": 2, "bssid": ap(1),
                             "rssi": -71, "path": "1.5"}, ts=t0 + 1)
        d = self.nodes(t0 + 2)[sta(3)]
        self.assertEqual((d["hop"], d["path"], d["rssi"], d["kids"], d["parent"]), (2, "1.5", -71, 0, sta(1)))
        self.assertEqual(d["status"], "online")

    def test_presence_follows_the_reads(self):
        t0 = 1000.0
        self.table(t0)
        for mac, _, _ in ROWS[:3]:
            self.c.ingest_event({"t": "ack", "mac": mac, "cmd": "app_ctrl", "aseq": 1, "res": 0}, ts=t0 + 1)
        # the root keeps listing A, B, C every 10 s; D (never heard of itself) drops off; C stays silent
        gone = [r for r in ROWS if r[0] != sta(4)]
        t = t0
        while t < t0 + 7 * PERIOD:
            t += 10
            self.table(t, gone)
            n = self.nodes(t)
            for mac in (sta(1), sta(2), sta(3)):
                self.assertEqual(n[mac]["status"], "online", (mac, t - t0))
            age = t - t0
            want = "online" if age <= 3 * PERIOD else "stale" if age <= 6 * PERIOD else "disconnected"
            self.assertEqual(n[sta(4)]["status"], want, age)
            self.assertEqual(n[sta(4)]["hop"], 3)                       # its last place stays shown
        # A stops being listed too (it had acked): stale, then disconnected
        t_last = t
        for k in range(1, 40):
            self.table(t_last + 10 * k, [r for r in gone if r[0] != sta(1)])
        n = self.nodes(t_last + 4 * PERIOD)
        self.assertEqual(n[sta(1)]["status"], "stale")
        n = self.nodes(t_last + 7 * PERIOD)
        self.assertEqual(n[sta(1)]["status"], "disconnected")
        self.assertEqual(n[sta(1)]["hop"], 1)
        summ = self.c.snapshot(now=t_last + 7 * PERIOD)["summary"]["counts"]
        self.assertEqual((summ["disconnected"], summ["unreported"]), (2, 0))


if __name__ == "__main__":
    unittest.main()
