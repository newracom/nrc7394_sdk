"""Source switch: a replaced source's thread ends after the next one started and must not mark it disconnected.

    python3 -m unittest discover tools
"""
import os
import shutil
import sys
import tempfile
import threading
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import paths  # noqa: E402
from canopy.compat import serial  # noqa: E402


class FakeSource(threading.Thread):
    """Says connected at start; after stop() it lingers, then says connected=False (as every real source does)."""

    def __init__(self, canopy, linger=0.2):
        super().__init__(daemon=True)
        self.c, self.linger = canopy, linger
        self._stop = threading.Event()

    def stop(self):
        self._stop.set()

    def write(self, data):
        return False

    def run(self):
        self.c.update_source_info(self, connected=True, detail="fake")
        self._stop.wait()
        time.sleep(self.linger)
        self.c.update_source_info(self, connected=False)


def wait_for(fn, timeout=5.0):
    end = time.time() + timeout
    while time.time() < end:
        if fn():
            return True
        time.sleep(0.05)
    return fn()


class SourceSwitchTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.model import Canopy
        self.c = Canopy(period=15.0, record=False)

    def tearDown(self):
        self.c.set_source(None, {"type": "none", "connected": False})
        time.sleep(0.3)
        shutil.rmtree(self.tmp, ignore_errors=True)

    def connected(self):
        with self.c.lock:
            return bool(self.c.source_info.get("connected"))

    def test_fake_to_fake(self):
        a, b = FakeSource(self.c), FakeSource(self.c)
        self.c.set_source(a, {"type": "fake", "connected": False})
        self.assertTrue(wait_for(self.connected))
        self.c.set_source(b, {"type": "fake", "connected": False})
        self.assertTrue(wait_for(self.connected))
        time.sleep(0.5)                       # a's last word arrives now
        self.assertIs(self.c.source, b)
        self.assertTrue(self.connected())
        self.assertFalse(self.c.update_source_info(a, connected=False))

    def sim(self):
        from canopy.sources.atsim import AtSimSource
        s = AtSimSource(self.c, {"sim_nodes": 5, "period": 15})
        return s, s.source_info()

    def test_sim_to_sim(self):
        self.c.set_source(*self.sim())
        self.assertTrue(wait_for(self.connected))
        self.c.set_source(*self.sim())
        self.assertTrue(wait_for(self.connected))
        time.sleep(1.0)                       # the first simulator's threads end meanwhile
        self.assertTrue(self.connected())

    @unittest.skipIf(serial is None, "pyserial not installed")
    def test_at_uart_to_sim(self):
        from canopy.adapters import make_adapter
        ad = make_adapter("at_uart", self.c, {"port": "/dev/canopy-test-no-such-port", "baud": 115200})
        self.c.set_source(ad, ad.source_info())
        self.assertTrue(wait_for(lambda: "detail" in self.c.source_info and self.c.source_info["detail"] != "opening"))
        self.c.set_source(*self.sim())
        self.assertTrue(wait_for(self.connected))
        time.sleep(2.5)                       # the adapter's reader wakes from its 2 s retry and ends
        self.assertTrue(self.connected())

    def test_late_events_of_a_replaced_source_dropped(self):
        a, b = FakeSource(self.c), FakeSource(self.c)
        self.c.set_source(a, {"type": "fake", "connected": False})
        self.c.ingest_event({"t": "root", "state": "up", "mac": "02:00:00:00:00:0a"}, src=a)
        with self.c.lock:
            self.assertEqual(self.c.source_info["root"]["mac"], "02:00:00:00:00:0a")
        self.c.set_source(b, {"type": "fake", "connected": False})
        self.c.ingest_event({"t": "root", "state": "up", "mac": "02:00:00:00:00:0b"}, src=b)
        # a's ROOT_UP, node report, table row and log line arrive after the switch: none of them counts
        self.c.ingest_event({"t": "root", "state": "up", "mac": "02:00:00:00:00:0a"}, src=a)
        self.c.ingest_event({"t": "rep", "mac": "02:00:00:00:00:01", "hop": 1, "rssi": -50}, src=a)
        self.c.ingest_event({"t": "tree", "mac": "02:00:00:00:00:02", "hop": 1, "parent": "root"}, src=a)
        self.c.ingest("late line of a", src=a)
        with self.c.lock:
            self.assertEqual(self.c.source_info["root"]["mac"], "02:00:00:00:00:0b")
            self.assertNotIn("02:00:00:00:00:01", self.c.nodes)
            self.assertNotIn("02:00:00:00:00:02", self.c.tree_known)
            self.assertFalse(any(e["raw"] == "late line of a" for e in self.c.events))
        self.c.ingest_event({"t": "rep", "mac": "02:00:00:00:00:03", "hop": 1, "rssi": -50}, src=b)
        with self.c.lock:
            self.assertIn("02:00:00:00:00:03", self.c.nodes)

    def test_connect_while_switching_is_busy(self):
        from canopy.api import Api
        api = Api(self.c)
        with self.c.switching():
            for res in (api.connect({"adapter": "sim"}), api.disconnect(), api.start_sim(15.0)):
                self.assertEqual(res[0], 409)
                self.assertEqual(res[1]["code"], "BUSY")
        self.assertEqual(api.connect({"adapter": "sim", "sim_nodes": 3})[0], 200)

    def test_concurrent_connects_one_wins_at_a_time(self):
        from canopy.api import Api
        api = Api(self.c)
        slow = threading.Event()
        orig = self.c.swap_source

        def swap(src, info):
            slow.set()
            time.sleep(0.4)                   # a slow close of the old source
            orig(src, info)
        self.c.swap_source = swap
        res = {}
        th = threading.Thread(target=lambda: res.update(first=api.connect({"adapter": "sim", "sim_nodes": 3})))
        th.start()
        self.assertTrue(slow.wait(2))
        res["second"] = api.connect({"adapter": "sim", "sim_nodes": 3})
        res["disc"] = api.disconnect()
        th.join(3)
        self.c.swap_source = orig
        self.assertEqual(res["first"][0], 200)
        self.assertEqual((res["second"][0], res["second"][1]["code"]), (409, "BUSY"))
        self.assertEqual((res["disc"][0], res["disc"][1]["code"]), (409, "BUSY"))

    def test_ts_since(self):
        t0 = time.time()
        a = FakeSource(self.c)
        self.c.set_source(a, {"type": "fake", "connected": False})
        self.assertTrue(wait_for(self.connected))
        with self.c.lock:
            si = dict(self.c.source_info)
        self.assertGreaterEqual(si["since"], t0)
        self.assertEqual(si["since"], si["ts"])
        self.c.update_source_info(a, connected=False, detail="gone")
        with self.c.lock:
            si = dict(self.c.source_info)
        self.assertIsNone(si["since"])
        self.assertGreaterEqual(si["ts"], t0)


if __name__ == "__main__":
    unittest.main()
