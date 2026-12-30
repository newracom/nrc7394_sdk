"""A recording read in place (GET /api/sessions/<name>?view=lines, the Log view's past sessions): a time range found
by a bisection, a text filter, pages (`next`), a name GET /api/sessions does not list refused.

    python3 -m unittest discover tools
"""
import json
import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import paths  # noqa: E402

T0 = 1793800000.0
N = 3000


class SessionLinesTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        os.makedirs(paths.SESSION_DIR, exist_ok=True)
        self.name = "20261112-100000.jsonl"
        with open(os.path.join(paths.SESSION_DIR, self.name), "w") as fh:
            for i in range(N):                    # one line a second; every 10th a ROOT_UP line
                raw = "+WSIOEVENT:\"ROOT_UP\",88:57:1D:F1:E1:76,%d" % i if i % 10 == 0 else "@C rep %05d" % i
                fh.write(json.dumps({"ts": T0 + i, "raw": raw}, separators=(",", ":")) + "\n")
            fh.write('{"ts": 17938')             # a torn last line (the recording being written)
        from canopy.api import Api
        from canopy.model import Canopy
        self.api = Api(Canopy(period=60.0, record=False), {"interface": {}, "root": {}})

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def get(self, **q):
        return self.api.session_lines(self.name, {k: [str(v)] for k, v in q.items()})

    def test_range_bisect_and_pages(self):
        code, r = self.get(**{"from": T0 + 1500, "to": T0 + 1519, "limit": 15})
        self.assertEqual(code, 200, r)
        self.assertEqual([x[0] for x in r["lines"]], [T0 + 1500 + i for i in range(15)])
        self.assertLess(r["scanned"], 200)                # found by a bisection, not read from the start
        self.assertEqual((r["first_ts"], r["last_ts"]), (T0, T0 + N - 1))
        code, r2 = self.get(**{"from": T0 + 1500, "to": T0 + 1519, "after": r["next"]})
        self.assertEqual([x[0] for x in r2["lines"]], [T0 + 1515 + i for i in range(5)])
        self.assertIsNone(r2["next"])                     # the range ended

    def test_text_filter_and_whole_file(self):
        code, r = self.get(q="root_up", limit=1000)
        self.assertEqual(code, 200)
        self.assertEqual(len(r["lines"]), N // 10)
        self.assertTrue(all("ROOT_UP" in x[1] for x in r["lines"]))
        self.assertIsNone(r["next"])
        code, r = self.get(limit=2000)
        self.assertEqual((len(r["lines"]), r["lines"][0][0]), (2000, T0))
        code, r = self.get(after=r["next"], limit=2000)
        self.assertEqual((len(r["lines"]), r["lines"][0][0]), (N - 2000, T0 + 2000))   # the torn line skipped

    def test_refused(self):
        self.assertEqual(self.api.session_lines("../etc/passwd", {})[0], 404)
        self.assertEqual(self.api.session_lines("nope.jsonl", {})[0], 404)
        self.assertEqual(self.get(limit=0)[0], 400)
        self.assertEqual(self.get(**{"from": "x"})[0], 400)


if __name__ == "__main__":
    unittest.main()
