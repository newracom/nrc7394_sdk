"""A node's tree settings over sample_wsio_tree's CTRL CFG (op 0x1b; docs/sample_smart_conn_l2.md "CFG, op 0x1b"),
and the tree-wide light on / off (SWQV-2061 phase 2): the ACK / EVENT CFG decode against the doc's own examples, the
key table's ids and remote RO keys, the Send action "cfg" (dry run: the exact frames; unicast: each frame's EVENT
waited for, a row per key LIVE / NEXT / refused; a SET checked before anything goes on air; more than one frame's
items split; a SET to every node as broadcasts with NOACK, rows "bcast"; a GET never broadcast), the node model's
kept values (GET /api/node), POST /api/node/<mac>/cfg, the light SET with NOACK in a broadcast, and the simulator's
CFG end to end.

    python3 -m unittest discover tools
"""
import os
import shutil
import sys
import tempfile
import time
import unittest

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, TOP)
sys.path.insert(0, os.path.join(TOP, "tools"))

from canopy import paths  # noqa: E402

from test_send_broadcast import Base, wait  # noqa: E402

M0 = "02:ca:10:00:00:01"
# the doc's examples (docs/sample_smart_conn_l2.md, CFG)
DOC_GET = "051b1234010000180c8081"
DOC_GET_ACK = "0581123400" "1b0004"
DOC_GET_EV = "0608123401041800ffffffb50c0100001f40800000000005810000000fa0"
DOC_SET = "051b1235020000" "1a00000005" "0b00000078"
DOC_SET_ACK = "0581123500" "1b0002"
DOC_SET_EV = "06081235020" "21a00000000050b0100000078"
DOC_BC_SET = "051b1236020200" "030000012c" "1f00000005"


def feed(c, mac, hexs):
    """A frame of node `mac` as an ATCMD root hands it over (+WSIORXD, hex)."""
    from canopy.adapters.wsio_app import decode_app_frame
    ev, _ = decode_app_frame(mac, bytes.fromhex(hexs))
    if ev is not None:
        c.ingest_event(ev)
    return ev


