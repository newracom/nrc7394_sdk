"""P6: optional login (canopy/auth.py) and the audit log (canopy/audit.py) over HTTP: mode none as before, the first
admin, cookies / Basic / Bearer, roles (viewer, operator, admin) and their 401 / 403 codes, the last admin, password
changes ending other sessions, failed-login limit, a foreign Origin; every change audited with secrets masked, dry
runs and reads not, filters, pages, CSV, the 12-month / size caps.

    python3 -m unittest discover tools
"""
import base64
import json
import os
import shutil
import sys
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import paths  # noqa: E402
from canopy import auth as A  # noqa: E402


class NeedTest(unittest.TestCase):
    def test_table(self):
        n = A.need
        self.assertIsNone(n("GET", "/api/auth"))
        self.assertIsNone(n("POST", "/api/auth/login"))
        self.assertEqual(n("GET", "/api/state"), "viewer")
        self.assertEqual(n("GET", "/api/audit"), "admin")
        self.assertEqual(n("GET", "/api/backup"), "admin")
        self.assertEqual(n("POST", "/api/planner"), "viewer")
        self.assertEqual(n("POST", "/api/send"), "operator")
        self.assertEqual(n("POST", "/api/send", lambda: {"action": "reboot", "targets": "all"}), "operator")
        self.assertEqual(n("POST", "/api/send", lambda: {"action": "raw", "hex": "0502", "dry_run": True}), "admin")
        self.assertEqual(n("POST", "/api/send", lambda: {"cancel": True}), "operator")
        self.assertEqual(n("POST", "/api/labels/02:00:00:00:00:01"), "operator")
        self.assertEqual(n("POST", "/api/labels/import"), "admin")
        self.assertEqual(n("POST", "/api/settings", lambda: {"changes": {"period": 60}, "dry_run": True}), "operator")
        self.assertEqual(n("POST", "/api/settings", lambda: {"changes": {"period": 60}}), "admin")
        self.assertEqual(n("POST", "/api/settings", lambda: {"period": 60, "dry_run": True}), "admin")
        self.assertEqual(n("POST", "/api/profiles/x", lambda: {"action": "apply", "dry_run": True}), "operator")
        self.assertEqual(n("POST", "/api/profiles/x", lambda: {"action": "save", "dry_run": True}), "admin")
        self.assertEqual(n("POST", "/api/node/02:00:00:00:00:01/parent", lambda: {"dry_run": 1}), "operator")
        for p in ("/api/root/start", "/api/fota/job", "/api/console", "/api/connect", "/api/fw", "/api/restore",
                  "/api/alerts/rules", "/api/users/x", "/api/whitelist"):
            self.assertEqual(n("POST", p, lambda: {"dry_run": True}), "admin", p)
        self.assertEqual(n("DELETE", "/api/fw/a.bin"), "admin")
        self.assertEqual(n("DELETE", "/api/snapshots/a"), "operator")


class Server(object):
    def __init__(self, tmp, mode, audit=None):
        paths.configure(tmp)
        from http.server import ThreadingHTTPServer
        from canopy.api import Api
        from canopy.httpd import make_handler
        from canopy.model import Canopy

        class Args(object):
            verbose = False
            theme = "dark"
        self.c = Canopy(period=15.0, record=False)
        self.api = Api(self.c, {"auth": {"mode": mode}, "audit": audit or {}})
        self.srv = ThreadingHTTPServer(("127.0.0.1", 0), make_handler(self.c, Args(), self.api))
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        self.base = "http://127.0.0.1:%d" % self.srv.server_address[1]

    def close(self):
        self.srv.shutdown()
        self.srv.server_close()

    def req(self, method, path, body=None, headers=None, cookie=None, basic=None, raw=False):
        h = dict(headers or {})
        data = None
        if body is not None:
            data = json.dumps(body).encode() if not isinstance(body, bytes) else body
        if method != "GET":
            h.setdefault("Content-Type", "application/json")      # every write: JSON (a cross-site form is not)
        if cookie:
            h["Cookie"] = "canopy_session=" + cookie
        if basic:
            h["Authorization"] = "Basic " + base64.b64encode(("%s:%s" % basic).encode()).decode()
        r = urllib.request.Request(self.base + path, data=data, method=method, headers=h)
        try:
            with urllib.request.urlopen(r, timeout=10) as resp:
                d = resp.read()
                return resp.status, (d if raw else json.loads(d.decode() or "{}")), dict(resp.headers)
        except urllib.error.HTTPError as e:
            d = e.read()
            return e.code, (d if raw else json.loads(d.decode() or "{}")), dict(e.headers)


