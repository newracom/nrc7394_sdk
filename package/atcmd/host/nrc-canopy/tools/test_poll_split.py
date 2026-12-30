"""The AT root's two polls (canopy/adapters/at_common.py): the table read (AT+WSIOTREE?) often, the nodes' SDK info
(AT+WSIOTREE="<mac>") on its own period, spread, held off after the link up / a ROOT_UP; never a table read while a
node query is out (the root answers +WSIOTREE:2 busy, tools/fake_atroot.py as the firmware); the tree echo
(AT+WSIOPING, POST /api/node/<mac>/ping); the runtime in GET /api/connection.

    python3 -m unittest discover tools
"""
import json
import os
import shutil
import sys
import tempfile
import threading
import time
import unittest

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, TOP)
sys.path.insert(0, os.path.join(TOP, "tools"))

from canopy import paths  # noqa: E402

KNOWN = "88:57:1d:f1:e0:f1"
UNKNOWN = "02:00:00:00:00:99"


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.model import Canopy
        self.c = Canopy(period=60.0, record=False)

    def tearDown(self):
        src = self.c.source
        if src is not None and hasattr(src, "stop_poller"):
            src.stop_poller(join=True)
        self.c.set_source(None, {"type": "none", "connected": False})
        shutil.rmtree(self.tmp, ignore_errors=True)

    def uart_fake(self, cfg=None):
        """at_uart in front of tools/fake_atroot.py's Root (as tools/test_sdk_info.py), the link up."""
        import fake_atroot
        from canopy.adapters.at_uart import AtUartAdapter
        ad = AtUartAdapter(self.c, dict({"port": "/dev/canopy-test-none"}, **(cfg or {})))
        self.c.source = ad
        lock = threading.Lock()

        def out(line):
            with lock:
                ad._feed((line + "\r\n").encode())
        root = fake_atroot.Root(out)
        root.info_delay = (0.02, 0.05)
        root.ping_gap = 0.02
        self.out, self.sent = out, []

        def write_line(line):
            self.sent.append(line)
            lines, final = root.handle(line)

            def later():
                for x in lines + ([final] if final else []):
                    out(x)
            threading.Thread(target=later, daemon=True).start()
            return "sent"
        ad._write_line = write_line
        ad.ready = True
        return ad, root


class PeriodsTest(Base):
    def test_defaults_and_bounds(self):
        ad, _ = self.uart_fake()
        self.assertEqual(ad.poll_periods(), (10.0, 300.0, 300.0))
        ad.cfg.update(tree_poll_s=2, node_poll_s=0, node_poll_delay_s=0)
        self.assertEqual(ad.poll_periods(), (5.0, 0.0, 0.0))            # a table read at least every 5 s
        ad.cfg.update(tree_poll_s=0, node_poll_s="x")
        self.assertEqual(ad.poll_periods()[:2], (0.0, 300.0))

    def test_hold_off(self):
        ad, root = self.uart_fake({"node_poll_s": 1, "node_poll_delay_s": 60})
        ad.tree_rows = [(KNOWN, 1)]
        ad.hold_node_poll()
        stop = threading.Event()
        ad._node_cycle(stop)
        self.assertIsNone(ad.last_node_poll)                           # held off: nothing asked
        self.assertFalse([c for c in self.sent if c.startswith('AT+WSIOTREE="')])
        ad._node_hold_until = 0
        ad._node_cycle(stop)
        self.assertEqual((ad.last_node_poll["asked"], ad.last_node_poll["answered"]), (1, 1))
        # a ROOT_UP holds it again
        self.out('+WSIOEVENT:"ROOT_UP","88:57:1D:F1:E1:76",1,1')
        time.sleep(0.1)
        self.assertGreater(ad._node_hold_until, time.time() + 50)

    def test_spread(self):
        ad, _ = self.uart_fake()
        ad.tree_rows = [(KNOWN, 1), ("88:57:1d:f1:e1:3b", 1), ("bc:10:2f:de:4b:98", 2), ("bc:10:2f:de:4b:99", 2)]
        t0 = time.time()
        out = ad.poll_nodes(spread_s=0.8)
        self.assertGreaterEqual(time.time() - t0, 0.55)                # 4 queries spread over 0.8 s
        self.assertEqual((out["asked"], out["answered"], out["of"]), (4, 4, 4))
        self.assertIsNone(ad.node_poll_progress)


class SerializeTest(Base):
    def test_tree_read_never_busy(self):
        ad, root = self.uart_fake()
        ad.tree_rows = [(KNOWN, 1), ("88:57:1d:f1:e1:3b", 1), ("bc:10:2f:de:4b:98", 2), ("bc:10:2f:de:4b:99", 2)] * 3
        th = threading.Thread(target=ad.poll_nodes, kwargs={"spread_s": 0.6}, daemon=True)
        th.start()
        reads = []
        while th.is_alive():
            reads.append(ad.poll_tree()[0].ok)
            time.sleep(0.03)
        th.join(5)
        self.assertTrue(reads)
        self.assertTrue(all(reads), reads)
        self.assertEqual(root.busy_seen, 0)                            # never +WSIOTREE:2
        self.assertEqual(ad.last_node_poll["answered"], 12)
        # without the lock the firmware's busy: the fake answers as it does
        root.tree_out = 1
        self.assertFalse(ad._read_tree()[0].ok)
        self.assertEqual(root.busy_seen, 1)
        root.tree_out = 0

    def test_poller_threads_and_relink(self):
        calls = []
        self.c.root_ready_hooks.append(lambda ad, why, restored: calls.append(why))
        ad, root = self.uart_fake({"tree_poll_s": 5, "node_poll_s": 0})
        ad.start_poller()
        time.sleep(0.4)
        self.assertEqual(calls, ["link"])                             # the link up: the root ready hooks once
        self.assertIn("AT+WSIOTREE?", self.sent)
        names = {t.name for t in threading.enumerate()}
        self.assertIn(ad.poller_name, names)
        self.assertIn(ad.poller_name + "-nodes", names)
        hold = ad._node_hold_mono
        del self.sent[:]
        ad.start_poller(relink=False)                                 # new periods: the table again, nothing else
        time.sleep(0.4)
        self.assertEqual(calls, ["link"])
        self.assertEqual(self.sent, ["AT+WSIOTREE?"])
        self.assertEqual(ad._node_hold_mono, hold)
        ad.stop_poller(join=True)


