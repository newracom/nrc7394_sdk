"""The Log view's consoles and the log as a file (canopy/console.py, api.py console / logport_post / log_export).

- POST /api/console: a line that resets / reconfigures the root or reboots / cleans a node needs confirm true (409
  CONFIRM_REQUIRED + the reason otherwise); urc_s: the root's lines after the reply (a node's +WSIONODE comes after
  the OK) without the reply and without the poller's table rows
- POST /api/logport: one line to the root's debug UART (the log port), its output until quiet
- GET /api/log/export: the console stream as text; GET /api/sessions/<file>: only a listed recording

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
from canopy import console  # noqa: E402

NODE = ('+WSIONODE:"88:57:1D:F1:E0:F2",1,"8A:57:1D:F1:E0:F0",-50,0,90,30720,7,"4",1,3,16,"1.3.7-rc1.c72-62f79d8",'
        '0,0,0,0,0,0,0,3')


class DangerTest(unittest.TestCase):
    def test_at(self):
        for line in ("ATZ", "AT&F", "AT+WSOFTAP=0", 'AT+WSOFTAP=918.0@4,"x"', "AT+WSIO=0", "AT+WDEAUTH=aa",
                     "AT+WCOUNTRY=\"KR\"", "AT+UART=921600", 'AT+CANOPYNCTRL="88:57:1D:F1:E0:F2",1',
                     'AT+CANOPYNCTRL="88:57:1D:F1:E0:F2", 2'):
            self.assertIsNotNone(console.danger(line, "at"), line)
        for line in ("AT", "AT+WSIO?", "AT+WSIOTREE?", 'AT+WSIOTREE="88:57:1D:F1:E0:F2"',
                     'AT+CANOPYNCTRL="88:57:1D:F1:E0:F2",3,7', "AT+WSOFTAP?", "AT+WCOUNTRY?"):
            self.assertIsNone(console.danger(line, "at"), line)

    def test_cli(self):
        for line in ("reboot", "fc clear", "wsio cfg set report_period_s 30", "canopy nctrl aa reboot", "nvs erase"):
            self.assertIsNotNone(console.danger(line, "cli"), line)
        for line in ("wsio tree", "wsio cfg", "show sysconfig", "canopy stats"):
            self.assertIsNone(console.danger(line, "cli"), line)

    def test_nctrl_unquoted_mac(self):
        """The firmware takes the MAC unquoted too (atcmd_wsio.c _atcmd_wsio_parse_mac())."""
        for line in ("AT+CANOPYNCTRL=88:57:1D:F1:E0:F2,1", "AT+CANOPYNCTRL=88:57:1D:F1:E0:F2,2,1",
                     "at+canopynctrl=88:57:1d:f1:e0:f2 , 2"):
            self.assertIsNotNone(console.danger(line, "at"), line)
        for line in ("AT+CANOPYNCTRL=88:57:1D:F1:E0:F2,3,7", "AT+WSIOTREE=88:57:1D:F1:E0:F2"):
            self.assertIsNone(console.danger(line, "at"), line)

    def test_at_line_in_cli_dialect(self):
        """A sample root's console (cli dialect) runs a typed AT line's console twin (cli.py send(): AT+CANOPYNCTRL
        -> `canopy nctrl <mac> reboot|clean`): the AT rules hold there too."""
        for line in ('AT+CANOPYNCTRL="88:57:1D:F1:E0:F2",1', "AT+CANOPYNCTRL=88:57:1D:F1:E0:F2,2,1",
                     'at+canopynctrl="88:57:1d:f1:e0:f2",2'):
            self.assertIsNotNone(console.danger(line, "cli"), line)
        for line in ('AT+CANOPYNCTRL="88:57:1D:F1:E0:F2",3,7', 'AT+WSIOTREE="88:57:1D:F1:E0:F2"', "AT",
                     "AT+WSIO?"):
            self.assertIsNone(console.danger(line, "cli"), line)


class ConsoleApiTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.model import Canopy
        from canopy.api import Api
        self.c = Canopy(period=60.0, record=False)
        self.api = Api(self.c)

    def tearDown(self):
        self.c.source = None
        shutil.rmtree(self.tmp, ignore_errors=True)

    def at_source(self):
        from canopy.adapters.at_common import AtAdapterBase
        from canopy.adapters.base import Result
        c = self

        class Ad(AtAdapterBase):
            name = "at_uart"

            def __init__(self):
                super().__init__(c.c, {})
                self.sent = []

            def send(self, cmd, timeout=3.0):
                self.sent.append(cmd)
                # the reply, then (after the OK) a node's answer and a poller's table row
                c.c.ingest("OK", src=self)

                def later():
                    time.sleep(0.1)
                    c.c.ingest(NODE, src=self)
                    c.c.ingest('+WSIOTREE:"88:57:1D:F1:E0:F2",1,"8A:57:1D:F1:E0:F0",100,-50,0', src=self)
                threading.Thread(target=later, daemon=True).start()
                return Result(True, [], cmd=cmd, end="ok", elapsed=0.01)
        ad = Ad()
        self.c.source = ad
        return ad

    def test_confirm(self):
        ad = self.at_source()
        code, r = self.api.console({"line": "ATZ"})
        self.assertEqual((code, r["code"]), (409, "CONFIRM_REQUIRED"))
        self.assertIn("resets", r["reason"])
        self.assertEqual(ad.sent, [])
        code, r = self.api.console({"line": "ATZ", "confirm": True})
        self.assertEqual(code, 200)
        self.assertTrue(r["confirmed"])
        self.assertEqual(ad.sent, ["ATZ"])

    def test_urcs(self):
        self.at_source()
        code, r = self.api.console({"line": 'AT+WSIOTREE="88:57:1D:F1:E0:F2"', "urc_s": 0.5})
        self.assertEqual(code, 200)
        lines = [u["line"] for u in r["urcs"]]
        self.assertEqual(lines, [NODE])                 # not the OK, not the poller's table row
        code, r = self.api.console({"line": "AT+WSIO?"})
        self.assertNotIn("urcs", r)

    def test_log_export_and_sessions(self):
        self.c.ingest("hello root")
        text, name = self.api.log_export({})
        self.assertIn("hello root", text)
        self.assertTrue(name.startswith("canopy-log-") and name.endswith(".txt"))
        text, _ = self.api.log_export({"since": [str(time.time() + 10)]})
        self.assertEqual(text, "")
        # wsio-console's line carries its date and time: one stamp, not two (bench 11-10); a time only: the date added
        t0 = time.time() + 20
        self.c.ingest("2026-11-10 07:38:20.333 [EVT ] target booted (reason 0x5)", ts=t0)
        self.c.ingest("07:38:21.000 [AT  ] OK", ts=t0 + 1)
        lines = self.api.log_export({"since": [str(t0 - 1)]})[0].splitlines()
        self.assertEqual(lines[0], "2026-11-10 07:38:20.333 [EVT ] target booted (reason 0x5)")
        self.assertRegex(lines[1], r"^\d{4}-\d\d-\d\d 07:38:21\.000 \[AT  \] OK$")
        first = [x for x in self.api.log_export({})[0].splitlines() if x.endswith("hello root")][0]
        self.assertRegex(first, r"^\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3} hello root$")     # Canopy's stamp
        os.makedirs(paths.SESSION_DIR, exist_ok=True)
        with open(os.path.join(paths.SESSION_DIR, "s1.jsonl"), "w") as f:
            f.write("{}\n")
        self.assertTrue(self.api.session_path("s1.jsonl").endswith("s1.jsonl"))
        self.assertIsNone(self.api.session_path("../x"))
        self.assertIsNone(self.api.session_path("nope.jsonl"))

    def test_logport(self):
        from canopy.adapters.logport import LogPortReader

        class Ser(object):
            def __init__(self, lp):
                self.lp = lp

            def write(self, data):
                line = data.decode().strip()

                def answer():
                    time.sleep(0.05)
                    for x in (line, "Free heap 31000", "OK"):        # its echo, then the output
                        self.lp._got(x)
                threading.Thread(target=answer, daemon=True).start()

            def flush(self):
                pass

        class Src(object):
            pass
        lp = LogPortReader(self.c, "/dev/ttyUSB9", 115200, "at_spi")
        lp.ser = Ser(lp)
        src = Src()
        src.logport = lp
        self.c.source = src
        code, r = self.api.logport_post({"line": "show heap"})
        self.assertEqual(code, 200)
        self.assertEqual(r["lines"], ["Free heap 31000", "OK"])
        code, r = self.api.logport_post({"line": "reboot"})
        self.assertEqual((code, r["code"]), (409, "CONFIRM_REQUIRED"))
        src.logport = None
        self.assertEqual(self.api.logport_post({"line": "x"})[0], 409)


if __name__ == "__main__":
    unittest.main()