def session_of(headers):
    sc = headers.get("Set-Cookie") or ""
    return sc.split(";")[0].split("=", 1)[1] if sc.startswith("canopy_session=") else None


class AuthHttpTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")

    def tearDown(self):
        self.s.close()
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_mode_none(self):
        self.s = Server(self.tmp, "none")
        st, j, _ = self.s.req("GET", "/api/auth")
        self.assertEqual((st, j["mode"], j["role"], j["setup"]), (200, "none", "admin", False))
        st, j, _ = self.s.req("POST", "/api/settings", {"changes": {"period": 120}})
        self.assertEqual(st, 200)
        st, j, _ = self.s.req("GET", "/api/audit")
        self.assertEqual(j["records"][0]["action"], "settings.apply")
        self.assertIsNone(j["records"][0]["user"])

    def test_basic_roles(self):
        s = self.s = Server(self.tmp, "basic")
        st, j, h = s.req("GET", "/api/state", headers={"X-Canopy-UI": "1"})
        self.assertEqual((st, j["code"]), (401, "UNAUTHORIZED"))
        self.assertNotIn("WWW-Authenticate", h)
        st, j, h = s.req("GET", "/api/state")
        self.assertEqual(st, 401)
        self.assertIn("Basic", h["WWW-Authenticate"])
        st, j, _ = s.req("GET", "/api/auth")
        self.assertTrue(j["setup"])
        st, j, _ = s.req("POST", "/api/auth/setup", {"password": "short"})
        self.assertEqual((st, j["code"]), (400, "INVALID"))
        st, j, h = s.req("POST", "/api/auth/setup", {"password": "admin-pass-1"})
        self.assertEqual((st, j["user"], j["role"]), (200, "admin", "admin"))
        self.assertIn("HttpOnly", h["Set-Cookie"])
        self.assertIn("SameSite=Lax", h["Set-Cookie"])
        adm = session_of(h)
        st, j, _ = s.req("POST", "/api/auth/setup", {"password": "admin-pass-2"})
        self.assertEqual((st, j["code"]), (409, "EXISTS"))
        st, j, _ = s.req("GET", "/api/state", cookie=adm)
        self.assertEqual(st, 200)
        for name, role in (("vic", "viewer"), ("oli", "operator")):
            st, j, _ = s.req("POST", "/api/users/" + name, {"role": role, "password": name + "-pass-1"}, cookie=adm)
            self.assertEqual((st, j["result"]), (200, "created"))
        st, j, _ = s.req("GET", "/api/users", cookie=adm)
        self.assertEqual([u["name"] for u in j["users"]], ["admin", "oli", "vic"])
        self.assertNotIn("hash", json.dumps(j))
        # viewer: reads, the Planner; no sends
        st, j, _ = s.req("GET", "/api/state", basic=("vic", "vic-pass-1"))
        self.assertEqual(st, 200)
        st, j, _ = s.req("POST", "/api/planner", {"nodes": 5}, basic=("vic", "vic-pass-1"))
        self.assertEqual(st, 200)
        st, j, _ = s.req("POST", "/api/send", {"action": "ping"}, basic=("vic", "vic-pass-1"))
        self.assertEqual((st, j["code"], j["need"]), (403, "FORBIDDEN", "operator"))
        st, j, _ = s.req("GET", "/api/audit", basic=("vic", "vic-pass-1"))
        self.assertEqual((st, j["code"]), (403, "FORBIDDEN"))
        # operator: the settings preview, not the apply
        st, j, h = s.req("POST", "/api/auth/login", {"user": "oli", "password": "oli-pass-1"})
        op = session_of(h)
        self.assertEqual((st, j["role"]), (200, "operator"))
        st, j, _ = s.req("POST", "/api/settings", {"changes": {"period": 120}, "dry_run": True}, cookie=op)
        self.assertEqual((st, j["dry_run"]), (200, True))
        st, j, _ = s.req("POST", "/api/settings", {"changes": {"period": 120}}, cookie=op)
        self.assertEqual((st, j["code"]), (403, "FORBIDDEN"))
        # a raw frame is an admin's (a preview too); the other sends an operator's
        st, j, _ = s.req("POST", "/api/send", {"action": "raw", "hex": "0502000100", "targets": "all", "dry_run": True}, cookie=op)
        self.assertEqual((st, j["code"], j["need"]), (403, "FORBIDDEN", "admin"))
        st, j, _ = s.req("POST", "/api/send", {"action": "ping", "targets": "all", "dry_run": True}, cookie=op)
        self.assertNotEqual(st, 403)
        st, j, _ = s.req("POST", "/api/settings", {"changes": {"period": 120}}, cookie=adm)
        self.assertEqual(st, 200)
        # a token
        st, j, _ = s.req("POST", "/api/users/oli", {"token": "new", "note": "site proxy"}, cookie=adm)
        tok = j["token"]
        self.assertTrue(tok.startswith("cnp_"))
        st, j, _ = s.req("GET", "/api/auth", headers={"Authorization": "Bearer " + tok})
        self.assertEqual((j["user"], j["role"], j["via"]), ("oli", "operator", "token"))
        st, j, _ = s.req("GET", "/api/users", cookie=adm)
        tid = [u for u in j["users"] if u["name"] == "oli"][0]["tokens"][0]["id"]
        s.req("POST", "/api/users/oli", {"revoke": tid}, cookie=adm)
        st, j, _ = s.req("GET", "/api/state", headers={"Authorization": "Bearer " + tok, "X-Canopy-UI": "1"})
        self.assertEqual(st, 401)
        # a role change follows into the session
        s.req("POST", "/api/users/oli", {"role": "viewer"}, cookie=adm)
        st, j, _ = s.req("GET", "/api/auth", cookie=op)
        self.assertEqual(j["role"], "viewer")
        # the last admin stays; nobody removes themselves
        st, j, _ = s.req("POST", "/api/users/admin", {"role": "viewer"}, cookie=adm)
        self.assertEqual((st, j["code"]), (409, "LAST_ADMIN"))
        st, j, _ = s.req("DELETE", "/api/users/admin", cookie=adm)
        self.assertEqual((st, j["code"]), (400, "INVALID"))
        st, j, _ = s.req("DELETE", "/api/users/vic", cookie=adm)
        self.assertEqual(st, 200)
        st, j, _ = s.req("GET", "/api/state", basic=("vic", "vic-pass-1"), headers={"X-Canopy-UI": "1"})
        self.assertEqual(st, 401)
        # a cookie write from another site
        st, j, _ = s.req("POST", "/api/settings", {"changes": {"period": 60}}, cookie=adm,
                         headers={"Origin": "http://evil.example"})
        self.assertEqual((st, j["code"]), (403, "CSRF"))
        # the own password: the other sessions end, this one stays
        st, j, h = s.req("POST", "/api/auth/login", {"user": "admin", "password": "admin-pass-1"})
        other = session_of(h)
        st, j, _ = s.req("POST", "/api/auth/password", {"old": "wrong-pass", "new": "admin-pass-2"}, cookie=adm)
        self.assertEqual(st, 401)
        st, j, _ = s.req("POST", "/api/auth/password", {"old": "admin-pass-1", "new": "admin-pass-2"}, cookie=adm)
        self.assertEqual(st, 200)
        self.assertEqual(s.req("GET", "/api/state", cookie=adm)[0], 200)
        self.assertEqual(s.req("GET", "/api/state", cookie=other, headers={"X-Canopy-UI": "1"})[0], 401)
        # logout
        st, j, h = s.req("POST", "/api/auth/logout", cookie=adm)
        self.assertIn("Max-Age=0", h["Set-Cookie"])
        self.assertEqual(s.req("GET", "/api/state", cookie=adm, headers={"X-Canopy-UI": "1"})[0], 401)
        # the audit: who did what; secrets masked; the dry run and the reads not written
        st, j, h = s.req("POST", "/api/auth/login", {"user": "admin", "password": "admin-pass-2"})
        adm = session_of(h)
        st, j, _ = s.req("GET", "/api/audit?limit=500", cookie=adm)
        acts = [(r["action"], r["user"], r["status"]) for r in j["records"]]
        self.assertIn(("settings.apply", "admin", 200), acts)
        self.assertIn(("settings.apply", "oli", 403), acts)
        self.assertIn(("send", "vic", 403), acts)
        self.assertIn(("auth.setup", "admin", 200), acts)
        self.assertIn(("user.delete", "admin", 200), acts)
        self.assertNotIn("planner", json.dumps(acts))
        self.assertEqual(sum(1 for a in acts if a[0] == "settings.apply" and a[1] == "oli"), 1)   # not the dry run
        pw = [r for r in j["records"] if r["action"] == "auth.password" and r["status"] == 200][0]
        self.assertNotIn("admin-pass", pw["summary"])
        self.assertIn("****", pw["summary"])
        st, j, _ = s.req("GET", "/api/audit?user=oli&action=settings", cookie=adm)
        self.assertEqual([r["status"] for r in j["records"]], [403])
        st, j, _ = s.req("GET", "/api/audit?limit=2", cookie=adm)
        self.assertEqual((len(j["records"]), j["next"]), (2, 2))
        st, j2, _ = s.req("GET", "/api/audit?limit=2&cursor=2", cookie=adm)
        self.assertNotEqual(j["records"][0], j2["records"][0])
        st, body, h = s.req("GET", "/api/audit?format=csv&action=user", cookie=adm, raw=True)
        self.assertTrue(body.startswith(b"\xef\xbb\xbftime,user,ip,action"))
        self.assertIn(b"user.delete", body)

    def test_failed_logins(self):
        s = self.s = Server(self.tmp, "basic")
        s.api.auth.users.set("admin", "admin", "admin-pass-1")
        for _ in range(A.FAIL_MAX):
            st, j, _ = s.req("POST", "/api/auth/login", {"user": "admin", "password": "nope-nope"})
            self.assertEqual((st, j["code"]), (401, "UNAUTHORIZED"))
        st, j, _ = s.req("POST", "/api/auth/login", {"user": "admin", "password": "admin-pass-1"})
        self.assertEqual((st, j["code"]), (429, "RATE_LIMITED"))
        st, j, _ = s.req("GET", "/api/audit", basic=("admin", "admin-pass-1"), headers={"X-Canopy-UI": "1"})
        self.assertEqual(st, 401)                         # Basic is held back too while locked
        s.api.auth.fails.clear()
        st, j, _ = s.req("GET", "/api/audit?action=auth.login", basic=("admin", "admin-pass-1"))
        self.assertEqual([r["status"] for r in j["records"]][:2], [429, 401])


