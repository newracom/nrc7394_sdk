"""The root's start for a root up since before this Canopy started (GET /api/connection runtime): the last ROOT_UP an
earlier run kept in the history (root_up_from "history"); none after a root failure, none once this run saw the
root reset, the source's own ROOT_UP first.

    python3 -m unittest discover tools
"""
import json
import os
import shutil
import sys
import tempfile
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import paths  # noqa: E402


class RootUpHistoryTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        os.makedirs(paths.HISTORY_DIR, exist_ok=True)
        self.t0 = time.time() - 3 * 3600

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def history(self, *recs):
        day = time.strftime("%Y%m%d", time.localtime(self.t0))
        with open(os.path.join(paths.HISTORY_DIR, day + ".jsonl"), "w") as fh:
            fh.write(json.dumps({"k": "key", "ts": self.t0 - 60, "why": "start", "nodes": {}}) + "\n")
            for kind, dt in recs:
                fh.write(json.dumps({"k": "e", "ts": self.t0 + dt, "kind": kind, "sev": "info", "text": kind,
                                     "p": {"mac": "88:57:1d:f1:e1:76"}}) + "\n")

    def runtime(self, root=None):
        from canopy.api import Api
        from canopy.model import Canopy
        api = Api(Canopy(period=60.0, record=False), {"interface": {}, "root": {}})
        info = {"connected": True, "since": time.time() - 60, "root": root or {"wsio_on": 1, "ap_up": True}}
        return api.runtime(None, info, True)

    def test_from_history(self):
        self.history(("root_up", 0), ("reboot", 100), ("root_up", 600))
        rt = self.runtime()
        self.assertEqual((round(rt["root_up"], 3), rt["root_up_from"], rt["root_up_restored"]),
                         (round(self.t0 + 600, 3), "history", None))

    def test_not_after_a_failure_or_a_reset_seen(self):
        self.history(("root_up", 0), ("root_down", 300))
        self.assertIsNone(self.runtime()["root_up"])
        self.history(("root_up", 0))
        self.assertIsNone(self.runtime({"state": "boot"})["root_up"])            # this run saw it reset

    def test_seen_first(self):
        self.history(("root_up", 0))
        now = time.time()
        rt = self.runtime({"state": "up", "up_ts": now, "up_restored": True})
        self.assertEqual((rt["root_up"], rt["root_up_from"], rt["root_up_restored"]), (now, "seen", True))

    def test_none_kept(self):
        rt = self.runtime()
        self.assertEqual((rt["root_up"], rt["root_up_from"]), (None, None))


if __name__ == "__main__":
    unittest.main()
