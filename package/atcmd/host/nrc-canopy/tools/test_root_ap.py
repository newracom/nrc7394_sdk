"""Settings -> Root AP (canopy/rootap.py, GET / POST /api/root/settings) and Settings without the nodes' keys: the
validation, the ATCMD commands per field, reading the root (tools/fake_atroot.py behind at_uart), the password never
answered, the saved settings in data_dir/root_conf.json before the config's [root] at a Start / Restart, the backup's
mask, and a node's key refused (NODE_KEY).

    python3 -m unittest discover tools
"""
import io
import json
import os
import shutil
import stat
import sys
import tempfile
import threading
import time
import unittest
import zipfile

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, TOP)
sys.path.insert(0, os.path.join(TOP, "tools"))

from canopy import cfgkeys, paths, rootap  # noqa: E402

CONF_ROOT = {"country": "US", "freq": "918.0@4", "ssid": "wsio_tree", "security": "wpa3-sae",
             "password": "config_secret_1"}


class ValidateTest(unittest.TestCase):
    def test_good_values_normalised(self):
        norm, errs = rootap.validate({
            "ssid": "tree 1", "security": "WPA2-PSK", "password": "abcdefgh", "country": "us", "freq": "917@2",
            "max_num_sta": "200", "mcs": "rc", "tx_power": {"type": "fixed", "power": 20},
            "auth_ctrl": {"enable": True, "slot": 100, "ti_min": 8, "ti_max": 12, "scale": 10},
            "bss_max_idle": {"period": 300, "retry": 3}})
        self.assertEqual(errs, {})
        self.assertEqual((norm["security"], norm["country"], norm["freq"], norm["max_num_sta"], norm["mcs"]),
                         ("wpa2", "US", "917.0@2", 200, "rc"))
        self.assertEqual(rootap.validate({"mcs": 255})[0]["mcs"], "rc")
        self.assertEqual(rootap.validate({"mcs": 10})[0]["mcs"], 10)
        self.assertEqual(rootap.validate({"auth_ctrl": {"enable": False, "slot": 999}})[0]["auth_ctrl"],
                         {"enable": False})
        self.assertEqual(rootap.validate({"tx_power": {"type": "auto", "power": 99}})[0]["tx_power"],
                         {"type": "auto"})
        self.assertEqual(rootap.validate({"bss_max_idle": {"period": 0, "retry": 0}})[0]["bss_max_idle"],
                         {"period": 0})
        self.assertEqual(rootap.validate({"security": "sae"})[0]["security"], "wpa3-sae")

    def test_bad_values(self):
        bad = {"ssid": "x" * 33, "security": "wep", "password": "short", "country": "USA", "freq": "918.0@3",
               "max_num_sta": 0, "mcs": 8, "tx_power": {"type": "fixed", "power": 31},
               "auth_ctrl": {"enable": True, "slot": 100, "ti_min": 12, "ti_max": 8},
               "bss_max_idle": {"period": 300, "retry": 0}, "nope": 1}
        _, errs = rootap.validate(bad)
        self.assertEqual(set(errs), set(bad))
        for v in ('a"b', "a\nb", ""):
            self.assertIn("ssid", rootap.validate({"ssid": v})[1])
        self.assertIn("password", rootap.validate({"password": 'abcdefg"h'})[1])
        self.assertIn("freq", rootap.validate({"freq": "2412.0@4"})[1])
        self.assertIn("auth_ctrl", rootap.validate({"auth_ctrl": {"enable": True, "slot": 1, "ti_min": 1,
                                                                  "ti_max": 2, "scale": 5}})[1])
        self.assertIn("auth_ctrl", rootap.validate({"auth_ctrl": {"slot": 1}})[1])
        self.assertIn("max_num_sta", rootap.validate({"max_num_sta": True})[1])
        self.assertEqual(rootap.validate({}), ({}, {"_": "changes: an object {field: value}"}))
        # the reason never carries the value
        self.assertNotIn("short", rootap.validate({"password": "short"})[1]["password"])

    def test_commands(self):
        c = rootap.set_commands
        self.assertEqual(c("max_num_sta", 200), ["AT+WMAXSTA=200"])
        self.assertEqual(c("bss_max_idle", {"period": 300, "retry": 3}), ["AT+WBSSMAXIDLE=300,3"])
        self.assertEqual(c("bss_max_idle", {"period": 0}), ["AT+WBSSMAXIDLE=0"])
        self.assertEqual(c("auth_ctrl", {"enable": True, "slot": 100, "ti_min": 8, "ti_max": 12, "scale": 1}),
                         ["AT+WAUTHCTRL=100,8,12,1"])
        self.assertEqual(c("auth_ctrl", {"enable": False}), ["AT+WAUTHCTRL=0"])
        self.assertEqual(c("mcs", "rc"), ["AT+WRATECTRL=1"])
        self.assertEqual(c("mcs", 3), ["AT+WRATECTRL=0", "AT+WMCS=3"])
        self.assertEqual(c("tx_power", {"type": "auto"}), ['AT+WTXPOWER=30,"auto"'])
        self.assertEqual(c("tx_power", {"type": "limit", "power": 17}), ['AT+WTXPOWER=17,"limit"'])
        for f in rootap.START_FIELDS:
            self.assertEqual(c(f, "x"), [])
        before, after = rootap.start_extras({"mcs": 3, "bss_max_idle": {"period": 0}, "ssid": "x",
                                             "auth_ctrl": {"enable": False}})
        self.assertEqual(before, ["AT+WBSSMAXIDLE=0"])
        self.assertEqual(after, ["AT+WAUTHCTRL=0", "AT+WRATECTRL=0", "AT+WMCS=3"])

    def test_parse(self):
        p = rootap.parse
        self.assertEqual(p("AT+WSOFTAP?", ['+WSOFTAP:4,918.0,"wsio_tree","wpa2-psk","",dhcp']),
                         {"softap": True, "ssid": "wsio_tree", "security": "wpa2", "freq": "918.0@4"})
        self.assertEqual(p("AT+WSOFTAP?", []), {"softap": False})
        self.assertEqual(p("AT+WCOUNTRY?", ['+WCOUNTRY:"K2"']), {"country": "K2"})
        self.assertEqual(p("AT+WAUTHCTRL?", ["+WAUTHCTRL:0,0,0,0,0"]), {"auth_ctrl": {"enable": False}})
        self.assertEqual(p("AT+WAUTHCTRL?", ["+WAUTHCTRL:1,100,8,12,1"])["auth_ctrl"]["ti_max"], 12)
        self.assertEqual(p("AT+WTXPOWER?", ['+WTXPOWER:24,0,"auto",30']), {"tx_power": {"type": "auto"},
                                                                         "_tx_power_now": 24})
        self.assertEqual(p("AT+WBSSMAXIDLE?", ["+WBSSMAXIDLE:0,3"]), {"bss_max_idle": {"period": 0}})
        dev = rootap.finish({"_rc": False, "_mcs_tx": 10})
        self.assertEqual(dev, {"mcs": 10})
        self.assertEqual(rootap.finish({"_rc": True, "_mcs_tx": 7}), {"mcs": "rc"})
        # AT+WBCMCMCS?: <mcs>,<3addr skipped> (atcmd_wifi.c _atcmd_wifi_bcmc_mcs_get())
        self.assertEqual(p("AT+WBCMCMCS?", ["+WBCMCMCS:-1,0"]), {"group_mcs": -1})
        self.assertEqual(p("AT+WBCMCMCS?", ["+WBCMCMCS:3,1234"]), {"group_mcs": 3})
        self.assertEqual(p("AT+WBCMCMCS?", []), {})

    def test_group_mcs(self):
        """AT+WBCMCMCS: -1 (the robust default), 0..7, 10 (atcmd_wifi.c _atcmd_wifi_bcmc_mcs_set()); a run-time field
        sent again after a start and when the root comes up (modem-global, not saved)."""
        for v, want in ((-1, -1), ("-1", -1), ("default", -1), (0, 0), ("7", 7), (10, 10)):
            self.assertEqual(rootap.validate({"group_mcs": v}), ({"group_mcs": want}, {}))
        for v in (8, 9, 11, -2, "rc", True, None):
            self.assertIn("group_mcs", rootap.validate({"group_mcs": v})[1])
        self.assertEqual(rootap.set_commands("group_mcs", -1), ["AT+WBCMCMCS=-1"])
        self.assertEqual(rootap.set_commands("group_mcs", 5), ["AT+WBCMCMCS=5"])
        self.assertEqual(rootap.start_extras({"group_mcs": 2, "mcs": 3}), ([], ["AT+WRATECTRL=0", "AT+WMCS=3",
                                                                               "AT+WBCMCMCS=2"]))
        self.assertIn("AT+WBCMCMCS?", rootap.READ_COMMANDS)
        self.assertEqual((rootap.APPLIES["group_mcs"], rootap.LIMITS["group_mcs"]),
                         ("live_boot", [-1, 0, 1, 2, 3, 4, 5, 6, 7, 10]))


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
        """at_uart in front of tools/fake_atroot.py's Root (as tools/test_sdk_info.py)."""
        import fake_atroot
        from canopy.adapters.at_uart import AtUartAdapter
        ad = AtUartAdapter(self.c, {"port": "/dev/canopy-test-none", "root": dict(CONF_ROOT)})
        self.c.source = ad
        lock = threading.Lock()

        def out(line):
            with lock:
                ad._feed((line + "\r\n").encode())
        root = fake_atroot.Root(out)
        self.out = out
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


