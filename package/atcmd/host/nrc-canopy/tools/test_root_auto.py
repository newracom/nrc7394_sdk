"""The root SoftAP auto-start (canopy/rootauto.py) through tools/fake_atroot.py behind at_uart: a root up without its
SoftAP started again when the operator last wanted it started, never after an operator Stop, never without settings,
a back-off after failed tries; the node poll held after a SoftAP start.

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
from unittest import mock

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, TOP)
sys.path.insert(0, os.path.join(TOP, "tools"))

from canopy import paths, rootauto  # noqa: E402
from canopy.adapters.at_common import mask_secrets  # noqa: E402

CONF_ROOT = {"country": "US", "freq": "918.0@4", "ssid": "wsio_tree", "security": "wpa3-sae",
             "password": "config_secret_1"}
AUTO = {"auto_start_after_s": "0.4", "auto_start_retry_s": "0.1", "auto_start_cooldown_s": "30"}
WAIT_MIN_S = 15.0


class AutoBase(unittest.TestCase):
    root_cfg = dict(CONF_ROOT, **AUTO)

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.model import Canopy
        self.c = Canopy(period=60.0, record=False)
        self.defaults = {"interface": {}, "root": dict(self.root_cfg)}
        self.ad, self.root = self.uart_fake()
        self.ad.ready = True
        self.ad.root_settle_s = 0.05
        self.root.boot_delay = (0.05, 0.15)
        from canopy.api import Api
        self.api = Api(self.c, self.defaults)

    def tearDown(self):
        self.c.set_source(None, {"type": "none", "connected": False})
        shutil.rmtree(self.tmp, ignore_errors=True)

    def uart_fake(self):
        import fake_atroot
        from canopy.adapters.at_uart import AtUartAdapter
        ad = AtUartAdapter(self.c, {"port": "/dev/canopy-test-none", "root": dict(self.root_cfg)})
        self.c.source = ad
        lock = threading.Lock()

        def out(line):
            with lock:
                ad._feed((line + "\r\n").encode())
        root = fake_atroot.Root(out)
        self.sent = []
        self.sent_mono = []           # when each line went (time.monotonic()), for the order checks

        def write_line(line):
            self.sent_mono.append(time.monotonic())
            self.sent.append(line)
            lines, final = root.handle(line)

            def later():
                for x in lines + ([final] if final else []):
                    out(x)
            threading.Thread(target=later, daemon=True).start()
            return "sent"
        ad._write_line = write_line
        return ad, root

    # -- helpers ---------------------------------------------------------------------------------------------
    def starts(self):
        return [c for c in self.sent if c.startswith("AT+WSOFTAP=") and c != "AT+WSOFTAP=0"]

    def auto_events(self):
        return [e for e in self.api.evc.events if e["kind"] == "root_auto"]

    def wait(self, cond, timeout=3.0):
        """cond() true within the timeout. The deadline only bounds a failure: at least WAIT_MIN_S, so a loaded
        machine (the suite under CPU load) does not turn a slow pass into a failure."""
        t0 = time.time()
        timeout = max(timeout, WAIT_MIN_S)
        while time.time() - t0 < timeout:
            if cond():
                return True
            time.sleep(0.02)
        return cond()

    def power_cycle(self, fc_record):
        """The root reset with or without its fast connect record (`fc clear` before it: without)."""
        self.root.fc_record = fc_record
        threading.Thread(target=self.root.reboot, args=("POR",), daemon=True).start()

    def want_started(self):
        self.api.auto.set_desired(rootauto.STARTED, "start", CONF_ROOT)


class AutoStartTest(AutoBase):
    def test_restored_no_start(self):
        """(1) root up restored from its fast connect record: no start."""
        self.want_started()
        self.power_cycle(True)
        self.assertTrue(self.wait(lambda: self.root.ap_up and self.root.restored))
        time.sleep(0.8)                                       # past the grace delay
        self.assertEqual(self.starts(), [])
        self.assertEqual(self.auto_events(), [])
        self.assertEqual(self.api.auto.desired()["state"], "started")

    def test_no_softap_one_start_after_grace(self):
        """(2) root up, no SoftAP, settings saved: one start after the grace delay, the /api/root/start sequence."""
        self.api._save_user({"mcs": 3, "password": "my_secret_99"})
        self.want_started()
        plan = self.api.root("start", {"dry_run": True})[1]["commands"]
        self.power_cycle(False)
        self.assertTrue(self.wait(lambda: self.api.auto.due is not None))     # the +BOOT seen
        due = self.api.auto.due
        self.assertTrue(self.wait(lambda: self.starts(), 3.0))
        # not before the grace delay: the start's own send time against the check's due time (no sleep: a loaded
        # machine oversleeps a fixed wait past the delay)
        first = self.sent_mono[self.sent.index(self.starts()[0])]
        self.assertGreaterEqual(first, due)
        # the event comes once the start's commands are all sent: the sequence read before it can be cut short
        self.assertTrue(self.wait(lambda: self.auto_events()))
        i = self.sent.index('AT+WCOUNTRY="US"')
        seq = [mask_secrets(c) for c in self.sent[i:] if "?" not in c and c != "AT+WSIORXMODE=1"][:len(plan)]
        self.assertEqual(seq, plan)                            # the same commands as POST /api/root/start
        self.assertIn('AT+WSOFTAP=918.0@4,"wsio_tree","wpa3-sae","my_secret_99"', self.sent)
        time.sleep(0.8)
        self.assertEqual(len(self.starts()), 1)                # once
        ev = self.auto_events()
        self.assertEqual([(e["severity"], e["params"]["result"]) for e in ev], [("info", "started")])
        self.assertIn("root SoftAP auto-started", ev[0]["text"])
        self.assertIn("after the root came up (a root reset +BOOT:POR)", ev[0]["text"])
        self.assertNotIn("my_secret_99", json.dumps(ev[0]) + json.dumps(self.api.auto.status()))
        self.assertTrue(self.root.ap_up)
        self.assertEqual(self.root.wifi["mcs"], 3)             # the saved run-time settings after it
        st = self.api.root_settings_get()[1]["auto_start"]
        self.assertEqual((st["enabled"], st["desired"]["state"], st["desired"]["by"], st["last"]["result"]),
                         (True, "started", "auto_start", "started"))
        self.assertEqual(self.api.get_connection()[1]["root_auto"]["last"]["result"], "started")

    def test_link_up_without_softap(self):
        """Canopy started (the link up) with the root up and no SoftAP: the same start."""
        self.want_started()
        self.root.ap_up = False
        self.ad.after_link_up()
        self.assertTrue(self.wait(lambda: self.starts(), 3.0))
        self.assertTrue(self.wait(lambda: self.auto_events()))
        self.assertIn("the link came up", self.auto_events()[0]["text"])

    def test_after_operator_stop_no_start(self):
        """(3) after POST /api/root/stop: stays stopped, across a Canopy restart and a root reset."""
        self.want_started()
        code, out = self.api.root("stop", {})
        self.assertEqual((code, out["ok"]), (200, True), out)
        with open(paths.ROOT_CONF_FILE, encoding="utf-8") as fh:
            self.assertEqual(json.load(fh)["desired"]["state"], "stopped")   # persisted
        from canopy.api import Api
        from canopy.model import Canopy
        c2 = Canopy(period=60.0, record=False)                      # a Canopy restart reads it back
        self.assertEqual(Api(c2, self.defaults).auto.desired()["state"], "stopped")
        self.power_cycle(False)
        self.assertTrue(self.wait(lambda: self.auto_events(), 3.0))
        time.sleep(0.3)
        self.assertEqual(self.starts(), [])
        ev = self.auto_events()
        self.assertEqual((ev[0]["severity"], ev[0]["params"]["result"]), ("info", "stopped"))
        # the next operator Start wants it started again
        code, out = self.api.root("start", {})
        self.assertEqual(code, 200, out)
        self.assertEqual(self.api.auto.desired()["state"], "started")

    def test_no_settings_alert(self):
        """(4) no usable settings: no start, a critical event."""
        self.ad.cfg["root"] = {}
        self.defaults["root"] = dict(AUTO)
        self.want_started()
        self.root.ap_up = False
        self.ad.after_link_up()
        self.assertTrue(self.wait(lambda: self.auto_events(), 3.0))
        ev = self.auto_events()[0]
        self.assertEqual((ev["severity"], ev["params"]["result"]), ("critical", "no_settings"))
        self.assertIn("root has no SoftAP and no saved settings", ev["text"])
        self.assertEqual(self.starts(), [])
        # a secured SoftAP without a password is no usable setting either
        self.ad.cfg["root"] = {k: v for k, v in CONF_ROOT.items() if k != "password"}
        conf, why = self.api.root_start_plan()
        self.assertIsNone(conf)
        self.assertIn("no password", why)

    def test_three_failures_back_off_alert(self):
        """(5) the start fails 3 times: tries 1, 2 (warning), 3 (critical), then the cool-down."""
        self.want_started()
        self.root.softap_fail = 10
        self.root.ap_up = False
        self.ad.after_link_up()
        self.assertTrue(self.wait(lambda: len(self.auto_events()) >= 3, 5.0))
        time.sleep(0.6)
        self.assertEqual(len(self.starts()), 3)                # no 4th within the cool-down
        ev = self.auto_events()
        self.assertEqual([(e["severity"], e["params"]["result"], e["params"]["tries"]) for e in ev],
                         [("warning", "failed", 1), ("warning", "failed", 2), ("critical", "failed", 3)])
        self.assertIn("failed 3 times in a row", ev[2]["text"])
        st = self.api.auto.status()
        self.assertEqual(st["failures"], 3)
        self.assertGreater(st["pending_at"], time.time() + 20)     # the cool-down (30 s here)
        # a root reset during the cool-down does not make the next try sooner
        self.power_cycle(False)
        time.sleep(0.6)
        self.assertEqual(len(self.starts()), 3)
        # an operator Start that works resets the count
        self.root.softap_fail = 0
        self.assertEqual(self.api.root("start", {})[0], 200)
        self.assertEqual(self.api.auto.status()["failures"], 0)

    def test_switch_off_and_fota_link(self):
        self.want_started()
        code, out = self.api.root_settings_post({"auto_start": False})
        self.assertEqual((code, out["auto_start"]["enabled"], out["auto_start"]["override"]), (200, False, False))
        self.root.ap_up = False
        self.ad.after_link_up()
        self.assertTrue(self.wait(lambda: self.auto_events(), 3.0))
        self.assertEqual(self.auto_events()[0]["params"]["result"], "off")
        self.assertEqual(self.starts(), [])
        self.assertEqual(self.api.root_settings_post({"auto_start": "x"})[0], 400)
        self.assertEqual(self.api.root_settings_post({"auto_start": None})[1]["auto_start"]["enabled"], True)
        # a FOTA chain job holding the link: put off, started once it is over
        self.c.fota_job_link = True
        try:
            self.ad.after_link_up()
            time.sleep(0.8)
            self.assertEqual(self.starts(), [])
        finally:
            self.c.fota_job_link = False
        self.assertTrue(self.wait(lambda: self.starts(), 3.0))

    def test_desired_from_old_root_conf_and_seen_up(self):
        api = self.api
        self.assertIsNone(api.auto.desired())
        # a root_conf.json from before the desired state: a start recorded -> started
        api.save_root_conf({"freq": "918.0@4", "ssid": "wsio_tree", "security": "wpa3-sae", "country": "US"}, "at_uart")
        d = api.auto.desired()
        self.assertEqual((d["state"], d.get("inferred")), ("started", True))
        api.root_conf.pop("ts")
        api.root_conf.pop("ssid")
        self.assertIsNone(api.auto.desired())
        # nothing known: not started, a warning
        self.root.ap_up = False
        self.ad.after_link_up()
        self.assertTrue(self.wait(lambda: self.auto_events(), 3.0))
        self.assertEqual(self.auto_events()[0]["params"]["result"], "unknown")
        self.assertEqual(self.starts(), [])
        # the SoftAP seen up (restored, or started by anyone): wanted started from then on, kept by a later start
        self.root.ap_up = True
        self.ad.after_link_up()
        self.assertTrue(self.wait(lambda: (api.auto.desired() or {}).get("state") == "started"))
        self.assertEqual(api.auto.desired()["by"], "seen_up")
        api.save_root_conf({"freq": "918.0@4", "ssid": "x", "security": "open", "country": "US"}, "at_uart")
        self.assertEqual(api.auto.desired()["by"], "seen_up")


class RootResetTest(AutoBase):
    """A root reset seen as wsio-console prints it (at_spi: "[EVT ] target booted (reason 0x1)", bench 11-06 - no
    +BOOT there), and one not seen at all (the safety net)."""

    def test_console_target_booted(self):
        import fake_atroot
        from canopy.adapters.at_spi import AtSpiAdapter
        from canopy.adapters.wsio_app import parse_console_tagged
        self.assertEqual(parse_console_tagged("EVT", "target booted (reason 0x1)"), [{"t": "_boot", "reason": "0x1"}])
        self.assertEqual(parse_console_tagged("SYS", "+BOOT:0x10"), [{"t": "_boot", "reason": "0x10"}])
        ad = AtSpiAdapter(self.c, {"fifo": "/nonexistent", "log": "/nonexistent", "node_poll_delay_s": 120,
                                   "root": dict(self.root_cfg, auto_start_after_s="30")})
        ad.ready = True
        self.c.source = ad
        self.api.auto.after_s = 30.0           # the check would run later: only that it is armed matters here

        def out(line):
            tag, text = fake_atroot.console_urc(line)
            ad._line("12:00:00.000 [%-4s] %s" % (tag, text))
        root = fake_atroot.Root(out)
        root.boot_delay = (0.0, 0.0)
        root.fc_record = False                 # fc clear: the root comes up without its SoftAP
        with self.c.lock:
            self.c.source_info["root"] = {"state": "up", "ap_up": True, "up_ts": 1.0}
        root.reboot("0x1")
        self.assertTrue(ad.node_held())                                       # the node poll waits
        self.assertGreater(ad._node_hold_until, time.time() + 100)
        r = self.c.source_info["root"]
        self.assertEqual((r.get("state"), r.get("reason"), r.get("ap_up"), r.get("up_ts")), ("boot", "0x1", None, None))
        with self.api.auto.lock:
            self.assertIsNotNone(self.api.auto.due)                           # the auto-start check armed
            self.assertEqual((self.api.auto.why, self.api.auto.boot_reason), ("boot", "0x1"))
            self.api.auto.due = None
        self.assertTrue(any(e["kind"] == "root" and (e.get("data") or {}).get("state") == "boot"
                            for e in self.c.events_since(0)["events"]))

    def test_safety_net_reset_not_seen(self):
        """No boot line at all: the table read that fails after one that worked asks AT+WSIO?; no SoftAP -> the
        reset's path (auto-start once, the node poll held); the reads that keep failing arm nothing more."""
        self.want_started()
        self.ad.cfg["node_poll_delay_s"] = 120
        self.ad.poll_tree()
        self.assertTrue(self.ad._tree_ok)
        self.ad._node_hold_until = 0.0
        self.root.ap_up = False                # reset, no fast connect record, its +BOOT lost
        self.ad.poll_tree()
        self.assertTrue(self.wait(lambda: self.auto_events(), 3.0))
        self.assertEqual(self.auto_events()[0]["params"]["why"], "lost")
        self.assertEqual(len(self.starts()), 1)
        self.assertGreater(self.ad._node_hold_until, time.time() + 100)
        # started again: reads work, nothing more armed
        self.assertTrue(self.wait(lambda: self.root.ap_up, 3.0))
        self.ad.poll_tree()
        self.assertTrue(self.ad._tree_ok)
        time.sleep(0.6)
        self.assertEqual(len(self.starts()), 1)

    def test_safety_net_quiet_while_softap_up(self):
        """A read that fails with the SoftAP up (busy, a lost reply) arms nothing."""
        self.ad.poll_tree()
        self.ad._node_hold_until = 0.0
        self.ad._tree_read_result(False)
        time.sleep(0.5)
        self.assertEqual(self.auto_events(), [])
        self.assertFalse(self.ad.node_held())


