"""The FOTA chain (canopy/fota_job.py over canopy/fota_at.py), target selection (canopy/targets.py) and sends
(canopy/control.py) with a fake AT adapter and the simulator's WSIO net (canopy/sources/sim_wsio.py).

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

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import paths  # noqa: E402

IMG = os.urandom(12 * 1024 + 100) + b"\x01CANOPY-FWID:t-new-1\x00"
SPEED = 100.0


def mac(i):
    return "02:ca:10:00:00:%02x" % i


# root -> R1 (relay), R2 (relay); R1 -> L10, L11, L12, R3; R2 -> L20, L21; R3 -> L30, L31
TOPO = [(1, 1, None, 4), (2, 1, None, 2), (10, 2, 1, 0), (11, 2, 1, 0), (12, 2, 1, 0), (3, 2, 1, 2), (20, 2, 2, 0),
        (21, 2, 2, 0), (30, 3, 3, 0), (31, 3, 3, 0)]


def make_at(canopy, name="at_uart", acks=True):
    """An AT adapter without a device: AT commands answer OK; an app CTRL sent with AT+WSIOSEND is ACKed; an SDK node
    info / control (AT+WSIOTREE="<mac>" / AT+CANOPYNCTRL="<mac>",op[,arg]) is answered with the node's +WSIONODE."""
    from canopy.adapters.at_common import AtAdapterBase
    from canopy.adapters.base import Result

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
            if acks and cmd.startswith("AT+WSIOSEND=") and '"05' in cmd:
                m, _, h = cmd[len("AT+WSIOSEND="):].split(",")
                fr = bytes.fromhex(h.strip('"'))
                ev = {"t": "ack", "mac": m.strip('"').lower(), "cmd": "app_ctrl", "aseq": fr[2] << 8 | fr[3], "res": 1}
                threading.Timer(0.05, lambda: self.c.ingest_event(dict(ev), src=self)).start()
            if acks and cmd.startswith(('AT+WSIOTREE="', 'AT+CANOPYNCTRL="')):
                a = cmd.split("=", 1)[1].split(",")
                op = int(a[1]) if len(a) > 1 else 0
                urc = '+WSIONODE:%s,2,"02:CA:20:00:00:01",-60,0,100,40960,7,"1.2",1,3,1,"t-old",0,0,0,0,0,%d,%d' % (
                    a[0], op, 0 if op else 255)

                def answer():
                    from canopy.adapters.wsio_app import parse_at_urc
                    self.c.ingest(urc, src=self)
                    self.handle_events(parse_at_urc(urc), urc)
                threading.Timer(0.05, answer).start()
            return Result(True, cmd=cmd, end="ok")

    return FakeAt(canopy, {"root": {}})


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.model import Canopy
        from canopy.api import Api
        self.c = Canopy(period=60.0, record=False)
        self.api = Api(self.c)
        # the tree as Canopy knows it: one report per node (hop, parent BSSID = the parent's STA MAC + 0x10 00)
        for i, hop, par, kids in TOPO:
            d = {"t": "rep", "mac": mac(i), "hop": hop, "bssid": "02:ca:20:00:00:%02x" % (par or 0), "rssi": -60,
                 "macs": "%s|%s|%s" % (mac(i), "02:ca:20:00:00:%02x" % i if kids else "00:00:00:00:00:00", mac(i))}
            self.c.ingest_event(d)
        self.c.labels.set(mac(10), "a", ["east"])
        self.c.labels.set(mac(30), "b", ["east", "deep"])
        self.c.labels.set(mac(1), "r1", ["relay"])
        self.api.fw.save("t.bin", IMG)

    def tearDown(self):
        j = self.api.job
        if j.running():
            j.abort()
            j.thread.join(10)
        self.c.set_source(None, {"type": "none", "connected": False})
        shutil.rmtree(self.tmp, ignore_errors=True)

    def connect_at(self, name="at_uart", acks=True):
        ad = make_at(self.c, name, acks)
        self.c.set_source(ad, {"type": "serial", "adapter": name, "connected": True})
        return ad


