"""The nodes' report mode and period (sample_wsio_tree CTRL RCFG 0x19 over an ATCMD root's AT+WSIOSEND): the frame,
its ACK and the LINKSTAT fields 28 / 29 decoded into the node's report_mode / report_period, the send (POST /api/send
{action: "report"}) with a result per node, and the node poll that follows a send to every node (periodic: rare,
poll: back to the period it had; GET /api/report).

    python3 -m unittest discover tools
"""
import os
import shutil
import sys
import tempfile
import threading
import unittest

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, TOP)
sys.path.insert(0, os.path.join(TOP, "tools"))

from canopy import paths  # noqa: E402

MAC1 = "02:ca:10:00:00:01"


def rcfg_ack(seq, res, mode, period):
    """The node's ACK of an RCFG: [0x81][seq][state][0x19][res][mode][period BE]."""
    return bytes([0x05, 0x81, seq >> 8, seq & 0xFF, 0, 0x19, res, mode, period >> 8, period & 0xFF])


def rxd(mac, frame):
    return '+WSIORXD:%d,"%s","%s"' % (len(frame), mac.upper(), frame.hex().upper())


def pb_u32(field, v):
    out = []
    for x in (field << 3, v):
        while True:
            b = x & 0x7F
            x >>= 7
            out.append(b | (0x80 if x else 0))
            if not x:
                break
    return bytes(out)


class DecodeTest(unittest.TestCase):
    def test_ack(self):
        from canopy.adapters.wsio_app import parse_at_urc
        ev = parse_at_urc(rxd(MAC1, rcfg_ack(0x1234, 0, 0, 60)))[0]
        self.assertEqual((ev["t"], ev["cmd"], ev["aseq"], ev["rcfg"], ev["report_mode"], ev["report_period"]),
                         ("ack", "app_ctrl", 0x1234, "ok", "periodic", 60))
        ev = parse_at_urc(rxd(MAC1, rcfg_ack(7, 1, 1, 3600)))[0]
        self.assertEqual((ev["rcfg"], ev["report_mode"], ev["report_period"]), ("refused", "poll", 3600))
        ev = parse_at_urc(rxd(MAC1, rcfg_ack(7, 2, 1, 120)))[0]
        self.assertEqual(ev["rcfg"], "not_saved")
        # any other ACK as before: no report keys
        ev = parse_at_urc(rxd(MAC1, bytes([0x05, 0x81, 0, 9, 1])))[0]
        self.assertEqual((ev["aseq"], ev["res"]), (9, 1))
        self.assertNotIn("rcfg", ev)
        self.assertNotIn("report_mode", ev)
        # a ROOTJOIN ACK (6 bytes, op 0x18) is not one
        ev = parse_at_urc(rxd(MAC1, bytes([0x05, 0x81, 0, 9, 0, 0x18, 1])))[0]
        self.assertNotIn("rcfg", ev)

    def test_linkstat(self):
        from canopy.adapters.wsio_app import decode_linkstat
        d = decode_linkstat(pb_u32(28, 0) + pb_u32(29, 120))
        self.assertEqual((d["rmode"], d["report_mode"], d["report_period"]), (0, "periodic", 120))
        d = decode_linkstat(pb_u32(28, 1))                  # an older node: no field 29
        self.assertEqual((d["report_mode"], d.get("report_period")), ("poll", None))
        self.assertNotIn("report_mode", decode_linkstat(pb_u32(17, 3)))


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
        self.c.set_source(None, {"type": "none", "connected": False})
        shutil.rmtree(self.tmp, ignore_errors=True)

    def api(self):
        from canopy.api import Api
        return Api(self.c, {"interface": {}, "root": {}, "app": {}})

    def connect(self, **kw):
        ad = fake_at(self.c, **kw)
        self.c.set_source(ad, {"type": "serial", "adapter": "at_uart", "connected": True})
        return ad


