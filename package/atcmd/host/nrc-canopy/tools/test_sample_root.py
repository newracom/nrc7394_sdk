"""The cli adapter: Canopy on a sample_wsio_tree root's console UART (canopy/adapters/cli.py), against
tools/fake_sampleroot.py on a pty - the poller, the node info and control, a ping, an application frame, a send
action, the settings, what a sample root has not, a root reset, and a whole Node FOTA job.

    python3 -m unittest tools.test_sample_root
"""
import json
import os
import shutil
import sys
import tempfile
import time
import unittest
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, HERE)

from canopy import paths  # noqa: E402

try:
    import pty  # noqa: F401
    import serial  # noqa: F401
    HAVE_PTY = os.name == "posix"
except ImportError:
    HAVE_PTY = False

IMG = os.urandom(12 * 1024 + 100) + b"\x01CANOPY-FWID:t-new-1\x00"
SPEED = 20.0


class TranslateTest(unittest.TestCase):
    """The console lines as the firmware prints them (bench 11-22 C1_root_cli.txt, api_wsio_tree_nid.c) -> AT."""

    def test_info_line(self):
        from canopy.adapters.cli import info_to_wsionode
        from canopy.adapters.wsio_app import parse_wsionode
        line = ("[WSIO-TREE] info 1c:e8:9e:cd:d3:fb: hop 1 path 3 parent 1c:e8:9e:cd:cf:74 rssi -44 mcs 7 children 0 "
                "up 940s heap 276992 | boots 71 rst 0x01 fw 1.3.7-rc1.c75-06953fe fota same 100% sess 30559 res "
                "complete | canopy 1")
        rep = parse_wsionode(info_to_wsionode(line))
        self.assertEqual((rep["mac"], rep["hop"], rep["bssid"], rep["rssi"], rep["mcs"], rep["up"], rep["path"]),
                         ("1c:e8:9e:cd:d3:fb", 1, "1c:e8:9e:cd:cf:74", -44, 7, 940, "3"))
        self.assertEqual((rep["boots"], rep["rst"], rep["fw"], rep["canopy"]), (71, 1, "1.3.7-rc1.c75-06953fe", True))
        self.assertEqual((rep["fota"]["st"], rep["fota"]["pct"], rep["fota"]["sess"], rep["fota"]["res"]),
                         (5, 100, 30559, 1))
        self.assertNotIn("ctrl", rep)
        # a control's answer, an MCS setting (its <tx_mcs> = the setting taken), a failed FOTA's reason
        ctl = parse_wsionode(info_to_wsionode(line.replace(" | canopy 1", " | ctrl reboot ok 0 | canopy 1")))
        self.assertEqual(ctl["ctrl"], {"op": 1, "res": 0})
        mcs = parse_wsionode(info_to_wsionode(line.replace("mcs 7", "mcs 255").replace(
            " | canopy 1", " | ctrl mcs ok 0 | canopy 1")))
        self.assertEqual((mcs["ctrl"]["op"], mcs["mcs_cfg"]), (3, 255))
        bad = parse_wsionode(info_to_wsionode(line.replace("res complete", "res failed crc")))
        self.assertEqual((bad["fota"]["res"], bad["fota"]["reason"]), (2, 1))
        # a root without the Canopy module: the line ends at the firmware id
        noc = parse_wsionode(info_to_wsionode(line.split(" fota ")[0]))
        self.assertEqual((noc["ext"], noc["boots"], noc["rst"], noc["fw"], noc["hop"]),
                         (1, 71, 1, "1.3.7-rc1.c75-06953fe", 1))
        self.assertNotIn("fota", noc)
        self.assertNotIn("ctrl", noc)
        self.assertIsNone(noc["canopy"])
        # an older node: nothing after the heap
        old = parse_wsionode(info_to_wsionode(line.split(" |")[0]))
        self.assertEqual((old["ext"], old["hop"]), (0, 1))
        self.assertIsNone(info_to_wsionode("[WSIO-TREE] nbr 1c:e8:9e:cd:d3:fb: 4 neighbor(s), 32 B"))

    def test_w_check(self):
        from canopy.adapters.cli import w_check
        import fake_sampleroot as fs
        line = fs.w_line("rx 256 88:57:1d:f1:e0:f1 3 0a0b0c")
        self.assertEqual(w_check(line), "@W rx 256 88:57:1d:f1:e0:f1 3 0a0b0c")
        self.assertEqual(w_check(line.replace("0a0b0c", "0a0b0d")), "")          # a changed character
        self.assertEqual(w_check("@W on 1 2176"), "")                            # version 1: no CRC
        self.assertEqual(w_check("[MR] st ..."), "[MR] st ...")                  # not a "@W" line

    def test_fake_checks_the_header(self):
        # a character lost in <proto> ("256" -> "26", a valid protocol) or <mac> is a CRC error, not a frame to
        # another protocol or node
        import fake_sampleroot as fs
        from canopy.adapters.cli import send_line
        out = []
        sr = fs.SampleRoot(out.append)
        sr.host = True
        good = send_line(5, 256, "88:57:1D:F1:E0:F1", b"\x05\x02\x00\x01")
        for bad in (good.replace(" 256 ", " 26 "), good.replace("88:57:1d:f1:e0:f1", "88:57:1d:f1:e0:1")):
            sr.handle(bad)
        sr.handle(good)
        self.assertEqual(out, [fs.w_line("err - crc"), fs.w_line("err - crc"), fs.w_line("ok 5 0")])
        self.assertEqual(sr.sent, [(256, "88:57:1D:F1:E0:F1", b"\x05\x02\x00\x01")])

    def test_fake_info_line_round_trip(self):
        import fake_sampleroot as fs
        from canopy.adapters.cli import info_to_wsionode
        from canopy.adapters.wsio_app import parse_wsionode
        urc = '+WSIONODE:"88:57:1D:F1:E0:F1",1,"88:57:1D:F1:E1:76",-50,2,600,41984,7,"1",1,3,1,"a1b2",0,0,0,0,0,1,0,3'
        rep = parse_wsionode(info_to_wsionode(fs.wsionode_to_info(urc)))
        self.assertEqual((rep["mac"], rep["boots"], rep["fw"], rep["ctrl"]), ("88:57:1d:f1:e0:f1", 3, "a1b2",
                                                                              {"op": 1, "res": 0}))

    def test_send_line(self):
        import base64
        from canopy.adapters.cli import send_line
        data = bytes(range(200)) * 5 + b"\x00" * 31          # a 1 KiB chunk's frame: 1031 B
        ln = send_line(7, 2, "FF:FF:FF:FF:FF:FF", data)
        w = ln.split()
        self.assertEqual(w[:4], ["@S", "7", "2", "all"])
        # the CRC covers "<seq> <proto> <dst> " and the payload (review m2)
        self.assertEqual(int(w[4], 16), zlib.crc32(data, zlib.crc32(b"7 2 all ")) & 0xFFFFFFFF)
        self.assertEqual(base64.b64decode(w[5]), data)
        self.assertLess(len(ln), 2176)                      # the root's line slot (HOST_LINE_MAX)
        self.assertLess(len(send_line(1, 2, "02:00:00:00:00:01", b"\xff" * 1495)), 2176)   # the longest payload
        # 115200 8N1: a chunk's line on the wire
        self.assertLess((len(ln) + 2) * 10 / 115200.0, 0.125)