class TargetsTest(Base):
    def test_kinds(self):
        from canopy.targets import resolve
        a = resolve(self.c, "all")
        self.assertEqual(a["count"], len(TOPO))
        self.assertEqual(a["macs"][:2], [mac(30), mac(31)])            # deepest hop first
        self.assertEqual(a["hops"], {"1": 2, "2": 6, "3": 2})
        g = resolve(self.c, {"kind": "groups", "groups": ["east"]})
        self.assertEqual(g["macs"], [mac(30), mac(10)])
        u = resolve(self.c, {"kind": "macs", "macs": [mac(11).upper(), "02-CA-10-00-00-99", mac(11)]})
        self.assertEqual(u["macs"], [mac(11), "02:ca:10:00:00:99"])     # unknown kept, duplicates dropped
        self.assertEqual(u["unknown"], ["02:ca:10:00:00:99"])
        for bad in ({"kind": "groups", "groups": ["nope"]}, {"kind": "macs", "macs": ["zz"]}, {"kind": "x"},
                    {"kind": "macs", "macs": []}):
            with self.assertRaises(ValueError):
                resolve(self.c, bad)

    def test_offline_left_out(self):
        from canopy.targets import resolve
        with self.c.lock:
            self.c.nodes[mac(31)].last_seen -= 3600            # disconnected (6 x period)
        a = resolve(self.c, "all")
        self.assertNotIn(mac(31), a["macs"])
        self.assertEqual(a["offline"], [mac(31)])
        self.assertIn(mac(31), resolve(self.c, {"kind": "all", "include_offline": True})["macs"])


