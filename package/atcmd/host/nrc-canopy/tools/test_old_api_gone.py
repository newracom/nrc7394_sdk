"""The old Canopy root's endpoints are gone: POST /api/cmd (signed CTRL), /api/nonce (the CTRL nonce), GET /api/fota and
POST /api/fota/upload|load|cmd|clear (the root's own Canopy FOTA session) answer 404 like any unknown path; the
endpoints that took their place (POST /api/send, /api/fota/job, /api/rootfw, GET /api/fw) still answer.

    python3 -m unittest discover tools
"""
import os
import shutil
import sys
import tempfile
import unittest

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, TOP)
sys.path.insert(0, os.path.join(TOP, "tools"))

from test_auth import Server  # noqa: E402

GONE = (("POST", "/api/cmd", {"cmd": 3, "mac": "02:00:00:00:00:01"}), ("POST", "/api/nonce", {"sync": True}),
        ("POST", "/api/nonce", {"nonce": 5}), ("GET", "/api/fota", None), ("POST", "/api/fota/upload", {}),
        ("POST", "/api/fota/load", {}), ("POST", "/api/fota/cmd", {"op": "status"}), ("POST", "/api/fota/clear", {}))


class GoneTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        self.s = Server(self.tmp, "none")

    def tearDown(self):
        self.s.close()
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_gone(self):
        for method, path, body in GONE:
            code, j, _ = self.s.req(method, path, body)
            self.assertEqual(code, 404, (method, path, j))
            self.assertEqual(j.get("error"), "not found", (method, path))

    def test_old_upload_not_an_upload(self):
        # an image upload of before (octet-stream): no upload path takes it any more (415, the JSON-only default)
        code, j, _ = self.s.req("POST", "/api/fota/upload", b"\x00" * 16,
                                headers={"Content-Type": "application/octet-stream", "X-Filename": "a.bin"})
        self.assertEqual((code, j.get("code")), (415, "CONTENT_TYPE"))

    def test_successors_answer(self):
        self.assertEqual(self.s.req("GET", "/api/fota/job")[0], 200)
        self.assertEqual(self.s.req("GET", "/api/rootfw")[0], 200)
        self.assertEqual(self.s.req("GET", "/api/fw")[0], 200)
        code, j, _ = self.s.req("POST", "/api/send", {"action": "ping", "targets": {"kind": "all"}, "dry_run": True})
        self.assertIn(code, (400, 501), j)          # no source: refused, but routed


if __name__ == "__main__":
    unittest.main()
