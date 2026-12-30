"""A Root FOTA (canopy/rootfw.py) locks every other action on the root: the operator's requests answer 409 BUSY_FOTA
and send nothing, the pollers stay off, from its start to its end (the reboot and the confirm included); the link's
own upkeep (settings put back at a ROOT_UP, the SoftAP auto-start) waits only while the session holds the link.

    python3 -m unittest discover tools
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from test_fota_job import Base, mac  # noqa: E402


class RootFwBusyTest(Base):
    def setUp(self):
        super().setUp()
        self.ad = self.connect_at()
        self.ad.sent.clear()
        self.c.rootfw_busy = True

    def tearDown(self):
        self.c.rootfw_busy = False
        self.c.fota_job_link = False
        super().tearDown()

    def busy(self, res):
        code, out = res
        self.assertEqual((code, out.get("code")), (409, "BUSY_FOTA"), out)
        self.assertIn("Root FOTA", out.get("error") or "")

    def test_operator_requests_refused(self):
        a = self.api
        self.busy(a.console({"line": "AT+WSIOTREE?"}))
        self.busy(a.console({"line": "AT+WRATECTRL=0", "confirm": True}))
        self.busy(a.send_post({"action": "ping", "targets": [mac(1)]}))
        self.busy(a.poll_post({"now": True}))
        self.busy(a.node_ping(mac(1), {"count": 1}))
        self.busy(a.node_neighbors(mac(1)))
        self.busy(a.root("restart", {}))
        self.busy(a.fota_job_post({"action": "start", "fw": "t.bin", "backend": "wsio", "targets": "all"}))
        self.busy(a.connect({"adapter": "at_uart", "port": "/dev/null"}))
        self.busy(a.disconnect())
        self.busy(a.root_settings_post({"changes": {"mcs": 4}}))      # a setting sent to the root now
        code, out = a.root_settings_post({"changes": {"ssid": "t2"}})  # kept for the next start: no command
        self.assertEqual((code, out["commands"]), (200, []), out)
        self.assertIs(self.c.source, self.ad)                         # still the same link
        self.assertEqual(self.ad.sent, [])                            # nothing reached the root

    def test_pollers_off_upkeep_waits_only_for_the_transfer(self):
        self.assertFalse(self.ad._pollable())
        self.assertEqual(self.c.link_busy(), self.c.ROOTFW_BUSY)
        # the reboot and confirm: the link's own upkeep goes on, the operator still waits
        self.assertIsNone(self.c.link_busy(operator=False))
        # the transfer (the session holds the link): the upkeep waits too
        self.c.fota_job_link = True
        self.assertEqual(self.c.link_busy(operator=False), self.c.ROOTFW_BUSY)
        self.c.rootfw_busy = False
        self.assertIn("FOTA chain job", self.c.link_busy())
        self.c.fota_job_link = False
        self.assertIsNone(self.c.link_busy())
        self.assertTrue(self.ad._pollable())

    def test_connection_tells(self):
        code, out = self.api.get_connection()
        self.assertTrue(out["rootfw_busy"])
        self.assertEqual(out["busy"], self.c.ROOTFW_BUSY)
        self.c.rootfw_busy = False
        out = self.api.get_connection()[1]
        self.assertFalse(out["rootfw_busy"])
        self.assertIsNone(out["busy"])

    def test_dry_runs_still_answer(self):
        code, out = self.api.root("restart", {"dry_run": True})
        self.assertNotEqual(out.get("code"), "BUSY_FOTA", out)
        self.assertEqual(self.ad.sent, [])


if __name__ == "__main__":
    unittest.main()