class FotaJobTest(Base):
    def run_job(self, body, net, until=("done", "failed", "aborted"), action=None, timeout=60):
        self.api.job.link_factory = lambda c, src: net
        code, r = self.api.fota_job_post(body)
        self.assertEqual(code, 200, r)
        t0 = time.time()
        acted = False
        while time.time() - t0 < timeout:
            st = self.api.job.state()
            if action and not acted and action[0](st):
                self.assertEqual(self.api.fota_job_post({"action": action[1]})[0], 200)
                acted = True
            if st["state"] in until and not st["running"]:
                return st
            time.sleep(0.05)
        self.fail("job did not end: %s" % json.dumps(self.api.job.state()["steps"]))

    def net(self, **kw):
        from canopy.sources.sim_wsio import FakeWsioNet
        topo = [(mac(i).upper(), hop, mac(p).upper() if p else None, kids) for i, hop, p, kids in TOPO]
        return FakeWsioNet(topo, speed=SPEED, seed=7, **kw)

    OPTS = {"apply_wait_s": 60, "census_spread_ms": 3000, "apply_spread_s": 20}

    def test_capability_and_codes(self):
        code, r = self.api.fota_job_post({"action": "start", "image": "t.bin"})
        self.assertEqual((code, r["code"]), (501, "NO_SOURCE"))
        self.connect_at()
        self.assertEqual(self.api.fota_job_post({"action": "start", "image": "none.bin"})[1]["code"], "NOT_FOUND")
        self.assertEqual(self.api.fota_job_post({"action": "start", "image": "t.bin", "options": {"slots": "x"}})[0],
                         400)
        self.assertEqual(self.api.fota_job_post({"action": "abort"})[1]["code"], "NO_JOB")
        code, r = self.api.fota_job_post({"action": "start", "image": "t.bin", "targets": {"kind": "groups",
                                                                                          "groups": ["east"]},
                                          "dry_run": True})
        self.assertEqual(code, 200, r)
        self.assertTrue(r["dry_run"])
        self.assertEqual(r["targets"]["count"], 2)
        self.assertEqual(r["steps"][0], "targets")
        self.assertTrue(any(c.startswith("sendp 2 all 20") for c in r["commands"]))
        self.assertIn("commands_at", r)
        self.assertEqual(self.api.job.state()["state"], "idle")         # a dry run starts nothing

    def test_chain_done(self):
        self.connect_at()
        net = self.net()
        net.bcmc = 0                   # the field root runs with one group frame: put back after the session
        st = self.run_job({"action": "start", "image": "t.bin", "targets": "all", "options": self.OPTS}, net)
        self.assertEqual(st["state"], "done", st["error"])
        self.assertEqual([s["status"] for s in st["steps"]], ["done"] * 7)
        self.assertGreaterEqual(st["complete"], 7)
        self.assertIn("1", st["hops"])
        self.assertEqual(st["census"]["ident"], "t-new-1")
        self.assertGreaterEqual(st["census"]["running"], 6)
        self.assertGreaterEqual(st["apply"]["accepted"], 6)
        self.assertEqual(net.bcmc, 0)
        self.assertEqual(st["restore"]["result"]["WSIOBCMC"]["set"], True)
        self.assertFalse(self.c.fota_job_link)
        # the session's frames went out: FSLOT to relays, INFO, chunks, APPLY; the census by the SDK node info
        words = {(w, b) for w, _, b in net.sent}
        for want in (("sendp", 0x20), ("sendp", 0x21), ("sendp", 0x22), ("sendp", 0x26), ("sendhex", "0517")):
            self.assertIn(want, words)
        self.assertNotIn(("sendhex", "0502"), words)
        self.assertTrue(any(w == "at" and c.startswith('AT+WSIOTREE="') for w, c, _ in net.sent))
        # the event stream carried the job
        self.assertTrue(any(e["kind"] == "job" for e in self.c.events))

    def test_abort(self):
        self.connect_at()
        net = self.net()
        st = self.run_job({"action": "start", "image": "t.bin", "options": dict(self.OPTS, bcast_passes=3)}, net,
                          action=(lambda s: s["step"] == "bcast" and (s.get("chunk") or {}).get("pos", 0) > 3,
                                  "abort"))
        self.assertEqual(st["state"], "aborted")
        self.assertIn(("sendp", "all", 0x27), net.sent)                  # ABORT x3
        self.assertTrue(any(w == "sendhex" and b == "0517" for w, _, b in net.sent[-60:]))   # the slots cleared
        self.assertFalse(self.c.fota_job_link)

    def test_skip_bcast(self):
        self.connect_at()
        net = self.net()
        st = self.run_job({"action": "start", "image": "t.bin", "options": dict(self.OPTS, bcast_passes=5,
                                                                                apply=False, census=False)}, net,
                          action=(lambda s: s["step"] == "bcast" and (s.get("chunk") or {}).get("pos", 0) > 2,
                                  "skip_step"))
        self.assertEqual(st["state"], "done", st["error"])
        steps = {s["name"]: s["status"] for s in st["steps"]}
        self.assertEqual((steps["bcast"], steps["repair"], steps["apply"]), ("skipped", "done", "skipped"))

    def test_busy(self):
        self.connect_at()
        net = self.net()
        self.api.job.link_factory = lambda c, src: net
        self.assertEqual(self.api.fota_job_post({"action": "start", "image": "t.bin", "options": self.OPTS})[0], 200)
        code, r = self.api.fota_job_post({"action": "start", "image": "t.bin"})
        self.assertEqual((code, r["code"]), (409, "BUSY_JOB"))
        # the AT link belongs to the job meanwhile
        self.assertEqual(self.api.console({"line": "AT"})[1]["code"], "BUSY_FOTA")
        self.assertEqual(self.api.send_post({"action": "ping", "targets": [mac(1)]})[1]["code"], "BUSY_FOTA")
        self.api.fota_job_post({"action": "abort"})
        self.api.job.thread.join(20)

    def test_state_reads_snapshot_only(self):
        """GET /api/fota/job never walks the session's tables from the HTTP thread: the job thread copies them."""
        self.connect_at()
        net = self.net()
        job = self.api.job
        orig = job._wsio_nodes
        threads = []

        def spy(f):
            threads.append(threading.current_thread() is job.thread)
            return orig(f)
        job._wsio_nodes = spy
        self.api.job.link_factory = lambda c, src: net
        self.assertEqual(self.api.fota_job_post({"action": "start", "image": "t.bin", "options": self.OPTS})[0], 200)
        seen_nodes = False
        while job.running():
            st = job.state()                              # the test thread asks, like the HTTP one
            seen_nodes = seen_nodes or bool(st["nodes"])
            time.sleep(0.01)
        self.assertTrue(threads and all(threads), "the session's tables were read off the job thread")
        self.assertTrue(seen_nodes)
        self.assertEqual(job.state()["state"], "done")

    def test_link_owned_before_the_thread_runs(self):
        """The AT link is the job's from the start answer on: a console line in between is refused, and a command
        from another thread is not even written (run_line_command checks the owner)."""
        from canopy.adapters.base import run_line_command
        self.connect_at()
        net = self.net()
        gate = threading.Event()

        def factory(c, src):
            gate.wait(10)                                  # the job thread holds here, before its first command
            return net
        self.api.job.link_factory = factory
        self.assertEqual(self.api.fota_job_post({"action": "start", "image": "t.bin", "options": self.OPTS})[0], 200)
        self.assertTrue(self.c.fota_job_link)
        self.assertIs(self.c.link_owner, self.api.job.thread)
        self.assertEqual(self.api.console({"line": "AT"})[1]["code"], "BUSY_FOTA")
        wrote = []
        r = run_line_command(self.c, threading.Lock(), wrote.append, "AT", 1.0, lambda ln: None)
        self.assertEqual((r.ok, r.end, wrote), (False, "busy", []))
        self.api.fota_job_post({"action": "abort"})
        gate.set()
        self.api.job.thread.join(20)
        self.assertFalse(self.c.fota_job_link)
        self.assertIsNone(self.c.link_owner)

    def apply_frames(self, net):
        return [d for w, d, b in net.sent if w == "sendp" and b == 0x26]

    def skip_at_first_apply(self):
        """A skip asked the moment the first APPLY goes out (from the session's progress, as an HTTP one would)."""
        job = self.api.job
        orig = job._progress

        def progress(kind, **kw):
            if kind == "apply" and kw.get("pos") == 0:
                job.skip()
            return orig(kind, **kw)
        job._progress = progress

    def test_skip_in_apply_goes_to_reboot_watch(self):
        """A skip during the APPLY loop: every complete target still gets its APPLY, the skip ends the REBOOT watch,
        the census after it runs."""
        self.connect_at()
        net = self.net()
        self.skip_at_first_apply()
        st = self.run_job({"action": "start", "image": "t.bin", "options": dict(self.OPTS, apply_spread_s=300)}, net)
        steps = {s["name"]: s for s in st["steps"]}
        self.assertEqual(steps["apply"]["status"], "skipped")
        self.assertEqual(steps["apply"].get("note"), "the REBOOT watch")
        self.assertEqual(steps["census"]["status"], "done")
        done = {m.upper() for m, n in st["nodes"].items() if n["done"]}
        self.assertEqual(set(self.apply_frames(net)) & done, done)              # all of them
        self.assertEqual(st["apply"]["sent"], len(done))

    def test_skip_in_apply_without_watch_is_dropped(self):
        self.connect_at()
        net = self.net()
        self.skip_at_first_apply()
        st = self.run_job({"action": "start", "image": "t.bin", "options": dict(self.OPTS, apply_wait_s=0)}, net)
        steps = {s["name"]: s["status"] for s in st["steps"]}
        self.assertEqual((steps["apply"], steps["census"]), ("done", "done"))  # the skip did not end the census

    def test_abort_after_apply_sends_no_abort(self):
        """An abort once an APPLY went out: no ABORT to the nodes (they reboot on their own timer) unless
        abort_after_apply."""
        for after, want in ((False, False), (True, True)):
            self.connect_at()
            net = self.net()
            st = self.run_job({"action": "start", "image": "t.bin",
                               "options": dict(self.OPTS, apply_spread_s=300, abort_after_apply=after)}, net,
                              action=(lambda s: s["step"] == "apply" and (s.get("wait") or {}).get("kind") ==
                                      "reboot_wait", "abort"))
            self.assertEqual(st["state"], "aborted")
            self.assertTrue(self.apply_frames(net))
            self.assertEqual(("sendp", "all", 0x27) in net.sent, want, after)
            if not after:
                self.assertTrue(any("no ABORT" in r["text"] for r in st["log"]))
            self.assertFalse(self.c.fota_job_link)


