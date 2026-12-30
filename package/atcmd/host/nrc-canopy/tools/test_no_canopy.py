"""A root built without the Canopy module: told passively from its +WSIONODE answers (the tree's 13 fields; 23 with
the module), never asked. Until known the root is taken to have it (as before); known without it, the node controls
(reboot / clean / MCS) and the parent control are off with one reason (root_no_canopy), and a bare ERROR to an
AT+CANOPY* command is said to be an unknown command. tools/fake_atroot.py plays both builds.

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

STA = "88:57:1D:F1:E1:3B"
# the firmware's lines (atcmd_wsio_tree.c; atcmd_canopy.c _atcmd_wsio_node_ext() after it on a root with the module)
L13 = '+WSIONODE:"%s",1,"88:57:1D:F1:E1:76",-50,0,600,41984,7,"1",1,3,1,"a1b2c3d-fake"' % STA
L23 = L13 + ',0,0,0,0,0,0,255,7,0,"00:00:00:00:00:00"'
L21 = L13 + ',0,0,0,0,0,0,255,3'                       # an older Canopy root (no pin fields)
L10 = '+WSIONODE:"%s",1,"88:57:1D:F1:E1:76",-50,0,600,41984,7,"1",0' % STA      # a cli URC of an older node
L13_CUT = '+WSIONODE:"%s",1,"88:57:1D:F1:E1:76",-50,0,600,41984,7,"1",1,3,1,"a1b2c' % STA


def uart_fake(c, canopy=True):
    """at_uart in front of tools/fake_atroot.py's Root (as test_sdk_info.AdapterTest.uart_fake), the Root built
    with the Canopy module or without it. -> (adapter, root, the command lines the root took)."""
    import fake_atroot
    from canopy.adapters.at_uart import AtUartAdapter
    ad = AtUartAdapter(c, {"port": "/dev/canopy-test-none"})
    c.source = ad
    lock = threading.Lock()
    took = []

    def out(line):
        with lock:
            ad._feed((line + "\r\n").encode())
    root = fake_atroot.Root(out)
    root.canopy = canopy
    root.info_delay = (0.02, 0.05)

    def write_line(line):
        took.append(line)
        lines, final = root.handle(line)

        def later():
            for x in lines + ([final] if final else []):
                out(x)
        threading.Thread(target=later, daemon=True).start()
        return "sent"
    ad._write_line = write_line
    return ad, root, took


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.api import Api
        from canopy.model import Canopy
        self.c = Canopy(period=60.0, record=False)
        self.api = Api(self.c)

    def tearDown(self):
        self.c.source = None                     # never opened: nothing to close
        self.c.set_source(None, {"type": "none", "connected": False})
        shutil.rmtree(self.tmp, ignore_errors=True)


class DetectTest(Base):
    def test_field_count(self):
        from canopy.adapters.cli import info_to_wsionode
        from canopy.adapters.wsio_app import wsionode_root_canopy
        self.assertIs(wsionode_root_canopy(L23), True)
        self.assertIs(wsionode_root_canopy(L21), True)
        self.assertIs(wsionode_root_canopy("12:00:00.000 [AT  ] " + L23), True)       # wsio-console's line
        self.assertIs(wsionode_root_canopy(L13), False)
        for x in (L10, L13_CUT, "+WSIOTREE:2", "", None):
            self.assertIsNone(wsionode_root_canopy(x), x)
        # a sample root's console (cli): the URC its line makes says the same
        from test_sdk_info import CLI_CTRL, CLI_NOCANOPY, CLI_OLD
        self.assertIs(wsionode_root_canopy(info_to_wsionode(CLI_NOCANOPY)), False)
        self.assertIs(wsionode_root_canopy(info_to_wsionode(CLI_CTRL)), True)
        self.assertIsNone(wsionode_root_canopy(info_to_wsionode(CLI_OLD)))           # an older node: nothing

    def test_known_from_the_answers_sticky_and_reset(self):
        from canopy.adapters.wsio_app import parse_at_urc
        from test_at_adapters import make_fake
        ad = make_fake(self.c)
        self.c.source = ad
        caps0, gaps0 = ad.capabilities(), ad.live_gaps()
        self.assertIsNone(ad.root_canopy)
        self.assertTrue(caps0["set_parent"] and caps0["set_parent_pin"])
        self.assertEqual(gaps0, {})
        ad.handle_events(parse_at_urc(L23), L23)
        self.assertIs(ad.root_canopy, True)
        self.assertEqual((ad.capabilities(), ad.live_gaps()), (caps0, gaps0))     # as before: nothing changes
        ad.handle_events(parse_at_urc(L13), L13)                                    # a line cut at the id: no undo
        self.assertIs(ad.root_canopy, True)
        ad._table_reset("boot")                                                     # a reset: another image may run
        self.assertIsNone(ad.root_canopy)
        ad.handle_events(parse_at_urc(L13), L13)
        self.assertIs(ad.root_canopy, False)
        caps = ad.capabilities()
        self.assertEqual((caps["set_parent"], caps["set_parent_pin"]), (False, False))
        self.assertEqual({k: v for k, v in caps.items() if k not in ("set_parent", "set_parent_pin")},
                         {k: v for k, v in caps0.items() if k not in ("set_parent", "set_parent_pin")})
        from canopy.protocol import ROOT_NO_CANOPY, ROOT_NO_CANOPY_TEXT
        gaps = ad.live_gaps()
        self.assertEqual(gaps, {ROOT_NO_CANOPY: ROOT_NO_CANOPY_TEXT, "set_parent": ROOT_NO_CANOPY_TEXT})
        self.assertEqual(self.api.get_connection()[1]["gaps"], gaps)
        logged = [e["raw"] for e in self.c.events if e["kind"] == "log"]
        self.assertTrue(any("13 fields" in x for x in logged))
        ad.handle_events(parse_at_urc(L23), L23)                                    # a yes after it: a new image
        self.assertIs(ad.root_canopy, True)
        ad.canopy_unknown()
        self.assertIsNone(ad.root_canopy)

    def test_cli_adapter_from_its_console_line(self):
        """The sample root's own `[WSIO-TREE] info` line: no new console command, the URC it makes counts."""
        from canopy.adapters.cli import CliAdapter
        from test_sdk_info import CLI_CTRL, CLI_NOCANOPY
        ad = CliAdapter(self.c, {"port": "/dev/canopy-test-none"})
        self.c.source = ad
        ad._line(CLI_NOCANOPY)
        self.assertIs(ad.root_canopy, False)
        self.assertIn("root_no_canopy", ad.live_gaps())
        self.assertIn("set_parent", ad.live_gaps())                       # the sample root's own reason stays
        self.assertNotEqual(ad.live_gaps()["set_parent"], ad.live_gaps()["root_no_canopy"])
        ad._table_reset("boot")
        ad._line(CLI_CTRL)
        self.assertIs(ad.root_canopy, True)
        self.assertNotIn("root_no_canopy", ad.live_gaps())
        self.c.source = None


