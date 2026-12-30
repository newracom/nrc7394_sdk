"""The node MCS control (SDK node control op 3, ATCMD root: AT+CANOPYNCTRL="<mac>",3,<mcs> -> +WSIONODE with the setting
in <tx_mcs>): its parsing, the command, the send (POST /api/send {action: "mcs"}) paced one node at a time with the
host gap, its acknowledgements (taken / refused / no answer), cancel, and tools/fake_atroot.py answering it.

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

MAC1 = "88:57:1D:F1:E0:F1"


def urc(mac, tx_mcs, op=0, res=255):
    return ('+WSIONODE:"%s",2,"8A:57:1D:F1:E0:F0",-61,1,3600,41984,%d,"3.1",1,12,16,"afb81dd-mh200s4",'
            '0,0,0,0,0,%d,%d' % (mac, tx_mcs, op, res))


class ParseTest(unittest.TestCase):
    def test_mcs_answer(self):
        from canopy.adapters.wsio_app import parse_at_urc
        rep, ack = parse_at_urc(urc(MAC1, 5, 3, 0))
        self.assertEqual(rep["ctrl"], {"op": 3, "res": 0})
        self.assertEqual(rep["mcs_cfg"], 5)
        self.assertNotIn("mcs", rep)                    # the setting, not a TX MCS
        self.assertEqual((ack["cmd"], ack["op"], ack["res"], ack["mcs"]), ("sdk_ctrl", 3, 0, 5))
        rep, ack = parse_at_urc(urc(MAC1, 255, 3, 0))
        self.assertEqual((rep["mcs_cfg"], ack["mcs"]), (255, 255))   # rate control
        rep, ack = parse_at_urc(urc(MAC1, 10, 3, 1))
        self.assertEqual((rep["mcs_cfg"], ack["res"]), (10, 1))      # refused
        # a plain info answer: <tx_mcs> is the last TX MCS (255 = none), no setting
        rep = parse_at_urc(urc(MAC1, 6))[0]
        self.assertEqual(rep["mcs"], 6)
        self.assertNotIn("mcs_cfg", rep)
        rep = parse_at_urc(urc(MAC1, 255))[0]
        self.assertNotIn("mcs", rep)
        self.assertNotIn("mcs_cfg", rep)
        # a reboot's answer keeps <tx_mcs> as the TX MCS
        rep = parse_at_urc(urc(MAC1, 4, 1, 0))[0]
        self.assertEqual(rep["mcs"], 4)
        self.assertNotIn("mcs_cfg", rep)

    def test_command_and_values(self):
        from canopy.adapters.at_common import node_info_cmd
        from canopy.control import parse_mcs
        self.assertEqual(node_info_cmd(MAC1.lower(), 3, 0), 'AT+CANOPYNCTRL="88:57:1D:F1:E0:F1",3,0')   # MCS 0 given
        self.assertEqual(node_info_cmd(MAC1, 3, 255), 'AT+CANOPYNCTRL="88:57:1D:F1:E0:F1",3,255')
        self.assertEqual(node_info_cmd(MAC1, 1, 0), 'AT+CANOPYNCTRL="88:57:1D:F1:E0:F1",1')          # unchanged
        self.assertEqual(node_info_cmd(MAC1, 2, 1), 'AT+CANOPYNCTRL="88:57:1D:F1:E0:F1",2,1')
        self.assertEqual(node_info_cmd(MAC1.lower()), 'AT+WSIOTREE="88:57:1D:F1:E0:F1"')             # the tree's info
        for v, want in (("rc", 255), ("RC", 255), (255, 255), ("10", 10), (0, 0), ("7", 7)):
            self.assertEqual(parse_mcs(v), want, v)
        for bad in (8, 9, 11, "x", None, "", -1, "3.5"):
            with self.assertRaises(ValueError):
                parse_mcs(bad)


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


def fake_at(canopy, refuse=(), silent=(), other=None):
    """An AT root whose AT+CANOPYNCTRL="<mac>",3,<mcs> is answered by the node's +WSIONODE with the setting taken (a MAC in
    `refuse`: ctrl res 1; in `silent`: no answer; `other`: it answers with this setting instead). `log` keeps
    (time, cmd) of each command and (time, "answer", mac) of each answer, to see the pacing."""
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
            self.log.append((time.time(), cmd))
            a = cmd.split("=", 1)[1].split(",")
            mac = a[0].strip('"')
            op = int(a[1]) if len(a) > 1 else 0
            arg = int(a[2]) if len(a) > 2 else 0
            if mac.lower() not in silent:
                took = other if other is not None else arg
                line = urc(mac, took if op == 3 else 7, op, (1 if mac.lower() in refuse else 0) if op else 255)

                def answer():
                    self.log.append((time.time(), "answer", mac))
                    self.c.ingest(line, src=self)
                    self.handle_events(parse_at_urc(line), line)
                threading.Timer(0.05, answer).start()
            return Result(True, cmd=cmd, end="ok")
    return FakeAt(canopy, {"root": {}})


class PlanTest(Base):
    def test_at_plan(self):
        api = self.api()
        self.c.set_source(fake_at(self.c), {"type": "serial", "adapter": "at_uart", "connected": True})
        code, r = api.send_post({"action": "mcs", "mcs": 0, "targets": [self.MACS[0]], "dry_run": True})
        self.assertEqual((code, r["commands"], r["group"], r["how"]), (200, ['AT+CANOPYNCTRL="02:CA:10:00:00:01",3,0'],
                                                                        "sdk", "sdk"))
        self.assertEqual((r["mcs"], r["gap_s"]), (0, 1.0))             # mcs: 1 s between two nodes by default
        code, r = api.send_post({"action": "mcs", "mcs": "rc", "targets": "all", "gap_s": 2, "dry_run": True})
        self.assertEqual(code, 200, r)
        self.assertEqual(r["commands"][0][-4:], ",255")
        self.assertEqual((r["mode"], r["gap_s"], r["targets"]["count"]), ("unicast", 2.0, 3))
        self.assertEqual(r["eta_max_s"], 15)                             # (3 s answer + 2 s gap) x 3
        for bad in ({"mcs": 8}, {}, {"mcs": 3, "gap_s": 11}, {"mcs": 3, "gap_s": "x"}):
            b = dict({"action": "mcs", "targets": "all", "dry_run": True}, **bad)
            self.assertEqual(api.send_post(b)[0], 400, bad)
        # never a group frame
        code, r = api.send_post({"action": "mcs", "mcs": 3, "targets": "all", "mode": "broadcast", "dry_run": True})
        self.assertEqual((code, r["code"]), (400, "NOT_BROADCAST"))
        acts = {x["name"]: x for x in api.send_get()[1]["actions"]}
        self.assertEqual((acts["mcs"]["group"], acts["mcs"]["unicast"], acts["mcs"]["broadcast"]), ("sdk", True, False))

    def test_node_detail_reboot(self):
        """The node detail's Reset on an ATCMD root (map.js rebootSdk): the Control page's SDK reboot of one node -
        a monitor-only node too (the SDK answers whatever the application), never a broadcast."""
        api = self.api()
        self.c.set_source(fake_at(self.c), {"type": "serial", "adapter": "at_uart", "connected": True})
        m = self.MACS[1]
        self.assertEqual(api.label_post(m, {"canopy_override": False})[0], 200)
        body = {"action": "reboot", "mode": "unicast", "dry_run": True,
                "targets": {"kind": "macs", "macs": [m], "include_offline": True, "include_monitor_only": True}}
        code, r = api.send_post(body)
        self.assertEqual((code, r["how"], r["commands"]), (200, "sdk", ['AT+CANOPYNCTRL="02:CA:10:00:00:02",1']), r)
        # without include_monitor_only the monitor-only node is left out (no target)
        b2 = dict(body, targets={"kind": "macs", "macs": [m], "include_offline": True})
        self.assertEqual(api.send_post(b2)[1]["code"], "NO_TARGET")
        # the SDK node control has no broadcast form (AT+WSIOBC carries the app CTRL; a reboot is ACKed by each node)
        code, r = api.send_post({"action": "reboot", "targets": "all", "mode": "broadcast", "dry_run": True})
        self.assertEqual((code, r["code"]), (400, "NOT_BROADCAST"))

    def test_audit_target(self):
        from canopy.audit import action_of
        self.assertEqual(action_of("POST", "/api/send", {"action": "mcs", "mcs": "rc"}), ("send", "mcs rc"))
        self.assertEqual(action_of("POST", "/api/send", {"cancel": True}), ("send", "cancel"))
        self.assertIsNone(action_of("POST", "/api/send", {"action": "mcs", "mcs": 3, "dry_run": True}))


class RunTest(Base):
    def run_job(self, api, b, wait=30):
        code, r = api.send_post(b)
        self.assertEqual(code, 200, r)
        api.ctl.thread.join(wait)
        self.assertFalse(api.ctl.running())
        return api.send_get()[1]["job"]

    def test_paced_one_at_a_time(self):
        api = self.api()
        ad = fake_at(self.c, refuse={self.MACS[1]})
        self.c.set_source(ad, {"type": "serial", "adapter": "at_uart", "connected": True})
        j = self.run_job(api, {"action": "mcs", "mcs": 5, "targets": "all", "gap_s": 0.3})
        rows = {r["mac"]: r for r in j["rows"]}
        self.assertEqual(rows[self.MACS[0]]["status"], "ok")
        self.assertIn("MCS 5 taken", rows[self.MACS[0]]["detail"])
        self.assertEqual(rows[self.MACS[1]]["status"], "refused")
        self.assertEqual(j["counts"], {"ok": 2, "refused": 1})
        self.assertEqual((j["action"], j["mcs"], j["gap_s"], j["state"]), ("mcs", 5, 0.3, "done"))
        # one control at a time: each command after the previous node's answer, and the gap after it
        seq = [x for x in ad.log]
        cmds = [x for x in seq if len(x) == 2]
        answers = [x for x in seq if len(x) == 3]
        self.assertEqual(len(cmds), 3)
        self.assertTrue(all(c[1].endswith(",3,5") for c in cmds))
        for i in range(1, 3):
            self.assertGreaterEqual(cmds[i][0] - answers[i - 1][0], 0.28)
        # the setting is the node's now (ext.mcs_cfg), its TX MCS untouched
        snap = self.c.snapshot()["nodes"]
        self.assertEqual(snap[self.MACS[0]]["ext"]["mcs_cfg"], 5)
        self.assertNotIn("mcs", snap[self.MACS[0]]["ext"])

    def test_rate_control_and_no_answer(self):
        api = self.api()
        self.c.set_source(fake_at(self.c, silent={self.MACS[2]}), {"type": "serial", "adapter": "at_uart",
                                                                     "connected": True})
        j = self.run_job(api, {"action": "mcs", "mcs": "rc", "targets": "all", "gap_s": 0})
        rows = {r["mac"]: r for r in j["rows"]}
        self.assertEqual((rows[self.MACS[0]]["status"], rows[self.MACS[0]]["mcs"]), ("ok", 255))
        self.assertIn("rate control taken", rows[self.MACS[0]]["detail"])
        self.assertEqual(rows[self.MACS[2]]["status"], "no_ack")
        self.assertEqual(self.c.snapshot()["nodes"][self.MACS[1]]["ext"]["mcs_cfg"], 255)

    def test_other_setting_is_refused(self):
        api = self.api()
        self.c.set_source(fake_at(self.c, other=255), {"type": "serial", "adapter": "at_uart", "connected": True})
        j = self.run_job(api, {"action": "mcs", "mcs": 2, "targets": [self.MACS[0]]})
        r = j["rows"][0]
        self.assertEqual(r["status"], "refused")
        self.assertIn("rate control", r["detail"])

    def test_cancel(self):
        api = self.api()
        ad = fake_at(self.c)
        self.c.set_source(ad, {"type": "serial", "adapter": "at_uart", "connected": True})
        self.assertEqual(api.send_post({"cancel": True})[0], 409)     # nothing runs
        code, r = api.send_post({"action": "mcs", "mcs": 1, "targets": "all", "gap_s": 5})
        self.assertEqual(code, 200, r)
        time.sleep(0.4)                                             # the first node answered, the gap runs
        self.assertEqual(api.send_post({"cancel": True})[0], 200)
        api.ctl.thread.join(5)
        j = api.send_get()[1]["job"]
        self.assertEqual(j["state"], "aborted")
        self.assertEqual(j["counts"], {"ok": 1, "skipped": 2})
        self.assertEqual(len([x for x in ad.log if len(x) == 2]), 1)


class FakeRootTest(Base):
    def test_fake_atroot_answers_op3(self):
        import fake_atroot
        from canopy.adapters.at_uart import AtUartAdapter
        ad = AtUartAdapter(self.c, {"port": "/dev/canopy-test-none"})
        self.c.source = ad
        lock = threading.Lock()

        def out(line):
            with lock:
                ad._feed((line + "\r\n").encode())
        root = fake_atroot.Root(out)
        root.info_delay = (0.02, 0.05)

        def write_line(line):
            lines, final = root.handle(line)

            def later():
                for x in lines + ([final] if final else []):
                    out(x)
            threading.Thread(target=later, daemon=True).start()
            return "sent"
        ad._write_line = write_line
        sta = "88:57:1d:f1:e0:f1"
        res, info, _ = ad.node_info_ex(sta, 3, 0)
        self.assertTrue(res.ok)
        self.assertEqual((info["ctrl"], info["mcs_cfg"]), ({"op": 3, "res": 0}, 0))
        self.assertEqual(ad.node_info(sta)["mcs"], 0)              # a fixed MCS: its TX MCS
        res, info, _ = ad.node_info_ex(sta, 3, 255)
        self.assertEqual(info["mcs_cfg"], 255)
        self.assertEqual(ad.node_info(sta)["mcs"], 7)              # rate control again
        res, info, _ = ad.node_info_ex(sta, 3, 8)                  # not an MCS: ERROR
        self.assertEqual((res.ok, info), (False, None))
        self.c.source = None

    def test_fake_atroot_info_and_control_commands(self):
        """As the firmware: the node info is the tree's AT+WSIOTREE="<mac>" (no op), a control the Canopy module's
        AT+CANOPYNCTRL="<mac>",<op 1..3>[,<arg 0..255>] (atcmd_canopy.c: op 0, op 3 without an MCS, an arg over 255:
        ERROR; the MAC quoted or not); busy: +<the command's name>:2."""
        import fake_atroot
        root = fake_atroot.Root(lambda line: None)
        root.info_delay = (0.0, 0.0)
        sta = "88:57:1D:F1:E0:F1"
        for cmd, want in (('AT+WSIOTREE="%s",1' % sta, "ERROR"), ('AT+CANOPYNCTRL="%s",0' % sta, "ERROR"),
                          ('AT+CANOPYNCTRL="%s",3' % sta, "ERROR"), ('AT+CANOPYNCTRL="%s",4' % sta, "ERROR"),
                          ('AT+CANOPYNCTRL="%s",1,256' % sta, "ERROR"), ('AT+CANOPYNCTRL="%s",2,300' % sta, "ERROR"),
                          ('AT+CANOPYNCTRL="%s",3,8' % sta, "ERROR"), ('AT+CANOPYNCTRL="%s",3,07' % sta, "ERROR"),
                          ('AT+WSIOTREE="%s"' % sta, "OK"), ('AT+CANOPYNCTRL="%s",1' % sta, "OK"),
                          ('AT+CANOPYNCTRL="%s",3,7' % sta, "OK"), ('AT+CANOPYNCTRL="%s",2,2' % sta, "OK"),
                          ('AT+CANOPYNCTRL="%s",1,255' % sta, "OK"), ('AT+CANOPYNCTRL=%s,1' % sta, "OK")):
            root.tree_out = 0
            self.assertEqual(root.handle(cmd)[1], want, cmd)
        # one tree request at a time: busy is printed under the command's own name
        time.sleep(0.2)                                  # the answers above are out (their tree_out -= 1 done)
        for cmd, want in (('AT+CANOPYNCTRL="%s",1' % sta, "+CANOPYNCTRL:2"), ('AT+WSIOTREE="%s"' % sta, "+WSIOTREE:2")):
            root.tree_out = 1
            self.assertEqual(root.handle(cmd), ([want], "ERROR"), cmd)
        root.tree_out = 0

    def test_cli_adapter_maps_both_commands(self):
        """The CLI adapter's twins: AT+WSIOTREE="<mac>" -> `wsio info`, AT+CANOPYNCTRL -> `canopy nctrl`; what the
        ATCMD root answers ERROR to (atcmd_canopy.c: op 1..3, arg 0..255, op 3 with an MCS) has no twin."""
        from canopy.adapters.cli import at_node_twin
        sta = "88:57:1D:F1:E0:F1"

        def twin(cmd):
            t = at_node_twin(cmd)
            return t and t[0]
        self.assertEqual(twin('AT+WSIOTREE="%s"' % sta), "wsio info %s" % sta.lower())
        self.assertEqual(twin('AT+CANOPYNCTRL="%s",1,5' % sta), "canopy nctrl %s reboot 5" % sta.lower())
        self.assertEqual(twin('AT+CANOPYNCTRL="%s",1' % sta), "canopy nctrl %s reboot" % sta.lower())
        self.assertEqual(twin('AT+CANOPYNCTRL="%s",2,1' % sta), "canopy nctrl %s clean noreboot" % sta.lower())
        self.assertEqual(twin('AT+CANOPYNCTRL="%s",2' % sta), "canopy nctrl %s clean" % sta.lower())
        self.assertEqual(twin('AT+CANOPYNCTRL=%s,2,255' % sta), "canopy nctrl %s clean noreboot" % sta.lower())
        self.assertEqual(twin('AT+CANOPYNCTRL="%s",3,0' % sta), "canopy nctrl %s mcs 0" % sta.lower())
        self.assertEqual(twin('AT+CANOPYNCTRL="%s",3,10' % sta), "canopy nctrl %s mcs 10" % sta.lower())
        self.assertEqual(twin('AT+CANOPYNCTRL="%s",3,255' % sta), "canopy nctrl %s mcs rc" % sta.lower())
        self.assertIsNone(at_node_twin('AT+WSIOTREE="%s",1' % sta))       # the old form: not a node command any more
        for cmd in ('AT+CANOPYNCTRL="%s",0', 'AT+CANOPYNCTRL="%s",4', 'AT+CANOPYNCTRL="%s",3',
                    'AT+CANOPYNCTRL="%s",3,8', 'AT+CANOPYNCTRL="%s",3,11', 'AT+CANOPYNCTRL="%s",1,256',
                    'AT+CANOPYNCTRL="%s",2,300', 'AT+CANOPYNCTRL="%s",01', 'AT+CANOPYNCTRL="%s",3,07'):
            t = at_node_twin(cmd % sta)
            self.assertIsNotNone(t, cmd)
            self.assertIsNone(t[0], cmd)                    # the root's ERROR: nothing runs on the console
            self.assertTrue(t[1], cmd)

    def test_cli_adapter_send_refuses_without_console(self):
        """CliAdapter.send() answers ERROR to an AT+CANOPYNCTRL the ATCMD root refuses, without a console line."""
        from canopy.adapters.cli import CliAdapter
        ad = CliAdapter(self.c, {"port": "/dev/canopy-test-none"})
        ran = []
        ad._console = lambda line, timeout=3.0, end=None: ran.append(line)
        for cmd in ('AT+CANOPYNCTRL="88:57:1D:F1:E0:F1",3', 'AT+CANOPYNCTRL="88:57:1D:F1:E0:F1",0'):
            r = ad.send(cmd)
            self.assertEqual((r.ok, r.end), (False, "error"), cmd)
        self.assertEqual(ran, [])

    def test_plain_info_before_the_control_answer(self):
        """A plain +WSIONODE of the node (the poll's, a late one) that comes before the control's answer is not taken
        as the answer (bench 11-05: an MCS the node took was shown "refused, the answer carries no control"); with
        no control answer at all, the plain one is what the timeout returns (a node without the control)."""
        import fake_atroot
        from canopy.adapters.at_uart import AtUartAdapter
        ad = AtUartAdapter(self.c, {"port": "/dev/canopy-test-none"})
        self.c.source = ad
        lock = threading.Lock()
        mode = {"answer": True}
        plain = []

        def out(line):
            # an old node: the root's control answer never comes, only the plain info
            if not mode["answer"] and "+WSIONODE" in line and line not in plain:
                return
            with lock:
                ad._feed((line + "\r\n").encode())
        root = fake_atroot.Root(out)
        root.info_delay = (0.0, 0.0)
        sta = "88:57:1d:f1:e0:f1"
        caught = []
        probe = fake_atroot.Root(caught.append)        # a node info (no control) as the fake root answers it
        probe.info_delay = (0.0, 0.0)
        lines, _ = probe.handle('AT+WSIOTREE="%s"' % sta.upper())
        time.sleep(0.2)
        plain.extend([x for x in list(lines) + caught if "+WSIONODE" in x][:1])

        def write_line(line):
            for x in plain:                          # the poll's answer first, before the command's own
                out(x)
            lines, final = root.handle(line)

            def later():
                time.sleep(0.05)
                for x in lines + ([final] if final else []):
                    out(x)
            threading.Thread(target=later, daemon=True).start()
            return "sent"
        ad._write_line = write_line
        if not plain:
            self.skipTest("fake root gave no plain answer")
        res, info, _ = ad.node_info_ex(sta, 3, 2)
        self.assertTrue(res.ok)
        self.assertEqual((info.get("ctrl"), info.get("mcs_cfg")), ({"op": 3, "res": 0}, 2))
        mode["answer"] = False                       # an old node: only the plain info comes
        res, info, _ = ad.node_info_ex(sta, 3, 2, timeout=0.5)
        self.assertIsNotNone(info)
        self.assertIsNone(info.get("ctrl"))
        self.c.source = None


if __name__ == "__main__":
    unittest.main()
