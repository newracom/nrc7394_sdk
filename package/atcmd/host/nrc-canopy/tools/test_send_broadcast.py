"""The Send job's tree-wide broadcast (POST /api/send mode "broadcast"; SWQV-2061 A1): one AT+WSIOBC=256,"<hex>"
[,<copies>] from an ATCMD root (atcmd_wsio_tx.c _atcmd_wsio_bc_set()), its +WSIOBC:<id> and the root's
+WSIOEVENT:"BC_DONE",<id>,<status> - targets "all" only, only the app CTRL forms no node answers (a report mode change
with MR_CTRL_F_NOACK, a raw no-ACK CTRL), rows never "ok" (bcast / bcast_partial / bcast_unknown / send_failed) and
never sent again by themselves; a root without the command (a bare ERROR) refused from then on. The root here is
canopy/sources/atroot.py's Root (the fake root's and the simulator's), behind a stub link.

    python3 -m unittest discover tools
"""
import os
import re
import shutil
import sys
import tempfile
import time
import unittest

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, TOP)
sys.path.insert(0, os.path.join(TOP, "tools"))

from canopy import paths  # noqa: E402


def wait(pred, timeout=10.0, step=0.05):
    end = time.time() + timeout
    while time.time() < end:
        v = pred()
        if v:
            return v
        time.sleep(step)
    return pred()


def root_at(canopy, name="at_uart"):
    """An AT adapter over atroot.Root in process: send() is Root.handle() (its URC lines, BC_DONE among them, go to
    the adapter's events as the reader's would), the root's own URCs (out) too. `cmds` keeps every command."""
    from canopy.adapters.at_common import AtAdapterBase
    from canopy.adapters.base import Result
    from canopy.adapters.wsio_app import URC_PREFIXES, parse_at_urc
    from canopy.sources.atroot import Root

    class RootAt(AtAdapterBase):
        def __init__(self, c, cfg_):
            super().__init__(c, cfg_)
            self.name = name
            self.cmds = []
            self.root = Root(self.urc)

        def open(self, cfg_):
            self.ready = True

        def close(self):
            self.stop_poller()

        def _write_line(self, line):
            return "sent"

        def urc(self, line):
            self.c.ingest(line, src=self)
            self.handle_events(parse_at_urc(line), line)

        def send(self, cmd, timeout=3.0):
            self.cmds.append(cmd)
            lines, final = self.root.handle(cmd)
            reply = []
            for ln in lines:
                if ln.startswith(URC_PREFIXES):
                    self.urc(ln)
                else:
                    reply.append(ln)
            return Result(final == "OK", reply, cmd=cmd, end="ok" if final == "OK" else "error")
    ad = RootAt(canopy, {"root": {}})
    ad.bc_done_wait_s = 2.0
    if name == "at_spi":
        ad.BC_DONE_SEEN = False
    return ad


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

    def api(self):
        from canopy.api import Api
        return Api(self.c, {"interface": {}, "root": {}, "app": {}})

    def src(self, name="at_uart"):
        ad = root_at(self.c, name)
        self.c.set_source(ad, {"type": "serial", "adapter": name, "connected": True})
        return ad

    def run_job(self, api, b, wait_s=30):
        code, r = api.send_post(b)
        self.assertEqual(code, 200, r)
        api.ctl.thread.join(wait_s)
        self.assertFalse(api.ctl.running())
        return api.send_get()[1]["job"]


REPORT = {"action": "report", "report_mode": "periodic", "report_period_s": 120, "targets": "all",
          "mode": "broadcast"}


