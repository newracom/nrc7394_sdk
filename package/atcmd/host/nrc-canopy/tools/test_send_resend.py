"""The Send job's automatic resend (POST /api/send "resend", [app] send_resend; SWQV-2061 O6): the unicast rows left
without an ACK are sent again, up to that many more rounds, each after the same ACK wait; an ACK of any try counts
(AT: by (mac, seq), each try a new seq; SDK reboot: the node info check against the first try); 0 is the send of before; never a broadcast, a raw frame or an unchecked reboot; a cancel stops between rounds.
Stubs only: an AT root that answers AT+WSIOSEND by the node's CTRL ACK.

    python3 -m unittest discover tools
"""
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

FAST = {"ack_wait_s": 1}


class Base(unittest.TestCase):
    MACS = ["02:ca:10:00:00:01", "02:ca:10:00:00:02", "02:ca:10:00:00:03"]

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.model import Canopy
        self.c = Canopy(period=60.0, record=False)
        for m in self.MACS:
            self.c.ingest_event({"t": "rep", "mac": m, "hop": 1, "bssid": "88:57:1d:f1:e1:76", "rssi": -50})

    def tearDown(self):
        self.c.source = None
        self.c.set_source(None, {"type": "none", "connected": False})
        shutil.rmtree(self.tmp, ignore_errors=True)

    def api(self, app=None):
        from canopy.api import Api
        return Api(self.c, {"interface": {}, "root": {}, "app": dict(app or {})})

    def run_job(self, api, b, wait=60):
        code, r = api.send_post(b)
        self.assertEqual(code, 200, r)
        api.ctl.thread.join(wait)
        self.assertFalse(api.ctl.running())
        return api.send_get()[1]["job"]

    def rows(self, j):
        return {r["mac"]: r for r in j["rows"]}


def fake_at(canopy, answer):
    """An AT root: AT+WSIOSEND="<mac>",n,"<frame hex>" is taken (OK); answer(mac, k, seq) -> None (no ACK) or the
    seq to ACK (this try's or an earlier one's) 0.05 s later, k the try to that node (1, 2, ..). `sent` keeps
    (mac, seq) of each frame."""
    from canopy.adapters.at_common import AtAdapterBase
    from canopy.adapters.base import Result

    class FakeAt(AtAdapterBase):
        def __init__(self, c, cfg_):
            super().__init__(c, cfg_)
            self.name = "at_uart"
            self.sent = []

        def open(self, cfg_):
            self.ready = True

        def close(self):
            self.stop_poller()

        def _write_line(self, line):
            return "sent"

        def send(self, cmd, timeout=3.0):
            if not cmd.startswith("AT+WSIOSEND="):
                return Result(False, cmd=cmd, end="error")
            a = cmd[len("AT+WSIOSEND="):].split(",")
            mac = a[0].strip('"').lower()
            fr = bytes.fromhex(a[2].strip('"'))
            seq = fr[2] << 8 | fr[3]
            self.sent.append((mac, seq))
            k = sum(1 for m, _ in self.sent if m == mac)
            s = answer(mac, k, seq, [q for m, q in self.sent if m == mac])
            if s is not None:
                threading.Timer(0.05, lambda: self.c.ingest_event(
                    {"t": "ack", "mac": mac, "cmd": "app_ctrl", "aseq": s, "res": 1})).start()
            return Result(True, cmd=cmd, end="ok")
    return FakeAt(canopy, {"root": {}})


def at_src(c, answer):
    ad = fake_at(c, answer)
    c.set_source(ad, {"type": "serial", "adapter": "at_uart", "connected": True})
    return ad