class RefusedTest(Base):
    def setUp(self):
        super().setUp()
        self.ad, self.root, self.took = uart_fake(self.c, canopy=False)
        self.ad.ready = True
        self.c.source = self.ad                  # as set_source() would, without opening the port

    def learn(self):
        """The node poll's plain info (AT+WSIOTREE="<mac>"): the root's answer has 13 fields."""
        info = self.ad.node_info(STA)
        self.assertIsNotNone(info)
        self.assertNotIn("fota", info)
        self.assertIs(self.ad.root_canopy, False)
        time.sleep(0.1)

    def body(self, action, **kw):
        return dict({"action": action, "targets": {"kind": "macs", "macs": [STA.lower()], "include_offline": True},
                     "mode": "unicast", "dry_run": True}, **kw)

    def test_unknown_until_an_answer_then_off(self):
        from canopy.protocol import ROOT_NO_CANOPY, ROOT_NO_CANOPY_TEXT
        # not known yet: as before (the controls offered; a bare ERROR is said to be an unknown command)
        self.c.ingest_event({"t": "rep", "mac": STA.lower(), "hop": 1, "bssid": "88:57:1d:f1:e1:76", "rssi": -50})
        code, out = self.api.send_post(self.body("reboot"))
        self.assertEqual(code, 200, out)
        res, info, _ = self.ad.node_info_ex(STA, 1)
        self.assertEqual((res.ok, info), (False, None))
        self.assertEqual(res.error, "AT+CANOPYNCTRL: the root does not know this command: built without Canopy, "
                                    "or older firmware")
        self.learn()
        n = len(self.took)
        # every node control refused with the one reason; the node info (ping) still goes
        for action, extra in (("reboot", {}), ("clean", {}), ("clean_noreboot", {}), ("mcs", {"mcs": 5})):
            for dry in (True, False):
                code, out = self.api.send_post(self.body(action, dry_run=dry, **extra))
                self.assertEqual((code, out["code"], out["gap"], out["reason"]),
                                 (501, "NOT_SUPPORTED_BY_DIALECT", ROOT_NO_CANOPY, ROOT_NO_CANOPY_TEXT), (action, out))
        code, out = self.api.send_post(self.body("ping"))
        self.assertEqual((code, out["commands"]), (200, ['AT+WSIOTREE="%s"' % STA]), out)
        acts = {a["name"]: a for a in self.api.send_get()[1]["actions"]}
        for a in ("reboot", "clean", "clean_noreboot", "mcs"):
            self.assertEqual((acts[a]["unicast"], acts[a]["reason"]), (False, ROOT_NO_CANOPY_TEXT), a)
        self.assertEqual((acts["ping"]["unicast"], acts["ping"]["reason"]), (True, None))
        self.assertEqual(self.took[n:], [])                                         # nothing went out

    def test_parent_refused(self):
        from canopy.protocol import ROOT_NO_CANOPY, ROOT_NO_CANOPY_TEXT
        self.learn()
        relay = "88:57:1d:f1:e0:f1"
        self.c.ingest_event({"t": "rep", "mac": relay, "hop": 1, "bssid": "88:57:1d:f1:e1:76", "rssi": -50,
                             "macs": "%s|8a:57:1d:f1:e0:f1|%s" % (relay, relay)})
        n = len(self.took)
        for mode in ("once", "pin"):
            code, out = self.api.node_parent(STA.lower(), {"bssid": "8a:57:1d:f1:e0:f1", "mode": mode, "dry_run": True})
            self.assertEqual((code, out["supported"], out["why"], out["reason"]),
                             (200, False, ROOT_NO_CANOPY, ROOT_NO_CANOPY_TEXT), out)
            code, out = self.api.node_parent(STA.lower(), {"bssid": "8a:57:1d:f1:e0:f1", "mode": mode})
            self.assertEqual((code, out["why"]), (501, ROOT_NO_CANOPY))
        code, out = self.api.node_parent(STA.lower(), {"mode": "unpin"})
        self.assertEqual((code, out["why"], out["reason"]), (501, ROOT_NO_CANOPY, ROOT_NO_CANOPY_TEXT))
        self.assertEqual(self.ad.set_parent(STA, "8A:57:1D:F1:E0:F1")["error"], ROOT_NO_CANOPY_TEXT)
        self.assertEqual(self.took[n:], [])


