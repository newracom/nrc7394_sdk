"""Several roots (sites) from one UI: every other root's Pi runs its own Canopy, this one lists them and proxies.

    [sites]                       in the config: name = URL [token]           (read-only in the UI)
    data_dir/sites.json           registered in the UI (admin): {"sites": {name: {url, token, note}}}

The token is what the remote Canopy asks for: empty ([auth] mode = none there), an API token of a user there (sent
as Authorization: Bearer) or user:password (HTTP Basic). GET /api/sites/<name>/summary: the remote's /api/state and
/api/fota/job folded to a few numbers, kept SUMMARY_TTL_S, each asked with a SUMMARY_TIMEOUT_S timeout (a failure is
the answer, not an error). /api/sites/<name>/api/<path>: the request passed to the remote's /api/<path> as is, the
answer passed back - the UI points every view there while a site is picked (S.site).

Two adapters on this Pi (two roots on one Canopy) are not what this is: run a Canopy per root.
"""
import base64
import json
import os
import re
import threading
import time
import urllib.error
import urllib.request
from urllib.parse import urlparse

from . import paths

NAME_RE = re.compile(r"^[A-Za-z0-9_][A-Za-z0-9_.-]{0,31}$")
RESERVED = ("local",)
SUMMARY_TTL_S = 30.0
SUMMARY_TIMEOUT_S = 3.0
PROXY_TIMEOUT_S = 40.0           # /api/events long-polls wait up to 30 s
MAX_BODY = 64 * 1024 * 1024
MAX_RESPONSE = 16 * 1024 * 1024  # a site's answer passed back (or summarised) at most this long
MASK = "****"
# a proxied request may not reach these on the remote (its own login, its own sites: no loops)
NOT_PROXIED = re.compile(r"^/api/(auth|sites)(/|$)")
# a site's own CSP is not passed back: httpd.py sets this Canopy's own on every proxied answer
PASS_HEADERS = ("Content-Type", "Content-Disposition")


class _NoRedirect(urllib.request.HTTPRedirectHandler):
    """A site's redirect is not followed (the token would go with it to wherever it points)."""

    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


_OPENER = urllib.request.build_opener(_NoRedirect)


class SiteError(Exception):
    def __init__(self, code, text, status=400):
        Exception.__init__(self, text)
        self.code = code
        self.status = status


def check_url(url):
    u = urlparse(str(url or "").strip())
    if u.scheme not in ("http", "https") or not u.netloc or u.query or u.fragment or u.path not in ("", "/"):
        raise SiteError("INVALID", "url: http(s)://host[:port] of the other Canopy, nothing after it")
    return "%s://%s" % (u.scheme, u.netloc)


def auth_header(token):
    token = str(token or "").strip()
    if not token:
        return None
    if ":" in token:
        return "Basic " + base64.b64encode(token.encode("utf-8")).decode("ascii")
    return "Bearer " + token


def summarize(state, job=None):
    """A remote /api/state (and /api/fota/job) -> the site card's numbers."""
    sm = state.get("summary") or {}
    counts = sm.get("counts") or {}
    src = state.get("source") or {}
    evc = state.get("events_center") or {}
    out = {"connected": bool(src.get("connected")), "adapter": src.get("adapter") or src.get("type"),
           "total": counts.get("total"), "online": counts.get("online", 0), "stale": counts.get("stale", 0),
           "gone": counts.get("disconnected", 0), "unreported": counts.get("unreported", 0),
           "max_hop": sm.get("max_hop"), "unread": evc.get("unread"), "top": evc.get("top"),
           "root_bssid": state.get("root_bssid"), "fota": None}
    if isinstance(job, dict):
        out["fota"] = {"state": job.get("state"), "step": job.get("step"), "id": job.get("id"),
                       "complete": job.get("complete"), "running": bool(job.get("running"))}
    return out