class AtResendTest(Base):
    def test_recovers_a_row(self):
        """Node 2's first frame is lost: the resend round sends it again, its ACK makes the row ok after 2 tries;
        the others answered the first time (1 try, no second frame)."""
        api = self.api()
        ad = at_src(self.c, lambda mac, k, seq, seqs: None if (mac == self.MACS[1] and k == 1) else seq)
        j = self.run_job(api, dict(FAST, action="light_on", targets="all", resend=2))
        rows = self.rows(j)
        self.assertEqual(j["counts"], {"ok": 3})
        self.assertEqual((rows[self.MACS[1]]["status"], rows[self.MACS[1]]["tries"]), ("ok", 2))
        self.assertEqual((rows[self.MACS[0]]["tries"], rows[self.MACS[2]]["tries"]), (1, 1))
        self.assertEqual([m for m, _ in ad.sent].count(self.MACS[1]), 2)
        self.assertEqual(len(ad.sent), 4)                     # no third round: nothing left to send again
        self.assertEqual((j["resend"], j["rounds"], j["round"], j["state"]), (2, 3, 2, "done"))
        s1, s2 = [s for m, s in ad.sent if m == self.MACS[1]]
        self.assertNotEqual(s1, s2)                           # each try its own seq

    def test_ack_of_an_earlier_try_counts(self):
        """Node 1's first ACK comes only while the resend round runs (after its second frame), the second try is
        never answered: the row is ok, 2 tries, the ACK of try 1."""
        api = self.api()
        ad = at_src(self.c, lambda mac, k, seq, seqs: (seqs[0] if k == 2 else None) if mac == self.MACS[0] else seq)
        j = self.run_job(api, dict(FAST, action="light_off", targets="all", resend=3))
        r = self.rows(j)[self.MACS[0]]
        self.assertEqual((r["status"], r["tries"], r["ack_try"]), ("ok", 2, 1))
        self.assertIsNotNone(r["rtt_ms"])
        self.assertEqual(j["counts"], {"ok": 3})
        self.assertEqual([m for m, _ in ad.sent].count(self.MACS[0]), 2)    # no third try after the ACK

    def test_zero_is_the_send_of_before(self):
        """resend 0 (asked, or no field and no [app] send_resend): one frame per node, the silent one no_ack after
        one try, one round."""
        for b in ({"resend": 0}, {}):
            api = self.api()
            ad = at_src(self.c, lambda mac, k, seq, seqs: None if mac == self.MACS[2] else seq)
            code, plan = api.send_post(dict(FAST, action="light_on", targets="all", dry_run=True, **b))
            self.assertEqual((code, plan["resend"], plan["rounds"], plan["resend_not"]), (200, 0, 1, None))
            j = self.run_job(api, dict(FAST, action="light_on", targets="all", **b))
            rows = self.rows(j)
            self.assertEqual(j["counts"], {"ok": 2, "no_ack": 1})
            self.assertEqual((rows[self.MACS[2]]["status"], rows[self.MACS[2]]["tries"]), ("no_ack", 1))
            self.assertNotIn("ack_try", rows[self.MACS[0]])
            self.assertEqual(len(ad.sent), 3)
            self.assertEqual((j["rounds"], j["round"]), (1, 1))
            self.c.set_source(None, {"type": "none", "connected": False})

    def test_config_default_and_range(self):
        api = self.api({"send_resend": "2"})
        at_src(self.c, lambda mac, k, seq, seqs: seq)
        self.assertEqual(api.send_get()[1]["resend_default"], 2)
        self.assertEqual(api.send_get()[1]["resend_range"], [0, 5])
        code, plan = api.send_post({"action": "light_on", "targets": "all", "dry_run": True})
        self.assertEqual((code, plan["resend"], plan["rounds"]), (200, 2, 3))
        code, plan = api.send_post({"action": "light_on", "targets": "all", "dry_run": True, "resend": 0})
        self.assertEqual((plan["resend"], plan["rounds"]), (0, 1))            # the request's wins
        for bad in (6, -1, "x", 1.5, True):
            code, r = api.send_post({"action": "light_on", "targets": "all", "dry_run": True, "resend": bad})
            self.assertEqual(code, 400, bad)
        self.assertEqual(self.api({"send_resend": "9"}).ctl.resend_default(), 0)   # out of range: RESEND_DEFAULT
        self.assertEqual(self.api().ctl.resend_default(), 0)

    def test_cancel_between_rounds(self):
        """A cancel during round 1's ACK wait: no round 2, the silent row stays no_ack after 1 try, aborted."""
        api = self.api()
        ad = at_src(self.c, lambda mac, k, seq, seqs: None if mac == self.MACS[1] else seq)
        code, r = api.send_post({"action": "light_on", "targets": "all", "resend": 3, "ack_wait_s": 2})
        self.assertEqual(code, 200, r)
        time.sleep(0.8)                                        # the frames out, round 1's ACK wait runs
        self.assertEqual(api.send_post({"cancel": True})[0], 200)
        api.ctl.thread.join(20)
        j = api.send_get()[1]["job"]
        row = self.rows(j)[self.MACS[1]]
        self.assertEqual(j["state"], "aborted")
        self.assertEqual((row["status"], row["tries"]), ("no_ack", 1))
        self.assertIn("cancelled: not sent again", row["detail"])
        self.assertEqual(len(ad.sent), 3)

    def test_not_resent_actions(self):
        """raw and the app REBOOT go once whatever resend says (the plan and the action list say why); the app
        ping (GET) and the report settings are resent."""
        api = self.api({"controls": "light, ctrl"})
        ad = at_src(self.c, lambda mac, k, seq, seqs: None)
        acts = {x["name"]: x for x in api.send_get()[1]["actions"]}
        self.assertIsNone(acts["light_on"]["resend_not"])
        self.assertIsNone(acts["ping"]["resend_not"])
        self.assertIsNone(acts["report"]["resend_not"])
        self.assertIn("reboot", acts["reboot"]["resend_not"])
        self.assertIn("hand-made", acts["raw"]["resend_not"])
        code, plan = api.send_post({"action": "reboot", "targets": [self.MACS[0]], "resend": 2, "dry_run": True})
        self.assertEqual((code, plan["how"], plan["rounds"]), (200, "app", 1))
        self.assertIn("reboot", plan["resend_not"])
        j = self.run_job(api, dict(FAST, action="raw", hex="0513000101", targets=[self.MACS[0]], resend=2))
        self.assertEqual((j["rows"][0]["status"], j["rows"][0]["tries"], j["rounds"]), ("no_ack", 1, 1))
        self.assertEqual(len(ad.sent), 1)