class RootApApiTest(Base):
    def test_read(self):
        ad, root = self.uart_fake()
        api = self.api()
        code, d = api.root_settings_get()
        self.assertEqual((code, d["supported"], d["softap"], d["error"]), (200, True, True, None))
        self.assertEqual(d["read"], list(rootap.READ_COMMANDS))
        f = d["fields"]
        self.assertEqual((f["ssid"]["device"], f["security"]["device"], f["freq"]["device"], f["country"]["device"]),
                         ("wsio_tree", "wpa3-sae", "918.0@4", "US"))
        self.assertEqual(f["max_num_sta"]["device"], 210)
        self.assertEqual(f["auth_ctrl"]["device"], {"enable": True, "slot": 100, "ti_min": 8, "ti_max": 12,
                                                    "scale": 1})
        # the many-station root's start: rate control off at the fixed MCS 0 (atcmd_wsio_i.h ATCMD_WSIO_MCS); the
        # group MCS the robust default until a host sets one
        self.assertEqual((f["mcs"]["device"], f["tx_power"]["device"], f["bss_max_idle"]["device"]),
                         (0, {"type": "auto"}, {"period": 300, "retry": 3}))
        self.assertEqual((f["group_mcs"]["device"], f["group_mcs"]["applies"]), (-1, "live_boot"))
        self.assertEqual((f["ssid"]["config"], f["ssid"]["next"], f["ssid"]["saved"]), ("wsio_tree", "wsio_tree", None))
        self.assertEqual(f["password"], {"applies": "start", "start_field": True, "saved": False, "config": True,
                                         "set": True})
        self.assertNotIn("config_secret_1", json.dumps(d))
        self.assertEqual((f["mcs"]["applies"], f["bss_max_idle"]["applies"], f["max_num_sta"]["applies"]),
                         ("live_reset", "start", "live"))
        # the SoftAP down: AT+WSOFTAP? answers OK alone
        root.ap_up = False
        self.assertIs(api.root_settings_get()[1]["softap"], False)

    def test_validation_and_password_requirement(self):
        self.uart_fake()
        self.defaults["root"].pop("password")
        api = self.api()
        code, out = api.root_settings_post({"changes": {"max_num_sta": 0, "ssid": "a" * 40}})
        self.assertEqual((code, out["code"], sorted(out["errors"])), (400, "INVALID", ["max_num_sta", "ssid"]))
        # wpa3-sae from the config, no password anywhere: refused until one is given
        code, out = api.root_settings_post({"changes": {"ssid": "t2"}})
        self.assertEqual((code, list(out["errors"])), (400, ["password"]))
        self.assertEqual(api.root_settings_post({"changes": {"ssid": "t2", "security": "open"}, "dry_run": True})[0],
                         200)
        self.assertEqual(api.root_settings_post({"changes": {"ssid": "t2", "password": "12345678"},
                                                 "dry_run": True})[0], 200)
        self.assertEqual(api.root_settings_post({})[1]["code"], "INVALID")

    def test_dry_run_then_apply(self):
        ad, root = self.uart_fake()
        api = self.api()
        ch = {"ssid": "mine", "security": "wpa2", "password": "my_secret_99", "max_num_sta": 120,
              "auth_ctrl": {"enable": True, "slot": 50, "ti_min": 4, "ti_max": 6, "scale": 10}, "mcs": 3,
              "tx_power": {"type": "fixed", "power": 20}, "bss_max_idle": {"period": 600, "retry": 2}}
        code, plan = api.root_settings_post({"changes": ch, "dry_run": True})
        self.assertEqual(code, 200)
        self.assertEqual(self.sent, [])                                       # a dry run sends nothing
        self.assertNotIn("my_secret_99", json.dumps(plan))
        want = ["AT+WMAXSTA=120", "AT+WAUTHCTRL=50,4,6,10", "AT+WRATECTRL=0", "AT+WMCS=3", 'AT+WTXPOWER=20,"fixed"',
                "AT+WBSSMAXIDLE=600,2"]
        self.assertEqual(plan["commands"], want)
        self.assertTrue(plan["restart_needed"])
        self.assertEqual({c["key"] for c in plan["codes"]}, {"ssid", "security", "password", "bss_max_idle"})
        self.assertEqual({c["code"] for c in plan["codes"]}, {"NEXT_START"})
        code, out = api.root_settings_post({"changes": ch})
        self.assertEqual((code, out["ok"]), (200, True), out)
        self.assertEqual(self.sent, want)
        self.assertEqual([r["cmd"] for r in out["results"]], want)
        self.assertEqual(set(out["saved"]), set(ch))
        self.assertNotIn("my_secret_99", json.dumps(out))
        w = root.wifi
        self.assertEqual((w["maxsta"], w["auth"], w["rc"], w["mcs"], w["txp"], w["idle"]),
                         (120, (1, 50, 4, 6, 10), False, 3, ("fixed", 20), (600, 2)))
        self.assertEqual(w["ssid"], "wsio_tree")                               # a SoftAP field: the next start
        # kept in root_conf.json, 0600, never answered
        with open(paths.ROOT_CONF_FILE, encoding="utf-8") as fh:
            rc = json.load(fh)
        self.assertEqual((rc["user"]["ssid"], rc["user"]["password"]), ("mine", "my_secret_99"))
        if os.name == "posix":
            self.assertEqual(stat.S_IMODE(os.stat(paths.ROOT_CONF_FILE).st_mode), 0o600)
        code, d = api.root_settings_get()
        self.assertNotIn("my_secret_99", json.dumps(d))
        self.assertEqual((d["fields"]["password"]["saved"], d["fields"]["ssid"]["next"],
                          d["fields"]["ssid"]["saved"]), (True, "mine", "mine"))
        conn = api.get_connection()[1]["root_conf"]
        self.assertNotIn("my_secret_99", json.dumps(conn))
        self.assertIn("password", conn["user_fields"])
        self.assertNotIn("user", conn)

    def test_refused_command_not_saved(self):
        ad, root = self.uart_fake()
        api = self.api()
        code, out = api.root_settings_post({"changes": {"max_num_sta": 250, "mcs": "rc"}})
        self.assertEqual((code, out["code"], out["saved"]), (502, "ROOT_FAILED", ["mcs"]))
        self.assertEqual([(r["cmd"], r["ok"]) for r in out["results"]], [("AT+WMAXSTA=250", False),
                                                                          ("AT+WRATECTRL=1", True)])
        self.assertEqual(api.root_user(), {"mcs": "rc"})

    def test_softap_down_saves_only(self):
        ad, root = self.uart_fake()
        with self.c.lock:
            self.c.source_info["root"] = {"ap_up": False}
        api = self.api()
        code, out = api.root_settings_post({"changes": {"mcs": 5, "max_num_sta": 100}})
        self.assertEqual((code, out["ok"], out["commands"], self.sent), (200, True, [], []))
        self.assertTrue(all(p["deferred"] for p in out["plan"]))
        self.assertEqual(api.root_user(), {"mcs": 5, "max_num_sta": 100})

    def test_start_uses_saved_before_config(self):
        ad, root = self.uart_fake()
        api = self.api()
        api.root_settings_post({"changes": {"ssid": "mine", "security": "wpa2", "password": "my_secret_99",
                                            "freq": "927.0@2", "country": "K2", "mcs": 3,
                                            "auth_ctrl": {"enable": False}, "bss_max_idle": {"period": 0}}})
        self.sent.clear()
        from canopy.api import Api
        api2 = Api(self.c, self.defaults)                                      # a Canopy restart: from the file
        code, out = api2.root("start", {"dry_run": True, "_after": ["ATZ"], "_before": ["ATZ"]})
        self.assertEqual(code, 200)
        self.assertEqual(out["commands"], ['AT+WCOUNTRY="K2"', "AT+WSIO=1", "AT+WBSSMAXIDLE=0",
                                           'AT+WSOFTAP=927.0@2,"mine","wpa2","****"',
                                           "AT+WAUTHCTRL=0", "AT+WRATECTRL=0", "AT+WMCS=3"])
        self.assertEqual(out["conf"], {"freq": "927.0@2", "ssid": "mine", "security": "wpa2", "country": "K2"})
        # a request's own field still wins over the saved one
        code, out = api2.root("start", {"dry_run": True, "ssid": "body"})
        self.assertIn('AT+WSOFTAP=927.0@2,"body","wpa2","****"', out["commands"])
        # the real start: the root takes the saved SoftAP, then the run-time settings the start reset
        code, out = api2.root("start", {})
        self.assertEqual((code, out["ok"]), (200, True), out)
        self.assertIn('AT+WSOFTAP=927.0@2,"mine","wpa2","my_secret_99"', self.sent)
        self.assertNotIn("ATZ", self.sent)
        w = root.wifi
        self.assertEqual((w["ssid"], w["security"], w["freq"], w["bw"], w["country"]),
                         ("mine", "wpa2-psk", 927.0, 2, "K2"))
        self.assertEqual((w["auth"][0], w["rc"], w["mcs"], w["idle"][0]), (0, False, 3, 0))
        self.assertNotIn("my_secret_99", json.dumps(out))
        with open(paths.ROOT_CONF_FILE, encoding="utf-8") as fh:
            rc = json.load(fh)
        self.assertEqual((rc["ssid"], rc["user"]["password"]), ("mine", "my_secret_99"))   # the start kept "user"
        # a saved setting the root refuses does not stop the start
        api2.root_conf["user"]["max_num_sta"] = 250
        code, out = api2.root("restart", {"mode": "softap"})
        self.assertEqual((code, out["ok"], out["settings_failed"]), (200, True, ["AT+WMAXSTA=250"]))

    def test_forget(self):
        self.uart_fake()
        api = self.api()
        api.root_settings_post({"changes": {"ssid": "mine", "mcs": 4}})
        self.assertEqual(api.root_settings_post({"forget": ["ssid"], "dry_run": True})[1]["forgot"], ["ssid"])
        self.assertEqual(api.root_user(), {"ssid": "mine", "mcs": 4})
        self.assertEqual(api.root_settings_post({"forget": ["nope"]})[0], 400)
        code, out = api.root_settings_post({"forget": "all"})
        self.assertEqual((code, sorted(out["forgot"]), out["saved_fields"]), (200, ["mcs", "ssid"], []))
        code, out = api.root("start", {"dry_run": True})
        self.assertIn('"wsio_tree"', [c for c in out["commands"] if c.startswith("AT+WSOFTAP=")][0])
        self.assertNotIn("AT+WMCS=4", out["commands"])

    def test_not_an_at_root(self):
        api = self.api()
        code, d = api.root_settings_get()
        self.assertEqual((code, d["supported"], d["code"], d["read"]), (200, False, "NO_SOURCE", []))
        self.assertEqual(api.root_settings_post({"changes": {"mcs": 3}})[:1], (409,))
        self.assertEqual(api.root_settings_post({"changes": {"mcs": 3}, "dry_run": True})[0], 200)
        from canopy.adapters.cli import CliAdapter
        self.c.source = CliAdapter(self.c, {"port": "/dev/canopy-test-none"})
        code, d = api.root_settings_get()
        self.assertEqual((d["supported"], d["code"], d["read"]), (False, "NOT_SUPPORTED_BY_DIALECT", []))
        self.assertIn("sample root", d["reason"])
        code, out = api.root_settings_post({"changes": {"mcs": 3}})
        self.assertEqual((code, out["code"]), (501, "NOT_SUPPORTED_BY_DIALECT"))

    def test_role_and_audit(self):
        from canopy import audit, auth
        body = {"changes": {"mcs": 3, "password": "my_secret_99"}, "dry_run": True}
        self.assertEqual(auth.need("POST", "/api/root/settings", lambda: body), "operator")
        self.assertEqual(auth.need("POST", "/api/root/settings", lambda: {"changes": {"mcs": 3}}), "admin")
        self.assertEqual(auth.need("POST", "/api/root/settings", lambda: {"forget": "all", "dry_run": True}), "admin")
        self.assertEqual(auth.need("GET", "/api/root/settings"), "viewer")
        self.assertEqual(audit.action_of("POST", "/api/root/settings", {"changes": {}}), ("root.settings", None))
        self.assertNotIn("my_secret_99", audit.summarize(body))