def fake_at(canopy, refuse=(), silent=(), period=None):
    """An AT root whose AT+WSIOSEND of an RCFG is answered by the node's ACK (+WSIORXD): the mode asked (a query: poll)
    and the period asked (none: `period` or 60); a MAC in `refuse`: result 1, in `silent`: no ACK (an older node)."""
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
            self.log.append(cmd)
            if cmd.startswith("AT+WSIOSEND="):
                a = cmd[len("AT+WSIOSEND="):].split(",")
                mac = a[0].strip('"').lower()
                fr = bytes.fromhex(a[2].strip('"'))
                if fr[1] == 0x19 and mac not in silent:
                    seq = fr[2] << 8 | fr[3]
                    mode = 1 if fr[4] == 0xFF else fr[4]
                    per = (fr[6] << 8 | fr[7]) or (period or 60)
                    line = rxd(mac, rcfg_ack(seq, 1 if mac in refuse else 0, mode, per))

                    def answer():
                        self.c.ingest(line, src=self)
                        self.handle_events(parse_at_urc(line), line)
                    threading.Timer(0.05, answer).start()
            return Result(True, cmd=cmd, end="ok")
    return FakeAt(canopy, {"root": {}})


class PlanTest(Base):
    def test_plan(self):
        api = self.api()
        self.connect()
        code, r = api.send_post({"action": "report", "report_mode": "periodic", "report_period_s": 60,
                                 "targets": [self.MACS[0]], "dry_run": True})
        self.assertEqual(code, 200, r)
        self.assertEqual((r["group"], r["how"], r["report"]), ("app", "app", {"mode": "periodic", "period_s": 60}))
        self.assertEqual(r["commands"], ['AT+WSIOSEND="02:CA:10:00:00:01",8,"0519<seq>0000003C"'])
        self.assertNotIn("node_poll_s", r)                  # one node: the node poll stays
        code, r = api.send_post({"action": "report", "report_mode": "poll", "targets": "all", "dry_run": True})
        self.assertEqual(code, 200, r)
        self.assertTrue(r["commands"][0].endswith('",8,"0519<seq>01000000"'))
        self.assertEqual((r["targets"]["count"], r["node_poll_s"]), (3, 300))
        code, r = api.send_post({"action": "report", "report_mode": "periodic", "targets": "all", "node_poll_s": 0,
                                 "dry_run": True})
        self.assertEqual((code, r["node_poll_s"], r["report"]["period_s"]), (200, 0, None))
        code, r = api.send_post({"action": "report", "report_mode": "query", "targets": "all", "dry_run": True})
        self.assertTrue(r["commands"][0].endswith('",8,"0519<seq>FF000000"'))
        self.assertNotIn("node_poll_s", r)
        for bad in ({}, {"report_mode": "x"}, {"report_mode": "periodic", "report_period_s": 29},
                    {"report_mode": "periodic", "report_period_s": 3601}, {"report_mode": "poll", "report_period_s": "a"},
                    {"report_mode": "query", "report_period_s": 60},
                    {"report_mode": "periodic", "node_poll_s": 5}):
            b = dict({"action": "report", "targets": "all", "dry_run": True}, **bad)
            self.assertEqual(api.send_post(b)[0], 400, bad)
        acts = {x["name"]: x for x in api.send_get()[1]["actions"]}
        # a broadcast too: RCFG with MR_CTRL_F_NOACK through AT+WSIOBC (tools/test_send_broadcast.py)
        self.assertEqual((acts["report"]["group"], acts["report"]["unicast"], acts["report"]["broadcast"]),
                         ("app", True, True))
        # the actions before it are the same
        self.assertEqual(list(acts)[:8], ["ping", "reboot", "clean", "clean_noreboot", "mcs", "light_on", "light_off",
                                          "raw"])

    def test_audit(self):
        from canopy.audit import action_of
        self.assertEqual(action_of("POST", "/api/send", {"action": "report", "report_mode": "periodic",
                                                         "report_period_s": 60}), ("send", "report periodic 60s"))
        self.assertEqual(action_of("POST", "/api/send", {"action": "report", "report_mode": "poll"}),
                         ("send", "report poll"))