class PlanTest(Base):
    def test_dry_run_command(self):
        """The exact command: one AT+WSIOBC for the whole tree, protocol 256 (NRC_WSIO_PROTO_APP), the report's RCFG
        with MR_CTRL_F_NOACK (its seq picked when it goes), copies only when given; at_spi through `at`."""
        api = self.api()
        self.src()
        code, r = api.send_post(dict(REPORT, dry_run=True))
        self.assertEqual(code, 200, r)
        self.assertEqual(r["commands"], ['AT+WSIOBC=256,"0519<seq>00020078"'])
        self.assertEqual(r["broadcast"], {"proto": 256, "copies": None, "command": r["commands"][0], "bc_done": True})
        code, r = api.send_post({"action": "raw", "hex": "05 02 00 01 03 27 10", "targets": "all", "mode": "broadcast",
                                 "copies": 3, "dry_run": True})
        self.assertEqual((code, r["commands"]), (200, ['AT+WSIOBC=256,"05020001032710",3']), r)
        self.src("at_spi")
        code, r = api.send_post(dict(REPORT, dry_run=True, copies="1"))
        self.assertEqual((code, r["commands"][0]), (200, 'at AT+WSIOBC=256,"0519<seq>00020078",1'), r)
        self.assertFalse(r["broadcast"]["bc_done"])                     # wsio-console drops BC_DONE

    def test_refusals(self):
        api = self.api()
        self.src()
        # every node, or none: a group or a list goes unicast
        for tg in ([self.MACS[0]], {"kind": "groups", "groups": ["east"]}):
            self.assertEqual(api.send_post(dict(REPORT, targets=tg, dry_run=True))[0], 400, tg)
        # what a node answers (an ACK, its reply) has no broadcast form
        for b in ({"action": "ping"}, {"action": "reboot"}, {"action": "mcs", "mcs": 3},
                  {"action": "clean"}, {"action": "report", "report_mode": "query"},
                  {"action": "cfg", "cfg_op": "get"},                # a settings read: each node answers
                  {"action": "raw", "hex": "0501000101"},            # SET: always ACKed
                  {"action": "raw", "hex": "0502000101"},            # GET without NOACK
                  {"action": "raw", "hex": "0502000107"},            # GET REPORT | NOW: an answer at once
                  {"action": "raw", "hex": "0519000101000078"},      # RCFG without NOACK
                  {"action": "raw", "hex": "0514000102"},            # a diagnostic without NOACK
                  {"action": "raw", "hex": "051400010200"},          # ... with NOACK but jitter 0
                  {"action": "raw", "hex": "05150001B50214"},        # SIGMIN: one node at a time
                  {"action": "raw", "hex": "0301020304"}):           # not a CTRL
            code, r = api.send_post(dict(b, targets="all", mode="broadcast", dry_run=True))
            self.assertEqual((code, r.get("code")), (400, "NOT_BROADCAST"), b)
        for b in ({"action": "raw", "hex": "0519000101020078"}, {"action": "raw", "hex": "0513000101 02".replace(" ", "")},
                  {"action": "raw", "hex": "05140001020214"}, {"action": "raw", "hex": "0514000102 02".replace(" ", "")}):
            self.assertEqual(api.send_post(dict(b, targets="all", mode="broadcast", dry_run=True))[0], 200, b)
        for bad in (0, 5, "x", True):
            self.assertEqual(api.send_post(dict(REPORT, copies=bad, dry_run=True))[0], 400, bad)
        self.assertEqual(api.send_post(dict(REPORT, mode="unicast", copies=2, dry_run=True))[0], 400)
        self.assertEqual(api.send_post(dict(REPORT, action="raw", hex="05" * 41, dry_run=True))[0], 400)

    def test_monitor_only_nodes(self):
        """A group frame reaches the nodes of another application too: asked for explicitly, or refused."""
        api = self.api()
        self.src()
        self.c.ingest_event({"t": "rep", "mac": "02:ca:10:00:00:09", "hop": 1, "bssid": "88:57:1d:f1:e1:76",
                             "rssi": -50})
        self.assertEqual(api.label_post("02:ca:10:00:00:09", {"canopy_override": False})[0], 200)
        code, r = api.send_post(dict(REPORT, dry_run=True))
        self.assertEqual((code, r["code"]), (400, "MONITOR_ONLY"), r)
        code, r = api.send_post(dict(REPORT, targets={"kind": "all", "include_monitor_only": True}, dry_run=True))
        self.assertEqual(code, 200, r)

    def test_actions(self):
        from canopy.adapters.cli import CliAdapter
        from canopy.control import GAPS, actions_for
        api = self.api()
        self.src()
        acts = {x["name"]: x for x in api.send_get()[1]["actions"]}
        self.assertTrue(acts["report"]["broadcast"] and acts["raw"]["broadcast"])
        self.assertTrue(acts["light_on"]["broadcast"] and acts["light_off"]["broadcast"] and acts["cfg"]["broadcast"])
        for a in ("ping", "reboot", "mcs"):
            self.assertFalse(acts[a]["broadcast"], a)
            self.assertTrue(acts[a]["broadcast_not"], a)
        self.assertIsNone(acts["report"]["broadcast_not"])
        # a cli root (sample_wsio_tree's console) has no AT+WSIOBC: the root's reason on every action
        acts = {x["name"]: x for x in actions_for("at", None, caps=dict(CliAdapter.CAPS))}
        self.assertFalse(any(x["broadcast"] for x in acts.values()))
        self.assertEqual(acts["report"]["broadcast_not"], GAPS["broadcast_root"])


