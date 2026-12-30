"""A line the ATCMD root cut at its 128 B message buffer (B2 / B3 / B4, field 11-06..08).

The root's ATCMD_MSG_LEN_MAX (128) turns the LF of a line of 125 characters into a NUL: "...\\r\\0", then the next
line at once. A hop-2 node's +WSIONODE answer is that long (its path), so its answer never parsed - the control's
ACK missing (R test), the node poll's "heard" stuck at 202 (P test), the FOTA census short. Canopy now splits at a
lone CR and a NUL too (adapters/wsio_app.split_at_line, at_uart, at_spi); a control without its answer is checked
with a plain node info (control.verify_verdict).

    python3 -m unittest discover tools
"""
import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import paths  # noqa: E402

# 125 characters: a hop-2 node's answer, then a hop-1 node's
A = ('+WSIONODE:"88:57:1D:F1:E0:F1",2,"8A:57:1D:F1:E0:F0",-61,1,3600,41984,7,"3.17",1,12,16,"1.3.7-rc1.c72-62f79d8",'
     '0,0,0,0,0,0,0,3')
B = ('+WSIONODE:"88:57:1D:F1:E0:F2",1,"8A:57:1D:F1:E0:F0",-50,0,90,30720,7,"4",1,3,16,"1.3.7-rc1.c72-62f79d8",'
     '0,0,0,0,0,0,0,3')
MA, MB = "88:57:1d:f1:e0:f1", "88:57:1d:f1:e0:f2"


class LineCutTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.model import Canopy
        self.c = Canopy(period=60.0, record=False)

    def tearDown(self):
        self.c.source = None
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_the_line_is_125(self):
        self.assertEqual(len(A), 125)

    def test_split(self):
        from canopy.adapters.wsio_app import split_at_line
        self.assertEqual(split_at_line(A + "\r\0" + B + "\r"), [A, B])
        self.assertEqual(split_at_line((A + "\r\0" + B).encode()), [A.encode(), B.encode()])
        self.assertEqual(split_at_line(A + "\0" + B), [A, B])
        self.assertEqual(split_at_line("OK\r"), ["OK"])

    def test_at_uart(self):
        from canopy.adapters.at_uart import AtUartAdapter
        ad = AtUartAdapter(self.c, {"port": "/dev/null"})
        self.c.source = ad
        rest = ad._feed((A + "\r\0" + B + "\r\nOK\r\n").encode())
        self.assertEqual(rest, b"")
        self.assertIn(MA, self.c.nodes)
        self.assertIn(MB, self.c.nodes)
        self.assertEqual(self.c.nodes[MA].report.get("fw"), "1.3.7-rc1.c72-62f79d8")

    def test_at_spi(self):
        from canopy.adapters.at_spi import AtSpiAdapter
        ad = AtSpiAdapter(self.c, {})
        self.c.source = ad
        # a console line carrying both (a console that printed the root's message as it came)
        ad._line("12:00:00.000 [AT  ] " + A + "\r\0" + B)
        self.assertIn(MA, self.c.nodes)
        self.assertIn(MB, self.c.nodes)

    def test_caps_cut_short(self):
        from canopy.adapters.wsio_app import parse_wsionode
        rep = parse_wsionode(A[:-1] + "x")           # its last field cut / run into something
        self.assertIsNotNone(rep)
        self.assertIsNone(rep["canopy"])
        self.assertEqual(rep["fw"], "1.3.7-rc1.c72-62f79d8")

    def test_fw_cut_short(self):
        from canopy.adapters.wsio_app import parse_wsionode
        whole = A[:A.index('",0,') + 1]              # 13 fields: a root without the Canopy module ends at the id
        rep = parse_wsionode(whole)
        self.assertEqual(rep["fw"], "1.3.7-rc1.c72-62f79d8")
        self.assertEqual(rep["boots"], 12)
        for cut in (whole[:-1], whole[:-6], whole + "+WSIONODE:", whole[:-1] + "OK"):
            rep = parse_wsionode(cut)                 # cut inside "<fw>, or run into the next line
            self.assertIsNotNone(rep, cut)
            self.assertEqual(rep["ext"], 1)
            self.assertNotIn("fw", rep, cut)
            self.assertNotIn("boots", rep, cut)


class VerifyVerdictTest(unittest.TestCase):
    def test_reboot(self):
        from canopy.control import verify_verdict
        t = 1000.0
        self.assertEqual(verify_verdict(1, 0, t, 12, None, now=t + 40)["status"], "no_ack")
        v = verify_verdict(1, 0, t, 12, {"boots": 13, "up": 30}, now=t + 40)
        self.assertEqual((v["status"], v["ack"]), ("ok", False))
        self.assertIn("boots 12 -> 13", v["detail"])
        v = verify_verdict(2, 0, t, None, {"boots": None, "up": 25}, now=t + 40)     # boots not known before
        self.assertEqual(v["status"], "ok")
        v = verify_verdict(1, 0, t, 12, {"boots": 12, "up": 3600}, now=t + 40)     # it did not reboot
        self.assertEqual(v["status"], "no_ack")

    def test_mcs(self):
        from canopy.control import verify_verdict
        self.assertEqual(verify_verdict(3, 2, 0.0, None, {"mcs_cfg": 2})["status"], "ok")
        self.assertEqual(verify_verdict(3, 2, 0.0, None, {"mcs_cfg": 255})["status"], "no_ack")

    def test_verifiable(self):
        from canopy.control import Control
        from canopy.protocol import SDK_CTRL_CLEAN_F_NOREBOOT
        self.assertTrue(Control._verifiable(1, 0))
        self.assertTrue(Control._verifiable(2, 0))
        self.assertFalse(Control._verifiable(2, SDK_CTRL_CLEAN_F_NOREBOOT))
        self.assertTrue(Control._verifiable(3, 4))


if __name__ == "__main__":
    unittest.main()