class PingTest(Base):
    def test_adapter_ping(self):
        ad, root = self.uart_fake()
        r = ad.ping(KNOWN.upper(), 2)
        self.assertEqual((r["ok"], r["sent"], r["received"], len(r["rtts"])), (True, 2, 2, 2))
        self.assertTrue(r["avg_ms"] > 0 and r["max_ms"] >= r["avg_ms"])
        self.assertIn('AT+WSIOPING="88:57:1D:F1:E0:F1",2', self.sent)
        r = ad.ping(UNKNOWN, 1)
        self.assertEqual((r["ok"], r["received"], r["error"]), (False, 0, "no reply"))
        root.ap_up = False
        r = ad.ping(KNOWN, 1)
        self.assertFalse(r["ok"])

    def test_console_lines(self):
        # wsio-console's form (at_spi): the same answer
        from canopy.adapters.at_common import PING_DONE_RE, PING_RE
        ln = "2026-11-05 12:00:00.000 [EVT ] ping 88:57:1d:f1:e0:f1 seq 2: 14 ms"
        self.assertEqual(PING_RE[1].search(ln).groups(), ("88:57:1d:f1:e0:f1", "2", "14"))
        ln = "2026-11-05 12:00:03.000 [EVT ] ping 88:57:1d:f1:e0:f1 done: 3 sent, 3 received, avg 15 ms"
        self.assertEqual(PING_DONE_RE[1].search(ln).groups()[:4], ("88:57:1d:f1:e0:f1", "3", "3", "15"))

    def test_api(self):
        from canopy.api import Api
        api = Api(self.c)
        self.assertEqual(api.node_ping(KNOWN, {})[0], 501)            # no source
        ad, _ = self.uart_fake()
        self.assertEqual(api.node_ping("nope", {})[0], 400)
        self.assertEqual(api.node_ping(KNOWN, {"count": 11})[0], 400)
        code, r = api.node_ping(KNOWN, {"count": 2})
        self.assertEqual((code, r["received"]), (200, 2))
        ev = [e for e in api.evc.events if e["kind"] == "ping"]
        self.assertEqual((ev[-1]["mac"], ev[-1]["severity"], ev[-1]["params"]["received"]), (KNOWN, "info", 2))
        code, r = api.node_ping(UNKNOWN, {"count": 1})
        self.assertEqual((code, r["ok"]), (200, False))
        self.assertEqual([e for e in api.evc.events if e["kind"] == "ping"][-1]["severity"], "warning")
        from canopy import auth, audit
        self.assertEqual(auth.need("POST", "/api/node/%s/ping" % KNOWN), "operator")
        self.assertEqual(audit.action_of("POST", "/api/node/%s/ping" % KNOWN, {}), ("node.ping", KNOWN))
        self.assertTrue(self.c.source.capabilities()["node_ping"])


class PollApiTest(Base):
    def test_poll_set_saved(self):
        from canopy.api import Api
        from canopy import control
        api = Api(self.c)
        ad, _ = self.uart_fake()
        self.c.source_info.update(adapter="at_uart", connected=True)
        code, r = api.poll_post({"interval_s": 5, "node_interval_s": 120, "node_delay_s": 60})
        self.assertEqual(code, 200, r)
        self.assertEqual((r["interval_s"], r["node_interval_s"], r["node_delay_s"]), (5.0, 120.0, 60.0))
        with open(paths.POLL_FILE, encoding="utf-8") as f:
            self.assertEqual(json.load(f), {"tree_poll_s": 5, "node_poll_s": 120, "node_poll_delay_s": 60})
        self.assertEqual(control.load_poll()["node_poll_s"], 120)
        self.assertEqual(api.poll_post({"node_delay_s": 4000})[0], 400)
        self.assertEqual(api.poll_post({"node_interval_s": 0})[0], 200)      # off
        g = api.poll_get()[1]
        self.assertEqual((g["node_interval_s"], g["node_command"].startswith('AT+WSIOTREE="<mac>"')), (0.0, True))
        ad.stop_poller(join=True)


class RuntimeTest(Base):
    def test_runtime(self):
        from canopy.api import Api
        api = Api(self.c)
        ad, _ = self.uart_fake()
        rt = api.get_connection()[1]["runtime"]
        self.assertAlmostEqual(rt["canopy_started"], self.c.started_at)
        self.assertIsNone(rt["root_up"])                               # no ROOT_UP seen: the root's uptime unknown
        self.out('+WSIOEVENT:"ROOT_UP","88:57:1D:F1:E1:76",1,1')
        time.sleep(0.1)
        ad.poll_tree()
        ad.query_status()                                              # a status read keeps the root's start
        rt = api.get_connection()[1]["runtime"]
        self.assertTrue(rt["root_up"] and rt["root_up_restored"])
        self.assertTrue(rt["tree_read"] and rt["tree_read_ok"])
        self.assertEqual(rt["tree_rows"], 4)


if __name__ == "__main__":
    unittest.main()