class LinkTest(unittest.TestCase):
    def test_at_uart_translate(self):
        from canopy.fota_link import AtUartLink
        tr = AtUartLink.translate
        self.assertEqual(tr('+WSIORXP:2,4,"88:57:1d:f1:e0:f1","2304AbCd"'),
                         ("RXP", "88:57:1D:F1:E0:F1 proto 2 4 B 2304abcd"))
        self.assertEqual(tr('+WSIORXD:3,"88:57:1D:F1:E0:F1","058101"'), ("RX", "88:57:1D:F1:E0:F1       05 81 01"))
        self.assertEqual(tr('+WSIOEVENT:"SEND_DONE","88:57:1D:F1:E0:F1",1031,17'),
                         ("EVT", "send done 88:57:1D:F1:E0:F1 1031 B (id 17)"))
        self.assertEqual(tr('+WSIOEVENT:"TX_RESULT","FF:FF:FF:FF:FF:FF",17,2'),
                         ("EVT", "tx result FF:FF:FF:FF:FF:FF id 17: unconfirmed"))
        self.assertEqual(tr('+WSIOEVENT:"SEND_ERROR","88:57:1D:F1:E0:F1",3,"no buffer"'),
                         ("EVT", "send FAILED 88:57:1D:F1:E0:F1: no buffer"))
        self.assertIsNone(tr("OK"))
        from canopy import fota_at
        self.assertEqual(fota_at.split_line("17:44:11.133 [RXP ] x"), ("RXP", "x"))
        self.assertEqual(fota_at.split_line("2026-10-15 17:44:11.133 [AT  ] OK"), ("AT", "OK"))

    def test_teardown_gives_the_console_its_hex_back(self):
        """bench 11-10: a FOTA's "hex off" left Canopy's wsio-console (-x) without hex lines - every report send
        after it refused as "not an RCFG ACK". The session's end gives back the console's own setting."""
        from canopy import fota_at
        from canopy.fota_link import ConsoleLink

        class Ad(object):
            def __init__(self, hx):
                self.console_hex = hx
                self.lines = []

            def _write_line(self, line):
                self.lines.append(line)

        class Canopy(object):
            def add_tap(self, fn, origin):
                pass

            def remove_tap(self, fn):
                pass

        class Fota(object):
            pass

        for hx, want in ((True, "hex on"), (False, "hex off")):
            ad = Ad(hx)
            f = Fota()
            f.con = ConsoleLink(Canopy(), ad)
            f.pump = lambda s: None
            fota_at.teardown(f)
            self.assertIn(want, ad.lines)
            self.assertNotIn("hex on" if want == "hex off" else "hex off", ad.lines)
            self.assertIn("proto off", ad.lines)


