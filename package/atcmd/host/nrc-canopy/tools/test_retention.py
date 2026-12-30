"""The keep times and caps set from the UI (canopy/retention.py, POST /api/data/retention): validated, saved in
data_dir/retention.json over the config's values, in force at once (the keepers and a clean-up pass), kept over a
restart, back to the config's value with null; admin only; audited.

    python3 -m unittest discover tools
"""
import json
import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import audit, auth, paths, retention  # noqa: E402


class RetentionTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        self.conf = {"record": {"keep_days": "7", "max_mb": "100", "min_free_mb": "200"},
                     "history": {"days": "14", "max_mb": "200"}, "audit": {"keep_months": "12", "max_mb": "50"}}

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def api(self):
        from canopy.api import Api
        from canopy.model import Canopy
        return Api(Canopy(period=60.0, record=False), {"interface": {}, "root": {}, **json.loads(json.dumps(self.conf))})

    @staticmethod
    def saved():
        with open(retention.path()) as fh:
            return json.load(fh)

    def fields(self, d):
        return {f["key"]: f for f in d["retention"]["fields"]}

    def test_set_apply_restart_reset(self):
        api = self.api()
        f = self.fields(api.data_usage()[1])
        self.assertEqual((f["record.keep_days"]["conf"], f["record.keep_days"]["saved"], f["record.keep_days"]["value"]),
                         (7, None, 7))
        self.assertEqual(f["history.max_mb"]["value"], 200)
        # an old audit month and an old history day: gone on the clean-up the change makes
        os.makedirs(api.audit.dir, exist_ok=True)
        old = os.path.join(api.audit.dir, "200001.jsonl")
        with open(old, "w") as fh:
            fh.write("{}\n")
        code, out = api.retention_post({"values": {"record.keep_days": 3, "history.days": 2, "audit.keep_months": 1,
                                                   "audit.max_mb": "5", "record.min_free_mb": 0}})
        self.assertEqual((code, out["applied"]), (200, True), out)
        self.assertEqual((api.keeper.keep_days, api.keeper.min_free_mb, api.hist.days, api.audit.keep_months),
                         (3.0, 0.0, 2, 1))
        self.assertEqual(api.audit.max_bytes, 5 * 1024 * 1024)
        self.assertFalse(os.path.exists(old))
        self.assertEqual(self.saved(),
                         {"record.keep_days": 3, "record.min_free_mb": 0, "history.days": 2, "audit.keep_months": 1,
                          "audit.max_mb": 5})
        self.assertEqual(self.fields(out)["record.keep_days"]["value"], 3)
        # a restart: the saved values over the config's
        api2 = self.api()
        self.assertEqual((api2.keeper.keep_days, api2.hist.days, api2.audit.keep_months), (3.0, 2, 1))
        self.assertEqual(self.fields(api2.data_usage()[1])["record.keep_days"]["conf"], 7)
        # null: back to the config's value
        code, out = api2.retention_post({"values": {"record.keep_days": None}})
        self.assertEqual((code, api2.keeper.keep_days), (200, 7.0))
        self.assertNotIn("record.keep_days", self.saved())

    def test_invalid(self):
        api = self.api()
        code, out = api.retention_post({"values": {"record.keep_days": -1, "history.days": 1.5, "audit.max_mb": "x",
                                                   "nope": 3}})
        self.assertEqual((code, out["code"]), (400, "INVALID"))
        self.assertEqual(set(out["errors"]), {"record.keep_days", "history.days", "audit.max_mb", "nope"})
        self.assertEqual(api.retention_post({"values": {}})[0], 400)
        self.assertFalse(os.path.exists(retention.path()))         # nothing saved
        code, out = api.retention_post({"values": {"history.days": 30}, "dry_run": True})
        self.assertEqual((code, api.hist.days), (200, 14))          # a preview changes nothing
        self.assertFalse(os.path.exists(retention.path()))

    def test_damaged_file_and_admin_audit(self):
        with open(retention.path(), "w") as fh:
            fh.write("{not json")
        api = self.api()
        self.assertEqual(api.keeper.keep_days, 7.0)                  # set aside, the config's values
        self.assertEqual(auth.need("POST", "/api/data/retention", lambda: {}), "admin")
        self.assertEqual(audit.action_of("POST", "/api/data/retention", {"values": {"history.days": 30}}),
                         ("data.retention", "history.days=30"))
        self.assertIsNone(audit.action_of("POST", "/api/data/retention", {"values": {"history.days": 30},
                                                                          "dry_run": True}))


if __name__ == "__main__":
    unittest.main()
