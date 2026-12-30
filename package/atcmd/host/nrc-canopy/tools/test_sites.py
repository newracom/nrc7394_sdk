"""P6: several roots (canopy/sites.py): sites from the config and from the UI, the summary of a remote Canopy (cached,
a dead one answered, not raised), requests passed through to it with its token (its login decides there, this one's
role here), what is not passed on, the audit on both sides.

    python3 -m unittest discover tools
"""
import json
import os
import shutil
import socket
import sys
import tempfile
import threading
import unittest
import urllib.error
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import paths  # noqa: E402

M1 = "02:ca:10:00:00:01"


def serve(c, api):
    from http.server import ThreadingHTTPServer
    from canopy.httpd import make_handler

    class Args(object):
        verbose = False
        theme = "dark"
    srv = ThreadingHTTPServer(("127.0.0.1", 0), make_handler(c, Args(), api))
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, "http://127.0.0.1:%d" % srv.server_address[1]


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


class SitesTest(unittest.TestCase):
    def setUp(self):
        from canopy.api import Api
        from canopy.model import Canopy
        # the remote root's Canopy: login on, a token for an operator
        self.rtmp = tempfile.mkdtemp(prefix="canopy-remote-")
        paths.configure(self.rtmp)
        self.rc = Canopy(period=15.0, record=False)
        self.rapi = Api(self.rc, {"auth": {"mode": "basic"}})
        self.rapi.auth.users.set("admin", "admin", "admin-pass-1")
        self.rapi.auth.users.set("proxy", "operator", "proxy-pass-1")
        self.tok, _ = self.rapi.auth.users.new_token("proxy", "site")
        self.rsrv, self.rbase = serve(self.rc, self.rapi)
        # this Canopy: login on too, one site from the config, a dead one
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        self.c = Canopy(period=15.0, record=False)
        self.api = Api(self.c, {"auth": {"mode": "basic"},
                                "sites": {"east": "%s %s" % (self.rbase, self.tok), "bad name!": "x"}})
        self.api.auth.users.set("admin", "admin", "local-pass-1")
        self.api.auth.users.set("vic", "viewer", "viewer-pass-1")
        self.srv, self.base = serve(self.c, self.api)

    def tearDown(self):
        for s in (self.srv, self.rsrv):
            s.shutdown()
            s.server_close()
        shutil.rmtree(self.tmp, ignore_errors=True)
        shutil.rmtree(self.rtmp, ignore_errors=True)

    def req(self, method, path, body=None, user=("admin", "local-pass-1")):
        import base64
        h = {"X-Canopy-UI": "1", "Authorization": "Basic " + base64.b64encode(("%s:%s" % user).encode()).decode()}
        data = None
        if body is not None:
            data = json.dumps(body).encode()
        if method != "GET":
            h["Content-Type"] = "application/json"
        r = urllib.request.Request(self.base + path, data=data, method=method, headers=h)
        try:
            with urllib.request.urlopen(r, timeout=15) as resp:
                return resp.status, json.loads(resp.read().decode() or "{}")
        except urllib.error.HTTPError as e:
            return e.code, json.loads(e.read().decode() or "{}")

    def test_list_and_ui_sites(self):
        st, j = self.req("GET", "/api/sites")
        self.assertEqual([(s["name"], s["from"]) for s in j["sites"]], [("local", "local"), ("east", "config")])
        self.assertEqual(j["bad_config"], ["bad name!"])
        self.assertNotIn(self.tok, json.dumps(j))
        st, j = self.req("POST", "/api/sites/dead", {"url": "http://127.0.0.1:%d" % free_port(), "token": "a:b",
                                                     "note": "spare"})
        self.assertEqual((st, j["result"], j["site"]["token_set"]), (200, "created", True))
        st, j = self.req("POST", "/api/sites/dead", {"token": "****", "note": "kept"})          # the token stays
        self.assertEqual(self.api.sites.get("dead")["token"], "a:b")
        for bad in ({"url": "ftp://x"}, {"url": "http://h:1/path"}):
            st, j = self.req("POST", "/api/sites/x2", bad)
            self.assertEqual((st, j["code"]), (400, "INVALID"))
        self.assertEqual(self.req("POST", "/api/sites/local", {"url": "http://h"})[1]["code"], "INVALID")
        self.assertEqual(self.req("DELETE", "/api/sites/east")[1]["code"], "INVALID")         # config: read-only
        self.assertEqual(self.req("POST", "/api/sites/x3", {"url": "http://h"}, user=("vic", "viewer-pass-1"))[0], 403)
        with open(os.path.join(self.tmp, "sites.json")) as f:
            self.assertIn('"dead"', f.read())
        st, j = self.req("GET", "/api/sites/dead/summary")
        self.assertEqual((st, j["ok"], j["code"]), (200, False, "SITE_DOWN"))
        self.assertEqual(self.req("DELETE", "/api/sites/dead")[0], 200)
        self.assertEqual(self.req("GET", "/api/sites/dead/summary")[1]["code"], "NOT_FOUND")

    def test_summary_and_proxy(self):
        self.rapi.label_post(M1, {"label": "far-1"})
        st, j = self.req("GET", "/api/sites/east/summary", user=("vic", "viewer-pass-1"))
        self.assertEqual((st, j["ok"], j["cached"]), (200, True, False))
        for k in ("connected", "online", "stale", "gone", "unread", "fota"):
            self.assertIn(k, j)
        self.assertEqual(j["fota"]["state"], "idle")
        self.assertTrue(self.req("GET", "/api/sites/east/summary")[1]["cached"])
        self.assertFalse(self.req("GET", "/api/sites/east/summary?refresh=1")[1]["cached"])
        st, j = self.req("GET", "/api/sites/local/summary")
        self.assertEqual((st, j["name"], j["ok"]), (200, "local", True))
        # passed through: a read, a write under the remote's token (operator there)
        st, j = self.req("GET", "/api/sites/east/api/labels")
        self.assertEqual(j["labels"][M1]["label"], "far-1")
        st, j = self.req("POST", "/api/sites/east/api/labels/" + M1, {"label": "renamed"})
        self.assertEqual(st, 200)
        self.assertEqual(self.rc.labels.get(M1)["label"], "renamed")
        st, j = self.req("POST", "/api/sites/east/api/root/start", {})                        # admin there: refused
        self.assertEqual((st, j["code"]), (403, "FORBIDDEN"))
        st, j = self.req("POST", "/api/sites/east/api/labels/" + M1, {"label": "x"}, user=("vic", "viewer-pass-1"))
        self.assertEqual((st, j["code"], j["need"]), (403, "FORBIDDEN", "operator"))         # viewer here
        st, j = self.req("GET", "/api/sites/east/api/auth")
        self.assertEqual((st, j["code"]), (400, "INVALID"))                                   # not passed on
        st, j = self.req("GET", "/api/sites/nope/api/state")
        self.assertEqual((st, j["code"]), (404, "NOT_FOUND"))
        # the audit: here with the site, there with the token's user
        acts = [(r["action"], r["user"], r["status"]) for r in self.api.audit.query()["records"]]
        self.assertIn(("site:east:label.set", "admin", 200), acts)
        self.assertIn(("site:east:root.start", "admin", 403), acts)
        racts = [(r["action"], r["user"], r["status"]) for r in self.rapi.audit.query()["records"]]
        self.assertIn(("label.set", "proxy", 200), racts)

    def raw_get(self, path):
        import base64
        h = {"Authorization": "Basic " + base64.b64encode(b"admin:local-pass-1").decode()}
        r = urllib.request.Request(self.base + path, headers=h)
        try:
            with urllib.request.urlopen(r, timeout=15) as resp:
                return resp.status, dict(resp.headers), resp.read()
        except urllib.error.HTTPError as e:
            return e.code, dict(e.headers), e.read()

    def test_proxy_answer_headers(self):
        """A site's answer: never sniffed, this Canopy's CSP (the site's dropped), HTML and other types the UI does
        not read only as a download."""
        answers = {"/api/a": ("text/html", b"<script>alert(1)</script>"), "/api/b": ("application/json", b"{}"),
                   "/api/c": ("image/svg+xml", b"<svg/>"), "/api/d": ("application/javascript", b"x()"),
                   "/api/e": ("text/csv", b"a,b\n")}

        def fake(method, url, headers, body, timeout):
            ct, data = answers[url[len(self.rbase):]]
            return 200, {"Content-Type": ct, "Content-Security-Policy": "script-src *",
                         "Content-Disposition": "inline"}, data
        self.api.sites.fetch = fake
        for p, (ct, _) in answers.items():
            st, h, data = self.raw_get("/api/sites/east" + p)
            self.assertEqual((st, h["X-Content-Type-Options"]), (200, "nosniff"), p)
            self.assertNotIn("script-src *", h["Content-Security-Policy"])
            self.assertIn("default-src 'none'", h["Content-Security-Policy"])
            if ct in ("text/html", "application/javascript"):
                self.assertEqual(h["Content-Disposition"], "attachment", p)
                self.assertIn("sandbox", h["Content-Security-Policy"])

    def test_proxy_no_redirect_and_size_cap(self):
        from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
        from canopy import sites as sites_mod
        seen = []

        class H(BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def do_GET(self):
                seen.append((self.path, self.headers.get("Authorization")))
                if self.path.startswith("/api/redir"):
                    self.send_response(302)
                    self.send_header("Location", "http://127.0.0.1:%d/api/elsewhere" % self.server.server_address[1])
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                    return
                body = b"x" * 5000
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
        srv = ThreadingHTTPServer(("127.0.0.1", 0), H)
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        try:
            self.api.sites.set("other", {"url": "http://127.0.0.1:%d" % srv.server_address[1], "token": "tok"})
            st, h, data = self.raw_get("/api/sites/other/api/redir")
            self.assertEqual((st, json.loads(data.decode())["code"]), (502, "SITE_DOWN"))
            self.assertEqual([p for p, _ in seen], ["/api/redir"])                    # not followed
            old = sites_mod.MAX_RESPONSE
            sites_mod.MAX_RESPONSE = 1000
            try:
                st, h, data = self.raw_get("/api/sites/other/api/big")
                self.assertEqual((st, json.loads(data.decode())["code"]), (502, "TOO_LARGE"))
            finally:
                sites_mod.MAX_RESPONSE = old
        finally:
            srv.shutdown()
            srv.server_close()


if __name__ == "__main__":
    unittest.main()
