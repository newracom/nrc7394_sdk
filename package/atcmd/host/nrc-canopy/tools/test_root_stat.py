"""The root's further settings and counters: the group frame form (AT+WSIOBCMC), the probe response policy
(AT+WPRESP), the GTK rekey period (AT+WGRPREKEY) as Root AP fields; the channel switch (AT+WSIO="CSA", POST
/api/root/csa); the root's tree settings saved / loaded / reset (AT+WSIOCFG="save" | "load" | "reset", POST
/api/root/wsiocfg); the root stat poll (AT+WSIOSTAT?, AT+WSTAINFO); the nodes' field diagnostics on request (CTRL
STAT / SCINFO, POST /api/node/<mac>/stat); the root's TX_RESULT / RX_DROP / TREE_FAIL as events.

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

from canopy import auth, paths, rootap  # noqa: E402
from canopy.adapters import wsio_app  # noqa: E402

CONF_ROOT = {"country": "US", "freq": "918.0@4", "ssid": "wsio_tree", "security": "wpa3-sae",
             "password": "config_secret_1"}


class FieldsTest(unittest.TestCase):
    def test_validate_and_commands(self):
        norm, errs = rootap.validate({"bcmc": 1, "presp": {"mode": "prob", "k": 3, "n": 200}, "grp_rekey": 0})
        self.assertEqual(errs, {})
        self.assertEqual(norm, {"bcmc": 1, "presp": {"mode": "prob", "k": 3, "n": 200}, "grp_rekey": 86400})
        self.assertEqual(rootap.set_commands("bcmc", 0), ["AT+WSIOBCMC=0"])
        self.assertEqual(rootap.set_commands("presp", {"mode": "always"}), ["AT+WPRESP=1"])
        self.assertEqual(rootap.set_commands("presp", norm["presp"]), ["AT+WPRESP=2,3,200"])
        self.assertEqual(rootap.set_commands("grp_rekey", 3600), ["AT+WGRPREKEY=3600"])
        self.assertEqual(rootap.validate({"presp": {"mode": 0, "k": 9}})[0]["presp"], {"mode": "legacy"})
        for f, v in (("bcmc", 2), ("grp_rekey", 59), ("grp_rekey", -1), ("presp", {"mode": "directed"}),
                     ("presp", {"mode": "prob", "k": 3}), ("presp", {"mode": "prob", "k": 256, "n": 1}),
                     ("presp", {"mode": "prob", "k": 1, "n": 65536}), ("presp", "always")):
            self.assertIn(f, rootap.validate({f: v})[1], (f, v))
        # sent again after each start: the start sets its own (bcmc 0, presp_always's policy, 86400 s)
        _, after = rootap.start_extras({"bcmc": 1, "presp": {"mode": "legacy"}, "grp_rekey": 600})
        self.assertEqual(after, ["AT+WSIOBCMC=1", "AT+WPRESP=0", "AT+WGRPREKEY=600"])
        self.assertEqual({rootap.APPLIES[f] for f in ("bcmc", "presp", "grp_rekey")}, {"live_reset"})

    def test_parse(self):
        p = rootap.parse
        self.assertEqual(p("AT+WSIOBCMC?", ["+WSIOBCMC:0"]), {"bcmc": 0})
        self.assertEqual(p("AT+WGRPREKEY?", ["+WGRPREKEY:86400"]), {"grp_rekey": 86400})
        d = p("AT+WPRESP?", ["+WPRESP:2,3,200,2,5,20,1"])
        self.assertEqual(d["presp"], {"mode": "prob", "k": 3, "n": 200})
        self.assertEqual(d["_presp_more"]["rate_cap"], 20)
        self.assertEqual(p("AT+WPRESP?", ["+WPRESP:1,1,0,2,0,20,1"])["presp"], {"mode": "always"})

    def test_stat_parsers(self):
        st = rootap.parse_wsiostat(['+WSIOSTAT:"AT",1,2,3,4,5', '+WSIOSTAT:"TXRES",6,7,8,9',
                                    '+WSIOSTAT:"L2",1,2,3,4,10,11,12,0,0', '+WSIOSTAT:"SYS",204,40000,25000'])
        self.assertEqual(st["sys"], {"stations": 204, "heap_free": 40000, "heap_min": 25000})
        self.assertEqual((st["l2"]["fwd_up"], st["l2"]["fwd_down"], st["l2"]["fwd_drop"]), (10, 11, 12))
        self.assertEqual(st["at"]["rx_drop"], 4)
        rows = rootap.parse_stainfo(['+WSTAINFO:1,"88:57:1D:F1:E0:F1",-61,22,3,4', '+WSTAINFO:2,"88:57:1d:f1:e1:3b"'])
        self.assertEqual(rows[0], {"mac": "88:57:1d:f1:e0:f1", "aid": 1, "rssi": -61, "snr": 22, "tx_mcs": 3,
                                   "rx_mcs": 4})
        self.assertIsNone(rows[1]["rssi"])

    def test_csa_channel(self):
        # docs/atcmd_wsio.md: US 9100 4M = 162, 9095 / 9105 1M = 37 / 38
        self.assertEqual(rootap.csa_channel("US", "910.0@4"), (162, None))
        self.assertEqual(rootap.csa_channel("US", "909.5@1"), (37, None))
        self.assertEqual(rootap.csa_channel("US", "910.5@1"), (38, None))
        self.assertIsNone(rootap.csa_channel("US", "918.0@3")[0])
        self.assertEqual(rootap.csa_command(15, 162), 'AT+WSIO="CSA",15,162')
        self.assertEqual((rootap.csa_count_for(1), rootap.csa_count_for(8)), (15, 24))

    def test_roles(self):
        body = lambda b: (lambda: b)        # noqa: E731
        for p in ("/api/root/csa", "/api/root/wsiocfg"):
            self.assertEqual(auth.need("POST", p, body({"op": "save"})), "admin")
            self.assertEqual(auth.need("POST", p, body({"dry_run": True})), "operator")
        self.assertEqual(auth.need("POST", "/api/node/02:ca:10:00:00:01/stat", body({})), "operator")


class WsioEventTest(unittest.TestCase):
    def test_urcs(self):
        ev = wsio_app.parse_at_urc('+WSIOEVENT:"TX_RESULT","88:57:1D:F1:E0:F1",12,1')
        self.assertEqual(ev, [{"t": "wsio", "ev": "tx_result", "mac": "88:57:1d:f1:e0:f1", "id": 12, "status": 1,
                               "result": "no_ack"}])
        self.assertEqual(wsio_app.parse_at_urc('+WSIOEVENT:"RX_DROP",7'), [{"t": "wsio", "ev": "rx_drop", "total": 7}])
        self.assertEqual(wsio_app.parse_at_urc('+WSIOEVENT:"TREE_FAIL"'), [{"t": "wsio", "ev": "tree_fail"}])
        # wsio-console's forms (its main.c)
        self.assertEqual(wsio_app.parse_console_tagged("EVT", "tx result 88:57:1d:f1:e0:f1 id 3: dropped")[0]["status"],
                         3)
        self.assertEqual(wsio_app.parse_console_tagged("EVT", "the target dropped received frames: 9 so far"),
                         [{"t": "wsio", "ev": "rx_drop", "total": 9}])
        self.assertEqual(wsio_app.parse_console_tagged("EVT", "tree query could not be sent"),
                         [{"t": "wsio", "ev": "tree_fail"}])

    def test_stat_scinfo_frames(self):
        body = bytes([0x06, 6, 0, 7, 1]) + (3600).to_bytes(4, "big") + (40000).to_bytes(4, "big") + \
            (30000).to_bytes(4, "big") + (5).to_bytes(4, "big") + bytes([0x10, 2, (-60) & 0xFF]) + \
            (1).to_bytes(2, "big") + (2).to_bytes(2, "big") + (3).to_bytes(2, "big") + (2).to_bytes(2, "big") + \
            (4).to_bytes(2, "big") + (3000).to_bytes(4, "big")
        ev, _ = wsio_app.decode_app_frame("02:ca:10:00:00:01", body)
        self.assertEqual((ev["t"], ev["via"], ev["heap"]), ("rep", "stat", 29))
        st = ev["nstat"]
        self.assertEqual((st["aseq"], st["loss"], st["silent"], st["last_reason"], st["last_loss_s"], st["heap_min_b"]),
                         (7, 3, 2, 4, 3000, 30000))
        self.assertNotIn("fslot", st)
        sc = bytes([0x06, 4, 0, 9, 0x0B, 2, (-70) & 0xFF]) + bytes([2, 0xCA, 0x20, 0, 0, 1]) + bytes([90, 80]) + \
            (500).to_bytes(2, "big") + bytes([(-85) & 0xFF, 5, 3, 6, 4, 2, 1]) + \
            bytes([2, 0xCA, 0x20, 0, 0, 2, (-75) & 0xFF, 80, 1]) + (450).to_bytes(2, "big")
        ev, _ = wsio_app.decode_app_frame("02:ca:10:00:00:01", sc)
        d = ev["nstat"]
        self.assertEqual((ev["t"], d["kind"], d["score"], d["parent"], d["flags"]),
                         ("nstat", "scinfo", 500, "02:ca:20:00:00:01", ["connected", "decision", "move"]))
        self.assertEqual(d["cand"], [{"bssid": "02:ca:20:00:00:02", "rssi": -75, "pq": 80, "hop": 1, "score": 450}])
        self.assertEqual(wsio_app.diag_frame("stat", 0x0102).hex(), "05160102000000")


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.model import Canopy
        self.c = Canopy(period=60.0, record=False)
        self.defaults = {"interface": {}, "root": dict(CONF_ROOT)}

    def tearDown(self):
        self.c.set_source(None, {"type": "none", "connected": False})
        shutil.rmtree(self.tmp, ignore_errors=True)

    def api(self):
        from canopy.api import Api
        return Api(self.c, self.defaults)

    def uart_fake(self):
        import fake_atroot
        from canopy.adapters.at_uart import AtUartAdapter
        ad = AtUartAdapter(self.c, {"port": "/dev/canopy-test-none", "root": dict(CONF_ROOT)})
        self.c.source = ad
        lock = threading.Lock()

        def out(line):
            with lock:
                ad._feed((line + "\r\n").encode())
        root = fake_atroot.Root(out)
        self.sent = []

        def write_line(line):
            self.sent.append(line)
            lines, final = root.handle(line)

            def later():
                for x in lines + ([final] if final else []):
                    out(x)
            threading.Thread(target=later, daemon=True).start()
            return "sent"
        ad._write_line = write_line
        return ad, root


class RootApiTest(Base):
    def test_fields_read_and_set(self):
        ad, root = self.uart_fake()
        api = self.api()
        code, d = api.root_settings_get()
        self.assertEqual(code, 200)
        f = d["fields"]
        self.assertEqual((f["bcmc"]["device"], f["presp"]["device"], f["grp_rekey"]["device"]),
                         (0, {"mode": "always"}, 86400))
        self.assertEqual(d["presp_more"]["rate_cap"], 20)
        code, out = api.root_settings_post({"changes": {"presp": {"mode": "prob", "k": 2, "n": 150}, "bcmc": 1,
                                                        "grp_rekey": 600}})
        self.assertEqual(code, 200, out)
        self.assertEqual((root.wifi["presp"][:3], root.wsio_vals["WSIOBCMC"], root.wifi["rekey"]), ([2, 2, 150], 1, 600))
        # the SoftAP down: the running SoftAP's queries are not asked
        root.ap_up = False
        code, d = api.root_settings_get()
        self.assertNotIn("AT+WGRPREKEY?", d["read"])
        self.assertIsNone(d["error"])

    def test_tree_keys_bcn_mcs_fc_reap(self):
        """The root's tree keys bcn_mcs_root (0..7, 10; 8 / 9 refused before the root) and fc_reap_root_s (0 off,
        65535 the build's) through Settings -> AT+WSIOCFG."""
        from canopy import cfgkeys
        m = cfgkeys.meta("bcn_mcs_root")
        self.assertEqual((m["id"], m["scope"], m["live"], m["default"]), (36, "root", True, 0))
        self.assertEqual([e[0] for e in m["enum"]], [0, 1, 2, 3, 4, 5, 6, 7, 10])
        f = cfgkeys.meta("fc_reap_root_s")
        self.assertEqual((f["id"], f["default"], f["range"], f["special"][1][0]), (37, 65535, [0, 65535], 65535))
        self.assertIn("bcn_mcs_root", cfgkeys.validate({"bcn_mcs_root": 8})[1])
        self.assertEqual(cfgkeys.validate({"bcn_mcs_root": 10, "fc_reap_root_s": 0})[0],
                         {"bcn_mcs_root": 10, "fc_reap_root_s": 0})
        self.assertEqual(cfgkeys.command("at", m, 10), 'AT+WSIOCFG="bcn_mcs_root",10')
        ad, root = self.uart_fake()
        self.assertEqual(root.handle('AT+WSIOCFG="bcn_mcs_root",9'), (["+WSIOCFG:1"], "ERROR"))
        self.assertEqual(root.handle('AT+WSIOCFG="bcn_mcs_root",10')[1], "OK")
        self.assertEqual(root.handle('AT+WSIOCFG="fc_reap_root_s",120')[1], "OK")
        self.assertEqual((root.cfg["bcn_mcs_root"], root.cfg["fc_reap_root_s"]), (10, 120))

    def test_csa(self):
        ad, root = self.uart_fake()
        api = self.api()
        code, out = api.root_csa({"freq": "910.0@4", "dry_run": True})
        self.assertEqual((code, out["command"], out["from"]), (200, 'AT+WSIO="CSA",15,162', "918.0@4"), out)
        self.assertEqual(api.root_csa({"freq": "918.0@4"})[0], 400)              # the channel it runs on
        self.assertEqual(api.root_csa({"freq": "918.0@3"})[0], 400)
        self.assertEqual(api.root_csa({"freq": "910.0@4", "count": 0})[0], 400)
        code, out = api.root_csa({"freq": "910.0@4", "count": 20})
        self.assertEqual(code, 200, out)
        self.assertEqual((root.csa_log, root.wifi["freq"]), ([(20, 162)], 910.0))
        self.assertEqual(api.root_user()["freq"], "910.0@4")          # the next Start's
        root.ap_up = False
        self.assertEqual(api.root_csa({"freq": "918.0@4"})[0], 409)

    def test_wsiocfg_ops(self):
        ad, root = self.uart_fake()
        api = self.api()
        self.assertEqual(api.root_wsiocfg({"op": "nope"})[0], 400)
        code, out = api.root_wsiocfg({"op": "save"})
        self.assertEqual((code, out["keys"], out["command"]), (200, len(root.cfg), 'AT+WSIOCFG="save"'))
        root.node_saved = 3
        code, out = api.root_wsiocfg({"op": "reset"})
        self.assertEqual((code, out["keys"]), (200, len(root.cfg) + 3))
        self.assertEqual(root.cfg_saved, {})
        kinds = [e["kind"] for e in api.evc.events]
        self.assertIn("root_settings", kinds)

    def test_stat_poll(self):
        ad, root = self.uart_fake()
        ad.ready = True
        out = ad.poll_root_stat()
        self.assertTrue(out["stat"]["ok"], out)
        self.assertEqual(self.c.source_info["root"]["stat"]["sys"]["stations"], 2)
        self.assertEqual((out["sta"]["rows"], out["sta"]["sig"]), (2, True))
        snap = self.c.snapshot()
        mac = "88:57:1d:f1:e0:f1"
        self.c.ingest_event({"t": "rep", "mac": mac, "hop": 1, "bssid": "88:57:1d:f1:e1:76", "rssi": -60})
        snap = self.c.snapshot()
        self.assertIn("rssi", snap["nodes"][mac]["root_link"])
        self.assertIsNotNone(self.c.node_detail(mac)["root_link"])
        self.assertEqual(ad.stat_periods(), (60.0, 300.0))
        ad.cfg.update(root_stat_poll_s=1, sta_info_poll_s=0)
        self.assertEqual(ad.stat_periods(), (10.0, 0.0))

    def test_root_wsio_events(self):
        ad, root = self.uart_fake()
        api = self.api()
        root.out('+WSIOEVENT:"RX_DROP",5')
        root.out('+WSIOEVENT:"TREE_FAIL"')
        deadline = time.time() + 3
        while time.time() < deadline and sum(1 for e in api.evc.events if e["kind"] == "root_wsio") < 2:
            time.sleep(0.05)
        evs = [e for e in api.evc.events if e["kind"] == "root_wsio"]
        self.assertEqual([e["params"]["ev"] for e in evs], ["rx_drop", "tree_fail"])
        self.assertTrue(any(e["kind"] == "root_wsio" for e in self.c.events))


