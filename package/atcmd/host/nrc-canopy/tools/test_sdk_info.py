"""The SDK tree service's node info / control (+WSIONODE, the CLI's `[WSIO-TREE] info` line): parsing, node_info() on
the adapters (tools/fake_atroot.py behind at_uart), the sends it carries (canopy/control.py, [app] controls) and the
FOTA reboot watch / census by it (canopy/fota_at.py over canopy/sources/sim_wsio.py).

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

URC_EXT = ('+WSIONODE:"88:57:1D:F1:E0:F1",2,"8A:57:1D:F1:E0:F0",-61,1,3600,41984,7,"3.1",1,12,16,"afb81dd-mh200s4",'
           '4,37,4660,2,1,0,255')
URC_OLD = '+WSIONODE:"88:57:1D:F1:E0:F2",1,"88:57:1D:F1:E1:76",-48,0,90,30720,255,"-",0,0,0,"",0,0,0,0,0,0,255'
URC_CTRL = ('+WSIONODE:"88:57:1D:F1:E0:F1",2,"8A:57:1D:F1:E0:F0",-61,1,3600,41984,7,"3.1",1,12,16,"afb81dd-mh200s4",'
            '0,0,0,0,0,1,0')
CLI_EXT = ("[WSIO-TREE] info 88:57:1d:f1:e0:f1: hop 2 path 3.1 parent 8a:57:1d:f1:e0:f0 rssi -61 mcs 7 children 1 "
           "up 3600s heap 41984 | boots 12 rst 0x10 fw afb81dd-mh200s4 fota failed 37% sess 4660 res failed crc")
CLI_CTRL = ("[WSIO-TREE] info 88:57:1d:f1:e0:f1: hop 2 path 3.1 parent 8a:57:1d:f1:e0:f0 rssi -61 mcs 7 children 1 "
            "up 3600s heap 41984 | boots 12 rst 0x10 fw afb81dd-mh200s4 fota idle 0% sess 0 res none "
            "| ctrl clean refused 1")
CLI_OLD = ("[WSIO-TREE] info 88:57:1d:f1:e1:76: hop 0 path - parent 00:00:00:00:00:00 rssi 0 mcs 255 children 2 "
           "up 50s heap 20480 (root)")
# a root without the Canopy module (CONFIG_CANOPY=n, or nrc_canopy_start() not called): no FOTA / ctrl / canopy part
CLI_NOCANOPY = ("[WSIO-TREE] info 88:57:1d:f1:e0:f1: hop 2 path 3.1 parent 8a:57:1d:f1:e0:f0 rssi -61 mcs 7 children 1 "
                "up 3600s heap 41984 | boots 12 rst 0x10 fw afb81dd-mh200s4")


class ParseTest(unittest.TestCase):
    def test_urc_ext(self):
        from canopy.adapters.wsio_app import parse_at_urc
        evs = parse_at_urc(URC_EXT)
        self.assertEqual(len(evs), 1)
        r = evs[0]
        self.assertEqual((r["t"], r["mac"], r["via"], r["src"]), ("rep", "88:57:1d:f1:e0:f1", "sdk", "sdk"))
        self.assertEqual((r["hop"], r["bssid"], r["rssi"], r["kids"], r["up"], r["heap_free"], r["mcs"], r["path"]),
                         (2, "8a:57:1d:f1:e0:f0", -61, 1, 3600, 41, 7, "3.1"))
        self.assertEqual((r["ext"], r["boots"], r["rst"], r["fw"]), (1, 12, 16, "afb81dd-mh200s4"))
        self.assertEqual(r["fota"], {"st": 4, "pct": 37, "sess": 4660, "res": 2, "reason": 1})
        self.assertNotIn("ctrl", r)

    def test_urc_old_node(self):
        from canopy.adapters.wsio_app import parse_at_urc
        r = parse_at_urc(URC_OLD)[0]
        self.assertEqual(r["ext"], 0)
        for k in ("boots", "rst", "fw", "fota", "ctrl", "mcs", "path"):
            self.assertNotIn(k, r)

    def test_urc_ctrl_ack(self):
        from canopy.adapters.wsio_app import URC_PREFIXES, parse_at_urc
        self.assertTrue(URC_CTRL.startswith(URC_PREFIXES))
        rep, ack = parse_at_urc(URC_CTRL)
        self.assertEqual(rep["ctrl"], {"op": 1, "res": 0})
        self.assertEqual((ack["t"], ack["mac"], ack["cmd"], ack["op"], ack["res"]),
                         ("ack", "88:57:1d:f1:e0:f1", "sdk_ctrl", 1, 0))
        self.assertEqual(parse_at_urc('+WSIONODE:"zz",1'), [])

    def test_urc_caps(self):
        """<caps> after <ctrl_res> (a root with the Canopy capability bits): bit 0 the Canopy module, bit 1 its FOTA
        receiver; 255 / absent (an older root or node) = unknown: None, so an earlier image's flag does not stay."""
        from canopy.adapters.wsio_app import parse_wsionode
        self.assertEqual((parse_wsionode(URC_EXT)["canopy"], parse_wsionode(URC_EXT)["fota_rx"]), (None, None))
        self.assertIsNone(parse_wsionode(URC_EXT + ",255")["canopy"])
        r = parse_wsionode(URC_EXT + ",3")
        self.assertEqual((r["canopy"], r["fota_rx"]), (True, True))
        r = parse_wsionode(URC_EXT + ",1")
        self.assertEqual((r["canopy"], r["fota_rx"]), (True, False))
        r = parse_wsionode(URC_CTRL + ",0")
        self.assertEqual((r["canopy"], r["fota_rx"], r["ctrl"]), (False, False, {"op": 1, "res": 0}))
        self.assertNotIn("canopy", parse_wsionode(URC_OLD + ",1"))      # ext 0: no identity, no caps

    def test_cli_line(self):
        from canopy.adapters.wsio_app import node_info_events, parse_cli_info, parse_wsionode
        r = parse_cli_info(CLI_EXT)
        u = parse_wsionode(URC_EXT)
        for k in ("mac", "hop", "bssid", "rssi", "kids", "up", "heap_free", "mcs", "path", "boots", "rst", "fw", "fota"):
            self.assertEqual(r[k], u[k], k)
        c = parse_cli_info("12:00:00 " + CLI_CTRL)
        self.assertEqual(c["ctrl"], {"op": 2, "res": 1})
        self.assertEqual(c["fota"]["res"], 0)
        self.assertEqual(node_info_events(c)[1]["cmd"], "sdk_ctrl")
        self.assertIsNone(r["canopy"])                                  # the identity, no flag: unknown
        self.assertIs(parse_cli_info(CLI_EXT + " 0 | canopy 0")["canopy"], False)
        self.assertEqual(parse_cli_info(CLI_CTRL + " | canopy 1")["ctrl"], {"op": 2, "res": 1})
        n = parse_cli_info(CLI_NOCANOPY)                               # the identity, no Canopy part
        self.assertEqual((n["ext"], n["boots"], n["rst"], n["fw"], n["hop"], n["mcs"]),
                         (1, 12, 16, "afb81dd-mh200s4", 2, 7))
        self.assertNotIn("fota", n)
        self.assertNotIn("ctrl", n)
        self.assertIsNone(n["canopy"])
        self.assertEqual(parse_cli_info(CLI_NOCANOPY + "\r")["fw"], "afb81dd-mh200s4")
        o = parse_cli_info(CLI_OLD)
        self.assertEqual((o["ext"], o["bssid"], o["hop"]), (0, None, 0))
        self.assertNotIn("mcs", o)
        self.assertIsNone(parse_cli_info("[WSIO-TREE] querying tree, 400 ms window..."))


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.model import Canopy
        self.c = Canopy(period=60.0, record=False)

    def tearDown(self):
        self.c.set_source(None, {"type": "none", "connected": False})
        shutil.rmtree(self.tmp, ignore_errors=True)


