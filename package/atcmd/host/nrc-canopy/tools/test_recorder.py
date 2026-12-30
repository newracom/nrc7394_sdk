"""P6: the session recordings' upkeep (canopy/recorder.py): days and size caps (never the current file, a rollover
when it alone is over half the cap), the recording stopped under the free-space floor and started again above it,
with the event center's storage events; GET /api/sessions carries the status.

    python3 -m unittest discover tools
"""
import os
import shutil
import sys
import tempfile
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import paths  # noqa: E402

MB = 1024 * 1024


class RecorderTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.model import Canopy
        from canopy.evcenter import EventCenter
        from canopy import recorder
        self.rec = recorder
        self.c = Canopy(period=15.0, record=True)
        self.evc = EventCenter(self.c)
        os.makedirs(paths.SESSION_DIR, exist_ok=True)

    def tearDown(self):
        self.c.set_recording(False)
        shutil.rmtree(self.tmp, ignore_errors=True)

    def old(self, name, size, age_days):
        p = os.path.join(paths.SESSION_DIR, name)
        with open(p, "wb") as f:
            f.write(b"x" * size)
        t = time.time() - age_days * 86400
        os.utime(p, (t, t))
        return p

    def names(self):
        return sorted(os.listdir(paths.SESSION_DIR))

    def test_days_and_size(self):
        k = self.rec.SessionKeeper(self.c, self.evc, keep_days=7, max_mb=1)
        cur = os.path.basename(self.c.session_path)
        self.old("20260101-000000.jsonl", 100, 30)                 # too old
        self.old("20260102-000000.jsonl", 400 * 1024, 3)           # over the 1 MB cap together with the next
        self.old("20260103-000000.jsonl", 400 * 1024, 2)
        self.old("20260104-000000.jsonl", 400 * 1024, 1)
        self.old("notes.txt", 10, 30)                              # not a recording: left alone
        r = k.cleanup()
        self.assertEqual(r["removed"], ["20260101-000000.jsonl", "20260102-000000.jsonl"])
        self.assertEqual(self.names(), sorted(["20260103-000000.jsonl", "20260104-000000.jsonl", "notes.txt", cur]))
        # the current file is never removed, even when it is the oldest
        os.utime(self.c.session_path, (time.time() - 40 * 86400,) * 2)
        k.cleanup()
        self.assertIn(cur, self.names())

    def test_rollover(self):
        k = self.rec.SessionKeeper(self.c, self.evc, keep_days=7, max_mb=1)
        first = self.c.session_path
        self.c.ingest("plain line " + "y" * (600 * 1024))          # the current file alone over half the cap
        k.cleanup()
        self.assertNotEqual(self.c.session_path, first)
        self.assertTrue(os.path.isfile(first))                     # kept until it is old or over the cap
        self.c.ingest("next line")
        with open(self.c.session_path, encoding="utf-8") as f:
            self.assertIn("next line", f.read())

    def test_low_space(self):
        free = [500.0]
        k = self.rec.SessionKeeper(self.c, self.evc, min_free_mb=200)
        k.free_fn = lambda: free[0]
        k.check_space()
        self.assertTrue(self.c.session_fh)
        free[0] = 150.0
        k.check_space()
        self.assertIsNone(self.c.session_fh)
        self.assertEqual(k.status()["stopped"]["reason"], "low_space")
        ev = self.evc.query()["events"][0]
        self.assertEqual((ev["kind"], ev["severity"], ev["params"]["state"]), ("storage", "warning", "stopped"))
        self.c.ingest("not written")
        free[0] = 220.0                                             # under the floor + slack: still stopped
        k.check_space()
        self.assertIsNone(self.c.session_fh)
        free[0] = 260.0
        k.check_space()
        self.assertTrue(self.c.session_fh)
        self.assertIsNone(k.status()["stopped"])
        ev = self.evc.query()["events"][0]
        self.assertEqual((ev["kind"], ev["severity"], ev["params"]["state"]), ("storage", "info", "resumed"))

    def test_disabled_and_api(self):
        from canopy.api import Api
        from canopy.model import Canopy
        c2 = Canopy(period=15.0, record=False)
        api = Api(c2, {"record": {"keep_days": "3", "max_mb": "50"}})
        code, j = api.sessions_get()
        self.assertEqual((code, j["record"]["enabled"], j["record"]["keep_days"], j["record"]["max_mb"]),
                         (200, False, 3.0, 50.0))
        api.keeper.free_fn = lambda: 1.0
        api.keeper.check_space()                                    # off: nothing to stop, no event
        self.assertIsNone(api.keeper.stopped)
        code, j = Api(self.c).sessions_get()
        self.assertEqual((j["record"]["enabled"], j["record"]["recording"]), (True, True))
        self.assertIn(j["current"], j["sessions"])


if __name__ == "__main__":
    unittest.main()