class RunTest(Base):
    def run_job(self, api, b, wait=30):
        code, r = api.send_post(b)
        self.assertEqual(code, 200, r)
        api.ctl.thread.join(wait)
        self.assertFalse(api.ctl.running())
        return api.send_get()[1]["job"]

    def test_send_and_poll_switch(self):
        api = self.api()
        ad = self.connect(refuse={self.MACS[1]}, silent={self.MACS[2]})
        j = self.run_job(api, {"action": "report", "report_mode": "periodic", "report_period_s": 120,
                               "targets": "all", "ack_wait_s": 1})
        rows = {r["mac"]: r for r in j["rows"]}
        self.assertEqual(rows[self.MACS[0]]["status"], "ok")
        self.assertIn("periodic 120 s taken", rows[self.MACS[0]]["detail"])
        self.assertEqual((rows[self.MACS[0]]["report_mode"], rows[self.MACS[0]]["report_period"]), ("periodic", 120))
        self.assertEqual(rows[self.MACS[1]]["status"], "refused")
        self.assertEqual(rows[self.MACS[2]]["status"], "no_ack")
        self.assertIn("older firmware", rows[self.MACS[2]]["detail"])
        self.assertEqual(j["node_poll"], {"node_poll_s": 3600, "was": 300.0})
        self.assertTrue(all("0519" in c for c in ad.log if c.startswith("AT+WSIOSEND")))
        # the node's report settings (ext) from its ACK
        ext = self.c.snapshot()["nodes"][self.MACS[0]]["ext"]
        self.assertEqual((ext["report_mode"], ext["report_period"]), ("periodic", 120))
        # the node poll: rare now, the poll mode's period kept
        self.assertEqual(ad.poll_periods()[1], 3600)
        from canopy.control import load_poll, load_report
        self.assertEqual(load_poll()["node_poll_s"], 3600)
        st = api.report_get()[1]
        self.assertEqual((st["tree"]["mode"], st["tree"]["period_s"], st["tree"]["node_poll_s_before"],
                          st["node_poll_s"]), ("periodic", 120, 300, 3600))
        # periodic again (another period): the kept poll period stays the poll mode's
        self.run_job(api, {"action": "report", "report_mode": "periodic", "report_period_s": 60, "targets": "all",
                           "ack_wait_s": 1})
        self.assertEqual(load_report()["node_poll_s_before"], 300)
        # back to poll: the node poll as it was
        j = self.run_job(api, {"action": "report", "report_mode": "poll", "targets": "all", "ack_wait_s": 1})
        self.assertEqual(j["node_poll"]["node_poll_s"], 300)
        self.assertEqual(ad.poll_periods()[1], 300)
        self.assertEqual(load_report().get("mode"), "poll")
        self.assertNotIn("node_poll_s_before", load_report())
        ext = self.c.snapshot()["nodes"][self.MACS[0]]["ext"]
        self.assertEqual(ext["report_mode"], "poll")

    def test_one_node_leaves_the_poll(self):
        api = self.api()
        ad = self.connect()
        j = self.run_job(api, {"action": "report", "report_mode": "periodic", "report_period_s": 30,
                               "targets": [self.MACS[0]], "ack_wait_s": 1})
        self.assertEqual(j["counts"], {"ok": 1})
        self.assertNotIn("node_poll", j)
        self.assertEqual(ad.poll_periods()[1], 300)
        from canopy.control import load_report
        self.assertEqual(load_report(), {})

    def test_query(self):
        api = self.api()
        self.connect(period=600)
        j = self.run_job(api, {"action": "report", "report_mode": "query", "targets": [self.MACS[0]],
                               "ack_wait_s": 1})
        r = j["rows"][0]
        self.assertEqual((r["status"], r["report_mode"], r["report_period"]), ("ok", "poll", 600))
        # a query changes nothing: the row says what the node runs, not that it took something
        self.assertEqual((r["detail"], r["report_query"]), ("now: poll 600 s", True))
        self.assertNotIn("taken", r["detail"])


if __name__ == "__main__":
    unittest.main()