class SnapshotTest(Base):
    def test_version_and_heap_from_the_node_info(self):
        """An ATCMD root's node reports through the SDK node info only: the snapshot's version and heap are its fw
        and heap_free (they were empty: "-" in the node panel, a version "?" in the summary). A node the table
        lists whose info is not read yet: counted in versions_unknown, not as a version."""
        from canopy.adapters.wsio_app import parse_at_urc
        self.c.ingest_event(parse_at_urc(URC_EXT)[0])
        self.c.ingest_event(parse_at_urc(URC_OLD)[0])          # an older node: no identity in its info
        s = self.c.snapshot()
        n = s["nodes"]["88:57:1d:f1:e0:f1"]
        self.assertEqual((n["ver"], n["heap"]), ("afb81dd-mh200s4", 41))
        self.assertEqual((n["ext"]["fw"], n["ext"]["heap_free"]), ("afb81dd-mh200s4", 41))
        o = s["nodes"]["88:57:1d:f1:e0:f2"]
        self.assertEqual((o["ver"], o["heap"]), (None, 30))
        self.assertEqual((s["summary"]["versions"], s["summary"]["versions_unknown"]), ([("afb81dd-mh200s4", 1)], 1))
        # a report's own version / heap stay first (a LINKSTAT's, a Canopy REPORT's)
        self.c.ingest_event({"t": "rep", "mac": "88:57:1d:f1:e0:f1", "hop": 2, "ver": "1.2.3", "heap": 17})
        n = self.c.snapshot()["nodes"]["88:57:1d:f1:e0:f1"]
        self.assertEqual((n["ver"], n["heap"], n["ext"]["fw"]), ("1.2.3", 17, "afb81dd-mh200s4"))
        self.assertEqual((n["ver_from"], o["ver_from"]), ("report", None))

    def test_versions_unknown_leaves_monitor_only_out(self):
        """A monitor-only node (its node info says: no Canopy module) without a version reports none: not a node
        whose version is still to come."""
        from canopy.adapters.wsio_app import parse_at_urc
        mo = "88:57:1d:f1:e0:f4"
        self.c.ingest_event({"t": "rep", "mac": mo, "src": "sdk", "via": "sdk", "hop": 1, "canopy": False})
        s = self.c.snapshot()
        n = s["nodes"][mo]
        self.assertEqual((n["monitor_only"], n["ver"], n["status"]), (True, None, "online"))
        self.assertEqual((s["summary"]["versions"], s["summary"]["versions_unknown"]), ([], 0))
        self.c.ingest_event(parse_at_urc(URC_OLD)[0])           # no identity, its Canopy flag unknown: counted
        s = self.c.snapshot()
        self.assertIs(s["nodes"]["88:57:1d:f1:e0:f2"]["monitor_only"], False)
        self.assertEqual(s["summary"]["versions_unknown"], 1)

    def test_version_from_report_or_info(self):
        """A node's version: its node info's firmware id ("ver_from" info) until a REPORT says a.b.c ("report")."""
        from canopy.adapters.wsio_app import parse_at_urc
        sta = "88:57:1d:f1:e0:f1"
        self.c.ingest_event(parse_at_urc(URC_EXT)[0])
        n0 = self.c.snapshot()["nodes"][sta]
        self.assertEqual((n0["ver"], n0["ver_from"]), ("afb81dd-mh200s4", "info"))
        self.c.ingest_event({"t": "rep", "mac": sta, "hop": 2, "ver": "1.2.3"})
        n1 = self.c.snapshot()["nodes"][sta]
        self.assertEqual((n1["ver"], n1["ver_from"]), ("1.2.3", "report"))

    def test_relay_forward_keys_are_node_keys(self):
        """lslot_w_ms / lslot_fanout: a relay's forward uses them (the firmware's s_keys[]: S_NODE), a root has
        neither - not keys of Settings, refused as a node's."""
        from canopy import cfgkeys
        for k in ("lslot_w_ms", "lslot_fanout"):
            self.assertEqual(cfgkeys.meta(k)["scope"], "node")
            self.assertNotIn(k, [m["key"] for m in cfgkeys.root_keys()])
            self.assertEqual(cfgkeys.validate({k: cfgkeys.meta(k)["default"]})[1], {k: cfgkeys.NODE_KEY_ERROR})
        self.assertEqual(cfgkeys.meta("rbc")["scope"], "both")