class DecodeTest(unittest.TestCase):
    def test_doc_examples(self):
        from canopy.adapters.wsio_app import decode_app_frame
        ev, _ = decode_app_frame(M0, bytes.fromhex(DOC_GET_ACK))
        self.assertEqual((ev["t"], ev["aseq"], ev["cfg_req"], ev["cfg_n"]), ("ack", 0x1234, "ok", 4))
        ev, text = decode_app_frame(M0, bytes.fromhex(DOC_GET_EV))
        self.assertEqual((ev["t"], ev["aseq"], ev["sub"]), ("cfg", 0x1234, "get"), text)
        self.assertEqual([(x["key"], x["res"], x["v"]) for x in ev["items"]],
                         [("sig_min", "live", -75), ("beacon_loss_min_ms", "next", 8000), ("st.bmt", "live", 5),
                          ("st.parent_bi", "live", 4000)])
        ev, _ = decode_app_frame(M0, bytes.fromhex(DOC_SET_EV))
        self.assertEqual([(x["key"], x["res"], x["v"]) for x in ev["items"]],
                         [("sig_dead", "live", 5), ("keep_alive_max_s", "next", 120)])
        self.assertEqual(decode_app_frame(M0, bytes.fromhex(DOC_SET_ACK))[0]["cfg_n"], 2)
        # cut short: not decoded; an id nobody knows: by number; a refused request
        self.assertIsNone(decode_app_frame(M0, bytes.fromhex(DOC_GET_EV[:-4]))[0])
        ev, _ = decode_app_frame(M0, bytes.fromhex("06080001010179030000000000"))
        self.assertEqual((ev["items"][0]["key"], ev["items"][0]["res"]), ("id121", "key"))
        self.assertEqual(decode_app_frame(M0, bytes.fromhex("0581000100" "1b0122"))[0]["cfg_req"], "toomany")

    def test_key_table(self):
        """The generated table: ids, the five remote RO keys, the status ids; root keys are not a node's."""
        from canopy import cfgkeys
        ro = sorted(m["key"] for m in cfgkeys.all_keys() if m.get("remote_ro"))
        self.assertEqual(ro, ["acked_uplink", "bi_ofs_max_tu", "bi_ofs_min_tu", "disc_mode", "oui"])
        self.assertEqual(cfgkeys.cfg_key("sig_min")["id"], 24)
        self.assertEqual(cfgkeys.cfg_key(12)["key"], "beacon_loss_min_ms")
        self.assertEqual(cfgkeys.cfg_key("0x80")["key"], "st.bmt")
        # MR_CFG_ST_N 11: 0x80..0x8a; 0x89 / 0x8a the node's own saved settings, written too (-1: erased)
        self.assertEqual([s["id"] for s in cfgkeys.status_ids()], list(range(0x80, 0x8b)))
        nv = cfgkeys.cfg_key("st.nv_fast_connect")
        self.assertEqual((nv["id"], cfgkeys.cfg_value(nv, "1"), cfgkeys.cfg_value(nv, -1)), (0x89, 1, -1))
        # 0x8a (a relay's children at most): read, not written remotely
        self.assertEqual(cfgkeys.cfg_key("st.nv_max_num_sta")["id"], 0x8a)
        for k, v in (("st.nv_max_num_sta", 8), ("st.nv_max_num_sta", -1), ("st.nv_fast_connect", 2),
                     ("st.nv_fast_connect", -2), ("st.parent_idle", 1), ("beacon_loss_min_ms", 0)):
            self.assertRaises(ValueError, cfgkeys.cfg_value, cfgkeys.cfg_key(k), v)
        self.assertEqual(cfgkeys.cfg_value(cfgkeys.cfg_key("beacon_loss_min_ms"), 3000), 3000)
        # the keys a broadcast does not write: one node at a time
        uni = sorted(m["key"] for m in cfgkeys.all_keys() if m.get("remote_unicast"))
        self.assertEqual(uni, ["sig_margin", "sig_min", "tree_lost_s"])
        for k, v in (("sig_min", -80), ("sig_margin", 5), ("tree_lost_s", 300), ("st.nv_fast_connect", 1)):
            self.assertEqual(cfgkeys.cfg_value(cfgkeys.cfg_key(k), v), v)
            self.assertRaises(ValueError, cfgkeys.cfg_value, cfgkeys.cfg_key(k), v, True)
        self.assertEqual(cfgkeys.cfg_value(cfgkeys.cfg_key("acked_dead_n"), 5, True), 5)
        ids = [m["id"] for m in cfgkeys.node_cfg_keys()]
        self.assertEqual(len(ids), len(set(ids)))
        for bad in ("bss_max_idle_root_s", "fast_connect", "nope", 99):
            self.assertRaises(ValueError, cfgkeys.cfg_key, bad)
        self.assertEqual(cfgkeys.cfg_value(cfgkeys.cfg_key("sig_min"), "-80"), -80)
        self.assertEqual(cfgkeys.cfg_value(cfgkeys.cfg_key("detached_fast"), "on"), 1)
        for k, v in (("sig_min", -40), ("oui", "00:11:22"), ("disc_mode", 1), ("st.bmt", 3), ("acked_dead_n", 11)):
            self.assertRaises(ValueError, cfgkeys.cfg_value, cfgkeys.cfg_key(k), v)


class ModelTest(Base):
    def test_kept_on_node(self):
        """The EVENT CFG's values kept per key with their result and time; GET /api/node carries them."""
        feed(self.c, M0, DOC_GET_EV)
        d = self.c.node_detail(M0)
        self.assertEqual(d["cfg"]["sig_min"]["v"], -75)
        self.assertEqual(d["cfg"]["beacon_loss_min_ms"]["res"], "next")
        self.assertEqual(d["cfg"]["st.parent_bi"]["v"], 4000)
        ts = d["cfg_ts"]
        self.assertTrue(ts)
        feed(self.c, M0, DOC_SET_EV)
        d = self.c.node_detail(M0)
        self.assertEqual((d["cfg"]["sig_dead"]["v"], d["cfg"]["sig_dead"]["sub"], d["cfg"]["sig_min"]["v"]),
                         (5, "set", -75))
        # an id the node does not know carries no value: not kept
        feed(self.c, M0, "06080001010179030000000000")
        self.assertNotIn("id121", self.c.node_detail(M0)["cfg"])


