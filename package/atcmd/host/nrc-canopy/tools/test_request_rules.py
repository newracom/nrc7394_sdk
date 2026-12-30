"""The rules every request passes before its route (canopy/httpd.py): Host names this Canopy (DNS rebinding), a write
comes from this origin (Origin / Sec-Fetch-Site, any login), carries JSON (an upload: its own types), its body is
capped (1 MiB, 16 KiB before a login, an upload's own cap) and a JSON body is an object.

    python3 -m unittest discover tools
"""
import json
import os
import shutil
import socket
import sys
import tempfile
import unittest
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from canopy import httpd  # noqa: E402
from test_auth import Server  # noqa: E402


class HostTest(unittest.TestCase):
    def test_allowed_hosts(self):
        names, any_ip, any_name = httpd.allowed_hosts("127.0.0.1", "canopy.lan, other.lan")
        self.assertFalse(any_ip or any_name)
        ok = lambda h: httpd.host_ok(h, names, any_ip, any_name)   # noqa: E731
        for h in ("127.0.0.1:8090", "localhost", "[::1]:8090", "canopy.lan:8090", "CANOPY.LAN.", "OTHER.lan",
                  socket.gethostname() + ":8090", None, ""):
            self.assertTrue(ok(h), h)
        for h in ("evil.example", "evil.example:8090", "192.168.1.50:8090", "127.0.0.1.evil.example"):
            self.assertFalse(ok(h), h)
        names, any_ip, any_name = httpd.allowed_hosts("0.0.0.0")
        self.assertTrue(any_ip)
        self.assertTrue(httpd.host_ok("192.168.1.50:8090", names, any_ip))
        self.assertTrue(httpd.host_ok("[fe80::1]:8090", names, any_ip))
        self.assertFalse(httpd.host_ok("rebind.evil.example:8090", names, any_ip))
        names, any_ip, any_name = httpd.allowed_hosts("192.168.1.50", "*")
        self.assertTrue(httpd.host_ok("anything", names, any_ip, any_name))

    def test_same_origin(self):
        so = httpd.same_origin
        self.assertIsNone(so({"Host": "pi:8090"}))
        self.assertIsNone(so({"Host": "pi:8090", "Origin": "http://pi:8090", "Sec-Fetch-Site": "same-origin"}))
        self.assertIsNone(so({"Host": "pi", "Origin": "http://pi:80"}))
        self.assertIsNone(so({"Host": "pi:8090", "Sec-Fetch-Site": "none"}))
        self.assertIsNotNone(so({"Host": "pi:8090", "Origin": "http://evil.example"}))
        self.assertIsNotNone(so({"Host": "pi:8090", "Origin": "http://pi:8080"}))       # another service on the Pi
        self.assertIsNotNone(so({"Host": "pi:8090", "Origin": "null"}))
        self.assertIsNotNone(so({"Host": "pi:8090", "Sec-Fetch-Site": "same-site"}))
        self.assertIsNotNone(so({"Host": "pi:8090", "Sec-Fetch-Site": "cross-site"}))

    def test_types_and_limits(self):
        self.assertEqual(httpd.body_types("POST", "/api/settings"), ("application/json",))
        self.assertIn("application/zip", httpd.body_types("POST", "/api/restore"))
        self.assertIn("image/svg+xml", httpd.body_types("PUT", "/api/floorplans/f/image"))
        self.assertNotIn("image/svg+xml", httpd.body_types("POST", "/api/floorplans/f"))
        self.assertIn("text/csv", httpd.body_types("POST", "/api/labels/import"))
        self.assertNotIn("text/plain", httpd.body_types("POST", "/api/whitelist"))
        self.assertEqual(httpd.body_limit("POST", "/api/auth/login"), httpd.PUBLIC_BODY_MAX)
        self.assertEqual(httpd.body_limit("POST", "/api/auth/setup"), httpd.PUBLIC_BODY_MAX)
        self.assertEqual(httpd.body_limit("POST", "/api/settings"), httpd.BODY_MAX)
        self.assertGreater(httpd.body_limit("PUT", "/api/fw/a.bin"), httpd.BODY_MAX)


class RulesHttpTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        self.s = Server(self.tmp, "none")

    def tearDown(self):
        self.s.close()
        shutil.rmtree(self.tmp, ignore_errors=True)

    def raw(self, method, path, data=None, headers=None):
        r = urllib.request.Request(self.s.base + path, data=data, method=method, headers=headers or {})
        try:
            with urllib.request.urlopen(r, timeout=10) as resp:
                return resp.status, json.loads(resp.read().decode() or "{}")
        except urllib.error.HTTPError as e:
            body = e.read().decode()
            try:
                return e.code, json.loads(body or "{}")
            except ValueError:
                return e.code, {"text": body}

    def test_host(self):
        st, j = self.raw("GET", "/api/state", headers={"Host": "rebind.evil.example:8090"})
        self.assertEqual((st, j["code"]), (403, "HOST"))
        st, j = self.raw("GET", "/", headers={"Host": "rebind.evil.example"})
        self.assertEqual(st, 403)
        self.assertEqual(self.raw("GET", "/api/auth", headers={"Host": "localhost"})[0], 200)

    def test_csrf_any_login(self):
        """mode none (no login at all): a write from another site's page is refused all the same."""
        body = json.dumps({"changes": {"period": 60}}).encode()
        for h in ({"Origin": "http://evil.example"}, {"Sec-Fetch-Site": "cross-site"}, {"Origin": "null"}):
            h = dict(h, **{"Content-Type": "application/json"})
            st, j = self.raw("POST", "/api/settings", body, h)
            self.assertEqual((st, j["code"]), (403, "CSRF"), h)
        st, j = self.raw("POST", "/api/settings", body, {"Content-Type": "application/json",
                                                        "Origin": self.s.base, "Sec-Fetch-Site": "same-origin"})
        self.assertEqual(st, 200, j)
        # the refusal is in the audit log
        code, a = self.s.api.audit_get({"action": ["settings"]})
        self.assertIn(403, [r["status"] for r in a["records"]])

    def test_content_type(self):
        body = json.dumps({"changes": {"period": 60}}).encode()
        for ct in (None, "application/x-www-form-urlencoded", "text/plain", "multipart/form-data; boundary=x"):
            h = {"Content-Type": ct} if ct else {}
            st, j = self.raw("POST", "/api/settings", body, h)
            self.assertEqual((st, j["code"]), (415, "CONTENT_TYPE"), ct)
        st, j = self.raw("DELETE", "/api/labels/02:00:00:00:00:01")
        self.assertEqual((st, j["code"]), (415, "CONTENT_TYPE"))
        st, j = self.raw("POST", "/api/settings", body, {"Content-Type": "application/json; charset=utf-8"})
        self.assertEqual(st, 200, j)
        # an upload's own type on its route only
        csv = b"mac,label\n02:00:00:00:00:01,a\n"
        self.assertEqual(self.raw("POST", "/api/labels/import?dry_run=1", csv, {"Content-Type": "text/csv"})[0], 200)
        self.assertEqual(self.raw("POST", "/api/settings", csv, {"Content-Type": "text/csv"})[0], 415)

    def test_json_object(self):
        for body in (b"[1, 2]", b"\"x\"", b"42", b"{not json", b"\xff\xfe"):
            st, j = self.raw("POST", "/api/settings", body, {"Content-Type": "application/json"})
            self.assertEqual((st, j["code"]), (400, "INVALID"), body)
        # an empty JSON write is {}
        st, j = self.raw("POST", "/api/disconnect", None, {"Content-Type": "application/json"})
        self.assertEqual(st, 200, j)

    def test_body_caps(self):
        big = b"{" + b" " * (httpd.BODY_MAX + 10) + b"}"
        st, j = self.raw("POST", "/api/settings", big, {"Content-Type": "application/json"})
        self.assertEqual((st, j["code"]), (413, "TOO_LARGE"))
        small = json.dumps({"user": "x", "password": "y" * (httpd.PUBLIC_BODY_MAX + 1)}).encode()
        st, j = self.raw("POST", "/api/auth/login", small, {"Content-Type": "application/json"})
        self.assertEqual((st, j["code"]), (413, "TOO_LARGE"))
        st, j = self.raw("POST", "/api/settings", b"{}", {"Content-Type": "application/json", "Content-Length": "-1"})
        self.assertEqual(st, 400)


if __name__ == "__main__":
    unittest.main()