class AdapterTest(Base):
    def uart_fake(self):
        """at_uart in front of tools/fake_atroot.py's Root (its replies and URCs fed to the adapter's reader)."""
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
        return ad, root

    def test_at_uart_node_info_via_fake_root(self):
        ad, root = self.uart_fake()
        sta = "88:57:1d:f1:e0:f1"
        r = ad.node_info(sta.upper())
        self.assertIsNotNone(r)
        self.assertEqual((r["mac"], r["fw"], r["boots"], r["ext"]), (sta, "a1b2c3d-fake", 3, 1))
        time.sleep(0.1)
        with self.c.lock:
            rep = dict(self.c.nodes[sta].report)
        self.assertEqual((rep["fw"], rep["boots"], rep["rst"], rep["hop"]), ("a1b2c3d-fake", 3, 1, 1))
        self.assertGreaterEqual(rep["up"], 600)
        # an unknown node does not answer; a reboot is acknowledged, its boot count goes up after it
        self.assertIsNone(ad.node_info("02:00:00:00:00:99", timeout=0.3))
        res, info, ts = ad.node_info_ex(sta, 1, 1)
        self.assertTrue(res.ok)
        self.assertEqual(info["ctrl"], {"op": 1, "res": 0})
        self.assertEqual(res.cmd, 'AT+CANOPYNCTRL="88:57:1D:F1:E0:F1",1,1')
        time.sleep(1.3)
        info = ad.node_info(sta)
        self.assertEqual((info["boots"], info["rst"]), (4, 0x10))
        self.assertLess(info["up"], 5)
        # the root down: ERROR, no wait
        root.ap_up = False
        res, info, _ = ad.node_info_ex(sta)
        self.assertEqual((res.ok, info), (False, None))
        self.c.source = None

    def test_at_spi_lines(self):
        from canopy.adapters.at_spi import AtSpiAdapter
        ad = AtSpiAdapter(self.c, {"fifo": "/nonexistent", "log": "/nonexistent"})
        self.c.source = ad
        ad._line("12:00:00.000 [AT  ] " + URC_EXT)
        ad._line(URC_OLD)                         # untagged: printed outside an `at` command's reply
        with self.c.lock:
            a = dict(self.c.nodes["88:57:1d:f1:e0:f1"].report)
            b = dict(self.c.nodes["88:57:1d:f1:e0:f2"].report)
        self.assertEqual((a["fw"], a["boots"], a["heap_free"]), ("afb81dd-mh200s4", 12, 41))
        self.assertEqual((b["hop"], b["up"]), (1, 90))
        self.assertNotIn("fw", b)
        self.c.source = None