class CanopyRootTest(Base):
    """A root with the module (the fake's default): 23 fields, AT+CANOPYPARENT, nothing off."""

    def test_fake_root_answers(self):
        import fake_atroot
        from canopy.adapters.wsio_app import parse_wsionode
        lines = []
        root = fake_atroot.Root(lines.append)
        root.info_delay = (0.0, 0.0)
        self.assertEqual(root.handle('AT+WSIOTREE="%s"' % STA), ([], "OK"))
        time.sleep(0.1)
        f = lines[-1][len("+WSIONODE:"):].split(",")
        self.assertEqual(len(f), 23)
        rep = parse_wsionode(lines[-1])
        self.assertEqual((rep["canopy"], rep["fota_rx"], rep["parent_ctl"]), (True, True, True))
        self.assertEqual(rep["pin"], {"pinned": False, "once": False, "refused": False, "bssid": None})
        # AT+CANOPYPARENT: pin, then unpin (its BSSID not read); a multicast / zero BSSID is refused, busy says so
        self.assertEqual(root.handle('AT+CANOPYPARENT="%s","8A:57:1D:F1:E0:F1",1' % STA), ([], "OK"))
        time.sleep(0.1)
        rep = parse_wsionode(lines[-1])
        self.assertEqual((rep["ctrl"], rep["pin"]["pinned"], rep["pin"]["bssid"]),
                         ({"op": 4, "res": 0}, True, "8a:57:1d:f1:e0:f1"))
        self.assertEqual(root.handle('AT+CANOPYPARENT="%s","00:00:00:00:00:00",2' % STA), ([], "OK"))
        time.sleep(0.1)
        self.assertFalse(parse_wsionode(lines[-1])["pin"]["pinned"])
        self.assertEqual(root.handle('AT+CANOPYPARENT="%s",NONE,2' % STA), ([], "OK"))     # unpin: any BSSID
        time.sleep(0.1)
        # a known command that fails: "+<CMD>:<code>" then ERROR (atcmd_core.c): 1 an argument, 2 busy, 3 not running
        inval = (["+CANOPYPARENT:1"], "ERROR")
        for args in ('"01:00:5E:00:00:01",0', '"00:00:00:00:00:00",0', '"8A:57:1D:F1:E0:F1",3', '"8A:57:1D:F1:E0:F1"',
                     'NONE,1', '"8A:57:1D:F1:E0:F1",01'):
            self.assertEqual(root.handle('AT+CANOPYPARENT="%s",%s' % (STA, args)), inval, args)
        self.assertEqual(root.handle('AT+CANOPYPARENT="BAD",NONE,2'), inval)
        for cmd in ('AT+CANOPYNCTRL="%s",4' % STA, 'AT+CANOPYNCTRL="%s",3' % STA, 'AT+CANOPYNCTRL="%s",3,8' % STA,
                    'AT+CANOPYNCTRL="%s",1,256' % STA, 'AT+CANOPYNCTRL="BAD",1', 'AT+CANOPYNCTRL="%s",1,2,3' % STA):
            self.assertEqual(root.handle(cmd), (["+CANOPYNCTRL:1"], "ERROR"), cmd)
        for cmd in ('AT+WSIOTREE="%s",1' % STA, 'AT+WSIOTREE="BAD"'):
            self.assertEqual(root.handle(cmd), (["+WSIOTREE:1"], "ERROR"), cmd)
        root.tree_out = 1
        self.assertEqual(root.handle('AT+CANOPYPARENT="%s","8A:57:1D:F1:E0:F1",0' % STA),
                         (["+CANOPYPARENT:2"], "ERROR"))
        self.assertEqual(root.handle('AT+CANOPYNCTRL="%s",1' % STA), (["+CANOPYNCTRL:2"], "ERROR"))
        self.assertEqual(root.handle('AT+WSIOTREE="%s"' % STA), (["+WSIOTREE:2"], "ERROR"))
        root.tree_out = 0
        root.ap_up = False
        self.assertEqual(root.handle('AT+CANOPYPARENT="%s","8A:57:1D:F1:E0:F1",0' % STA),
                         (["+CANOPYPARENT:3"], "ERROR"))
        self.assertEqual(root.handle('AT+CANOPYNCTRL="%s",1' % STA), (["+CANOPYNCTRL:3"], "ERROR"))
        self.assertEqual(root.handle('AT+WSIOTREE="%s"' % STA), (["+WSIOTREE:3"], "ERROR"))
        self.assertEqual(root.handle('AT+WSIOTREE?'), (["+WSIOTREE:3"], "ERROR"))
        root.ap_up = True
        # built without the module: 13 fields, a bare ERROR to AT+CANOPY*
        root.canopy = False
        self.assertEqual(root.handle('AT+CANOPYNCTRL="%s",1' % STA), ([], "ERROR"))
        self.assertEqual(root.handle('AT+CANOPYPARENT="%s","8A:57:1D:F1:E0:F1",0' % STA), ([], "ERROR"))
        self.assertEqual(root.handle('AT+WSIOTREE="%s"' % STA), ([], "OK"))
        time.sleep(0.1)
        self.assertEqual(len(lines[-1][len("+WSIONODE:"):].split(",")), 13)

    def test_move_through_the_fake_root(self):
        """at_uart in front of the fake root: the node info says the root has the module, a move is sent as
        AT+CANOPYPARENT and taken; a busy root's +CANOPYPARENT:2 keeps its own error."""
        ad, root, took = uart_fake(self.c)
        ad.ready = True
        self.c.source = ad
        relay = "88:57:1d:f1:e0:f1"
        self.c.ingest_event({"t": "rep", "mac": relay, "hop": 1, "bssid": "88:57:1d:f1:e1:76", "rssi": -50,
                             "macs": "%s|8a:57:1d:f1:e0:f1|%s" % (relay, relay)})
        self.assertIsNotNone(ad.node_info(STA))
        self.assertIs(ad.root_canopy, True)
        time.sleep(0.1)
        code, out = self.api.node_parent(STA.lower(), {"bssid": "8a:57:1d:f1:e0:f1", "mode": "pin"})
        self.assertEqual((code, out["result"]["res"]), (200, "ok"), out)
        self.assertEqual(took[-1], 'AT+CANOPYPARENT="%s","8A:57:1D:F1:E0:F1",1' % STA)
        self.assertEqual(out["result"]["pin"]["bssid"], "8a:57:1d:f1:e0:f1")
        code, out = self.api.node_parent(STA.lower(), {"mode": "unpin"})
        self.assertEqual((code, out["result"]["pin"]["pinned"]), (200, False), out)
        self.assertEqual(self.api.get_connection()[1]["gaps"], {})
        # a failure of the command (+CANOPYPARENT:3 the root not running, +CANOPYNCTRL:2 busy): the root's own error
        # stands - also while the root's build is not known (its "+<CMD>:<code>" line says it knows the command)
        for known in (True, None):
            ad.root_canopy = known
            root.ap_up = False
            r = ad.set_parent(STA, "8A:57:1D:F1:E0:F1", "once")
            self.assertEqual(r["error"], "the root answered ERROR", known)
            root.ap_up = True
            root.tree_out = 1
            res, _, _ = ad.node_info_ex(STA, 1)
            self.assertEqual((res.ok, res.error), (False, "the root answered ERROR"), known)
            self.assertIn("+CANOPYNCTRL:2", res.lines)
            root.tree_out = 0