SAVED_RUN = {"mcs": 3, "max_num_sta": 120, "tx_power": {"type": "fixed", "power": 20},
             "auth_ctrl": {"enable": True, "slot": 50, "ti_min": 4, "ti_max": 6, "scale": 10},
             "bss_max_idle": {"period": 600, "retry": 2}}
RUN_CMDS = ["AT+WBSSMAXIDLE=600,2", "AT+WMAXSTA=120", "AT+WAUTHCTRL=50,4,6,10", "AT+WRATECTRL=0", "AT+WMCS=3",
            'AT+WTXPOWER=20,"fixed"']
ROOT_UP = '+WSIOEVENT:"ROOT_UP","88:57:1D:F1:E1:76",%d,1'


class RootUpTest(Base):
    """The root up by itself (a reset, a power return, a fast connect restore; Canopy connecting to a running root):
    the saved run-time settings sent again, once, never the SoftAP fields."""

    def setUp(self):
        Base.setUp(self)
        self.ad, self.root = self.uart_fake()
        self.ad.ready = True
        self.ad.root_settle_s = 0.05
        self.api = self.api()

    def wait_reapply(self, timeout=3.0):
        t0 = time.time()
        while self.api.root_reapply is None and time.time() - t0 < timeout:
            time.sleep(0.02)
        time.sleep(0.1)
        return self.api.root_reapply

    def set_cmds(self):
        return [c for c in self.sent if "?" not in c and c != "AT+WSIORXMODE=1"]

    def events(self):
        return [e for e in self.api.evc.events if e["kind"] == "root_settings"]

    def test_root_up_restored_resends(self):
        self.api._save_user(dict(SAVED_RUN, password="my_secret_99"))
        self.root.wifi_start_defaults()                 # the restore: the build's auth control and MCS 0
        self.out(ROOT_UP % 1)
        rec = self.wait_reapply()
        self.assertIsNotNone(rec)
        self.assertEqual((rec["why"], rec["restored"], rec["sent"], rec["failed"], rec["mismatch"]),
                         ("root_up", True, RUN_CMDS, [], []))
        self.assertEqual(self.set_cmds(), RUN_CMDS)
        self.assertIn("AT+WSIO?", self.sent[:self.sent.index(RUN_CMDS[0])])     # after the root said it runs
        w = self.root.wifi
        self.assertEqual((w["auth"], w["rc"], w["mcs"], w["txp"], w["maxsta"], w["idle"]),
                         ((1, 50, 4, 6, 10), False, 3, ("fixed", 20), 120, (600, 2)))
        ev = self.events()
        self.assertEqual((len(ev), ev[0]["severity"], ev[0]["params"]["sent"]), (1, "info", RUN_CMDS))
        self.assertNotIn("my_secret_99", json.dumps(ev[0]))
        # the same root up seen twice: once
        self.out(ROOT_UP % 1)
        time.sleep(0.4)
        self.assertEqual(self.set_cmds(), RUN_CMDS)
        self.assertEqual(self.api.root_settings_get()[1]["last_reapply"]["sent"], RUN_CMDS)

    def test_nothing_saved_nothing_sent(self):
        self.out(ROOT_UP % 0)
        time.sleep(0.5)
        self.assertIsNone(self.api.root_reapply)
        self.assertEqual(self.set_cmds(), [])
        self.assertEqual(self.events(), [])

    def test_cli_root_nothing(self):
        # a sample root's console (cli): AT hooks, but no root control - its SoftAP is its build's, nothing re-sent,
        # no auto-start armed
        from canopy.adapters.cli import CliAdapter
        self.api._save_user(dict(SAVED_RUN))
        cli = CliAdapter(self.c, {"port": "/dev/canopy-test-none"})
        self.c.source = cli
        self.api._on_root_ready(cli, "root_up", False)
        self.assertIsNone(self.api.root_reapply)
        cli.root_ready("root_up")
        self.assertIsNone(self.api.root_reapply)
        cli.root_state("boot", {})
        self.assertIsNone(self.api.auto.due)
        # an AT adapter that is no longer the source: its ROOT_UP is not served either
        self.ad.root_ready("root_up")
        self.assertIsNone(self.api.root_reapply)
        self.assertEqual(self.set_cmds(), [])

    def test_link_up_to_running_root(self):
        self.api._save_user({"mcs": "rc"})
        self.ad.after_link_up()                       # Canopy (re)started, the root's SoftAP runs already
        rec = self.wait_reapply()
        self.assertEqual((rec["why"], rec["sent"]), ("link", ["AT+WRATECTRL=1"]))
        self.assertTrue(self.root.wifi["rc"])
        # the root down: no link-up send
        self.api.root_reapply, self.api._reapplied = None, None
        self.root.ap_up = False
        self.ad.after_link_up()
        self.assertIsNone(self.api.root_reapply)

    def test_own_start_not_twice(self):
        self.api._save_user({"mcs": 3})
        code, out = self.api.root("start", {})
        self.assertEqual(code, 200, out)
        time.sleep(0.5)                               # its ROOT_UP's settle has passed
        self.assertEqual(self.sent.count("AT+WMCS=3"), 1)
        self.assertIsNone(self.api.root_reapply)

    def test_softap_fields_differ_warning_no_restart(self):
        self.api._save_user({"ssid": "other", "freq": "917.0@2", "mcs": 3, "password": "my_secret_99"})
        self.out(ROOT_UP % 1)
        rec = self.wait_reapply()
        self.assertEqual([m["field"] for m in rec["mismatch"]], ["ssid", "freq"])
        self.assertEqual(rec["mismatch"][0], {"field": "ssid", "saved": "other", "running": "wsio_tree"})
        self.assertFalse([c for c in self.sent if c.startswith("AT+WSOFTAP=")])     # never restarted by itself
        self.assertEqual(self.root.wifi["ssid"], "wsio_tree")
        ev = self.events()[0]
        self.assertEqual(ev["severity"], "warning")
        self.assertNotIn("my_secret_99", json.dumps(ev))
        d = self.api.root_settings_get()[1]
        self.assertEqual([m["field"] for m in d["start_mismatch"]], ["ssid", "freq"])

    def test_refused_logged(self):
        self.api._save_user({"max_num_sta": 250, "mcs": 4})
        self.out(ROOT_UP % 0)
        rec = self.wait_reapply()
        self.assertEqual((rec["sent"], rec["failed"]), (["AT+WRATECTRL=0", "AT+WMCS=4"], ["AT+WMAXSTA=250"]))
        ev = self.events()[0]
        self.assertEqual((ev["severity"], ev["params"]["failed"]), ("warning", ["AT+WMAXSTA=250"]))
        self.assertIn("refused: AT+WMAXSTA=250", ev["text"])

    def test_group_mcs_set_lost_at_reset_sent_again(self):
        """Settings -> Root AP group MCS: set at once (AT+WBCMCMCS, the fake root keeps it over a SoftAP start), lost
        at a reset (modem-global, not saved: -1 again) and sent again when the root comes back up by itself."""
        code, out = self.api.root_settings_post({"changes": {"group_mcs": 4}})
        self.assertEqual((code, out["ok"], out["commands"]), (200, True, ["AT+WBCMCMCS=4"]), out)
        self.assertEqual(self.root.wsio_vals["WBCMCMCS"], 4)
        self.assertEqual(self.api.root_settings_get()[1]["fields"]["group_mcs"]["device"], 4)
        # a value the root refuses: 400 before anything is sent
        self.assertEqual(self.api.root_settings_post({"changes": {"group_mcs": 9}})[0], 400)
        # a SoftAP start keeps it (only the unicast MCS / auth control go back to the build's)
        self.root.handle('AT+WSOFTAP=918.0@4,"wsio_tree","wpa3-sae","config_secret_1"')
        self.assertEqual((self.root.wsio_vals["WBCMCMCS"], self.root.wsio_vals["WSIOBCMC"]), (4, 0))
        # a reset: the default, then the fast connect restore's ROOT_UP - Canopy sends the saved one again
        self.root.boot_delay = (0.05, 0.05)
        self.sent.clear()
        self.root.reboot()
        self.assertEqual(self.root.wsio_vals["WSIOBCMC"], 0)          # the restore's root setup: one group frame
        rec = self.wait_reapply()
        self.assertEqual((rec["why"], rec["restored"], rec["sent"]), ("root_up", True, ["AT+WBCMCMCS=4"]))
        self.assertEqual(self.root.wsio_vals["WBCMCMCS"], 4)

    def test_fota_link_skips(self):
        self.api._save_user({"mcs": 4})
        self.c.fota_job_link = True
        try:
            self.api._on_root_ready(self.ad, "root_up", False)
        finally:
            self.c.fota_job_link = False
        rec = self.api.root_reapply
        self.assertTrue(rec["skipped"])
        self.assertEqual(self.set_cmds(), [])
        self.assertEqual(self.events()[0]["severity"], "warning")