def fake_at(canopy, name="at_uart"):
    """An AT adapter whose AT+WSIOTREE="<mac>" is answered by a +WSIONODE (no device)."""
    from canopy.adapters.at_common import AtAdapterBase
    from canopy.adapters.base import Result
    from canopy.adapters.wsio_app import parse_at_urc

    class FakeAt(AtAdapterBase):
        def __init__(self, c, cfg_):
            super().__init__(c, cfg_)
            self.name = name
            self.sent = []

        def open(self, cfg_):
            self.ready = True

        def close(self):
            self.stop_poller()

        def _write_line(self, line):
            self.sent.append(line)
            return "sent"

        def send(self, cmd, timeout=3.0):
            self.sent.append(cmd)
            if cmd.startswith(('AT+WSIOTREE="', 'AT+CANOPYNCTRL="')):
                a = cmd.split("=", 1)[1].split(",")
                op = int(a[1]) if len(a) > 1 else 0
                urc = '+WSIONODE:%s,1,"88:57:1D:F1:E1:76",-50,0,10,40960,7,"1",1,2,1,"fw-x",0,0,0,0,0,%d,%d' % (
                    a[0], op, 0 if op else 255)

                def answer():
                    self.c.ingest(urc, src=self)
                    self.handle_events(parse_at_urc(urc), urc)
                threading.Timer(0.03, answer).start()
            return Result(True, cmd=cmd, end="ok")
    return FakeAt(canopy, {"root": {}})