class NodePollHoldTest(AutoBase):
    def test_start_holds_node_poll(self):
        """A SoftAP start holds the node poll node_poll_delay_s - also when no ROOT_UP is seen (field 11-06)."""
        self.ad.cfg["node_poll_delay_s"] = 120
        self.root.start_urc = False
        self.ad._node_hold_until = 0.0
        t0 = time.time()
        code, out = self.api.root("start", {})
        self.assertEqual(code, 200, out)
        self.assertGreaterEqual(self.ad._node_hold_until, t0 + 119)
        self.assertAlmostEqual(out["node_poll_hold_until"], self.ad._node_hold_until, delta=0.5)
        self.ad._node_hold_until = 0.0
        self.api.root("restart", {"mode": "softap"})
        self.assertGreaterEqual(self.ad._node_hold_until, t0 + 119)
        # a stop or a dry run holds nothing
        self.ad._node_hold_until = 0.0
        self.api.root("start", {"dry_run": True})
        self.api.root("stop", {})
        self.assertEqual(self.ad._node_hold_until, 0.0)
        # the node cycle stays off meanwhile
        self.ad.hold_node_poll(60)
        self.ad.tree_rows = [("88:57:1d:f1:e0:f1", 1)]
        self.ad.last_node_poll = None
        self.ad._node_cycle(threading.Event())
        self.assertIsNone(self.ad.last_node_poll)

    def test_hold_survives_wall_clock_jump(self):
        """Field 11-05 X17/X18: the Pi boots ~25 min behind (fake-hwclock), the link comes up and holds the node
        poll, then NTP steps the clock forward. The hold still lasts node_poll_delay_s (time.monotonic()); its wall
        time in the API follows the stepped clock."""
        self.ad.cfg.update(node_poll_delay_s=300, node_poll_s=1)
        self.ad.tree_rows = [("88:57:1d:f1:e0:f1", 1)]
        self.ad.last_node_poll = None
        self.ad.hold_node_poll()
        real_time, real_mono = time.time, time.monotonic
        m0 = real_mono()
        jumped = lambda: real_time() + 1500.0                      # noqa: E731 - NTP: +25 min
        with mock.patch("time.time", jumped):
            self.assertTrue(self.ad.node_held())
            self.ad._node_cycle(threading.Event())
            self.assertIsNone(self.ad.last_node_poll)              # still held: nobody asked
            self.assertGreater(self.ad._node_hold_until, time.time() + 290)
            self.assertAlmostEqual(self.api.runtime()["node_hold_until"], time.time() + 300, delta=2)
            self.assertIsNotNone(self.api.ctl.poll_state()["node_hold_until"])
            # ... and it ends after node_poll_delay_s of monotonic time, not before
            with mock.patch("time.monotonic", lambda: m0 + 299.0):
                self.assertTrue(self.ad.node_held())
            with mock.patch("time.monotonic", lambda: m0 + 301.0):
                self.assertFalse(self.ad.node_held())
                self.assertEqual(self.ad._node_hold_until, 0.0)
        # a clock stepped back does not stretch it either
        with mock.patch("time.time", lambda: real_time() - 1500.0):
            self.assertTrue(self.ad.node_held())
            self.assertLess(self.ad._node_hold_until, time.time() + 301)

    def test_auto_start_due_survives_wall_clock_jump(self):
        """The auto-start's grace delay is monotonic too: a clock stepped forward right after the root came up
        neither runs the check early nor moves pending_at off the stepped clock."""
        auto = self.api.auto
        with auto.lock:
            auto.due = time.monotonic() + 60.0
        real_time = time.time
        with mock.patch("time.time", lambda: real_time() + 1500.0):
            st = auto.status()
            self.assertAlmostEqual(st["pending_at"], time.time() + 60.0, delta=2)
        with auto.lock:
            self.assertGreater(auto.due - time.monotonic(), 55.0)
            auto.due = None

    def test_boot_holds_node_poll(self):
        self.ad.cfg["node_poll_delay_s"] = 120
        self.ad._node_hold_until = 0.0
        self.power_cycle(False)
        self.assertTrue(self.wait(lambda: self.ad._node_hold_until > time.time() + 100))


if __name__ == "__main__":
    unittest.main()