class RootFastConnectTest(Base):
    """Canopy's fast connect setting (default 1; the firmware's default is 0) made the root's
    before each Start / Restart: AT+WFASTCONN? first, AT+WFASTCONN=<v> only when it differs; a
    root that refuses or does not answer does not stop the start."""

    def setUp(self):
        Base.setUp(self)
        self.ad, self.root = self.uart_fake()
        self.api = self.api()

    def fc_sent(self):
        return [c for c in self.sent if c.startswith("AT+WFASTCONN")]

    def events(self):
        return [e for e in self.api.evc.events if e["kind"] == "root_settings"]

    def test_off_root_turned_on_before_the_softap(self):
        self.root.fast = 0                                   # a fresh root: NVS fast_connect absent
        code, out = self.api.root("start", {})
        self.assertEqual((code, out["ok"]), (200, True), out)
        self.assertEqual(self.fc_sent(), ["AT+WFASTCONN?", "AT+WFASTCONN=1"])
        soft = [i for i, c in enumerate(self.sent) if c.startswith("AT+WSOFTAP=")][0]
        self.assertLess(self.sent.index("AT+WFASTCONN=1"), soft)     # armed by that start
        self.assertEqual(self.root.fast, 1)
        fc = out["fast_connect"]
        self.assertEqual((fc["want"], fc["was"], fc["sent"], fc["result"]),
                         (1, 0, "AT+WFASTCONN=1", "set"))
        ev = self.events()
        self.assertEqual((len(ev), ev[0]["severity"], ev[0]["params"]["result"]),
                         (1, "info", "set"))
        self.assertEqual(self.api.root_settings_get()[1]["fast_connect"]["last"]["result"], "set")

    def test_same_sends_only_the_query(self):
        code, out = self.api.root("restart", {"mode": "softap"})
        self.assertEqual((code, out["ok"]), (200, True), out)
        self.assertEqual(self.fc_sent(), ["AT+WFASTCONN?"])
        self.assertEqual(out["fast_connect"]["result"], "same")
        self.assertEqual(self.events(), [])

    def test_setting_off_is_kept_and_applied(self):
        code, out = self.api.settings_post({"changes": {"fast_connect": 0}})
        self.assertEqual((code, out["ok"]), (200, True), out)
        self.assertEqual((self.root.fast, self.api.root_fast_connect_wanted()), (0, 0))
        self.root.fast = 1                       # turned on behind Canopy's back (a console)
        self.sent.clear()
        code, out = self.api.root("start", {})
        self.assertEqual((code, out["ok"], self.fc_sent()),
                         (200, True, ["AT+WFASTCONN?", "AT+WFASTCONN=0"]), out)
        self.assertEqual(self.root.fast, 0)
        with open(paths.ROOT_CONF_FILE, encoding="utf-8") as fh:
            self.assertEqual(json.load(fh)["fast_connect"], 0)      # a start's root_conf keeps it
        from canopy.api import Api
        # a Canopy restart: from the file
        self.assertEqual(Api(self.c, self.defaults).root_fast_connect_wanted(), 0)
        # 2 (erase the records) is an action, not the setting
        self.api.settings_post({"changes": {"fast_connect": 2}})
        self.assertEqual(self.api.root_fast_connect_wanted(), 0)

    def test_not_supported_does_not_stop_the_start(self):
        self.root.fast, self.root.fast_reply = 0, "notsupp"
        code, out = self.api.root("start", {})
        self.assertEqual((code, out["ok"]), (200, True), out)
        self.assertEqual(out["fast_connect"]["result"], "not_supported")
        self.assertTrue([c for c in self.sent if c.startswith("AT+WSOFTAP=")])
        self.assertEqual(self.events()[0]["severity"], "warning")

    def test_older_root_error_does_not_stop_the_start(self):
        self.root.fast_reply = "error"
        code, out = self.api.root("start", {})
        self.assertEqual((code, out["ok"], out["fast_connect"]["result"]),
                         (200, True, "unknown"), out)
        self.assertEqual(self.fc_sent(), ["AT+WFASTCONN?"])

    def test_no_answer_does_not_stop_the_start(self):
        self.root.fast_reply = "none"
        code, out = self.api.root("start", {})
        self.assertEqual((code, out["ok"], out["fast_connect"]["result"]),
                         (200, True, "unknown"), out)
        self.assertIn("no answer", self.events()[0]["text"])

    def test_dry_run_and_a_start_that_cannot_be_made(self):
        code, out = self.api.root("start", {"dry_run": True})
        self.assertEqual((code, out["fast_connect"]["set"], self.sent), (200, "AT+WFASTCONN=1", []))
        self.defaults["root"].pop("freq")
        self.ad.cfg["root"].pop("freq")
        code, out = self.api.root("start", {})
        self.assertEqual((code, self.fc_sent()), (400, []))


