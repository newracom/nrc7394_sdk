"""P4: moving a node under another relay (POST /api/node/<mac>/parent): the plan, 501 where the root's firmware has no
command (the CLI root) or the node's has no parent control (caps bit 2), the checks, the ATCMD root's AT+CANOPYPARENT and
the node's answer (+WSIONODE ctrl op 4, its pin fields), and the AT simulator's move (once / pin / unpin).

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

ROOT_AP = "8a:57:1d:f1:e1:76"


def mac(i):
    return "02:ca:10:00:00:%02x" % i


def ap(i):
    return "02:ca:20:00:00:%02x" % i


def wsionode(m, op=0, res=255, caps=None, pin=None, pin_bssid="00:00:00:00:00:00"):
    """A node's +WSIONODE: caps / pin None = a line without those fields (an older root / node)."""
    s = ('+WSIONODE:"%s",2,"%s",-61,0,3600,41984,7,"3.1",1,12,16,"afb81dd",0,0,0,0,0,%d,%d'
         % (m.upper(), ap(1).upper(), op, res))
    if caps is not None:
        s += ",%d" % caps
        if pin is not None:
            s += ',%d,"%s"' % (pin, pin_bssid.upper())
    return s


def wait(cond, timeout=15.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if cond():
            return True
        time.sleep(0.1)
    return cond()


def fake_at(canopy, answer, error=(), event_lag=0.0):
    """An AT root: AT+CANOPYPARENT / AT+WSIOTREE answered OK, then `answer(cmd)` -> a +WSIONODE line (None: silent); a
    command starting with one of `error` answers ERROR (a root without it). event_lag: the answer's event reaches the
    model this long after its line was seen (the wait for it ends on the line)."""
    from canopy.adapters.at_common import AtAdapterBase
    from canopy.adapters.base import Result
    from canopy.adapters.wsio_app import parse_at_urc

    class FakeAt(AtAdapterBase):
        def __init__(self, c, cfg_):
            super().__init__(c, cfg_)
            self.name = "at_uart"
            self.cmds = []

        def open(self, cfg_):
            self.ready = True

        def close(self):
            self.stop_poller()

        def _write_line(self, line):
            return "sent"

        def send(self, cmd, timeout=3.0):
            self.cmds.append(cmd)
            if any(cmd.startswith(e) for e in error):
                return Result(False, cmd=cmd, end="error")
            line = answer(cmd)
            if line:
                def later():
                    self.c.ingest(line, src=self)
                    if event_lag:
                        time.sleep(event_lag)
                    self.handle_events(parse_at_urc(line), line)
                threading.Timer(0.05, later).start()
            return Result(True, cmd=cmd, end="ok")
    return FakeAt(canopy, {"root": {}})


class ParentTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.api import Api
        from canopy.model import Canopy
        self.c = Canopy(period=60.0, record=False)
        self.api = Api(self.c)
        self.api.parent_retry_s = 0.05          # a move to a node that just joined: its second try (10 s on a root)

    def tearDown(self):
        self.c.set_source(None, {"type": "none", "connected": False})
        shutil.rmtree(self.tmp, ignore_errors=True)

    def rep(self, i, hop=1, par=None, relay=False):
        self.c.ingest_event({"t": "rep", "mac": mac(i), "hop": hop, "bssid": ap(par) if par else ROOT_AP, "rssi": -60,
                             "macs": "%s|%s|%s" % (mac(i), ap(i) if relay else "00:00:00:00:00:00", mac(i))})

    def nodes(self):
        return self.c.snapshot()["nodes"]

    def sim(self, n=30):
        """The AT simulator (canopy/sources/atsim.py), started: its reports, its table and every node's info (the
        Canopy flag, the parent control) in the model. -> (source, the nodes a move may take: reporting, not flaky,
        with the Canopy module, lower-case)."""
        from canopy.sources.atsim import AtSimSource
        sim = AtSimSource(self.c, {"sim_nodes": n, "period": 2, "seed": 3, "tree_poll_s": 1, "node_poll_s": 4,
                                   "node_poll_delay_s": 0})
        self.c.set_source(sim, sim.source_info())
        t = sim.tree
        t.roam = lambda m: None                # calm: no roam or reboot of a node's own (atsim.SimTree.tick)
        t.reboot = lambda *a, **k: None
        ok = [m.lower() for m in t.order if not (t.nodes[m]["dead"] or t.nodes[m]["stop_after"] is not None or
                                                 t.nodes[m]["other_app"] or t.nodes[m]["no_canopy"] or
                                                 t.nodes[m]["flaky"])]
        mo = [m.lower() for m in t.order if t.nodes[m]["no_canopy"]]

        def settled():
            n_ = self.nodes()
            return sim.ready and all((n_.get(m) or {}).get("status") == "online" and
                                     (n_[m].get("ext") or {}).get("parent_ctl") for m in ok) and \
                all((n_.get(m) or {}).get("monitor_only") for m in mo)
        self.assertTrue(wait(settled, 30), "the simulated tree did not settle")
        return sim, ok

    @staticmethod
    def subtree(n, m):
        out, stack = set(), [m]
        while stack:
            x = stack.pop()
            out.add(x)
            stack.extend(n[x]["children"])
        return out

    def test_no_firmware_has_it(self):
        self.rep(1, relay=True)
        self.rep(2, relay=True)
        self.rep(3, hop=2, par=1)
        code, out = self.api.node_parent(mac(3), {"bssid": ap(2), "dry_run": True})
        self.assertEqual((code, out["supported"], out["code"]), (200, False, "NO_SOURCE"))
        self.assertEqual((out["plan"]["from"]["key"], out["plan"]["to"]["key"], out["plan"]["hop_after"]),
                         (mac(1), mac(2), 2))
        self.assertEqual(self.api.node_parent(mac(3), {"bssid": ap(2)})[0], 501)
        from canopy.adapters.cli import CliAdapter
        self.c.source = CliAdapter(self.c, {"port": "/dev/null"})
        code, out = self.api.node_parent(mac(3), {"bssid": ap(2), "mode": "pin"})
        self.assertEqual((code, out["code"]), (501, "NOT_SUPPORTED_BY_DIALECT"))
        self.assertIn("AT+CANOPYPARENT", out["reason"])
        self.c.source = None
        self.assertEqual(self.api.node_parent("02:00:00:00:00:99", {"bssid": ap(2)})[0], 404)
        self.assertEqual(self.api.node_parent(mac(3), {"bssid": "02:00:00:00:00:98"})[0], 400)

    def test_checks_and_sim_move(self):
        sim, ok = self.sim()
        t = sim.tree
        n = self.nodes()
        relays = [m for m, d in n.items() if m in ok and d["children"]]
        leaves = [m for m in ok if not t.nodes[m.upper()]["relay"]]           # no SoftAP (a relay without a child has)
        r0 = relays[0]
        below = n[r0]["children"][0]
        self.assertEqual(self.api.node_parent(r0, {"bssid": n[below]["macs"]["ap"] or below, "dry_run": True})[0], 400)
        # (a leaf named as the parent: an AT root's reports carry no SoftAP MAC, so the relay MAC rule names one -
        # the node refuses a BSSID it does not hear; the 400 for a leaf a report told is the old simulator's only)
        target = relays[-1]
        leaf = next(m for m in leaves if n[m]["parent"] != target and m not in self.subtree(n, target))
        self.assertEqual(self.api.node_parent(leaf, {"bssid": n[n[leaf]["parent"]]["macs"]["ap"] or "x",
                                                     "dry_run": True})[0], 400)    # already its parent
        self.assertEqual(self.api.node_parent(leaf, {"bssid": ap(1), "mode": "sometimes"})[0], 400)
        code, out = self.api.node_parent(leaf, {"bssid": n[target]["macs"]["ap"], "mode": "pin"})
        self.assertEqual(code, 200, out)
        self.assertTrue(wait(lambda: t.nodes[leaf.upper()]["parent"] == target.upper()))    # the roam after the answer
        self.assertTrue(wait(lambda: self.nodes()[leaf]["parent"] == target))
        self.assertEqual(sim.root.ident[leaf.upper()]["pin"] & 1, 1)
        type(t).roam(t, leaf.upper())                                                # a pinned node stays
        self.assertEqual(t.nodes[leaf.upper()]["parent"], target.upper())
        # the root itself is a valid target (by its placeholder key)
        rk = next(m for m, d in self.nodes().items() if d.get("is_root"))
        code, out = self.api.node_parent(leaf, {"bssid": rk, "dry_run": True})
        self.assertEqual((code, out["plan"]["hop_after"], out["plan"]["to"]["is_root"]), (200, 1, True))
        mo = next(m.lower() for m in t.order if t.nodes[m]["no_canopy"])
        self.assertEqual(self.api.node_parent(mo, {"bssid": n[target]["macs"]["ap"], "dry_run": True})[1]["code"],
                         "MONITOR_ONLY")

    def test_unknown_parent_answer(self):
        """A node firmware without the directed probe answers a parent control with result 2 (unknown parent): POST
        /api/node/<mac>/parent says so (the base's text was "the node does not hear that parent"), nothing moves."""
        sim, ok = self.sim()
        t = sim.tree
        n = self.nodes()
        relays = [m for m, d in n.items() if m in ok and d["children"]]
        target = relays[-1]
        leaf = next(m for m in ok if not t.nodes[m.upper()]["relay"] and n[m]["parent"] != target
                    and m not in self.subtree(n, target))
        before = t.nodes[leaf.upper()]["parent"]
        sim.root.no_probe.add(leaf.upper())
        code, out = self.api.node_parent(leaf, {"bssid": n[target]["macs"]["ap"]})
        self.assertEqual((code, out["code"], out["result"]["res"]), (502, "ROOT_FAILED", "unknown"), out)
        self.assertEqual(out["error"], "unknown parent (a node firmware without the directed probe)")
        self.assertEqual(out["result"]["sent"], True)
        from canopy.sources.atsim import PARENT_ROAM_S
        time.sleep(PARENT_ROAM_S[1] + 0.5)                                  # past a taken move's roam
        self.assertEqual(t.nodes[leaf.upper()]["parent"], before)          # not moved
        sim.root.no_probe.clear()                                           # the default: taken
        self.assertEqual(self.api.node_parent(leaf, {"bssid": n[target]["macs"]["ap"]})[0], 200)


    def test_parse_pin_fields(self):
        from canopy.adapters.wsio_app import parse_at_urc
        rep = parse_at_urc(wsionode(mac(3), caps=7, pin=1, pin_bssid=ap(2)))[0]
        self.assertEqual((rep["canopy"], rep["fota_rx"], rep["parent_ctl"]), (True, True, True))
        self.assertEqual(rep["pin"], {"pinned": True, "once": False, "refused": False, "bssid": ap(2)})
        rep = parse_at_urc(wsionode(mac(3), caps=3, pin=2))[0]
        self.assertEqual((rep["parent_ctl"], rep["pin"]),
                         (False, {"pinned": False, "once": True, "refused": False, "bssid": None}))
        rep = parse_at_urc(wsionode(mac(3), caps=3))[0]                 # an older root: 21 fields
        self.assertEqual((rep["parent_ctl"], rep["pin"]), (False, None))
        rep = parse_at_urc(wsionode(mac(3), caps=255, pin=255))[0]      # an older node
        self.assertEqual((rep["parent_ctl"], rep["pin"]), (None, None))
        rep, ack = parse_at_urc(wsionode(mac(3), op=4, res=2, caps=7, pin=0))
        self.assertEqual((rep["ctrl"], ack["op"], ack["res"]), ({"op": 4, "res": 2}, 4, 2))
        # pinned and a once pending; a request the path rules refused at the roam
        rep = parse_at_urc(wsionode(mac(3), caps=7, pin=3, pin_bssid=ap(2)))[0]
        self.assertEqual(rep["pin"], {"pinned": True, "once": True, "refused": False, "bssid": ap(2)})
        rep = parse_at_urc(wsionode(mac(3), caps=7, pin=5, pin_bssid=ap(2)))[0]
        self.assertEqual((rep["pin"]["pinned"], rep["pin"]["refused"]), (True, True))
        # an older root's 20 fields (no caps, no pin): both unknown, the state an earlier answer left dropped
        rep = parse_at_urc(wsionode(mac(3)))[0]
        self.assertEqual((rep["canopy"], rep["parent_ctl"], rep["pin"]), (None, None, None))

    def test_at_root(self):
        from canopy.adapters.at_common import parent_cmd
        self.assertEqual(parent_cmd(mac(3), ap(2), "once"), 'AT+CANOPYPARENT="02:CA:10:00:00:03","02:CA:20:00:00:02",0')
        self.assertEqual(parent_cmd(mac(3), None, "unpin"), 'AT+CANOPYPARENT="02:CA:10:00:00:03","00:00:00:00:00:00",2')
        self.rep(1, relay=True)
        self.rep(2, relay=True)
        self.rep(3, hop=2, par=1)
        state = {"res": 0, "pin": 0, "caps": 7}

        def answer(cmd):
            if cmd.startswith("AT+CANOPYPARENT="):
                a = cmd[len("AT+CANOPYPARENT="):].split(",")
                mode = int(a[2])
                if state["res"] == 0:
                    state["pin"] = 1 if mode == 1 else 0 if mode == 2 else state["pin"]
                return wsionode(a[0].strip('"'), op=4, res=state["res"], caps=state["caps"], pin=state["pin"],
                                pin_bssid=a[1].strip('"') if state["pin"] else "00:00:00:00:00:00")
            return None
        ad = fake_at(self.c, answer)
        self.c.set_source(ad, {"type": "serial", "adapter": "at_uart", "connected": True})
        # no node info yet: not known whether the node takes it
        code, out = self.api.node_parent(mac(3), {"bssid": ap(2), "dry_run": True})
        self.assertEqual((code, out["supported"]), (200, False))
        self.assertIn("not known yet", out["reason"])
        # its node info says no (caps bit 2 clear)
        from canopy.adapters.wsio_app import parse_wsionode
        self.c.ingest_event(parse_wsionode(wsionode(mac(3), caps=3, pin=0)))
        code, out = self.api.node_parent(mac(3), {"bssid": ap(2), "dry_run": True})
        self.assertEqual((code, out["supported"]), (200, False))
        self.assertIn("does not take a parent", out["reason"])
        self.assertEqual(out["why"], "node")
        self.assertEqual(self.api.node_parent(mac(3), {"bssid": ap(2)})[0], 501)
        self.assertEqual(self.api.node_parent(mac(3), {"mode": "unpin"})[0], 501)       # an older node: unpin too
        # it does: sent, the node's answer taken
        self.c.ingest_event(parse_wsionode(wsionode(mac(3), caps=7, pin=0)))
        code, out = self.api.node_parent(mac(3), {"bssid": ap(2), "dry_run": True})
        self.assertEqual((code, out["supported"], out["plan"]["command"].split()[0]), (200, True, "parent"))
        code, out = self.api.node_parent(mac(3), {"bssid": ap(2), "mode": "pin"})
        self.assertEqual((code, out["result"]["res"]), (200, "ok"), out)
        self.assertEqual(ad.cmds[-1], 'AT+CANOPYPARENT="02:CA:10:00:00:03","02:CA:20:00:00:02",1')
        self.assertEqual(out["result"]["pin"], {"pinned": True, "once": False, "refused": False, "bssid": ap(2)})
        self.assertEqual(self.nodes()[mac(3)]["ext"]["pin"]["bssid"], ap(2))
        # pinned where it is: a pin to its own parent is a plan too, a once is not
        self.assertEqual(self.api.node_parent(mac(3), {"bssid": ap(1), "mode": "pin", "dry_run": True})[0], 200)
        self.assertEqual(self.api.node_parent(mac(3), {"bssid": ap(1), "dry_run": True})[0], 400)
        # the node does not hear it / refuses it: 502 with the node's word
        state["res"] = 2
        code, out = self.api.node_parent(mac(3), {"bssid": ap(2)})
        self.assertEqual((code, out["code"], out["result"]["res"]), (502, "ROOT_FAILED", "unknown"))
        state["res"] = 1
        code, out = self.api.node_parent(mac(3), {"bssid": ap(2)})
        self.assertEqual((code, out["result"]["res"]), (502, "refused"))
        # unpin: no parent named
        state["res"] = 0
        code, out = self.api.node_parent(mac(3), {"mode": "unpin", "dry_run": True})
        self.assertEqual((code, out["supported"], out["plan"]["pinned"]), (200, True, ap(2)))
        code, out = self.api.node_parent(mac(3), {"mode": "unpin"})
        self.assertEqual((code, out["result"]["pin"]["pinned"]), (200, False), out)
        self.assertEqual(ad.cmds[-1], 'AT+CANOPYPARENT="02:CA:10:00:00:03","00:00:00:00:00:00",2')
        # no answer: not reached
        ad2 = fake_at(self.c, lambda cmd: None)
        self.c.set_source(ad2, {"type": "serial", "adapter": "at_uart", "connected": True})
        code, out = self.api.node_parent(mac(3), {"bssid": ap(2)})       # the node info wait (3 s)
        self.assertEqual((code, out["result"]["error"]), (502, "no answer from the node"))
        # a node that answers its plain info (no parent control in it): refused, said so
        ad3 = fake_at(self.c, lambda cmd: wsionode(mac(3), caps=7, pin=0))
        self.c.set_source(ad3, {"type": "serial", "adapter": "at_uart", "connected": True})
        code, out = self.api.node_parent(mac(3), {"bssid": ap(2)})
        self.assertEqual((code, out["result"]["res"]), (502, "refused"))
        self.assertIn("carries no parent control", out["result"]["error"])
        # a root without AT+CANOPYPARENT: ERROR
        ad4 = fake_at(self.c, answer, error=("AT+CANOPYPARENT",))
        self.c.set_source(ad4, {"type": "serial", "adapter": "at_uart", "connected": True})
        code, out = self.api.node_parent(mac(3), {"bssid": ap(2)})
        self.assertEqual((code, out["code"], out["result"]["sent"]), (502, "ROOT_FAILED", False))
        self.assertIn("AT+CANOPYPARENT", out["result"]["error"])
        # a FOTA chain job owns the link
        self.c.fota_job_link = True
        try:
            code, out = self.api.node_parent(mac(3), {"bssid": ap(2)})
        finally:
            self.c.fota_job_link = False
        self.assertEqual((code, out["code"]), (409, "BUSY_FOTA"))
        self.assertEqual(len(ad4.cmds), 1)                                   # nothing sent

    def test_just_joined_retry(self):
        """bench 11-09: a once 3-7 s after the node's join -> no answer; the move is sent again once, after a wait."""
        from canopy.adapters.wsio_app import parse_wsionode
        self.rep(1, relay=True)
        self.rep(2, relay=True)
        self.rep(3, hop=2, par=1)
        self.c.ingest_event(parse_wsionode(wsionode(mac(3), caps=7, pin=0)))       # it takes a parent
        tries = {"n": 0, "answer_at": 2}

        def answer(cmd):
            if cmd.startswith("AT+CANOPYPARENT="):
                tries["n"] += 1
                if tries["n"] >= tries["answer_at"]:
                    return wsionode(mac(3), op=4, res=0, caps=7, pin=0)
            return None
        ad = fake_at(self.c, answer)
        self.c.set_source(ad, {"type": "serial", "adapter": "at_uart", "connected": True})
        # joined moments ago (its first line just now): no answer, then taken on the second try
        code, out = self.api.node_parent(mac(3), {"bssid": ap(2)})
        self.assertEqual((code, out["result"]["res"], out.get("retried")), (200, "ok", True), out)
        self.assertEqual(out["first_result"]["error"], "no answer from the node")
        self.assertEqual(tries["n"], 2)
        # no answer either time: the operator's message, not the root's failure
        tries.update(n=0, answer_at=99)
        code, out = self.api.node_parent(mac(3), {"bssid": ap(2)})
        self.assertEqual((code, out["code"], out["fresh"], tries["n"]), (502, "NODE_JUST_JOINED", "joined", 2))
        self.assertIn("joined moments ago", out["error"])
        # a node in the tree for long: no answer is the root's failure, one try
        self.c.nodes[mac(3)].first_seen = time.time() - 120
        tries.update(n=0)
        code, out = self.api.node_parent(mac(3), {"bssid": ap(2)})
        self.assertEqual((code, out["code"], tries["n"], out.get("retried")), (502, "ROOT_FAILED", 1, None))
        # a refusal is the node's word: never sent again
        self.c.nodes[mac(3)].first_seen = time.time()
        ad2 = fake_at(self.c, lambda cmd: wsionode(mac(3), op=4, res=1, caps=7, pin=0)
                      if cmd.startswith("AT+CANOPYPARENT=") else None)
        self.c.set_source(ad2, {"type": "serial", "adapter": "at_uart", "connected": True})
        code, out = self.api.node_parent(mac(3), {"bssid": ap(2)})
        self.assertEqual((code, out["result"]["res"], len(ad2.cmds)), (502, "refused", 1))

    def at_tree(self):
        """An ATCMD root's tree as its node info gives it (bench 11-09): no SoftAP MAC in any report, the parent by
        the AID path. Relay R1 (STA d3:6d, SoftAP d3:6c, one child), relay R2 (cf:75 / cf:74, no child seen), leaf X
        under R1."""
        r1, r2, x = "1c:e8:9e:cd:d3:6d", "1c:e8:9e:cd:cf:75", "1c:e8:9e:cd:ce:9d"
        for m, hop, path, par, kids in ((r1, 1, "1", ROOT_AP, 1), (r2, 1, "2", ROOT_AP, 0),
                                        (x, 2, "1.1", "1c:e8:9e:cd:d3:6c", 0)):
            self.c.ingest_event({"t": "rep", "mac": m, "via": "sdk", "src": "sdk", "hop": hop, "bssid": par,
                                 "rssi": -50, "kids": kids, "path": path, "ext": 1, "canopy": True,
                                 "parent_ctl": True, "pin": None})
        return r1, r2, x

    def test_path_parent_relay_target(self):
        r1, r2, x = self.at_tree()
        n = self.nodes()
        self.assertEqual((n[x]["parent"], n[x]["parent_from"]), (r1, "path"))
        # R1's SoftAP from its child's BSSID; R2 (no child) none in the snapshot
        self.assertEqual((n[r1]["macs"]["ap"], n[r1]["ap_from"]), ("1c:e8:9e:cd:d3:6c", "child"))
        self.assertIsNone(n[r2]["macs"]["ap"])
        # a move to R2 by its STA MAC (the map's drop) or its SoftAP MAC (a raw BSSID): the relay MAC rule
        for target in (r2, "1c:e8:9e:cd:cf:74"):
            code, out = self.api.node_parent(x, {"bssid": target, "dry_run": True})
            self.assertEqual((code, out["plan"]["to"]["key"], out["plan"]["to"]["bssid"]),
                             (200, r2, "1c:e8:9e:cd:cf:74"), out)
        # and a pin to R1, where it is, by R1's SoftAP MAC
        code, out = self.api.node_parent(x, {"bssid": "1c:e8:9e:cd:d3:6c", "mode": "pin", "dry_run": True})
        self.assertEqual((code, out["plan"]["to"]["key"]), (200, r1))

    def test_node_info_asked(self):
        """No node info yet (the poll's 300 s): the move asks the node first (AT+WSIOTREE="<mac>"), then decides."""
        self.rep(1, relay=True)
        self.rep(2, relay=True)
        self.rep(3, hop=2, par=1)

        def answer(cmd):
            if cmd.startswith("AT+WSIOTREE="):
                return wsionode(cmd[len("AT+WSIOTREE="):].split(",")[0].strip('"'), caps=7, pin=0)
            return None
        ad = fake_at(self.c, answer)
        self.c.set_source(ad, {"type": "serial", "adapter": "at_uart", "connected": True})
        code, out = self.api.node_parent(mac(3), {"bssid": ap(2), "dry_run": True})
        self.assertEqual((code, out["supported"]), (200, True), out)
        self.assertEqual(ad.cmds, ['AT+WSIOTREE="02:CA:10:00:00:03"'])
        self.assertTrue(self.nodes()[mac(3)]["ext"]["parent_ctl"])

    def test_node_info_asked_event_late(self):
        """Bench 11-09: the node's answer (37 ms) reached the model after the wait for it ended - the request still
        said node_unknown. The decision is the answer's own."""
        self.rep(1, relay=True)
        self.rep(2, relay=True)
        self.rep(3, hop=2, par=1)

        def answer(cmd):
            if cmd.startswith("AT+WSIOTREE="):
                return wsionode(cmd[len("AT+WSIOTREE="):].split(",")[0].strip('"'), caps=7, pin=0)
            return None
        ad = fake_at(self.c, answer, event_lag=0.5)
        self.c.set_source(ad, {"type": "serial", "adapter": "at_uart", "connected": True})
        code, out = self.api.node_parent(mac(3), {"bssid": ap(2), "dry_run": True})
        self.assertEqual((code, out["supported"]), (200, True), out)
        self.assertNotIn("parent_ctl", self.nodes()[mac(3)]["ext"])      # the model had not had it yet

    def test_moved_by_table(self):
        """Bench 11-09: after a roam the node's report (its AID path) named the old relay for minutes while the
        root's table row named the new BSSID. A row read after the report wins (no path), and the AT adapter asks
        the node again."""
        r1, r2, x = self.at_tree()
        time.sleep(0.01)
        self.c.ingest_event({"t": "tree", "src": "at-tree", "mac": x, "hop": 2, "bssid": "1c:e8:9e:cd:cf:74",
                             "age_ms": 100, "rssi": -45, "kids": 0})
        n = self.nodes()
        self.assertEqual((n[x]["parent"], n[x]["parent_from"], n[x]["path"], n[x]["bssid"]),
                         (r2, "bssid", None, "1c:e8:9e:cd:cf:74"))

        def answer(cmd):
            if cmd.startswith("AT+WSIOTREE="):
                return ('+WSIONODE:"%s",2,"1C:E8:9E:CD:CF:74",-45,0,600,41984,7,"2.1",1,5,16,"afb81dd",0,0,0,0,0,0,'
                        '255,7,0,"00:00:00:00:00:00"' % x.upper())
            return None
        ad = fake_at(self.c, answer)
        self.c.set_source(ad, {"type": "serial", "adapter": "at_uart", "connected": True})
        ad.tree_bssid = {x: "1c:e8:9e:cd:cf:74", r1: ROOT_AP}
        ad._ask_moved()
        self.assertEqual(ad.cmds, ['AT+WSIOTREE="%s"' % x.upper()])
        time.sleep(0.1)
        n = self.nodes()
        self.assertEqual((n[x]["parent"], n[x]["parent_from"], n[x]["path"]), (r2, "path", "2.1"))
        ad._ask_moved()                                                   # agrees now: nothing asked
        self.assertEqual(len(ad.cmds), 1)

    def test_too_deep(self):
        # relays 1..3 in a chain (hop 1..3), node 10 (hop 1) with a child 11 (hop 2): under 3 its child is at hop 5,
        # past the WSIO tree's hop max 4 (NRC_WSIO_TREE_HOP_MAX)
        for i in range(1, 4):
            self.rep(i, hop=i, par=i - 1 if i > 1 else None, relay=True)
        self.rep(10, hop=1, relay=True)
        self.rep(11, hop=2, par=10)
        code, out = self.api.node_parent(mac(10), {"bssid": ap(3), "dry_run": True})
        pl = out["plan"]
        self.assertEqual((code, pl["hop_after"], pl["height"], pl["warnings"], pl["depth_after"], pl["hop_max"]),
                         (200, 4, 1, ["too_deep"], 5, 4))
        code, out = self.api.node_parent(mac(10), {"bssid": ap(2), "dry_run": True})
        self.assertNotIn("warnings", out["plan"])

    def test_sim_unpin(self):
        sim, ok = self.sim()
        n = self.nodes()
        relays = [m for m, d in n.items() if m in ok and d["children"]]
        leaf = next(m for m, d in n.items() if m in ok and not d["children"] and d["parent"] != relays[-1] and
                    relays[-1] not in self.subtree(n, m))
        self.assertEqual(self.api.node_parent(leaf, {"bssid": n[relays[-1]]["macs"]["ap"], "mode": "pin"})[0], 200)
        self.assertTrue(self.nodes()[leaf]["ext"]["pin"]["pinned"])                  # the node's answer says so
        self.assertEqual(sim.root.ident[leaf.upper()]["pin"] & 1, 1)
        self.assertEqual(self.api.node_parent(leaf, {"mode": "unpin"})[0], 200)
        self.assertEqual(sim.root.ident[leaf.upper()]["pin"] & 1, 0)
        self.assertFalse(self.nodes()[leaf]["ext"]["pin"]["pinned"])
        self.assertEqual(self.api.node_parent(leaf, {"mode": "sometimes"})[0], 400)


if __name__ == "__main__":
    unittest.main()