class ControlTest(Base):
    MACS = ["02:ca:10:00:00:01", "02:ca:10:00:00:02"]

    def setUp(self):
        super().setUp()
        for m in self.MACS:
            self.c.ingest_event({"t": "rep", "mac": m, "hop": 1, "bssid": "88:57:1d:f1:e1:76", "rssi": -50})

    def api(self, controls=None):
        from canopy.api import Api
        return Api(self.c, {"interface": {}, "root": {}, "app": {} if controls is None else {"controls": controls}})

    def test_at_plan(self):
        api = self.api()
        ad = fake_at(self.c)
        self.c.set_source(ad, {"type": "serial", "adapter": "at_uart", "connected": True})
        want = {"ping": 'AT+WSIOTREE="02:CA:10:00:00:01"', "reboot": 'AT+CANOPYNCTRL="02:CA:10:00:00:01",1',
                "clean": 'AT+CANOPYNCTRL="02:CA:10:00:00:01",2', "clean_noreboot": 'AT+CANOPYNCTRL="02:CA:10:00:00:01",2,1',
                "light_on": 'AT+WSIOSEND="02:CA:10:00:00:01",5,"0501<seq>01"'}
        for a, cmd in want.items():
            code, r = api.send_post({"action": a, "targets": [self.MACS[0]], "dry_run": True})
            self.assertEqual((code, r["commands"]), (200, [cmd]), a)
            self.assertEqual(r["group"], "app" if a == "light_on" else "sdk")
        acts = {x["name"]: x for x in api.send_get()[1]["actions"]}
        self.assertEqual((acts["clean"]["group"], acts["clean"]["unicast"]), ("sdk", True))
        self.assertEqual((acts["light_on"]["group"], acts["light_on"]["unicast"]), ("app", True))
        self.assertNotIn("mon_on", acts)          # the old Canopy root's MON_CFG: removed
        # a run: the node's answer is the ACK, with its rtt
        code, r = api.send_post({"action": "ping", "targets": self.MACS})
        self.assertEqual(code, 200, r)
        api.ctl.thread.join(20)
        j = api.send_get()[1]["job"]
        self.assertEqual({x["status"] for x in j["rows"]}, {"ok"})
        self.assertTrue(all(isinstance(x.get("rtt_ms"), int) for x in j["rows"]))
        self.assertIn("fw fw-x", j["rows"][0]["detail"])

    def test_at_spi_preview(self):
        api = self.api()
        self.c.set_source(fake_at(self.c, "at_spi"), {"type": "spi", "adapter": "at_spi", "connected": True})
        code, r = api.send_post({"action": "reboot", "targets": [self.MACS[1]], "dry_run": True})
        self.assertEqual(r["commands"], ['at AT+CANOPYNCTRL="02:CA:10:00:00:02",1'])

    def test_app_features_off(self):
        api = self.api("none")
        self.c.set_source(fake_at(self.c), {"type": "serial", "adapter": "at_uart", "connected": True})
        code, r = api.send_post({"action": "light_on", "targets": [self.MACS[0]], "dry_run": True})
        self.assertEqual((code, r["code"]), (501, "NOT_SUPPORTED_BY_DIALECT"))
        self.assertIn("[app] controls", r["reason"])
        acts = {x["name"]: x for x in api.send_get()[1]["actions"]}
        self.assertEqual((acts["light_off"]["unicast"], acts["light_off"]["group"]), (False, "app"))
        self.assertTrue(acts["reboot"]["unicast"])
        # [app] controls ctrl: ping / reboot as the app CTRL again
        api = self.api("light ctrl")
        code, r = api.send_post({"action": "reboot", "targets": [self.MACS[0]], "dry_run": True})
        self.assertEqual((r["commands"], r["group"]), (['AT+WSIOSEND="02:CA:10:00:00:01",5,"0510<seq>00"'], "app"))

    def test_poll_nodes(self):
        ad = fake_at(self.c)
        self.c.set_source(ad, {"type": "serial", "adapter": "at_uart", "connected": True})
        ad.ready = True
        ad.tree_rows = [(m, 1) for m in self.MACS]
        out = ad.poll_nodes()
        self.assertEqual((out["how"], out["asked"], out["answered"]), ("sdk_info", 2, 2))
        ad.cfg["app"] = {"linkstat_poll": "1"}
        del ad.sent[:]
        out = ad.poll_nodes()
        self.assertEqual(out["how"], "linkstat")
        self.assertTrue(ad.sent[0].startswith('AT+WSIOSEND="FF:FF:FF:FF:FF:FF",7,"0502'))


