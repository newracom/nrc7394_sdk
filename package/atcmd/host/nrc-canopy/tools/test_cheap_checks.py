"""Small input checks: GET /api/audit from / to outside 0..2^31-1 is 400, not a 500 from localtime().

    python3 -m unittest discover tools
"""
import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import paths  # noqa: E402


class AuditRangeTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.api import Api
        from canopy.model import Canopy
        self.api = Api(Canopy(period=15.0, record=False))
        self.api.audit.record("u", "1.2.3.4", "label.set", "m", "", 200)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_extremes(self):
        for q in ({"from": ["1e20"]}, {"to": ["-5"]}, {"from": ["1e300"], "to": ["1e301"]}, {"to": ["inf"]},
                  {"from": ["nan"]}):
            code, j = self.api.audit_get(q)
            self.assertEqual((code, j["code"]), (400, "INVALID"), q)
            code, j = self.api.audit_csv(q)
            self.assertEqual((code, j["code"]), (400, "INVALID"), q)
        code, j = self.api.audit_get({"from": ["0"], "to": [str(2 ** 31 - 1)]})
        self.assertEqual((code, len(j["records"])), (200, 1))


if __name__ == "__main__":
    unittest.main()