class RunTest(Base):
    def test_bc_done_sent(self):
        """BC_DONE 2: every row bcast (never ok), the job's broadcast its id and the root's word; the frame the root
        took is the RCFG with NOACK; no resend round although one was asked for."""
        api = self.api()
        ad = self.src()
        j = self.run_job(api, dict(REPORT, resend=2))
        self.assertEqual(j["counts"], {"bcast": 3})
        bc = j["broadcast"]
        self.assertEqual((bc["result"], bc["id"], bc["bc_done"], bc["copies"]), ("sent", 1, 2, None))
        self.assertEqual(len(ad.root.bc_log), 1)
        proto, data, copies = ad.root.bc_log[0]
        self.assertEqual((proto, data[0], data[1], data[4], data[5], copies), (256, 5, 0x19, 0, 2, 2))
        self.assertEqual(data[2] << 8 | data[3], bc["seq"])
        self.assertTrue(re.match(r'^AT\+WSIOBC=256,"0519[0-9A-F]{4}00020078"$', bc["command"]), bc)
        self.assertEqual([c for c in ad.cmds if c.startswith("AT+WSIOBC")], [bc["command"]])
        # nothing failed: a retry has nothing to send
        code, r = api.send_post(dict(REPORT, retry_failed=True))
        self.assertEqual(code, 400, r)

    def test_bc_done_partial_and_first(self):
        api = self.api()
        ad = self.src()
        ad.root.bc_done = 3
        j = self.run_job(api, REPORT)
        self.assertEqual((j["counts"], j["broadcast"]["result"], j["broadcast"]["bc_done"]),
                         ({"bcast_partial": 3}, "partial", 3))
        # one copy: the root's BC_DONE comes before its OK (the callback runs in nrc_wsio_send_rbc() itself)
        ad.root.bc_done, ad.root.bc_done_first = 2, True
        j = self.run_job(api, dict(REPORT, copies=1))
        self.assertEqual((j["counts"], j["broadcast"]["id"], j["broadcast"]["bc_done"]), ({"bcast": 3}, 2, 2))

    def test_no_bc_done(self):
        """No BC_DONE in the wait (or none can come: at_spi) -> bcast_unknown, the reason in the row."""
        api = self.api()
        ad = self.src()
        ad.root.bc_done = None
        ad.bc_done_wait_s = 0.3
        j = self.run_job(api, REPORT)
        self.assertEqual((j["counts"], j["broadcast"]["result"]), ({"bcast_unknown": 3}, "unknown"))
        self.assertIn("no BC_DONE", j["rows"][0]["detail"])
        # at_spi, a console that does not pass BC_DONE on: a short wait, then unknown with that said
        ad = self.src("at_spi")
        ad.root.bc_done = None
        ad.bc_done_wait_s = 0.3
        j = self.run_job(api, REPORT)
        self.assertEqual(j["counts"], {"bcast_unknown": 3})
        self.assertIn("wsio-console", j["rows"][0]["detail"])
        # at_spi, a console that passes it on: the first broadcast already has its BC_DONE
        ad = self.src("at_spi")
        j = self.run_job(api, REPORT)
        self.assertEqual((j["counts"], j["broadcast"]["bc_done"]), ({"bcast": 3}, 2))

    def test_old_root_and_root_down(self):
        """A root image without AT+WSIOBC (a bare ERROR): send_failed, then refused (501) until the next link up;
        a root that is not running: +WSIOBC:3, send_failed, still offered."""
        api = self.api()
        ad = self.src()
        ad.root.ap_up = False
        j = self.run_job(api, REPORT)
        self.assertEqual(j["counts"], {"send_failed": 3})
        self.assertIn("+WSIOBC:3", j["rows"][0]["detail"])
        self.assertTrue(api.send_get()[1]["actions"][0]["broadcast"] is False)       # ping: never
        ad.root.ap_up, ad.root.wsiobc = True, False
        j = self.run_job(api, REPORT)
        self.assertEqual((j["counts"], j["broadcast"]["result"]), ({"send_failed": 3}, "failed"))
        self.assertFalse(ad.capabilities()["send_broadcast"])
        code, r = api.send_post(dict(REPORT, dry_run=True))
        self.assertEqual((code, r["code"], r["gap"]), (501, "NOT_SUPPORTED_BY_DIALECT", "AT+WSIOBC"))
        self.assertIn("bare ERROR", r["error"] if "error" in r else str(r))
        acts = {x["name"]: x for x in api.send_get()[1]["actions"]}
        self.assertFalse(acts["report"]["broadcast"])
        self.assertIn("AT+WSIOBC", acts["report"]["broadcast_not"])
        # a failed broadcast's rows are retried unicast
        code, r = api.send_post(dict(REPORT, retry_failed=True, dry_run=True))
        self.assertEqual((code, r["mode"], len(r["macs"])), (200, "unicast", 3), r)