class NodeStatTest(Base):
    def test_stat_and_scinfo_through_the_simulator(self):
        from canopy.api import Api
        from canopy.sources import atsim
        api = Api(self.c, self.defaults)
        src = atsim.AtSimSource(self.c, {"sim_nodes": 6, "period": 2, "seed": 3, "node_poll_delay_s": 1,
                                         "tree_poll_s": 2})
        self.c.set_source(src, src.source_info())
        deadline = time.time() + 20
        while time.time() < deadline and not src.ready:
            time.sleep(0.1)
        mac = src.tree.order[-1]
        self.assertEqual(api.node_stat_read(mac, {"kind": "nope"})[0], 400)
        for kind in ("stat", "scinfo"):
            code, out = api.node_stat_read(mac, {"kind": kind})
            self.assertEqual(code, 200, out)
            deadline = time.time() + 5
            d = None
            while time.time() < deadline:
                d = self.c.node_detail(mac)
                if d and (d.get("nstat") or {}).get(kind):
                    break
                time.sleep(0.05)
            self.assertIn(kind, d["nstat"] or {}, kind)
        st = d["nstat"]["stat"]
        self.assertEqual((st["loss"], st["silent"]), (1, 1))
        self.assertIn("fslot", st)
        self.assertIsNotNone(d["nstat"]["scinfo"]["score"])


class SendTxResultTest(Base):
    def test_tx_result_on_the_row(self):
        from canopy.control import Control
        ctl = Control(self.c)
        ctl.job = {"id": 4, "rows": [{"mac": "88:57:1d:f1:e0:f1", "status": "ok"}]}
        ctl.tx_ids[12] = ("88:57:1d:f1:e0:f1", 4)
        self.c.ingest_event({"t": "wsio", "ev": "tx_result", "mac": "88:57:1D:F1:E0:F1", "id": 12, "status": 1,
                             "result": "no_ack"})
        self.assertEqual(ctl.job["rows"][0]["tx"], "no_ack")


if __name__ == "__main__":
    unittest.main()