class BackupMaskTest(Base):
    def test_password_masked_and_kept(self):
        from canopy import backup
        api = self.api()
        api._save_user({"ssid": "mine", "password": "my_secret_99"})
        data, man = backup.build(mask=True)
        z = zipfile.ZipFile(io.BytesIO(data))
        rc = json.loads(z.read("data/root_conf.json").decode("utf-8"))
        self.assertEqual(rc["user"]["password"], "****")
        raw, _ = backup.build(mask=False)
        self.assertIn(b"my_secret_99", zipfile.ZipFile(io.BytesIO(raw)).read("data/root_conf.json"))
        # a masked backup restored: the password here stays
        backup.restore(data, select=["root_conf"], skip_auto_backup=True)
        with open(paths.ROOT_CONF_FILE, encoding="utf-8") as fh:
            self.assertEqual(json.load(fh)["user"]["password"], "my_secret_99")
        # ... and with none here, the masked one is dropped (the config's again), never "****"
        os.remove(paths.ROOT_CONF_FILE)
        backup.restore(data, select=["root_conf"], skip_auto_backup=True)
        with open(paths.ROOT_CONF_FILE, encoding="utf-8") as fh:
            self.assertNotIn("password", json.load(fh)["user"])


class NodeKeysTest(Base):
    def test_settings_without_node_keys(self):
        api = self.api()
        node = {m["key"] for m in cfgkeys.all_keys() if m["scope"] == "node"}
        self.assertEqual(len(node), 26)
        doc = api.settings_keys()[1]
        self.assertFalse(node & {m["key"] for m in doc["keys"]})
        self.assertEqual({m["key"] for m in doc["node_keys"]}, node)
        self.assertFalse(node & set(api.settings_get()[1]["values"]))
        for k in node:
            code, out = api.settings_post({"changes": {k: cfgkeys.meta(k)["default"]}, "dry_run": True})
            self.assertEqual((code, out["code"], out["node_keys"]), (400, "NODE_KEY", [k]))
        # mixed with a root key: still refused as a whole, the root key's change not made
        code, out = api.settings_post({"changes": {"tree_lost_s": 300, "period": 30}})
        self.assertEqual((code, out["code"]), (400, "NODE_KEY"))
        self.assertNotEqual(self.c.period, 30)
        # the CLI root's table answer naming a node key (older firmware): not shown
        self.assertNotIn("tree_lost_s", [m["key"] for m in cfgkeys.root_keys()])

    def test_settings_read_through_fake_root(self):
        ad, root = self.uart_fake()
        api = self.api()
        d = api.settings_get()[1]
        self.assertEqual(d["source"], "device")
        self.assertEqual(d["missing_on_device"], [])
        self.assertEqual(d["values"]["heartbeat_s"]["from"], "device")
        # GET /api/settings?keys=: the root is read for those keys only - the table for one of its keys (not the
        # fast connect's own read), nothing at all for Canopy's own keys
        d = api.settings_get({"rbc"})[1]
        self.assertEqual((list(d["values"]), d["read"], d["values"]["rbc"]["from"]), (["rbc"], ["AT+WSIOCFG?"], "device"))
        d = api.settings_get({"fast_connect"})[1]
        self.assertEqual((list(d["values"]), d["read"]), (["fast_connect"], ["AT+WFASTCONN?"]))
        d = api.settings_get({"period", "psk"})[1]         # psk: a key of before, no longer there
        self.assertEqual((sorted(d["values"]), d["read"], d["error"]), (["period"], [], None))
        self.assertEqual(d["values"]["period"]["from"], "console")
        self.assertEqual(api.settings_get()[1]["read"], ["AT+WSIOCFG?", "AT+WFASTCONN?"])
        # the fake root refuses a node key as the firmware does (+WSIOCFG:3)
        self.assertFalse(ad.send('AT+WSIOCFG="tree_lost_s",600').ok)

    def test_profile_with_node_keys(self):
        api = self.api()
        os.makedirs(paths.PROFILE_DIR, exist_ok=True)
        with open(os.path.join(paths.PROFILE_DIR, "old.json"), "w", encoding="utf-8") as fh:
            json.dump({"values": {"tree_lost_s": 600, "rp": 1, "period": 45}}, fh)
        code, out = api.profile_post("old", {"action": "apply", "dry_run": True})
        self.assertEqual((code, out["skipped_node_keys"]), (200, ["rp", "tree_lost_s"]))
        self.assertEqual([p["key"] for p in out["plan"]], ["period"])
        with open(os.path.join(paths.PROFILE_DIR, "nodes.json"), "w", encoding="utf-8") as fh:
            json.dump({"values": {"rp": 1}}, fh)
        self.assertEqual(api.profile_post("nodes", {"action": "apply"})[1]["code"], "NODE_KEY")
        self.assertEqual(api.profile_post("x", {"values": {"rp": 1}})[1]["code"], "NODE_KEY")


if __name__ == "__main__":
    unittest.main()