class FotaWatchTest(unittest.TestCase):
    def test_reboot_watch_and_census_by_info(self):
        from canopy import fota_at as fa
        from canopy.sources.sim_wsio import ST_COMPLETE, FakeWsioNet
        topo = [("02:CA:10:00:00:01", 1, None, 1), ("02:CA:10:00:00:02", 2, "02:CA:10:00:00:01", 0)]
        net = FakeWsioNet(topo, speed=20.0, seed=1, quirks=False, reboot_event=False)
        args = fa.Options({"node_info": True})
        f = fa.Fota(net, args, speed=20.0)
        f.id, f.session = "t-new-2", 0x1234
        for m, hop, _, _ in topo:
            n = net.nodes[m]
            n.sess, n.ident, n.state, n.total = f.session, f.id, ST_COMPLETE, 1
            t = f.targets.setdefault(m, f.new_target())
            t.update(hop=hop, done=True)
        acc = f.apply(2, 0, 0, False, 120)
        self.assertEqual(sorted(acc), sorted(m for m, _, _, _ in topo))
        self.assertEqual({m: f.reboots.get(m) for m in acc}, {m: "t-new-2" for m in acc})   # no REBOOT event sent
        self.assertTrue(any(w == "at" and c.startswith('AT+WSIOTREE="') for w, c, _ in net.sent))
        run, other, silent = f.census(f.id)
        self.assertEqual((sorted(run), other, silent), (sorted(acc), {}, []))
        # node_info off: the event-fed watch only (no REBOOT event here: nobody booted)
        net2 = FakeWsioNet(topo, speed=20.0, seed=1, quirks=False, reboot_event=False)
        f2 = fa.Fota(net2, fa.Options({"node_info": False}), speed=20.0)
        f2.id, f2.session = f.id, 0x1235
        for m, hop, _, _ in topo:
            n = net2.nodes[m]
            n.sess, n.ident, n.state, n.total = f2.session, f2.id, ST_COMPLETE, 1
            f2.targets.setdefault(m, f2.new_target()).update(hop=hop, done=True)
        f2.apply(1, 0, 0, False, 10)
        self.assertEqual(f2.reboots, {})
        self.assertFalse(any(w == "at" for w, _, _ in net2.sent))


if __name__ == "__main__":
    unittest.main()