class SdkResendTest(Base):
    """The SDK reboot on an AT root: sent again only to a node whose plain node info says it did not reboot."""

    def setUp(self):
        super().setUp()
        from canopy import control
        self._vr = control.VERIFY_REBOOT_S, control.VERIFY_RETRY_S
        control.VERIFY_REBOOT_S, control.VERIFY_RETRY_S = 0.0, 0.1

    def tearDown(self):
        from canopy import control
        control.VERIFY_REBOOT_S, control.VERIFY_RETRY_S = self._vr
        super().tearDown()

    def fake(self, behave):
        """AT+WSIOTREE="<mac>" / AT+CANOPYNCTRL="<mac>",op: behave(mac, op, k) -> "answer" (the control taken / the info), "plain" (a plain
        info, no reboot), None (no answer); k the command count to that node."""
        from test_node_mcs import urc
        from canopy.adapters.at_common import AtAdapterBase
        from canopy.adapters.base import Result
        from canopy.adapters.wsio_app import parse_at_urc

        class FakeAt(AtAdapterBase):
            def __init__(self, c, cfg_):
                super().__init__(c, cfg_)
                self.name = "at_uart"
                self.log = []

            def open(self, cfg_):
                self.ready = True

            def close(self):
                self.stop_poller()

            def _write_line(self, line):
                return "sent"

            def send(self, cmd, timeout=3.0):
                a = cmd.split("=", 1)[1].split(",")
                mac = a[0].strip('"').lower()
                op = int(a[1]) if len(a) > 1 else 0
                self.log.append((mac, op))
                k = sum(1 for m, o in self.log if m == mac and o == op)
                how = behave(mac, op, k)
                if how:
                    line = urc(mac.upper(), 7, op if how == "answer" else 0, 0 if how == "answer" and op else 255)

                    def answer():
                        self.c.ingest(line, src=self)
                        self.handle_events(parse_at_urc(line), line)
                    threading.Timer(0.05, answer).start()
                return Result(True, cmd=cmd, end="ok")
        ad = FakeAt(self.c, {"root": {}})
        self.c.set_source(ad, {"type": "serial", "adapter": "at_uart", "connected": True})
        return ad

    def test_reboot_resent_when_info_says_not_done(self):
        m0, m1 = self.MACS[0], self.MACS[1]

        def behave(mac, op, k):
            if op == 0:
                return "plain" if mac == m0 else None        # m0's info: no reboot; m1: nothing at all
            if mac in (m0, m1) and k == 1:
                return None                                  # the first reboot of both lost
            return "answer"
        ad = self.fake(behave)
        api = self.api()
        j = self.run_job(api, {"action": "reboot", "targets": [m0, m1], "resend": 2, "gap_s": 0})
        rows = self.rows(j)
        self.assertEqual((rows[m0]["status"], rows[m0]["tries"]), ("ok", 2))
        # m1: no node info after it - whether it rebooted is not known, so never a second reboot
        self.assertEqual((rows[m1]["status"], rows[m1]["tries"]), ("no_ack", 1))
        self.assertIn("not sent again", rows[m1]["detail"])
        self.assertEqual([x for x in ad.log if x == (m1, 1)], [(m1, 1)])

    def test_reboot_zero_unchanged(self):
        self.fake(lambda mac, op, k: "plain" if op == 0 else None)
        api = self.api()
        j = self.run_job(api, {"action": "reboot", "targets": [self.MACS[0]], "gap_s": 0})
        r = j["rows"][0]
        self.assertEqual((r["status"], r["tries"]), ("no_ack", 1))
        self.assertNotIn("not sent again", r["detail"])
        self.assertIn("no reboot", r["detail"])


if __name__ == "__main__":
    unittest.main()