@unittest.skipUnless(HAVE_PTY, "needs a pty and pyserial")
class SampleRootTest(unittest.TestCase):
    def setUp(self):
        import fake_sampleroot as fs
        self.fs = fs
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.model import Canopy
        from canopy.api import Api
        self.c = Canopy(period=60.0, record=False)
        self.api = Api(self.c)
        self.net = fs.fota_net(SPEED)
        self.path, self.sr, self.stop = fs.start_pty(self.net)
        code, r = self.api.connect({"adapter": "cli", "port": self.path, "tree_poll_s": 5, "node_poll_s": 0},
                                   remember=False)
        self.assertEqual(code, 200, r)
        self.ad = self.c.source
        self.wait(lambda: getattr(self.ad, "ready", False), 10, "the link up (`wsioh on`)")

    def tearDown(self):
        j = self.api.job
        if j.running():
            j.abort()
            j.thread.join(10)
        self.c.set_source(None, {"type": "none", "connected": False})
        self.stop()
        shutil.rmtree(self.tmp, ignore_errors=True)

    def wait(self, cond, timeout, what):
        t0 = time.time()
        while time.time() - t0 < timeout:
            if cond():
                return
            time.sleep(0.05)
        self.fail("timed out: %s" % what)

    def test_link_poll_info_ping_control(self):
        import fake_atroot as fa
        self.assertTrue(self.sr.host)
        self.assertEqual(self.c.source_info.get("connected"), True)
        st = self.ad.query_status()
        self.assertEqual((st["role"], st["ap_up"], st["stations"]), ("root", True, 2))
        # the poll: the console's table as +WSIOTREE rows; the tree map's nodes
        r, rows = self.ad.poll_tree()
        self.assertTrue(r.ok, r.error)
        self.assertEqual(rows, len(fa.NODES))
        self.assertTrue(all(ln.startswith("+WSIOTREE:") for ln in r.lines))
        self.assertIn("+WSIOTREE:BC:10:2F:DE:4B:98,2,88:57:1D:F1:E0:F1,", " ".join(r.lines))
        hop1 = {m for m, h in self.ad.tree_rows if h == 1}
        self.assertEqual(hop1, {fa.NODES[0][0].lower(), fa.NODES[1][0].lower()})
        # application frames (the nodes' LINKSTAT reports) reach the model as reports
        self.wait(lambda: any(n.report.get("hop") for n in list(self.c.nodes.values())), 10, "a LINKSTAT report")
        # node info
        mac = fa.NODES[2][0].lower()
        rep = self.ad.node_info(mac)
        self.assertIsNotNone(rep)
        self.assertEqual((rep["mac"], rep["hop"], rep["fw"]), (mac, 2, "a1b2c3d-fake"))
        self.assertIn("wsio info %s" % mac, self.sr.lines_in)
        # a ping
        p = self.ad.ping(mac, 2)
        self.assertTrue(p["ok"], p)
        self.assertEqual((p["sent"], p["received"]), (2, 2))
        # a node control (reboot) and the MCS one
        r, rep, _ = self.ad.node_info_ex(mac, 1, 0)
        self.assertTrue(r.ok)
        self.assertEqual(rep["ctrl"], {"op": 1, "res": 0})
        r, rep, _ = self.ad.node_info_ex(mac, 3, 4)
        self.assertEqual((rep["ctrl"]["op"], rep["mcs_cfg"]), (3, 4))
        self.assertIn("canopy nctrl %s mcs 4" % mac, self.sr.lines_in)
        # an application frame: an "@S" line under protocol 0x0100
        self.assertTrue(self.ad.app_send(mac, bytes([0x05, 0x02, 0x12, 0x34, 0x03, 0x0b, 0xb8])))
        self.assertIn((0x100, mac.upper(), bytes([0x05, 0x02, 0x12, 0x34, 0x03, 0x0b, 0xb8])), self.sr.sent)
        self.assertEqual(self.sr.bad, [])

    def test_send_action(self):
        import fake_atroot as fa
        self.ad.poll_tree()
        macs = [fa.NODES[2][0].lower(), fa.NODES[3][0].lower()]
        self.wait(lambda: all(m in self.c.nodes for m in macs), 10, "the nodes known")
        code, r = self.api.send_post({"action": "reboot", "targets": macs})
        self.assertEqual(code, 200, r)
        self.api.ctl.thread.join(30)
        j = self.api.send_get()[1]["job"]
        self.assertEqual({x["mac"]: x["status"] for x in j["rows"]}, {macs[0]: "ok", macs[1]: "ok"})
        self.assertTrue(all(("canopy nctrl %s reboot" % m) in self.sr.lines_in for m in macs))
        # a broadcast: the ATCMD root's gap, the same here
        code, r = self.api.send_post({"action": "ping", "targets": "all", "mode": "broadcast"})
        self.assertEqual((code, r["code"]), (501, "NOT_SUPPORTED_BY_DIALECT"))

    def test_settings_and_gaps(self):
        code, d = self.api.settings_get()
        self.assertEqual(code, 200)
        self.assertEqual(d["source"], "device", d.get("error"))
        self.assertEqual(d["read"], ["wsio cfg"])
        self.assertEqual(d["values"]["heartbeat_s"]["from"], "device")
        code, out = self.api.settings_post({"changes": {"heartbeat_s": 900}})
        self.assertEqual(code, 200, out)
        self.assertIn("wsio cfg heartbeat_s 900", self.sr.lines_in)
        self.assertEqual(self.sr.root.cfg["heartbeat_s"], 900)
        # what a sample root has not: a clear reason each
        code, r = self.api.root_post("start", {}) if hasattr(self.api, "root_post") else self.api._root("start", {},
                                                                                                         None)
        self.assertEqual((code, r["code"]), (501, "NOT_SUPPORTED_BY_DIALECT"))
        self.assertIn("console", r["reason"])
        code, d = self.api.root_settings_get()
        self.assertEqual((d["supported"], d["code"]), (False, "NOT_SUPPORTED_BY_DIALECT"))
        conn = self.api.get_connection()[1]
        self.assertEqual((conn["adapter"], conn["dialect"], conn["console_dialect"]), ("cli", "at", "cli"))
        for k in ("root_control", "root_fwup", "set_parent"):
            self.assertFalse(conn["capabilities"][k], k)
        for k in ("fota", "canopy_ctrl", "nonce_sync"):           # the caps of before: removed
            self.assertNotIn(k, conn["capabilities"])
        for k in ("root_control", "root_fwup", "root_ap", "fast_connect", "set_parent"):
            self.assertIn(k, conn["gaps"])
        ifs = {a["name"]: a for a in self.api.get_interfaces()[1]["adapters"]}
        self.assertTrue(ifs["cli"]["capabilities"]["fota_chain"])
        self.assertIn("root_fwup", ifs["cli"]["gaps"])
        # a raw console line runs as typed
        r = self.api.send_line("wsio tree", 3.0)
        self.assertTrue(r.ok)
        self.assertTrue(any("[WSIO-TREE] root" in ln for ln in r.lines))

    def test_root_reset(self):
        self.sr.reboot()
        self.wait(lambda: self.sr.host, 10, "`wsioh on` again after the root's reset")
        r, rows = self.ad.poll_tree()
        self.assertTrue(r.ok)

    def test_damaged_line_sent_again(self):
        # bench 11-23: ~1 % of the chunk lines lose characters on the console UART -> "@W err <seq> decode";
        # the adapter sends the line again (nothing of it went on air)
        import fake_atroot as fa
        self.sr.lose_every = 2
        mac = fa.NODES[2][0]
        for i in range(4):
            self.assertTrue(self.ad.app_send(mac, bytes([0x05, 0x02, 0, i, 0x03, 0x0b, 0xb8])))
        self.assertEqual(len(self.sr.bad), 3)            # lines 2, 4, 6 of 7
        self.assertEqual(self.ad.line_retries, 3)
        self.assertEqual([d[3] for p, m, d in self.sr.sent if m == mac.upper()][-4:], [0, 1, 2, 3])

    def test_send_id_with_txres(self):
        # the frame's id (AT+WSIOTXRES=1) comes back as +WSIOSENDP:<id> (inline) / SEND_DONE (data mode): the FOTA
        # session matches the TX result by it
        import fake_atroot as fa
        mac = fa.NODES[2][0]
        self.assertTrue(self.ad.send("AT+WSIOTXRES=1").ok)
        r = self.ad.send('AT+WSIOSENDP=2,"%s",3,"010203"' % mac)
        self.assertTrue(r.ok, r.error)
        self.assertEqual(r.lines, ["+WSIOSENDP:1"])
        seen = []
        self.c.add_tap(seen.append, self.ad)
        try:
            r = self.ad.send_data('AT+WSIOSENDP=2,"%s",100' % mac, bytes(100))
        finally:
            self.c.remove_tap(seen.append)
        self.assertTrue(r.ok, r.error)
        self.assertIn('+WSIOEVENT:"SEND_DONE","%s",100,2' % mac, seen)
        self.assertTrue(self.ad.send("AT+WSIOTXRES=0").ok)

    def test_mixed_line_dropped(self):
        # review M1: frame A's "@W rx" header with frame B's hex tail (two tasks printing at once) is all hex - it
        # must be dropped, never read as A's frame
        import fake_atroot as fa
        a, b = fa.NODES[0][0], fa.NODES[1][0]
        seen = []
        self.c.add_tap(seen.append, self.ad)
        try:
            self.sr.mixed(a, bytes(range(40)), b, bytes(range(100, 230)))
            self.sr.w("rx 256 %s 5 0102" % a.lower())                     # a CRC that checks, a length that does not
            self.sr.frame(a, bytes([0x06, 0x01, 0, 0, 0, 4, 0x10]))        # a good one after them
            self.wait(lambda: any(x.startswith("+WSIORXD:7,") for x in seen), 5, "the good frame")
        finally:
            self.c.remove_tap(seen.append)
        self.assertEqual(self.ad.stats["w_bad_crc"], 1)
        self.assertEqual(self.ad.stats["w_bad_len"], 1)
        self.assertEqual([x for x in seen if x.startswith("+WSIORXD")], ['+WSIORXD:7,"%s","06010000000410"' % a])
        self.assertEqual(self.c.source_info["host_stats"]["w_bad_crc"], 1)

    def test_silent_reset_long_line(self):
        # review m1: after a reset Canopy did not see, the console's CLI answers a long "@S" line "Command too
        # long": `wsioh on` again and the line again
        import fake_atroot as fa
        self.sr.silent_reset()
        r = self.ad.send_data('AT+WSIOSENDP=2,"%s",1031' % fa.NODES[2][0], bytes(1031))
        self.assertTrue(r.ok, r.error)
        self.assertTrue(self.sr.host)
        self.assertEqual(self.ad.stats["relinks"], 1)
        long_lines = [x for x in self.sr.lines_in if x.startswith("@S ")]
        self.assertEqual(len(long_lines), 2)           # the first answered "Command too long", then sent again

    def test_damaged_prefix_resent(self):
        # bench l2b: an "@S" line that lost its "S" (or "@") on the UART reached the root as a 1.4 KB console command
        # ("Command too long", read as a reset); the root now answers "@W err - format" and the line goes again
        import fake_sampleroot as fs
        out = []
        sr = fs.SampleRoot(out.append)
        sr.host = True
        sr.handle("@ 7 2 all 00000000 " + "A" * 1400)
        sr.handle("S 7 2 all 00000000 " + "A" * 1400)
        self.assertEqual(out, [fs.w_line("err - format"), fs.w_line("err - format")])
        self.assertEqual(sr.sent, [])

    def test_stat_host0_relinks(self):
        # review m1: `wsioh stat` host 0 while the adapter takes the root as attached
        self.sr.silent_reset()
        self.assertTrue(self.ad.send("AT").ok)
        self.wait(lambda: self.sr.host, 5, "`wsioh on` again")
        self.assertGreaterEqual(self.ad.stats["relinks"], 1)

    def test_idle_off_reattach(self):
        # review M2: the root gives a silent host up (its idle time-out); Canopy attaches again by itself
        self.sr.idle_s = 1
        self.wait(lambda: self.sr.lines_in.count("wsioh on") >= 2, 15, "`wsioh on` after the root's idle off")
        self.sr.idle_s = 0
        self.wait(lambda: self.sr.host, 5, "attached again")
        self.assertGreaterEqual(self.ad.stats["relinks"], 1)

    def test_keepalive(self):
        # review M2: with the table read off the adapter still sends a line every KEEPALIVE_S
        from canopy.adapters import cli
        old = cli.KEEPALIVE_S
        cli.KEEPALIVE_S = 1.0
        try:
            self.assertEqual(self.api.poll_post({"interval_s": 0})[0], 200)
            n = self.sr.lines_in.count("wsioh stat")
            self.wait(lambda: self.sr.lines_in.count("wsioh stat") > n, 12, "a keep-alive `wsioh stat`")
            self.assertGreaterEqual(self.ad.stats["keepalives"], 1)
        finally:
            cli.KEEPALIVE_S = old

    def test_unknown_at_command(self):
        r = self.ad.send("AT+WSOFTAP=918.0@4,\"x\"")
        self.assertFalse(r.ok)
        self.assertIn("no console twin", r.error)

    def test_node_fota_job(self):
        from canopy import fota_link
        self.ad.poll_tree()
        for m, _, _, _ in __import__("fake_atroot").NODES:
            self.ad.node_info(m)                  # each node's report: the job's targets
        self.wait(lambda: len([n for n in list(self.c.nodes.values()) if n.report.get("hop")]) >= 4, 15,
                  "the four nodes' reports: %s" % sorted(self.c.nodes))
        self.api.fw.save("t.bin", IMG)

        class Link(fota_link.AtUartLink):
            speed = SPEED
        self.api.job.link_factory = lambda c, src: Link(c, src)
        code, r = self.api.fota_job_post({"action": "start", "image": "t.bin", "targets": "all",
                                          "options": {"apply_wait_s": 60, "census_spread_ms": 3000,
                                                      "apply_spread_s": 20}})
        self.assertEqual(code, 200, r)
        t0 = time.time()
        while time.time() - t0 < 180:
            st = self.api.job.state()
            if st["state"] in ("done", "failed", "aborted") and not st["running"]:
                break
            time.sleep(0.2)
        st = self.api.job.state()
        self.assertEqual(st["state"], "done", json.dumps({k: st.get(k) for k in ("error", "steps")})[:2000])
        self.assertGreaterEqual(st["complete"], 4)
        self.assertEqual(st["census"]["ident"], "t-new-1")
        self.assertGreaterEqual(st["census"]["running"], 4)
        # the frames went as "@S" lines: INFO, chunks, END, APPLY under protocol 2; the chunks whole (1 KiB + header)
        kinds = {(p, d[0]) for p, _, d in self.sr.sent}
        for k in ((2, 0x20), (2, 0x21), (2, 0x22), (2, 0x26)):
            self.assertIn(k, kinds)
        self.assertTrue(any(p == 2 and d[0] == 0x21 and len(d) > 1024 for p, _, d in self.sr.sent))
        self.assertEqual(self.sr.bad, [])
        # the knobs went as their twins and were put back
        for ln in ("wsioh proto 2", "wsioh txres 1", "wsioh proto 0", "wsioh txres 0"):
            self.assertIn(ln, self.sr.lines_in)
        self.assertEqual((self.sr.proto, self.sr.txres), (0, False))
        self.assertFalse(self.c.fota_job_link)


if __name__ == "__main__":
    unittest.main()
