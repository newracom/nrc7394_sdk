"""The AT adapters' shared part (canopy/adapters/at_common.py): password masking, root control, argument checks.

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

PW = "s3cret_pw"
ROOT = {"freq": "918.0@4", "ssid": "wsio_t", "security": "wpa3-sae", "password": PW, "country": "US"}


def make_fake(canopy, replies=None, cfg=None):
    """An AtAdapterBase that answers from `replies` {command prefix: ok / Result} instead of a device."""
    from canopy.adapters.at_common import AtAdapterBase
    from canopy.adapters.base import Result

    class FakeAt(AtAdapterBase):
        name = "at_fake"

        def __init__(self, c, cfg_):
            super().__init__(c, cfg_)
            self.sent = []

        def open(self, cfg_):
            pass

        def close(self):
            self.stop_poller()

        def send(self, cmd, timeout=3.0):
            self.sent.append(cmd)
            for pre, how in sorted((replies or {}).items(), key=lambda kv: -len(kv[0])):
                if cmd.startswith(pre):
                    if isinstance(how, Result):
                        how.cmd = cmd
                        return how
                    return Result(how, cmd=cmd, end="ok" if how else "error",
                                  error=None if how else "the root answered ERROR")
            return Result(True, cmd=cmd, end="ok")

    return FakeAt(canopy, cfg or {"root": dict(ROOT)})


class AtCommonTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.model import Canopy
        self.c = Canopy(period=15.0, record=False)

    def tearDown(self):
        self.c.set_source(None, {"type": "none", "connected": False})
        shutil.rmtree(self.tmp, ignore_errors=True)

    # -- password masking ----------------------------------------------------------------------------------
    def test_mask_secrets(self):
        from canopy.adapters.at_common import mask_secrets
        cases = [
            ('AT+WSOFTAP=918.0@4,"ssid","wpa3-sae","%s"' % PW, 'AT+WSOFTAP=918.0@4,"ssid","wpa3-sae","****"'),
            ("12:00:00.000 [CMD ] at AT+WSOFTAP=918.0@4,\"a,b\",\"wpa2\",\"%s\"" % PW,
             "12:00:00.000 [CMD ] at AT+WSOFTAP=918.0@4,\"a,b\",\"wpa2\",\"****\""),
            ("at+wsoftap=918.0@4,ssid,wpa2,%s" % PW, 'at+wsoftap=918.0@4,ssid,wpa2,"****"'),
            ('AT+WSOFTAP=918.0@4,"open_ssid"', 'AT+WSOFTAP=918.0@4,"open_ssid"'),
            ("AT+WSOFTAP=0", "AT+WSOFTAP=0"),
            ("+WSIO:1,1,1,0,0,2", "+WSIO:1,1,1,0,0,2"),
        ]
        for raw, want in cases:
            self.assertEqual(mask_secrets(raw), want)

    def test_root_start_dry_run_and_results_masked(self):
        ad = make_fake(self.c)
        out = ad.root_control("start", {"dry_run": True})
        self.assertTrue(out["ok"])
        self.assertNotIn(PW, repr(out))
        self.assertIn('AT+WSOFTAP=918.0@4,"wsio_t","wpa3-sae","****"', out["commands"])
        out = ad.root_control("restart", {"mode": "softap"})
        self.assertNotIn(PW, repr(out))
        self.assertTrue(any(PW in c for c in ad.sent))          # the root got the real password

    # -- AT arguments ----------------------------------------------------------------------------------------
    def test_unquotable_values_refused_not_altered(self):
        from canopy.adapters.at_common import at_quote
        self.assertEqual(at_quote("my ssid,1", "ssid"), '"my ssid,1"')
        for bad in ('a"b', "a\rb", "a\nb", "a\0b"):
            with self.assertRaises(ValueError):
                at_quote(bad, "ssid")
        ad = make_fake(self.c)
        for body in ({"ssid": 'x"y'}, {"password": 'p"w'}, {"country": "U\nS"}, {"freq": "918"},
                     {"freq": "918.0@4,\"evil\""}, {"freq": "abc@4"}):
            with self.assertRaises(ValueError, msg=repr(body)):
                ad.root_control("start", dict(body, dry_run=True))
        self.assertTrue(ad.root_control("start", {"freq": "917@2", "dry_run": True})["ok"])

    def test_api_root_and_console_answer_400_invalid(self):
        from canopy.api import Api
        api = Api(self.c)
        ad = make_fake(self.c)
        self.c.source = ad                     # as set_source() would
        code, out = api.root("start", {"ssid": 'x"y', "dry_run": True})
        self.assertEqual((code, out["code"]), (400, "INVALID"))
        for t in ("nan", "inf", "-inf", 0, -1, "x", [1]):
            code, out = api.console({"line": "AT", "timeout": t})
            self.assertEqual((code, out.get("code")), (400, "INVALID"), repr(t))
        code, out = api.console({"line": "AT", "timeout": 600})          # clamped to 60 s, not refused
        self.assertEqual(code, 200)
        code, out = api.console({"line": "AT", "timeout": 0.5})
        self.assertEqual((code, out["ok"]), (200, True))
        self.c.source = None

    # -- root control: stations, deauth, restart ------------------------------------------------------------
    def test_stations_follow_the_table(self):
        from canopy.adapters.base import Result
        rows = ['+WSIOTREE:"02:00:00:00:00:01",1,"88:57:1d:00:00:01",100,-40,0',
                '+WSIOTREE:"02:00:00:00:00:03",2,"02:00:00:00:00:01",100,-50,0']
        ad = make_fake(self.c, {"AT+WSIOTREE?": Result(True, rows, end="ok")})
        ad.handle_events([{"t": "sta", "mac": "02:00:00:00:00:02", "joined": True}])   # left without a DISCONNECT
        self.assertEqual(ad.station_list()[0], ["02:00:00:00:00:02"])
        ad.poll_tree()
        macs, ts = ad.station_list()
        self.assertEqual(macs, ["02:00:00:00:00:01"])                 # replaced, not added to; hop 2 not a station
        self.assertIsNotNone(ts)
        # a truncated or failed table changes nothing
        ad2 = make_fake(self.c, {"AT+WSIOTREE?": Result(True, rows[:1] + ['+WSIOTREE:"TRUNCATED",40,32'], end="ok")})
        ad2.handle_events([{"t": "sta", "mac": "02:00:00:00:00:02", "joined": True}])
        ad2.poll_tree()
        self.assertEqual(ad2.station_list()[0], ["02:00:00:00:00:02"])

    def test_deauth_all_goes_on_after_an_error(self):
        from canopy.adapters.base import Result
        ad = make_fake(self.c, {"AT+WSIOTREE?": Result(False, [], end="timeout"),
                                "AT+WDEAUTH=02:00:00:00:00:02": False})
        for i in (1, 2, 3):
            ad.handle_events([{"t": "sta", "mac": "02:00:00:00:00:0%d" % i, "joined": True}])
        dry = ad.root_control("stop", {"mode": "deauth_all", "dry_run": True})
        self.assertEqual(len(dry["commands"]), 3)
        self.assertIn("list_as_of", dry)
        self.assertNotIn("AT+WSIOTREE?", ad.sent)                    # a dry run does not re-read the table
        out = ad.root_control("stop", {"mode": "deauth_all"})
        self.assertEqual([c for c in ad.sent if c.startswith("AT+WDEAUTH")],
                         ["AT+WDEAUTH=02:00:00:00:00:01", "AT+WDEAUTH=02:00:00:00:00:02", "AT+WDEAUTH=02:00:00:00:00:03"])
        self.assertFalse(out["ok"])
        self.assertEqual(out["failed"], ["02:00:00:00:00:02"])
        self.assertEqual(len(out["results"]), 3)

    def test_restart_starts_even_when_the_stop_fails(self):
        ad = make_fake(self.c, {"AT+WSOFTAP=0": False})
        out = ad.root_control("restart", {"mode": "softap"})
        self.assertTrue(out["ok"], out)
        self.assertTrue(out["stop_failed"])
        self.assertTrue(any(c.startswith("AT+WSOFTAP=918") for c in ad.sent))

    def test_station_set_safe_under_concurrent_change(self):
        ad = make_fake(self.c)
        stop = threading.Event()

        def churn():
            i = 0
            while not stop.is_set():
                i += 1
                ad.handle_events([{"t": "sta", "mac": "02:00:00:00:%02x:%02x" % (i >> 8 & 0xff, i & 0xff),
                                   "joined": i % 3 != 0}])
        th = threading.Thread(target=churn, daemon=True)
        th.start()
        try:
            for _ in range(200):
                ad.stop_commands("deauth_all", refresh=False)
        finally:
            stop.set()
            th.join(2)

    # -- the node-table poller -----------------------------------------------------------------------------
    def test_one_poller_per_adapter(self):
        ad = make_fake(self.c, cfg={"root": dict(ROOT), "tree_poll_s": 10})

        def alive():
            return [t for t in threading.enumerate() if t.name == ad.poller_name and t.is_alive()]
        for _ in range(5):                     # the link comes up again and again (reconnect, respawn)
            ad.start_poller()
        time.sleep(0.2)
        self.assertEqual(len(alive()), 1)
        ad.stop_poller(join=True)
        time.sleep(0.1)
        self.assertEqual(alive(), [])

    # -- replies: only the adapter's own stream, drained after a timeout ----------------------------------------
    def _uart(self, answer):
        """An at_uart whose writer answers through `answer(cmd)` -> [(delay_s, bytes)] fed to its line reader."""
        from canopy.adapters.at_uart import AtUartAdapter
        ad = AtUartAdapter(self.c, {"port": "/dev/canopy-test-none"})
        self.c.source = ad                     # as set_source() would, without opening the port

        def write_line(line):
            def later():
                for delay, data in answer(line):
                    time.sleep(delay)
                    if callable(data):
                        data()
                    else:
                        ad._feed(data)
            threading.Thread(target=later, daemon=True).start()
            return "sent"
        ad._write_line = write_line
        return ad

    def test_at_uart_reply_has_only_its_own_lines(self):
        ad = None

        def answer(cmd):
            return [(0.05, lambda: ad.emit({"t": "rep", "mac": "02:00:00:00:00:01", "hop": 1, "rssi": -40}, "x")),
                    (0.0, lambda: self.c.ingest("I (1234) debug console of the root", src=ad, tap=False)),
                    (0.0, b'+WSIORXD:3,"02:00:00:00:00:01","030102"\r\n'),
                    (0.0, b"+WSIO:1,1,1,0,0,2\r\nOK\r\n")]
        ad = self._uart(answer)
        r = ad.send("AT+WSIO?")
        self.assertEqual((r.ok, r.lines), (True, ["+WSIO:1,1,1,0,0,2"]))
        self.c.source = None

    def test_at_uart_echo_masked(self):
        from canopy.adapters.at_uart import AtUartAdapter
        ad = AtUartAdapter(self.c, {"port": "/dev/canopy-test-none"})
        self.c.source = ad
        ad._last_cmd = 'AT+WSOFTAP=918.0@4,"s","wpa2","%s"' % PW
        ad._feed(b'AT+WSOFTAP=918.0@4,"s","wpa2","' + PW.encode() + b'"\r\n')         # the echo we sent: dropped
        ad._feed(b' at+wsoftap=918.0@4,"s","wpa2","' + PW.encode() + b'"\r\n')        # an echo that differs
        evs = self.c.events_since(0)["events"]
        self.assertEqual(len(evs), 1)
        self.assertNotIn(PW, repr(evs))
        self.c.source = None

    def test_at_uart_late_ok_drained(self):
        def answer(cmd):
            if cmd == "AT+SLOW":
                return [(0.35, b"OK\r\n")]           # after the 0.2 s timeout, inside the drain
            return [(0.3, b"+X:1\r\nERROR\r\n")]        # without the drain the late OK would end this one
        ad = self._uart(answer)
        r1 = ad.send("AT+SLOW", 0.2)
        r2 = ad.send("AT+NEXT", 2.0)
        self.assertEqual(r1.end, "timeout")
        self.assertEqual((r2.end, r2.lines), ("error", ["+X:1"]))
        self.c.source = None

    def test_at_spi_console_echo_masked_in_log_and_session(self):
        from canopy.adapters.at_spi import AtSpiAdapter
        from canopy.model import Canopy
        c = Canopy(period=15.0, record=True)
        ad = AtSpiAdapter(c, {"fifo": "/nonexistent", "log": "/nonexistent"})
        c.source = ad                          # as set_source() would, without opening anything
        ad._line('12:00:00.000 [CMD ] at AT+WSOFTAP=918.0@4,"s","wpa2","%s"' % PW)
        evs = c.events_since(0)["events"]
        self.assertTrue(evs)
        self.assertNotIn(PW, repr(evs))
        c.session_fh.close()
        with open(c.session_path, encoding="utf-8") as f:
            rec = f.read()
        self.assertIn('\\"****\\"', rec)
        self.assertNotIn(PW, rec)
        c.source = None


if __name__ == "__main__":
    unittest.main()