class RootTest(unittest.TestCase):
    """atroot.Root's AT+WSIOBC, as _atcmd_wsio_bc_set() checks it."""

    def test_arguments(self):
        from canopy.sources.atroot import Root
        out = []
        r = Root(out.append)
        r.bc_done_first = True
        self.assertEqual(r.handle('AT+WSIOBC=0x0100,"0502000103"'), (['+WSIOEVENT:"BC_DONE",1,2', "+WSIOBC:1"], "OK"))
        self.assertEqual(r.handle('AT+WSIOBC=2,"00",4')[1], "OK")
        for bad in ('AT+WSIOBC=0,"05"', 'AT+WSIOBC=1,"05"', 'AT+WSIOBC=3,"05"', 'AT+WSIOBC=4,"05"',
                    'AT+WSIOBC=65536,"05"', 'AT+WSIOBC=256,""', 'AT+WSIOBC=256,"050"', 'AT+WSIOBC=256,"%s"' % ("00" * 41),
                    'AT+WSIOBC=256,"05",0', 'AT+WSIOBC=256,"05",5', 'AT+WSIOBC=256'):
            self.assertEqual(r.handle(bad), (["+WSIOBC:1"], "ERROR"), bad)
        r.ap_up = False
        self.assertEqual(r.handle('AT+WSIOBC=256,"05"'), (["+WSIOBC:3"], "ERROR"))
        r.wsiobc = False
        self.assertEqual(r.handle('AT+WSIOBC=256,"05"'), ([], "ERROR"))

    def test_bc_done_urc(self):
        from canopy.adapters.wsio_app import parse_at_urc
        self.assertEqual(parse_at_urc('+WSIOEVENT:"BC_DONE",17,3'), [{"t": "bc_done", "id": 17, "status": 3}])
        self.assertEqual(parse_at_urc('+WSIOEVENT:"BC_DONE",x,3'), [])

    def test_console_drops_bc_done(self):
        import fake_atroot
        self.assertIsNone(fake_atroot.console_urc('+WSIOEVENT:"BC_DONE",1,2'))


class SimTest(unittest.TestCase):
    """End to end on the simulator: the report mode reaches every node in one broadcast, no node ACKs it."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.model import Canopy
        from canopy.sources import atsim
        self.c = Canopy(period=60.0, record=False)
        self.src = atsim.AtSimSource(self.c, {"sim_nodes": 12, "period": 2, "seed": 5, "node_poll_delay_s": 1,
                                              "tree_poll_s": 2})
        self.c.set_source(self.src, self.src.source_info())

    def tearDown(self):
        self.c.set_source(None, {"type": "none", "connected": False})
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_report_broadcast(self):
        from canopy.api import Api
        self.assertTrue(wait(lambda: self.src.ready))
        t = self.src.tree
        live = [m for m in t.order if not t.nodes[m]["other_app"] and t.nodes[m]["stop_after"] is None]
        self.assertTrue(wait(lambda: all(m.lower() in self.c.nodes for m in live), 20), "the nodes known")
        api = Api(self.c, {"interface": {}, "root": {}, "app": {}})
        acks = []
        self.c.add_tap(lambda ln: acks.append(ln) if "0581" in ln.replace(" ", "").upper() else None, self.src)
        code, r = api.send_post(dict(REPORT, report_period_s=300,
                                     targets={"kind": "all", "include_monitor_only": True, "include_offline": True}))
        self.assertEqual(code, 200, r)
        api.ctl.thread.join(30)
        j = api.send_get()[1]["job"]
        self.assertEqual(set(j["counts"]), {"bcast"}, j["counts"])
        self.assertTrue(wait(lambda: all(t.nodes[m]["rmode"] == 0 and t.nodes[m]["rperiod"] == 300 for m in live
                                         if t.reachable(m)), 5))
        time.sleep(0.5)
        self.assertEqual(acks, [])


if __name__ == "__main__":
    unittest.main()
