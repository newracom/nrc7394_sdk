"""B5: the AT link restarts itself when it stops answering (canopy/adapters/at_common.py link_stalled / relink).

Bench 11-06 (twice): after a root-only GPIO reset the HSPI / AT link stayed dead until `systemctl restart nrc-canopy`.
Now: LINK_STALL_TIMEOUTS AT commands in a row without a reply, or no answer to AT BOOT_PROBE_S after the root's
+BOOT, restart the adapter's link (at_spi: a new wsio-console; at_uart: the serial port opened again), at most once
per RELINK_MIN_GAP_S.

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
from canopy.adapters import at_common  # noqa: E402
from canopy.adapters.base import Result  # noqa: E402


def wait_for(fn, s=3.0):
    end = time.time() + s
    while time.time() < end:
        if fn():
            return True
        time.sleep(0.02)
    return fn()


class RelinkTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.model import Canopy
        self.c = Canopy(period=60.0, record=False)
        self.saved = (at_common.BOOT_PROBE_S, at_common.RELINK_MIN_GAP_S)

    def tearDown(self):
        at_common.BOOT_PROBE_S, at_common.RELINK_MIN_GAP_S = self.saved
        self.c.source = None
        shutil.rmtree(self.tmp, ignore_errors=True)

    def adapter(self, answer):
        c = self.c

        class Ad(at_common.AtAdapterBase):
            name = "at_test"

            def __init__(self):
                super().__init__(c, {})
                self.opened = True
                self.relinked = []
                self.sent = []

            def send(self, cmd, timeout=3.0):
                self.sent.append(cmd)
                return answer(cmd)

            def relink(self, why):
                self.relinked.append(why)
                return True
        ad = Ad()
        self.c.source = ad
        return ad

    def test_timeouts_in_a_row(self):
        ad = self.adapter(lambda cmd: Result(False, cmd=cmd, end="timeout"))
        ad.at("AT+WSIOTREE?")
        ad.at("AT+WSIOTREE?")
        self.assertEqual(ad.relinked, [])
        ad.at("AT+WSIOTREE?")
        self.assertTrue(wait_for(lambda: len(ad.relinked) == 1))
        self.assertIn("without a reply", ad.relinked[0])
        self.assertEqual(self.c.source_info.get("relinks"), 1)
        for _ in range(3):                      # again at once: within RELINK_MIN_GAP_S, not a second restart
            ad.at("AT+WSIOTREE?")
        time.sleep(0.2)
        self.assertEqual(len(ad.relinked), 1)

    def test_an_answer_resets_the_count(self):
        seq = iter(["timeout", "timeout", "ok", "timeout", "timeout"])
        ad = self.adapter(lambda cmd: Result(True, cmd=cmd, end=next(seq)))
        for _ in range(5):
            ad.at("AT")
        time.sleep(0.2)
        self.assertEqual(ad.relinked, [])

    def test_boot_probe(self):
        at_common.BOOT_PROBE_S = 0.05
        ad = self.adapter(lambda cmd: Result(False, cmd=cmd, end="timeout"))
        ad.handle_events([{"t": "_boot", "reason": "0x1"}])
        self.assertTrue(wait_for(lambda: len(ad.relinked) == 1))
        self.assertIn("after the root's reset", ad.relinked[0])
        self.assertEqual(ad.sent.count("AT"), at_common.BOOT_PROBE_TRIES)

    def test_boot_probe_answered(self):
        at_common.BOOT_PROBE_S = 0.05
        ad = self.adapter(lambda cmd: Result(True, cmd=cmd, end="ok"))
        ad.handle_events([{"t": "_boot", "reason": "0x1"}])
        self.assertTrue(wait_for(lambda: "AT" in ad.sent))
        time.sleep(0.2)
        self.assertEqual(ad.relinked, [])

    def test_busy_is_no_stall(self):
        at_common.BOOT_PROBE_S = 0.05
        ad = self.adapter(lambda cmd: Result(False, cmd=cmd, end="busy"))   # a FOTA job owns the link
        ad.handle_events([{"t": "_boot", "reason": "0x1"}])
        time.sleep(0.3)
        self.assertEqual(ad.relinked, [])

    def test_at_spi_kills_its_console(self):
        from canopy.adapters.at_spi import AtSpiAdapter

        class Proc(object):
            killed = False

            def poll(self):
                return None

            def kill(self):
                Proc.killed = True
        ad = AtSpiAdapter(self.c, {})
        self.c.source = ad
        ad.mode, ad.proc, ad.ready = "spawn", Proc(), True
        self.assertTrue(ad.relink("test"))
        self.assertTrue(Proc.killed)
        self.assertFalse(ad.ready)
        ad.mode = "fifo"
        self.assertFalse(ad.relink("test"))

    def spi(self):
        """an at_spi adapter up (its console spawned), relink recorded instead of done"""
        from canopy.adapters.at_spi import AtSpiAdapter
        ad = AtSpiAdapter(self.c, {})
        self.c.source = ad
        ad.opened, ad.ready, ad.mode = True, True, "spawn"
        self.c.update_source_info(ad, connected=True, detail="")
        ad.relinked = []
        ad.relink = lambda why: ad.relinked.append(why) or True
        return ad

    def test_bench_1109_read_failures(self):
        """The bench's log after a root-only reset (11-09, 2 of 5): the root booted, wsio-console's reads failed
        once a second, no [AT] line, /api/connection still connected."""
        ad = self.spi()
        ad._line("12:01:00.100 [EVT ] target booted (reason 0x5)")
        for i in range(4):
            ad._line("wsio_host: read failed (Operation not permitted)")
        self.assertEqual(ad.relinked, [])
        ad._line("wsio_host: read failed (Operation not permitted)")
        self.assertTrue(wait_for(lambda: len(ad.relinked) == 1))
        self.assertIn("HSPI reads failed", ad.relinked[0])
        # the connection is not connected (stalled) from the stall on, not "connected" with no rows
        self.assertFalse(self.c.source_info["connected"])
        self.assertTrue(self.c.source_info["stalled"])
        self.assertIn("stalled", self.c.source_info["detail"])
        # the new console comes up ("ready"): connected again
        ad.ready = False
        ad._link_up = type(ad)._link_up.__get__(ad)
        ad.start_poller = lambda relink=True: None
        ad._link_up()
        self.assertTrue(self.c.source_info["connected"])
        self.assertFalse(self.c.source_info["stalled"])

    def test_read_failure_cleared_by_the_root(self):
        ad = self.spi()
        for i in range(4):
            ad._line("wsio_host: read failed (Operation not permitted)")
        ad._line("12:01:03.000 [AT  ] +WSIO:1,1,1,0,1,3")       # a line of the root between them
        for i in range(4):
            ad._line("wsio_host: read failed (Operation not permitted)")
        time.sleep(0.1)
        self.assertEqual(ad.relinked, [])
        ad._line("wsio_host: the host interface does not recover: giving up")
        self.assertTrue(wait_for(lambda: len(ad.relinked) == 1))

    def test_stall_within_the_gap_waits(self):
        at_common.RELINK_MIN_GAP_S = 0.3
        ad = self.adapter(lambda cmd: Result(False, cmd=cmd, end="timeout"))
        ad.link_stalled("first")
        self.assertTrue(wait_for(lambda: len(ad.relinked) == 1))
        ad.link_stalled("again")                # within the gap: not now ...
        time.sleep(0.05)
        self.assertEqual(len(ad.relinked), 1)
        self.assertFalse(self.c.source_info.get("connected"))
        self.assertTrue(wait_for(lambda: len(ad.relinked) == 2, 2.0))   # ... when the gap is over, still stalled
        # an answer: healthy, no restart pending
        ad.ready = True
        ad._note_reply(Result(True, cmd="AT", end="ok"))
        self.assertIsNone(ad._stalled)

    def test_at_uart_closes_its_port(self):
        from canopy.adapters.at_uart import AtUartAdapter

        class Ser(object):
            closed = False

            def close(self):
                Ser.closed = True
        ad = AtUartAdapter(self.c, {"port": "/dev/null"})
        self.c.source = ad
        ad.ser, ad.ready = Ser(), True
        self.assertTrue(ad.relink("test"))
        self.assertTrue(Ser.closed)
        self.assertFalse(ad.ready)


if __name__ == "__main__":
    unittest.main()
