"""The Canopy root of before's console text, and today's firmware's Canopy FOTA lines ("[CANOPY] fota: ...", "FOTA
LOAD ..." on a sample root's console or an ATCMD root's log port): from any source (an AT adapter, the cli adapter, a
replay) they only land in the log - no state of theirs, no root BSSID, no root (re)start event from its banner, no
node from its scan answer. A WSIO tree row is read from every source.

    python3 -m unittest discover tools
"""
import os
import shutil
import sys
import tempfile
import unittest

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, TOP)
sys.path.insert(0, os.path.join(TOP, "tools"))

from canopy import paths  # noqa: E402

# what today's firmware prints on a root running a tree FOTA, and old root lines of every kind the parsers knew
NEW_FW_LINES = [
    "[CANOPY] fota: image 70000 B crc 1234abcd id golden-x, 69 chunks",
    "FOTA LOAD READY max 140 erase 9000 ms",
    "FOTA LOAD OK 70000 crc 1234abcd id golden-x",
    "[CANOPY] fota: erase wait: done after 2 probe(s)",
]
OLD_ROOT_LINES = [
    "FOTA 70000 idle sess=7 nodes=2 ok=0 missing=2",
    "FOTA START FAIL no image",
    "[CANOPY] ctrl cmd 1 -> 88:57:1d:f1:e0:f1 nonce 900: sent",
    "[CANOPY] ctrl cmd 1 -> mac nonce 900: sent",
    "nonce next=1201 floor=1200",
    "[CANOPY] root on period 5s epoch 1 | tx rep 0 ev 0 ctrl 3 err 0 | rx rep 19 reply 0 ctrl 0 bad 0 | nodes 10",
    "[CANOPY] 02:ca:10:00:00:01 hop 1 bssid 02:ca:20:00:00:00 rssi -64 snr 27 kids 0 roam 0 up 58282 heap 245 age 0s",
    '@C {"t":"fota","st":"load","sess":0,"chunk":0,"total":7,"abs":0,"nodes":0,"missing":0,"ok":0,"txerr":0,'
    '"nonce":104}',
    '@C {"t":"nack","seq":526,"mac":"02:ca:10:00:00:03","sess":105,"fin":0,"rcv":4,"miss":3,"r":[[2,3],[5,5]]}',
    '@C {"t":"scan","seq":825,"mac":"02:ca:10:00:00:05","nonce":104,"aps":[["02:ca:20:00:00:06",-70]]}',
    "[CANOPY] started as root, on, period 5s, epoch 1",
]
WSIO_TREE_ROW = "[1] 88:57:1d:f1:e0:f1 hop 1 parent root rssi -50 children 0"


class OldRootTextTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.model import Canopy
        self.c = Canopy(period=15.0, record=False)

    def tearDown(self):
        self.c.source = None
        shutil.rmtree(self.tmp, ignore_errors=True)

    def _feed(self, src, lines):
        self.c.source = src                    # as set_source() would, without opening anything
        for ln in lines:
            self.c.ingest(ln, src=src, tap=False)

    def check(self, src):
        root_events = []
        self.c.event_hooks.append(lambda ev: root_events.append(ev) if ev.get("kind") == "root" else None)
        self._feed(src, NEW_FW_LINES + OLD_ROOT_LINES + [WSIO_TREE_ROW])
        s = self.c.snapshot()
        for k in ("fota", "nonce", "nonce_seen", "nonce_sync", "commands"):
            self.assertNotIn(k, s)
        self.assertIsNone(self.c.root_bssid)
        self.assertEqual(root_events, [])
        self.assertNotIn("02:ca:10:00:00:05", s["nodes"])        # nor its scan answer
        self.assertNotIn("02:ca:10:00:00:01", s["nodes"])        # the old root's table text: not a node's report
        self.assertNotIn("02:ca:10:00:00:03", s["nodes"])        # nor its NACK
        # the lines themselves are in the log; the tree row is read from every source
        logged = [e.get("raw") for e in self.c.events if e.get("kind") == "log"]
        for ln in NEW_FW_LINES + OLD_ROOT_LINES:
            self.assertIn(ln, logged)
        self.assertEqual(self.c.tree_known["88:57:1d:f1:e0:f1"]["src"], "tree")

    def test_at_adapter(self):
        from test_at_adapters import make_fake
        self.check(make_fake(self.c))

    def test_cli_adapter(self):
        from canopy.adapters.cli import CliAdapter
        self.check(CliAdapter(self.c, {"port": "/dev/null"}))

    def test_replay(self):
        from canopy.sources.replay import ReplaySource
        self.check(ReplaySource(self.c, os.path.join(self.tmp, "none.jsonl")))


if __name__ == "__main__":
    unittest.main()