class CliRootTest(Base):
    """A sample root (cli adapter, tools/fake_sampleroot.py on a pty): the console prints no "+CANOPY...:<code>"."""

    def connect(self, canopy):
        import fake_sampleroot as fs
        self.path, self.sr, self.stop = fs.start_pty(None, traffic=False, canopy=canopy)
        code, r = self.api.connect({"adapter": "cli", "port": self.path, "tree_poll_s": 0, "node_poll_s": 0},
                                   remember=False)
        self.assertEqual(code, 200, r)
        self.ad = self.c.source
        t0 = time.time()
        while not getattr(self.ad, "ready", False) and time.time() - t0 < 10:
            time.sleep(0.05)
        self.assertTrue(self.ad.ready)

    def tearDown(self):
        self.c.set_source(None, {"type": "none", "connected": False})
        if getattr(self, "stop", None):
            self.stop()
        super().tearDown()

    def test_unknown_command_only_after_the_consoles_own_answer(self):
        from canopy.protocol import CANOPY_CMD_UNKNOWN
        # a root with the module whose `canopy nctrl` fails (the firmware's line, then the CLI's ERROR): its error
        self.connect(True)
        self.assertIsNone(self.ad.root_canopy)

        def fails(a):
            self.sr.out("[CANOPY] nctrl: the tree service is not started")
            self.sr.out("ERROR: canopy")
        self.sr.canopy = fails
        res, info, _ = self.ad.node_info_ex(STA, 1)
        self.assertEqual((res.ok, info), (False, None))
        self.assertNotIn(CANOPY_CMD_UNKNOWN, res.error or "")
        self.assertEqual(res.error, "the root answered ERROR")

    def test_unknown_command_on_a_root_without_the_module(self):
        from canopy.protocol import CANOPY_CMD_UNKNOWN
        self.connect(False)
        res, info, _ = self.ad.node_info_ex(STA, 1)                     # "Unknown command: canopy"
        self.assertEqual((res.ok, info), (False, None))
        self.assertEqual(res.error, "AT+CANOPYNCTRL: " + CANOPY_CMD_UNKNOWN)
        from canopy.adapters.cli import _console_unknown
        self.assertTrue(_console_unknown(["nctrl is not a sub-command of canopy"], "canopy nctrl x reboot"))
        self.assertFalse(_console_unknown(["Unknown command: wsio"], "canopy nctrl x reboot"))
        self.assertFalse(_console_unknown(["ERROR: canopy"], "canopy nctrl x reboot"))

    def test_parent_why_stays_root(self):
        """A sample root never has a parent command, Canopy or not: why "root" also once it is known without."""
        self.connect(False)
        self.assertIsNotNone(self.ad.node_info(STA))
        self.assertIs(self.ad.root_canopy, False)
        time.sleep(0.1)
        relay = "88:57:1d:f1:e0:f1"
        self.c.ingest_event({"t": "rep", "mac": relay, "hop": 1, "bssid": "88:57:1d:f1:e1:76", "rssi": -50,
                             "macs": "%s|8a:57:1d:f1:e0:f1|%s" % (relay, relay)})
        code, out = self.api.node_parent(STA.lower(), {"bssid": "8a:57:1d:f1:e0:f1", "mode": "once", "dry_run": True})
        self.assertEqual((code, out["supported"], out["why"]), (200, False, "root"), out)
        code, out = self.api.node_parent(STA.lower(), {"mode": "unpin"})
        self.assertEqual((code, out["why"]), (501, "root"), out)


if __name__ == "__main__":
    unittest.main()