class Sites(object):
    def __init__(self, config=None, path=None):
        """config: [sites] of the config file, {name: "URL [token]"}."""
        self.path = path or os.path.join(paths.DATA_DIR, "sites.json")
        self.lock = threading.Lock()
        self.cfg = {}
        self.bad_config = []
        for name, v in (config or {}).items():
            parts = str(v or "").split()
            try:
                if not NAME_RE.match(name) or name in RESERVED or not parts:
                    raise SiteError("INVALID", "name")
                self.cfg[name] = {"url": check_url(parts[0]), "token": parts[1] if len(parts) > 1 else "",
                                  "note": "", "from": "config"}
            except SiteError:
                self.bad_config.append(name)
        self.ui = {}
        self.writable = True
        self.reload()
        self.cache = {}                  # name -> (ts, summary)
        self.fetch = self._fetch         # tests: fn(method, url, headers, body, timeout) -> (status, headers, bytes)

    def reload(self):
        raw, w = paths.load_json_guarded(self.path, dict)
        ui = {}
        for name, s in ((raw or {}).get("sites") or {}).items():
            if NAME_RE.match(name or "") and name not in RESERVED and isinstance(s, dict):
                try:
                    ui[name] = {"url": check_url(s.get("url")), "token": str(s.get("token") or ""),
                                "note": str(s.get("note") or "")[:200], "from": "ui"}
                except SiteError:
                    continue
        with self.lock:
            self.ui, self.writable = ui, w

    def _save(self):
        if not self.writable:
            raise OSError("%s is damaged and could not be set aside: not overwriting it" % self.path)
        paths.write_json(self.path, {"sites": {n: {k: s[k] for k in ("url", "token", "note")}
                                               for n, s in sorted(self.ui.items())}})
        try:
            os.chmod(self.path, 0o600)
        except OSError:
            pass

    def all(self):
        with self.lock:
            d = dict(self.ui)
            d.update(self.cfg)               # the config wins over a UI entry of the same name
            return d

    def get(self, name):
        s = self.all().get(name)
        if s is None:
            raise SiteError("NOT_FOUND", "no site %s" % name, 404)
        return s

    def list(self):
        return [{"name": n, "url": s["url"], "from": s["from"], "token_set": bool(s["token"]), "note": s["note"]}
                for n, s in sorted(self.all().items())]

    def set(self, name, b):
        if not NAME_RE.match(name or "") or name in RESERVED:
            raise SiteError("INVALID", "name: 1..32 of A-Z a-z 0-9 _ . -, not 'local'")
        if name in self.cfg:
            raise SiteError("INVALID", "%s comes from the config file: change it there" % name)
        with self.lock:
            cur = self.ui.get(name)
            url = check_url(b.get("url") if b.get("url") not in (None, "") or cur is None else cur["url"])
            tok = b.get("token")
            tok = (cur or {}).get("token", "") if tok in (None, MASK) else str(tok)
            note = str(b.get("note") if b.get("note") is not None else (cur or {}).get("note", ""))[:200]
            old = cur
            self.ui[name] = {"url": url, "token": tok, "note": note, "from": "ui"}
            try:
                self._save()
            except OSError:
                if old is None:
                    del self.ui[name]
                else:
                    self.ui[name] = old
                raise
            self.cache.pop(name, None)
        return {"name": name, "url": url, "from": "ui", "token_set": bool(tok), "note": note}, (
            "created" if old is None else "updated")

    def delete(self, name):
        if name in self.cfg:
            raise SiteError("INVALID", "%s comes from the config file: remove it there" % name)
        with self.lock:
            if name not in self.ui:
                raise SiteError("NOT_FOUND", "no site %s" % name, 404)
            old = self.ui.pop(name)
            try:
                self._save()
            except OSError:
                self.ui[name] = old
                raise
            self.cache.pop(name, None)

    # -- talking to a remote Canopy ----------------------------------------------------------------------------
    @staticmethod
    def _read(r, url):
        data = r.read(MAX_RESPONSE + 1)
        if len(data) > MAX_RESPONSE:
            raise SiteError("TOO_LARGE", "%s: the answer is over %d MiB" % (url, MAX_RESPONSE // 1048576), 502)
        return data

    @staticmethod
    def _fetch(method, url, headers, body, timeout):
        """-> (status, headers, at most MAX_RESPONSE bytes); a redirect is refused (SiteError SITE_DOWN)."""
        req = urllib.request.Request(url, data=body, method=method, headers=headers)
        try:
            with _OPENER.open(req, timeout=timeout) as r:
                return r.status, dict(r.headers), Sites._read(r, url)
        except urllib.error.HTTPError as e:
            if 300 <= e.code < 400:
                e.close()
                raise SiteError("SITE_DOWN", "%s answered a redirect (%d to %s): not followed" % (
                    url, e.code, e.headers.get("Location")), 502)
            try:
                return e.code, dict(e.headers), Sites._read(e, url)
            finally:
                e.close()

    def _headers(self, s, extra=None):
        h = {"X-Canopy-UI": "1", "User-Agent": "Canopy-site-proxy"}
        a = auth_header(s["token"])
        if a:
            h["Authorization"] = a
        h.update(extra or {})
        return h

    def summary(self, name, refresh=False):
        s = self.get(name)
        now = time.time()
        with self.lock:
            c = self.cache.get(name)
        if c and not refresh and now - c[0] < SUMMARY_TTL_S:
            return dict(c[1], cached=True, age_s=round(now - c[0], 1))
        out = {"name": name, "url": s["url"], "ok": False, "ts": now}
        t0 = time.time()
        try:
            st, _, body = self.fetch("GET", s["url"] + "/api/state", self._headers(s), None, SUMMARY_TIMEOUT_S)
            if st != 200:
                code = None
                try:
                    code = json.loads(body.decode("utf-8")).get("code")
                except (ValueError, UnicodeDecodeError, AttributeError):
                    pass
                out.update(error="HTTP %d" % st, code=code or "SITE_DOWN", status=st)
            else:
                state = json.loads(body.decode("utf-8"))
                job = None
                try:
                    st2, _, b2 = self.fetch("GET", s["url"] + "/api/fota/job", self._headers(s), None, SUMMARY_TIMEOUT_S)
                    job = json.loads(b2.decode("utf-8")) if st2 == 200 else None
                except (OSError, ValueError, UnicodeDecodeError, SiteError):
                    job = None
                out.update(summarize(state, job), ok=True)
        except SiteError as e:
            out.update(error=str(e), code=e.code)
        except (OSError, ValueError, UnicodeDecodeError) as e:
            out.update(error=str(getattr(e, "reason", None) or e), code="SITE_DOWN")
        out["ms"] = int((time.time() - t0) * 1000)
        with self.lock:
            self.cache[name] = (now, out)
        return dict(out, cached=False, age_s=0.0)

    def proxy(self, name, method, path_qs, headers, body):
        """-> (status, {header: value}, bytes). SiteError for an unknown site or a path that is not passed on."""
        s = self.get(name)
        path = path_qs.split("?", 1)[0]
        if not path.startswith("/api/") or NOT_PROXIED.match(path):
            raise SiteError("INVALID", "%s is not passed to a site (its own login and sites stay there)" % path)
        h = self._headers(s, {k: headers[k] for k in ("Content-Type", "X-Filename") if headers.get(k)})
        try:
            st, rh, data = self.fetch(method, s["url"] + path_qs, h, body if method in ("POST", "PUT") else None,
                                      PROXY_TIMEOUT_S)
        except (OSError, ValueError) as e:
            raise SiteError("SITE_DOWN", "%s (%s): %s" % (name, s["url"], getattr(e, "reason", None) or e), 502)
        low = {k.lower(): v for k, v in rh.items()}
        return st, {k: low[k.lower()] for k in PASS_HEADERS if low.get(k.lower())}, data