SET2 = {"action": "cfg", "cfg_op": "set", "values": {"sig_dead": 5, "keep_alive_max_s": 120}, "targets": [M0]}


class PlanTest(Base):
    def test_dry_run_frames(self):
        """The exact frames (the doc's, but for the seq): a GET of chosen keys, of every key (no ids), a SET; a SET of
        more than 6 items in two frames; the broadcast SET's NOACK; at_spi's sendhex."""
        api = self.api()
        self.src()
        code, r = api.send_post({"action": "cfg", "cfg_op": "get", "targets": [M0], "dry_run": True,
                                 "keys": ["sig_min", "beacon_loss_min_ms", "st.bmt", "0x81"]})
        self.assertEqual(code, 200, r)
        self.assertEqual(r["commands"], ['AT+WSIOSEND="02:CA:10:00:00:01",11,"051B<seq>%s"' % DOC_GET[8:].upper()])
        code, r = api.send_post({"action": "cfg", "cfg_op": "get", "targets": [M0], "dry_run": True})
        self.assertEqual((r["commands"], r["cfg"]["all"]), (['AT+WSIOSEND="02:CA:10:00:00:01",7,"051B<seq>010000"'],
                                                            True))
        code, r = api.send_post(dict(SET2, dry_run=True))
        self.assertEqual(r["commands"], ['AT+WSIOSEND="02:CA:10:00:00:01",17,"051B<seq>%s"' % DOC_SET[8:].upper()])
        self.assertEqual(r["cfg"]["values"], {"sig_dead": 5, "keep_alive_max_s": 120})
        seven = {"sig_min": -80, "sig_margin": 5, "sig_dead": 5, "tree_lost_s": 300, "acked_dead_n": 5,
                 "keep_alive_max_s": 120, "beacon_loss_min_ms": 8000}
        # a broadcast: without the keys that go to one node at a time
        seven_bc = {"sig_dead": 5, "heartbeat_s": 300, "acked_dead_n": 5, "keep_alive_max_s": 120,
                    "beacon_loss_min_ms": 8000, "report_period_s": 60, "nbr_n": 2}
        code, r = api.send_post({"action": "cfg", "cfg_op": "set", "values": seven, "targets": "all",
                                 "dry_run": True})
        self.assertEqual((code, len(r["commands"]) // 3, r["cfg"]["frames"]), (200, 2, 2), r)
        self.assertEqual([len(c.split('"')[3]) // 2 for c in r["commands"][:2]], [37, 12])
        code, r = api.send_post({"action": "cfg", "cfg_op": "set", "values": {"heartbeat_s": 300, "acked_dead_n": 5},
                                 "targets": "all", "mode": "broadcast", "dry_run": True})
        self.assertEqual(code, 200, r)
        self.assertEqual(r["commands"], ['AT+WSIOBC=256,"051B<seq>%s"' % DOC_BC_SET[8:].upper()])
        self.assertEqual(r["cfg"]["verify"]["cfg_op"], "get")
        code, r = api.send_post({"action": "cfg", "cfg_op": "set", "values": seven_bc, "targets": "all",
                                 "mode": "broadcast", "dry_run": True})
        self.assertEqual((len(r["commands"]), len(r["broadcast"]["commands"])), (2, 2))
        self.src("at_spi")
        code, r = api.send_post(dict(SET2, dry_run=True))
        self.assertEqual(r["commands"], ["sendhex 02:CA:10:00:00:01 051b<seq>%s" % DOC_SET[8:]])

    def test_refused_before_air(self):
        """A remote RO key, a status id, a root's key, out of range, unknown, a GET broadcast: 400, nothing sent."""
        api = self.api()
        ad = self.src()
        for vals in ({"oui": "00:11:22"}, {"disc_mode": 1}, {"st.bmt": 2}, {"bss_max_idle_root_s": 60},
                     {"sig_min": -20}, {"acked_dead_n": 11}, {"nope": 1}, {"sig_min": -80, "bi_ofs_min_tu": 0}):
            code, r = api.send_post({"action": "cfg", "cfg_op": "set", "values": vals, "targets": [M0]})
            self.assertEqual((code, r.get("code")), (400, "CFG_INVALID"), vals)
            self.assertTrue(set(r["errors"]) <= set(vals), r)
        code, r = api.send_post({"action": "cfg", "cfg_op": "set", "values": {"oui": "00:11:22"}, "targets": [M0]})
        self.assertIn("not written remotely", r["errors"]["oui"])
        # beacon-loss detection off and a relay's children at most: not remotely; the roam floor, the tree search
        # and the saved fast connect: not by a broadcast
        for vals in ({"beacon_loss_min_ms": 0}, {"st.nv_max_num_sta": 4}):
            code, r = api.send_post({"action": "cfg", "cfg_op": "set", "values": vals, "targets": [M0]})
            self.assertEqual((code, r.get("code")), (400, "CFG_INVALID"), vals)
        for vals in ({"sig_min": -80}, {"sig_margin": 5}, {"tree_lost_s": 300}, {"st.nv_fast_connect": 0},
                     {"acked_dead_n": 5, "sig_min": -80}):
            code, r = api.send_post({"action": "cfg", "cfg_op": "set", "values": vals, "targets": "all",
                                     "mode": "broadcast", "dry_run": True})
            self.assertEqual((code, r.get("code")), (400, "CFG_INVALID"), vals)
            self.assertIn("broadcast", " ".join(r["errors"].values()))
            self.assertEqual(api.send_post({"action": "cfg", "cfg_op": "set", "values": vals, "targets": [M0],
                                            "dry_run": True})[0], 200, vals)
        for b in ({"cfg_op": "x"}, {"cfg_op": "set"}, {"cfg_op": "get", "keys": "sig_min"}):
            self.assertEqual(api.send_post(dict(b, action="cfg", targets=[M0]))[0], 400, b)
        code, r = api.send_post({"action": "cfg", "cfg_op": "get", "targets": "all", "mode": "broadcast"})
        self.assertEqual((code, r["code"]), (400, "NOT_BROADCAST"))
        self.assertFalse([c for c in ad.cmds if "WSIOSEND" in c or "WSIOBC" in c])

    def test_auth(self):
        """A settings write an admin's (its dry run, a read an operator's), the node's read now an operator's."""
        from canopy.auth import need as required_role
        self.assertEqual(required_role("POST", "/api/send", lambda: dict(SET2)), "admin")
        self.assertEqual(required_role("POST", "/api/send", lambda: dict(SET2, dry_run=True)), "operator")
        self.assertEqual(required_role("POST", "/api/send", lambda: {"action": "cfg", "cfg_op": "get"}), "operator")
        self.assertEqual(required_role("POST", "/api/node/%s/cfg" % M0, lambda: {}), "operator")


class RunTest(Base):
    """Unicast on the stub root: the node's ACK and EVENT CFG fed in as the root's +WSIORXD would."""

    def answer(self, ad, fn):
        """Each AT+WSIOSEND to a node -> fn(mac, frame) -> the frames it answers with (hex), fed a moment later."""
        import threading
        from canopy.adapters.base import Result
        send = ad.send

        def send2(cmd, timeout=3.0):
            if not cmd.startswith("AT+WSIOSEND="):
                return send(cmd, timeout)
            ad.cmds.append(cmd)
            mac, _, h = cmd[len("AT+WSIOSEND="):].split(",", 2)
            mac = mac.strip('"').lower()
            fr = bytes.fromhex(h.strip('"'))
            for out in fn(mac, fr) or []:
                threading.Timer(0.05, feed, (self.c, mac, out)).start()
            return Result(True, [], cmd=cmd, end="ok")
        ad.send = send2

    def test_set_live_and_next(self):
        api = self.api()
        ad = self.src()

        def node(mac, fr):
            seq = fr[2:4].hex()
            return ["0581%s00%s" % (seq, "1b0002"), "0608%s0202" % seq + "1a00000000050b0100000078"]
        self.answer(ad, node)
        j = self.run_job(api, SET2)
        r = j["rows"][0]
        self.assertEqual((r["status"], r["tries"]), ("ok", 1), r)
        self.assertEqual(r["cfg"], {"sig_dead": {"res": "live", "v": 5}, "keep_alive_max_s": {"res": "next", "v": 120}})
        self.assertIn("applied now: sig_dead", r["detail"])
        self.assertIn("at the next start: keep_alive_max_s", r["detail"])
        self.assertEqual(self.c.node_detail(M0)["cfg"]["keep_alive_max_s"]["res"], "next")

    def test_refused_items_and_no_answer(self):
        api = self.api()
        ad = self.src()
        seen = []
        quiet = []

        def node(mac, fr):
            seen.append(fr)
            seq = fr[2:4].hex()
            if not quiet:           # range on sig_dead (the node's own check), next on the other
                return ["0608%s0202" % seq + "1a02000000030b0100000078"]
            return []
        self.answer(ad, node)
        j = self.run_job(api, dict(SET2, ack_wait_s=1, resend=1))
        r = j["rows"][0]
        self.assertEqual(r["status"], "refused", r)
        self.assertIn("sig_dead range", r["detail"])
        self.assertEqual(r["tries"], 1)                       # refused: not sent again
        seen.clear()
        quiet.append(1)
        j = self.run_job(api, dict(SET2, ack_wait_s=1, resend=1, targets=[M0]))
        r = j["rows"][0]
        self.assertEqual((r["status"], r["tries"], len(seen)), ("no_ack", 2, 2), r)

    def test_split_frames_waited(self):
        """7 SET items: two frames to the node, the second only after the first one's EVENT; one row with all 7."""
        api = self.api()
        ad = self.src()
        frames = []

        def node(mac, fr):
            frames.append((time.time(), fr))
            seq = fr[2:4].hex()
            items = fr[7:]
            n = len(items) // 5
            body = "".join("%02x00%s" % (items[i * 5], items[i * 5 + 1:i * 5 + 5].hex()) for i in range(n))
            return ["0608%s02%02x%s" % (seq, n, body)]
        self.answer(ad, node)
        seven = {"sig_min": -80, "sig_margin": 5, "sig_dead": 5, "tree_lost_s": 300, "acked_dead_n": 5,
                 "detached_fast": 1, "nbr_n": 3}
        j = self.run_job(api, {"action": "cfg", "cfg_op": "set", "values": seven, "targets": [M0]})
        r = j["rows"][0]
        self.assertEqual((r["status"], len(r["cfg"]), len(frames)), ("ok", 7, 2), r)
        self.assertEqual([len(f) for _, f in frames], [37, 12])
        self.assertNotEqual(frames[0][1][2:4], frames[1][1][2:4])             # a new seq per frame
        self.assertEqual(r["cfg"]["sig_min"], {"res": "live", "v": -80})

    def test_broadcast_set(self):
        """A SET to every node in one broadcast with NOACK: rows bcast, never sent again, no answer awaited."""
        api = self.api()
        ad = self.src()
        j = self.run_job(api, {"action": "cfg", "cfg_op": "set", "values": {"heartbeat_s": 300, "acked_dead_n": 5},
                               "targets": "all", "mode": "broadcast", "resend": 2})
        self.assertEqual(j["counts"], {"bcast": 3})
        proto, data, _ = ad.root.bc_log[0]
        self.assertEqual((proto, data[:2].hex(), data[4:].hex()), (256, "051b", DOC_BC_SET[8:]))
        self.assertEqual(data[2] << 8 | data[3], j["broadcast"]["seq"])
        nine = {k: 1 for k in ("detached_fast", "uplink_pending", "dac_adapt", "rbc")}
        nine.update(keep_alive_max_s=120, heartbeat_s=300, sig_dead=5, report_period_s=60, acked_dead_n=5)
        j = self.run_job(api, {"action": "cfg", "cfg_op": "set", "values": nine, "targets": "all",
                               "mode": "broadcast"})
        self.assertEqual((j["counts"], j["broadcast"]["frames"], j["broadcast"]["sent"]), ({"bcast": 3}, 2, 2))
        self.assertEqual(len(ad.root.bc_log), 3)

    def test_light_broadcast(self):
        """light_on / off to every node: one broadcast of SET with its NOACK flags byte; rows bcast."""
        api = self.api()
        ad = self.src()
        code, r = api.send_post({"action": "light_on", "targets": "all", "mode": "broadcast", "dry_run": True})
        self.assertEqual(code, 200, r)
        self.assertEqual(r["commands"], ['AT+WSIOBC=256,"0501<seq>0102"'])
        self.assertIn("ACKs", r["broadcast"]["note"])
        j = self.run_job(api, {"action": "light_off", "targets": "all", "mode": "broadcast"})
        self.assertEqual(j["counts"], {"bcast": 3})
        self.assertEqual(ad.root.bc_log[-1][1][4:].hex(), "0002")
        # unicast: the SET as before (no flags byte)
        code, r = api.send_post({"action": "light_on", "targets": [M0], "dry_run": True})
        self.assertEqual(r["commands"], ['AT+WSIOSEND="02:CA:10:00:00:01",5,"0501<seq>01"'])

    def test_read_now(self):
        """POST /api/node/<mac>/cfg: one GET, ACKed, no jitter (every key: no ids), fire and return."""
        api = self.api()
        ad = self.src()
        sent = []
        ad.app_send = lambda mac, fr: sent.append((mac, fr)) or True
        code, r = api.node_cfg_read(M0, {})
        self.assertEqual((code, r["ok"]), (200, True), r)
        self.assertEqual(sent[0][1][:2].hex() + sent[0][1][4:].hex(), "051b010000")
        code, r = api.node_cfg_read(M0, {"keys": ["sig_min", "st.bmt"]})
        self.assertEqual(sent[1][1][4:].hex(), "0100001880")
        self.assertEqual(api.node_cfg_read(M0, {"keys": ["oui", "nope"]})[0], 400)
        self.assertEqual(api.node_cfg_read("x", {})[0], 400)


class SimTest(unittest.TestCase):
    """End to end on the simulator: a GET of every key, a SET with LIVE and NEXT (NEXT in force after a reboot), RO
    refused before air, a broadcast SET applied silently, the light broadcast with no ACK; a node of an older firmware
    (no CFG op) no_ack."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.api import Api
        from canopy.model import Canopy
        from canopy.sources import atsim
        self.c = Canopy(period=60.0, record=False)
        self.src = atsim.AtSimSource(self.c, {"sim_nodes": 8, "period": 2, "seed": 7, "node_poll_delay_s": 1,
                                              "tree_poll_s": 2})
        self.c.set_source(self.src, self.src.source_info())
        self.api = Api(self.c, {"interface": {}, "root": {}, "app": {}})
        self.assertTrue(wait(lambda: self.src.ready))
        t = self.src.tree
        self.live = [m for m in t.order if not t.nodes[m]["other_app"] and t.nodes[m]["stop_after"] is None]
        self.assertTrue(wait(lambda: all(m.lower() in self.c.nodes for m in self.live), 20), "the nodes known")

    def tearDown(self):
        self.c.set_source(None, {"type": "none", "connected": False})
        shutil.rmtree(self.tmp, ignore_errors=True)

    def job(self, b):
        code, r = self.api.send_post(b)
        self.assertEqual(code, 200, r)
        self.api.ctl.thread.join(60)
        return self.api.send_get()[1]["job"]

    def test_get_set(self):
        from canopy import cfgkeys
        t = self.src.tree
        m = self.live[0].lower()
        j = self.job({"action": "cfg", "cfg_op": "get", "targets": [m]})
        r = j["rows"][0]
        self.assertEqual(r["status"], "ok", r)
        self.assertEqual(len(r["cfg"]), len(cfgkeys.node_cfg_keys()) + len(cfgkeys.status_ids()))
        self.assertEqual(r["cfg"]["sig_min"], {"res": "live", "v": -70})
        self.assertEqual(r["cfg"]["beacon_loss_min_ms"]["res"], "next")
        d = self.c.node_detail(m)
        self.assertEqual(d["cfg"]["st.bmt"]["v"], 5)
        j = self.job({"action": "cfg", "cfg_op": "set", "values": {"sig_min": -82, "beacon_loss_min_ms": 8000},
                      "targets": [m]})
        r = j["rows"][0]
        self.assertEqual((r["status"], r["cfg"]["sig_min"], r["cfg"]["beacon_loss_min_ms"]),
                         ("ok", {"res": "live", "v": -82}, {"res": "next", "v": 8000}), r)
        n = t.nodes[self.live[0]]
        self.assertEqual((n["cfg"][24], n["cfg"][12], n["cfg_next"]), (-82, 96000, {12: 8000}))
        with t.lock:
            t.reboot(self.live[0], delay=0.0)
        self.assertTrue(wait(lambda: n["cfg"][12] == 8000, 5))
        # the node itself (a frame past Canopy's check): a broadcast SET of sig_min and beacon-loss detection off
        # are not written, the rest of the frame is
        root = self.src.root
        with t.lock:
            out = root._cfg_apply(n, [(24, -60), (12, 0), (31, 7), (0x89, 1), (0x8a, 3)], True)
        self.assertEqual([(i, r) for i, r, _ in out], [(24, 5), (12, 5), (31, 0), (0x89, 5), (0x8a, 5)])
        self.assertEqual((n["cfg"][24], n["cfg"][31], n.get("cfg_nv", {})), (-82, 7, {}))
        with t.lock:
            out = root._cfg_apply(n, [(24, -60), (0x8a, 3)])                 # unicast: sig_min yes, 0x8a never
        self.assertEqual(([(i, r) for i, r, _ in out], n["cfg"][24]), ([(24, 0), (0x8a, 5)], -60))
        self.assertEqual(self.api.send_post({"action": "cfg", "cfg_op": "set", "values": {"oui": "00:00:01"},
                                             "targets": [m]})[0], 400)
        # the node's own saved settings (0x89 / 0x8a): saved for the next boot (NEXT), -1 erased (the build's)
        self.assertEqual(r["cfg"].get("st.nv_fast_connect", {"v": -1})["v"], -1)
        self.assertTrue(wait(lambda: t.reachable(self.live[0]), 20))       # back from the reboot above
        j = self.job({"action": "cfg", "cfg_op": "set", "values": {"st.nv_fast_connect": 0}, "targets": [m]})
        r = j["rows"][0]
        self.assertEqual(r["cfg"]["st.nv_fast_connect"], {"res": "next", "v": 0}, r)
        self.assertEqual(self.api.send_post({"action": "cfg", "cfg_op": "set", "values": {"st.nv_max_num_sta": 6},
                                             "targets": [m]})[0], 400)
        self.assertEqual(n["cfg_nv"], {0x89: 0})
        self.assertEqual(self.api.send_post({"action": "cfg", "cfg_op": "set", "values": {"st.parent_idle": 3},
                                             "targets": [m]})[0], 400)

    def test_broadcast_set_and_light(self):
        t = self.src.tree
        acks = []
        # an ACK (05 81) or an EVENT CFG (06 08) frame from any node
        self.c.add_tap(lambda ln: acks.append(ln) if ln.startswith("+WSIORXD") and
                       ln.rstrip('"').rsplit('"', 1)[-1].upper()[:4] in ("0581", "0608") else None, self.src)
        tg = {"kind": "all", "include_monitor_only": True, "include_offline": True}
        j = self.job({"action": "cfg", "cfg_op": "set", "values": {"heartbeat_s": 120}, "targets": tg,
                      "mode": "broadcast"})
        self.assertEqual(set(j["counts"]), {"bcast"}, j["counts"])
        reach = [m for m in self.live if t.reachable(m)]
        self.assertTrue(wait(lambda: all(t.nodes[m].get("cfg", {}).get(3) == 120 for m in reach), 5))
        j = self.job({"action": "light_on", "targets": tg, "mode": "broadcast"})
        self.assertEqual(set(j["counts"]), {"bcast"})
        self.assertTrue(wait(lambda: all(t.nodes[m]["light"] == 1 for m in reach), 5))
        time.sleep(0.5)
        self.assertEqual(acks, [])

    def test_older_node(self):
        self.src.tree.cfg_op = False
        j = self.job({"action": "cfg", "cfg_op": "get", "targets": [self.live[0].lower()], "ack_wait_s": 1})
        r = j["rows"][0]
        self.assertEqual(r["status"], "no_ack", r)
        self.assertIn("ACKed", r["detail"])


if __name__ == "__main__":
    unittest.main()