class SendTest(Base):
    def test_at_actions(self):
        ad = self.connect_at()
        # a broadcast (AT+WSIOBC) of the SDK node info: none - a request to one node, every answer at once
        code, r = self.api.send_post({"action": "ping", "targets": "all", "mode": "broadcast"})
        self.assertEqual((code, r["code"]), (400, "NOT_BROADCAST"))
        self.assertEqual(self.api.send_post({"action": "mon_on", "targets": [mac(1)]})[0], 400)    # removed
        code, r = self.api.send_post({"action": "light_on", "targets": {"kind": "groups", "groups": ["east"]},
                                      "dry_run": True})
        self.assertEqual(code, 200, r)
        self.assertEqual(r["commands"], ['AT+WSIOSEND="02:CA:10:00:00:1E",5,"0501<seq>01"',
                                         'AT+WSIOSEND="02:CA:10:00:00:0A",5,"0501<seq>01"'])
        self.assertEqual(ad.sent, [])                                   # a dry run sends nothing
        # reboot = the SDK node control (AT+CANOPYNCTRL="<mac>",1): the node's answer is the ACK
        code, r = self.api.send_post({"action": "reboot", "targets": [mac(10), mac(11)]})
        self.assertEqual(code, 200, r)
        self.api.ctl.thread.join(20)
        j = self.api.send_get()[1]["job"]
        self.assertEqual(j["state"], "done")
        self.assertEqual({r["mac"]: r["status"] for r in j["rows"]}, {mac(10): "ok", mac(11): "ok"})
        self.assertEqual(ad.sent, ['AT+CANOPYNCTRL="02:CA:10:00:00:0A",1', 'AT+CANOPYNCTRL="02:CA:10:00:00:0B",1'])
        # [app] controls ctrl: as before the SDK node control, the app CTRL REBOOT
        del ad.sent[:]
        self.api.ctl.controls = {"light", "ctrl"}
        code, r = self.api.send_post({"action": "reboot", "targets": [mac(10), mac(11)]})
        self.assertEqual(code, 200, r)
        self.api.ctl.thread.join(20)
        j = self.api.send_get()[1]["job"]
        self.assertEqual({r["mac"]: r["status"] for r in j["rows"]}, {mac(10): "ok", mac(11): "ok"})
        self.assertTrue(all(s.startswith('AT+WSIOSEND="02:CA:10:00:00:0') and '"0510' in s for s in ad.sent))

    def test_at_retry_failed(self):
        self.connect_at(acks=False)
        from canopy import control
        control.ACK_WAIT_S = 0.5
        self.assertEqual(self.api.send_post({"action": "ping", "targets": [mac(1), mac(2)]})[0], 200)
        self.api.ctl.thread.join(20)
        j = self.api.send_get()[1]["job"]
        self.assertEqual({r["status"] for r in j["rows"]}, {"no_ack"})
        code, r = self.api.send_post({"action": "ping", "retry_failed": True, "dry_run": True})
        self.assertEqual((code, r["targets"]["count"]), (200, 2))
        control.ACK_WAIT_S = 10.0

    def test_raw_checks(self):
        self.connect_at()
        self.assertEqual(self.api.send_post({"action": "raw", "hex": "zz", "targets": [mac(1)]})[0], 400)
        self.assertEqual(self.api.send_post({"action": "raw", "hex": "00" * 41, "targets": [mac(1)]})[0], 400)
        code, r = self.api.send_post({"action": "raw", "hex": "05 13 00 01 02", "targets": [mac(1)], "dry_run": True})
        self.assertEqual(r["commands"], ['AT+WSIOSEND="02:CA:10:00:00:01",5,"0513000102"'])

    def test_poll_at(self):
        ad = self.connect_at()
        code, r = self.api.poll_post({"interval_s": 4})          # an AT table read: at least 5 s
        self.assertEqual(code, 400)
        self.assertEqual(self.api.poll_post({"node_interval_s": 10})[0], 400)    # node info: 0 or at least 30 s
        code, r = self.api.poll_post({"interval_s": 120, "dry_run": True})
        self.assertEqual((r["commands"][0], len(r["commands"]), r["interval_s"]), ("AT+WSIOTREE?", 2, 120))
        self.assertTrue(r["commands"][1].startswith('AT+WSIOTREE="<mac>"'))
        code, r = self.api.poll_post({"interval_s": 120, "now": True})
        self.assertEqual((code, r["interval_s"], r["by"]), (200, 120.0, "adapter"))
        time.sleep(0.3)
        self.assertIn("AT+WSIOTREE?", ad.sent)
        self.assertEqual(self.api.poll_get()[1]["last"]["ok"], True)


if __name__ == "__main__":
    unittest.main()