class SetupTokenTest(unittest.TestCase):
    """The first admin: from this machine as before; from another host only with the journal's one-time token; two
    setups at once make one admin."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")

    def tearDown(self):
        self.s.close()
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_remote_needs_token(self):
        from unittest import mock
        s = self.s = Server(self.tmp, "basic")
        tok = s.api.auth.setup_token()
        self.assertTrue(tok)
        self.assertTrue(A.is_local("127.0.0.1") and A.is_local("::1") and A.is_local("::ffff:127.0.0.1"))
        self.assertFalse(A.is_local("192.168.1.20") or A.is_local(None) or A.is_local("x"))
        with mock.patch("canopy.auth.is_local", return_value=False):
            st, j, _ = s.req("GET", "/api/auth")
            self.assertTrue(j["setup"] and j["setup_token"])
            st, j, _ = s.req("POST", "/api/auth/setup", {"password": "admin-pass-1"})
            self.assertEqual((st, j["code"]), (403, "SETUP_TOKEN"))
            st, j, _ = s.req("POST", "/api/auth/setup", {"password": "admin-pass-1", "token": "wrong"})
            self.assertEqual((st, j["code"]), (403, "SETUP_TOKEN"))
            self.assertEqual(s.api.auth.users.count(), 0)
            st, j, _ = s.req("POST", "/api/auth/setup", {"password": "admin-pass-1", "token": tok})
            self.assertEqual((st, j["role"]), (200, "admin"))
        self.assertIsNone(s.api.auth.setup_token())          # used: gone
        st, j, _ = s.req("POST", "/api/auth/setup", {"password": "admin-pass-2"})
        self.assertEqual((st, j["code"]), (409, "EXISTS"))
        st, j, _ = s.req("GET", "/api/audit?action=auth.setup", basic=("admin", "admin-pass-1"))
        self.assertTrue(all(tok not in r["summary"] for r in j["records"]))

    def test_one_admin_of_two_setups(self):
        s = self.s = Server(self.tmp, "basic")
        out = []

        def go(name):
            try:
                s.api.auth.users.create_first(name, name + "-pass-1")
                out.append(name)
            except A.AuthError as e:
                out.append(e.code)
        th = [threading.Thread(target=go, args=("adm%d" % i,)) for i in range(6)]
        for t in th:
            t.start()
        for t in th:
            t.join()
        self.assertEqual(out.count("EXISTS"), 5)
        self.assertEqual(s.api.auth.users.count(), 1)


class AuditFileTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_caps_and_mask(self):
        from canopy import audit
        a = audit.AuditLog(None, keep_months=12, max_mb=1)
        os.makedirs(a.dir)
        lt = time.localtime()
        months = []
        y, m = lt.tm_year, lt.tm_mon
        for _ in range(14):
            months.append("%04d%02d" % (y, m))
            m -= 1
            if m == 0:
                y, m = y - 1, 12
        for ym in months[1:]:
            with open(os.path.join(a.dir, ym + ".jsonl"), "w") as f:
                f.write("x" * 100 + "\n")
        a.record("u", "1.2.3.4", "root.start", None, audit.summarize({"password": "p4ss", "ssid": "x", "bcast_passes": 2,
                                                                       "changes": {"psk": "abc", "period": 5}}), 200)
        names = sorted(n for n in os.listdir(a.dir))
        self.assertEqual(len(names), 12)                  # this month + the 11 before it
        self.assertEqual(names[-1], months[0] + ".jsonl")
        r = a.query()["records"][0]
        self.assertIn('"password":"****"', r["summary"])
        self.assertIn('"psk":"****"', r["summary"])
        self.assertIn('"bcast_passes":2', r["summary"])
        # the size cap: the oldest months go, never the current one
        for ym in months[1:4]:
            with open(os.path.join(a.dir, ym + ".jsonl"), "w") as f:
                f.write("y" * (600 * 1024) + "\n")
        a.prune()
        left = sorted(os.listdir(a.dir))
        self.assertIn(months[0] + ".jsonl", left)
        self.assertLessEqual(sum(os.path.getsize(os.path.join(a.dir, n)) for n in left), 1024 * 1024)

    def test_action_of(self):
        from canopy.audit import action_of
        self.assertEqual(action_of("POST", "/api/root/start", {}), ("root.start", None))
        self.assertIsNone(action_of("POST", "/api/root/start", {"dry_run": True}))
        self.assertIsNone(action_of("GET", "/api/state"))
        self.assertEqual(action_of("GET", "/api/backup"), ("backup.download", None))
        self.assertEqual(action_of("DELETE", "/api/labels/02%3A00", {}), ("label.delete", "02:00"))
        self.assertEqual(action_of("POST", "/api/fota/job", {"action": "abort"}), ("fota.job.abort", None))
        self.assertEqual(action_of("PUT", "/api/floorplans/f1/image", {}), ("floor.image", "f1"))
        self.assertIsNone(action_of("POST", "/api/planner", {"nodes": 3}))


if __name__ == "__main__":
    unittest.main()
