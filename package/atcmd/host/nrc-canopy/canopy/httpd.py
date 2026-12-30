"""HTTP: the static UI and the JSON API.

Before a request reaches its route (docs/api.md "Request rules"): its Host must name this Canopy (DNS rebinding), a
write (any method but GET) must come from this origin (Origin / Sec-Fetch-Site, whatever the login) and carry
Content-Type application/json (an upload: its own types), its body is capped, and a JSON body is an object.
"""
import ipaddress
import json
import os
import re
import socket
import sys
from http.server import BaseHTTPRequestHandler
from urllib.parse import parse_qs, unquote, urlparse

from . import __version__, audit as audit_mod, auth as auth_mod, paths
from .adapters.at_common import mask_secrets
from .api import Api
from .compat import serial
from .backup import MAX_BYTES as RESTORE_MAX
from .sites import MAX_BODY as SITE_MAX_BODY, SiteError
from .floorplan import MAX_IMAGE as FLOOR_MAX_IMAGE, FloorError
from .fwlib import MAX_BYTES as FW_MAX_BYTES, FwError, parse_multipart
from .snapshots import diff_csv
from .sources.atsim import AtSimSource

FW_FORM_SLACK = 64 * 1024       # a multipart upload's headers and other fields on top of the image
# a floor plan image (an SVG may carry anything): shown, never run
IMAGE_CSP = "default-src 'none'; style-src 'unsafe-inline'; img-src data:; sandbox"


SITE_RE = re.compile(r"^/api/sites/([^/]+)(/api/.*)$")   # a request passed on to a site (canopy/sites.py)
JSON_PEEK_MAX = 1024 * 1024      # a JSON body read to decide a request's role (dry_run) at most this long
NOT_AUDITED_403 = ("/api/events/center/read",)


MIME = {".html": "text/html; charset=utf-8", ".js": "application/javascript; charset=utf-8",
        ".css": "text/css; charset=utf-8", ".json": "application/json", ".svg": "image/svg+xml",
        ".png": "image/png", ".ico": "image/x-icon"}

BODY_MAX = 1024 * 1024           # a request body, unless its route has its own cap (uploads)
PUBLIC_BODY_MAX = 16 * 1024      # ... and before a login (login, logout, setup)
JSON_TYPE = "application/json"
OCTET = "application/octet-stream"
MULTIPART = "multipart/form-data"
WILDCARD_BINDS = ("", "0.0.0.0", "::")


def media_type(ctype):
    return (ctype or "").split(";", 1)[0].strip().lower()


def body_types(method, path):
    """The Content-Types a write to `path` (an /api path) may carry: JSON, and an upload's own. A cross-site <form>
    can send none of these but multipart (refused by its Origin), so a write cannot come from another site's page."""
    if path == "/api/restore":
        return (JSON_TYPE, "application/zip", OCTET, MULTIPART)
    if path == "/api/fw" and method == "POST":
        return (JSON_TYPE, MULTIPART, OCTET)
    if path.startswith("/api/fw/") and method == "PUT":
        return (JSON_TYPE, OCTET)
    if path.startswith("/api/floorplans/") and path.endswith("/image") and method == "PUT":
        return (JSON_TYPE, "image/png", "image/jpeg", "image/svg+xml", OCTET)
    if path in ("/api/labels/import", "/api/whitelist") or (path.startswith("/api/floorplans/") and
                                                            path.endswith("/import")):
        return (JSON_TYPE, "text/csv", MULTIPART) if path == "/api/whitelist" else (JSON_TYPE, "text/csv")
    return (JSON_TYPE,)


def body_limit(method, path):
    """The most bytes a request body to `path` may have (413 TOO_LARGE past it, before anything reads it)."""
    if (method, path) in auth_mod.PUBLIC:
        return PUBLIC_BODY_MAX
    if path == "/api/restore":
        return RESTORE_MAX + FW_FORM_SLACK
    if path == "/api/fw" or (path.startswith("/api/fw/") and method == "PUT"):
        return FW_MAX_BYTES + FW_FORM_SLACK
    if path.startswith("/api/floorplans/") and path.endswith("/image") and method == "PUT":
        return FLOOR_MAX_IMAGE
    return BODY_MAX


PROXY_SHOWN = ("application/json", "text/csv", "application/zip", "image/png", "image/jpeg", "image/svg+xml")
PROXY_CSP = "default-src 'none'; sandbox"


def proxy_headers(ctype, disposition=None):
    """The headers this Canopy puts on a site's answer (the site's own CSP is dropped): never sniffed, a CSP of its
    own (an image: shown, never run; anything else: nothing loads, a sandbox), and a type the UI does not read
    (HTML, script, ...) only as a download."""
    mt = media_type(ctype)
    h = {"X-Content-Type-Options": "nosniff", "Content-Security-Policy": IMAGE_CSP if mt.startswith("image/")
         else PROXY_CSP}
    if mt not in PROXY_SHOWN:
        h["Content-Disposition"] = "attachment"
    elif disposition:
        h["Content-Disposition"] = disposition
    return h


def split_host(host):
    """'name:port' / '[v6]:port' / 'name' -> (name lower case without a final dot, port or None)."""
    host = (host or "").strip().lower()
    if host.startswith("["):
        name, _, rest = host[1:].partition("]")
        port = rest[1:] if rest.startswith(":") else None
    elif host.count(":") == 1:
        name, port = host.split(":")
    else:
        name, port = host, None
    return name.rstrip("."), port


def allowed_hosts(bind=None, extra=None):
    """The names a request's Host may carry: this machine's (loopback, hostname, hostname.local, FQDN), the bind
    address and the config's [server] hosts. -> (set, any IP literal too: a wildcard bind, any name: "*" in hosts)."""
    names = {"localhost", "127.0.0.1", "::1"}
    try:
        hn = socket.gethostname().lower()
        names.update((hn, hn + ".local", socket.getfqdn().lower()))
    except OSError:
        pass
    bind = (bind or "").strip()
    if bind not in WILDCARD_BINDS:
        names.add(split_host(bind)[0])
    any_name = False
    for h in re.split(r"[\s,]+", str(extra or "")):
        if h == "*":
            any_name = True
        elif h:
            names.add(split_host(h)[0])
    return names, bind in WILDCARD_BINDS, any_name


def host_ok(host, names, any_ip, any_name=False):
    """A missing Host (HTTP/1.0) passes; an IP literal passes with a wildcard bind (a rebinding needs a name)."""
    if any_name or not host:
        return True
    name = split_host(host)[0]
    if name in names:
        return True
    if any_ip:
        try:
            ipaddress.ip_address(name)
            return True
        except ValueError:
            return False
    return False


def same_origin(headers):
    """None when a write may go on; else why not (another site's page sent it). Origin, when sent, must be this
    request's own scheme://Host; Sec-Fetch-Site, when sent, same-origin or none (typed / a script outside a page)."""
    origin = headers.get("Origin")
    host = (headers.get("Host") or "").strip().lower()
    if origin is not None:
        o = urlparse(origin.strip())
        net = (o.netloc or "").lower()
        strip = {"http": ":80", "https": ":443"}.get(o.scheme)
        if strip:
            net = net[:-len(strip)] if net.endswith(strip) else net
            host = host[:-len(strip)] if host.endswith(strip) else host
        if origin.strip() == "null" or not net or net != host:
            return "a request from another site (Origin %s)" % origin
    sfs = (headers.get("Sec-Fetch-Site") or "").strip().lower()
    if sfs and sfs not in ("same-origin", "none"):
        return "a request from another site (Sec-Fetch-Site %s)" % sfs
    return None


def make_handler(canopy, args, api=None):
    api = api or Api(canopy)
    auth, audit = api.auth, api.audit
    hosts, any_ip, any_name = allowed_hosts(getattr(args, "bind", None) or "127.0.0.1", getattr(args, "hosts", None))

    class Handler(BaseHTTPRequestHandler):
        server_version = "Canopy/" + __version__

        def log_message(self, fmt, *a):  # quiet
            if args.verbose:
                sys.stderr.write("%s - %s\n" % (self.address_string(), fmt % a))

        # -- helpers
        def _json(self, obj, code=200, headers=None):
            body = json.dumps(obj, separators=(",", ":")).encode("utf-8")
            self._st, self._code = code, obj.get("code") if isinstance(obj, dict) else None
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            for k, v in (headers or {}).items():
                self.send_header(k, v)
            self.end_headers()
            self.wfile.write(body)

        def _raw_out(self, data, ctype, code=200, headers=None):
            self._st = code
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-store")
            for k, v in (headers or {}).items():
                self.send_header(k, v)
            self.end_headers()
            self.wfile.write(data)

        def _api(self, res):
            code, obj = res
            return self._json(obj, code)

        def _text(self, text, ctype="text/plain; charset=utf-8", code=200, headers=None):
            body = text.encode("utf-8")
            self._st = code
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            for k, v in (headers or {}).items():
                self.send_header(k, v)
            self.end_headers()
            self.wfile.write(body)

        def _clen(self):
            """Content-Length as a number; -1 when it is not one (refused by _check_body before any read)."""
            try:
                n = int(self.headers.get("Content-Length") or 0)
            except ValueError:
                return -1
            return n if n >= 0 else -1

        def _body(self):
            if self._raw is None:
                n = max(0, self._clen())
                self._raw = self.rfile.read(n) if n else b""
            return self._raw

        def _too_large(self, limit):
            """A body over `limit` bytes (Content-Length) is not kept: drained (a client still sending would not see
            the answer otherwise), then 413 TOO_LARGE and the connection closed."""
            n = self._clen()
            if n <= limit:
                return False
            self.close_connection = True
            left = min(n, 4 * limit)
            while left > 0:
                got = self.rfile.read(min(left, 65536))
                if not got:
                    break
                left -= len(got)
            self._json({"ok": False, "code": "TOO_LARGE", "error": "%d bytes: at most %d" % (n, limit)}, 413)
            return True

        def _fw_upload(self, name=None):
            """POST /api/fw (multipart: file + note + overwrite, or the raw image with X-Filename) and
            PUT /api/fw/<name> (the raw image; ?note=&overwrite=1)."""
            if self._too_large(FW_MAX_BYTES + FW_FORM_SLACK):
                return None
            q = parse_qs(urlparse(self.path).query)
            ctype = self.headers.get("Content-Type", "")
            note = q.get("note", [None])[0]
            over = q.get("overwrite", ["0"])[0] not in ("", "0", "false")
            raw = self._body()
            if name is None and "multipart/form-data" in ctype:
                try:
                    form = parse_multipart(ctype, raw)
                except FwError as e:
                    return self._api(api._fw_err(e))
                f = form.get("file") or next((v for v in form.values() if v[0]), None)
                if f is None:
                    return self._json({"ok": False, "code": "INVALID", "error": "file: a form field with a file"}, 400)
                name, raw = os.path.basename(f[0].replace("\\", "/")), f[1]     # a browser may send a path
                if "note" in form:
                    note = form["note"][1].decode("utf-8", "replace")
                if "overwrite" in form:
                    over = form["overwrite"][1].decode("ascii", "replace").strip() not in ("", "0", "false")
            elif name is None:
                name = unquote(self.headers.get("X-Filename", ""))
            return self._api(api.fw_upload(name, raw, note, over))

        def _body_json(self):
            if self._bj is not None:
                return self._bj
            raw = self._body()
            if not raw:
                self._bj = {}
            else:
                try:
                    self._bj = json.loads(raw.decode("utf-8"))
                except ValueError:
                    self._bj = {"_raw": raw.decode("utf-8", "replace")}
            return self._bj

        def _peek_json(self):
            """The JSON body for the role check (a dry run needs less); a body too long for that counts as {}."""
            if self._clen() > JSON_PEEK_MAX or media_type(self.headers.get("Content-Type")) != JSON_TYPE:
                return {}
            b = self._body_json()
            return b if isinstance(b, dict) else {}

        # -- who asks, may they, and what they did (canopy/auth.py, canopy/audit.py) ------------------------
        def _ip(self):
            return self.client_address[0] if self.client_address else None

        def _gate(self, method, p):
            """True when the request may go on; else the 401 / 403 answer is sent. A request for a site needs here
            what it needs there (the site's own login decides again)."""
            self._who = auth.identify(self.headers, self._ip())
            m = SITE_RE.match(p)
            role = auth_mod.need(method, unquote(m.group(2)) if m else p, self._peek_json)
            if m and role is None:
                role = "viewer"
            if role is None:
                return True
            who = self._who
            if who is None:
                hdr = {}
                ui = self.headers.get("X-Canopy-UI") or self.headers.get("Sec-Fetch-Mode") in ("cors", "same-origin")
                if not ui:
                    hdr["WWW-Authenticate"] = 'Basic realm="Canopy", charset="UTF-8"'
                self._json({"ok": False, "code": "UNAUTHORIZED", "error": "log in first (POST /api/auth/login, HTTP "
                            "Basic or a Bearer token)", "need": role}, 401, hdr)
                return False
            if auth_mod.rank(who["role"]) < auth_mod.rank(role):
                self._json({"ok": False, "code": "FORBIDDEN", "error": "%s needs the %s role (%s has %s)" % (
                    p, role, who.get("user") or "-", who["role"]), "need": role, "role": who["role"]}, 403)
                return False
            return True

        def _check_request(self, method, u):
            """Host, origin, body type and size, JSON shape (the module's docstring): True when the request may go on;
            else its answer is sent (403 HOST / CSRF, 415 CONTENT_TYPE, 400 INVALID, 413 TOO_LARGE)."""
            api_path = u.path.startswith("/api/")
            if not host_ok(self.headers.get("Host"), hosts, any_ip, any_name):
                self._drain(PUBLIC_BODY_MAX)
                if not api_path:
                    self._text("unknown host", code=403)
                    return False
                self._json({"ok": False, "code": "HOST", "error": "Host %s does not name this Canopy (add it to "
                            "[server] hosts)" % self.headers.get("Host")}, 403)
                return False
            if method == "GET":
                return True
            why = same_origin(self.headers)
            if why:
                self._drain(PUBLIC_BODY_MAX)
                self._json({"ok": False, "code": "CSRF", "error": why}, 403)
                return False
            if self._clen() < 0 or self.headers.get("Transfer-Encoding"):
                self.close_connection = True
                self._json({"ok": False, "code": "INVALID", "error": "a body needs a Content-Length (no chunked "
                            "transfer)"}, 400)
                return False
            if not api_path:
                return True
            m = SITE_RE.match(u.path)
            inner = unquote(m.group(2)) if m else u.path
            limit = body_limit(method, inner)
            if m:
                limit = min(limit, SITE_MAX_BODY)
            if self._too_large(limit):
                return False
            types = body_types(method, inner)
            ctype = media_type(self.headers.get("Content-Type"))
            if ctype not in types:
                self._drain(limit)
                self._json({"ok": False, "code": "CONTENT_TYPE", "error": "Content-Type %s: %s" % (
                    ctype or "(none)", " | ".join(types))}, 415)
                return False
            if ctype == JSON_TYPE and self._clen():
                try:
                    b = json.loads(self._body().decode("utf-8"))
                except (ValueError, UnicodeDecodeError):
                    b = None
                if not isinstance(b, dict):
                    self._json({"ok": False, "code": "INVALID", "error": "the body: a JSON object"}, 400)
                    return False
                self._bj = b
            return True

        def _drain(self, limit=BODY_MAX):
            """The body of a request refused before its route: read off the connection (a client still sending would
            not see the answer otherwise) when it is short, else the connection closes after the answer."""
            n = self._clen()
            if self._raw is None and n > 0:
                if n <= limit:
                    self._body()
                else:
                    self.close_connection = True

        def _audit(self, method, u):
            p = u.path
            ctype = self.headers.get("Content-Type", "")
            body = {}
            if self._raw is not None:
                body = self._bj if self._bj is not None else (self._raw if "json" not in ctype else self._body_json())
            q = parse_qs(u.query)
            if q.get("dry_run", ["0"])[0] not in ("", "0", "false"):
                return
            if method != "GET" and self._st in (401, 403) and p in NOT_AUDITED_403:
                return
            site = SITE_RE.match(p)
            act = audit_mod.action_of(method, unquote(site.group(2)) if site else p, body if isinstance(body, dict) else {})
            if act is None and method == "GET" and self._st in (401, 403):
                act = ("read", p)               # a refused read is written too (rate limited per address)
            if act is None or self._st is None:
                return
            action, target = act
            if site:
                action = "site:%s:%s" % (unquote(site.group(1)), action)
            if isinstance(body, dict) and p in ("/api/console", "/api/logport"):
                body = dict(body, line=mask_secrets(str(body.get("line") or "")))
            if isinstance(body, (bytes, bytearray)):
                name = self.headers.get("X-Filename") or ""
                summary = "%d bytes%s" % (len(body), " " + unquote(name) if name else "")
            else:
                summary = audit_mod.summarize(body)
            who = self._who or {}
            user = who.get("user")
            if action in ("auth.login", "auth.setup") and isinstance(body, dict):
                user = body.get("user") or user
            audit.record(user, self._ip(), action, target, summary, self._st, self._code)

        def _dispatch(self, method, route):
            u = urlparse(self.path)
            self._raw, self._bj, self._who, self._st, self._code = None, None, None, None, None
            try:
                if not self._check_request(method, u):
                    return
                if u.path.startswith("/api/") and not self._gate(method, u.path):
                    return
                m = SITE_RE.match(u.path)
                if m:
                    return self._proxy(method, unquote(m.group(1)), m.group(2), u)
                route()
            except (BrokenPipeError, ConnectionResetError):
                pass
            finally:
                if u.path.startswith("/api/"):
                    try:
                        self._audit(method, u)
                    except Exception:  # noqa: BLE001 - an audit failure must not break the answer
                        pass

        def do_GET(self):
            self._dispatch("GET", self._route_get)

        def do_POST(self):
            self._dispatch("POST", self._route_post)

        def do_PUT(self):
            self._dispatch("PUT", self._route_put)

        def do_DELETE(self):
            self._dispatch("DELETE", self._route_delete)

        def _proxy(self, method, name, inner, u):
            """/api/sites/<name>/api/...: the request to that site's Canopy, its answer back as it is."""
            try:
                if method in ("POST", "PUT"):
                    if self._too_large(SITE_MAX_BODY):
                        return None
                    body = self._body()
                else:
                    body = None
                st, hdr, data = api.sites.proxy(name, method, inner + ("?" + u.query if u.query else ""),
                                                self.headers, body)
            except SiteError as e:
                return self._json({"ok": False, "code": e.code, "error": str(e), "site": name}, e.status)
            ctype = hdr.pop("Content-Type", OCTET)
            hdr.update(proxy_headers(ctype, hdr.get("Content-Disposition")))
            if "json" in ctype and st >= 400:
                try:
                    self._code = json.loads(data.decode("utf-8")).get("code")
                except (ValueError, UnicodeDecodeError, AttributeError):
                    pass
            code = self._code
            self._raw_out(data, ctype, st, hdr)
            self._code = code
            return None

        def _restore(self, u):
            """POST /api/restore?dry_run=1&select=a,b: the zip as the body (or a multipart form's file)."""
            if self._too_large(RESTORE_MAX + FW_FORM_SLACK):
                return None
            q = parse_qs(u.query)
            raw = self._body()
            ctype = self.headers.get("Content-Type", "")
            if "multipart/form-data" in ctype:
                try:
                    form = parse_multipart(ctype, raw)
                except FwError as e:
                    return self._json({"ok": False, "code": "INVALID", "error": str(e)}, 400)
                f = form.get("file") or next((v for v in form.values() if v[0]), None)
                raw = f[1] if f else b""
            sel = [x.strip() for x in q.get("select", [""])[0].split(",") if x.strip()] or None
            dry = q.get("dry_run", ["0"])[0] not in ("", "0", "false")
            skip = q.get("skip_auto_backup", ["0"])[0] not in ("", "0", "false")
            return self._api(api.restore_post(raw, dry, sel, skip))

        # -- /api/auth (canopy/auth.py) ---------------------------------------------------------------------
        def _auth_post(self, what):
            b = self._body_json()
            b = b if isinstance(b, dict) else {}
            who = self._who
            try:
                if what == "login":
                    tok, w = auth.login(b.get("user"), b.get("password"), self._ip())
                    self._who = w
                    return self._json(dict(auth.describe(w), ok=True), 200, {"Set-Cookie": auth.cookie(tok)})
                if what == "logout":
                    if who and who.get("session"):
                        auth.logout(who["session"])
                    return self._json({"ok": True}, 200, {"Set-Cookie": auth.cookie(None, clear=True)})
                if what == "setup":
                    tok, w = auth.setup(str(b.get("user") or "admin"), str(b.get("password") or ""), self._ip(),
                                        b.get("token"))
                    self._who = w
                    return self._json(dict(auth.describe(w), ok=True), 200, {"Set-Cookie": auth.cookie(tok)})
                if what == "password":
                    if not who or not who.get("user"):
                        return self._json({"ok": False, "code": "INVALID", "error": "no user to change ([auth] mode "
                                           "is none)"}, 400)
                    if auth.users.verify(who["user"], str(b.get("old") or "")) is None:
                        return self._json({"ok": False, "code": "UNAUTHORIZED", "error": "the old password is wrong"},
                                          401)
                    auth.users.set(who["user"], password=str(b.get("new") or ""))
                    auth.forget(who["user"], keep=who.get("session"))
                    return self._json({"ok": True})
            except auth_mod.AuthError as e:
                return self._json({"ok": False, "code": e.code, "error": str(e)}, e.status)
            except OSError as e:
                return self._json({"ok": False, "code": "WRITE_FAILED", "error": "users not saved: %s" % e}, 500)
            return self._json({"error": "not found", "code": "NOT_FOUND"}, 404)

        def _static(self, path):
            if path in ("/", ""):
                path = "/index.html"
            rel = os.path.normpath(path.lstrip("/")).replace("\\", "/")
            if rel.startswith("..") or os.path.isabs(rel):
                return self._text("forbidden", code=403)
            fp = os.path.join(paths.STATIC_DIR, rel)
            if not os.path.isfile(fp):
                return self._text("not found", code=404)
            ext = os.path.splitext(fp)[1].lower()
            with open(fp, "rb") as f:
                data = f.read()
            if rel == "index.html":
                # --theme sets the initial default; a theme remembered in the browser (localStorage) wins
                data = data.replace(b'data-theme="dark" data-default-theme="dark"',
                                    ('data-theme="%s" data-default-theme="%s"' % (args.theme, args.theme)).encode("ascii"))
            self.send_response(200)
            self.send_header("Content-Type", MIME.get(ext, "application/octet-stream"))
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-cache")
            self.end_headers()
            self.wfile.write(data)

        # -- GET
        def _route_get(self):
            u = urlparse(self.path)
            q = parse_qs(u.query)
            p = u.path
            try:
                if p == "/api/auth":
                    d = auth.describe(self._who)
                    d["setup_token"] = bool(d["setup"] and not auth_mod.is_local(self._ip()))
                    d["canopy"] = {"version": __version__, "build": paths.build_id()}
                    return self._json(d)
                if p == "/api/users":
                    return self._api(api.users_get())
                if p == "/api/sites":
                    return self._api(api.sites_get())
                if p.startswith("/api/sites/") and p.endswith("/summary"):
                    return self._api(api.site_summary(unquote(p[len("/api/sites/"):-len("/summary")]),
                                                      q.get("refresh", ["0"])[0] not in ("", "0", "false")))
                if p == "/api/backup":
                    code, data, name = api.backup_get(q)
                    if code != 200:
                        return self._json(data, code)
                    return self._raw_out(data, "application/zip", 200, {
                        "Content-Disposition": 'attachment; filename="%s"' % name})
                if p == "/api/audit":
                    if q.get("format", [""])[0] == "csv":
                        code, body = api.audit_csv(q)
                        if code != 200:
                            return self._json(body, code)
                        return self._text("\ufeff" + body, "text/csv; charset=utf-8",
                                          headers={"Content-Disposition": 'attachment; filename="canopy-audit.csv"'})
                    return self._api(api.audit_get(q))
                if p == "/api/state":
                    snap = canopy.snapshot()
                    snap["events_center"] = api.evc.badge()
                    return self._json(snap)
                if p == "/api/events/center":
                    if q.get("format", [""])[0] == "csv":
                        return self._text("﻿" + api.events_csv(q), "text/csv; charset=utf-8",
                                          headers={"Content-Disposition": 'attachment; filename="canopy-events.csv"'})
                    return self._api(api.events_center(q))
                if p == "/api/alerts":
                    return self._api(api.alerts_get(self._who))
                if p == "/api/health":
                    return self._api(api.health(q.get("window_s", [None])[0]))
                if p == "/api/history":
                    return self._api(api.history_get(q))
                if p == "/api/history/daily":
                    return self._api(api.history_daily(q))
                if p == "/api/history/series":
                    return self._api(api.history_series(q))
                if p == "/api/replay/sources":
                    return self._api(api.replay_sources())
                if p == "/api/replay":
                    return self._api(api.replay_get(q))
                if p == "/api/snapshot":
                    return self._api(api.snapshot_get(q))
                if p == "/api/snapshot/diff":
                    code, d = api.snapshot_diff(q)
                    if code == 200 and q.get("format", [""])[0] == "csv":
                        return self._text("﻿" + diff_csv(d), "text/csv; charset=utf-8",
                                          headers={"Content-Disposition": 'attachment; filename="canopy-diff.csv"'})
                    return self._json(d, code)
                if p == "/api/snapshots":
                    return self._api(api.snapshots_list())
                if p.startswith("/api/snapshots/"):
                    return self._api(api.snapshot_saved(unquote(p[len("/api/snapshots/"):])))
                if p == "/api/floorplans":
                    return self._api(api.floors_list())
                if p.startswith("/api/floorplans/"):
                    rest = unquote(p[len("/api/floorplans/"):])
                    if rest.endswith("/image"):
                        try:
                            data, ctype = api.floors.image(rest[:-len("/image")])
                        except FloorError as e:
                            return self._api(api._floor_err(e))
                        self.send_response(200)
                        self.send_header("Content-Type", ctype)
                        self.send_header("Content-Length", str(len(data)))
                        self.send_header("Cache-Control", "no-cache")
                        self.send_header("X-Content-Type-Options", "nosniff")
                        self.send_header("Content-Security-Policy", IMAGE_CSP)
                        self.end_headers()
                        self.wfile.write(data)
                        return None
                    if rest.endswith("/export.csv"):
                        name = rest[:-len("/export.csv")]
                        try:
                            body = api.floor_csv(name)
                        except FloorError as e:
                            return self._api(api._floor_err(e))
                        return self._text("﻿" + body, "text/csv; charset=utf-8", headers={
                            "Content-Disposition": 'attachment; filename="canopy-floor-%s.csv"' % name})
                    return self._api(api.floor_get(rest))
                if p.startswith("/api/node/") and p.endswith("/diag"):
                    return self._api(api.node_diag(unquote(p[len("/api/node/"):-len("/diag")]),
                                                   q.get("minutes", ["60"])[0]))
                if p == "/api/events":
                    since = int(q.get("since", ["0"])[0])
                    wait = min(float(q.get("wait", ["0"])[0]), 30.0)
                    return self._json(canopy.events_since(since, wait))
                if p == "/api/ports":
                    ports = []
                    if serial is not None:
                        for pi in serial.tools.list_ports.comports():
                            ports.append({"device": pi.device, "description": pi.description, "hwid": pi.hwid})
                    ports.sort(key=lambda d: d["device"])
                    return self._json({"ports": ports, "pyserial": serial is not None})
                if p == "/api/node":
                    d = canopy.node_detail(q.get("mac", [""])[0])
                    return self._json(d if d else {"error": "unknown node"}, 200 if d else 404)
                if p == "/api/whitelist":
                    if q.get("format", [""])[0] == "csv":
                        return self._text(canopy.whitelist_csv(), "text/csv; charset=utf-8")
                    with canopy.lock:
                        return self._json({"whitelist": canopy.whitelist})
                if p == "/api/fota/job":
                    return self._api(api.fota_job_get())
                if p == "/api/rootfw":
                    return self._api(api.rootfw_get())
                if p == "/api/send":
                    return self._api(api.send_get())
                if p == "/api/poll":
                    return self._api(api.poll_get())
                if p == "/api/report":
                    return self._api(api.report_get())
                if p == "/api/settings/keys":
                    return self._api(api.settings_keys())
                if p == "/api/settings":
                    ks = parse_qs(urlparse(self.path).query).get("keys")
                    return self._api(api.settings_get({k for k in ks[0].split(",") if k} if ks else None))
                if p == "/api/root/settings":
                    return self._api(api.root_settings_get())
                if p == "/api/root/channels":
                    return self._api(api.root_channels())
                if p == "/api/aprule":
                    return self._api(api.aprule_get())
                if p == "/api/profiles":
                    return self._api(api.profiles_list())
                if p.startswith("/api/profiles/"):
                    return self._api(api.profile_get(p[len("/api/profiles/"):]))
                if p == "/api/interfaces":
                    return self._api(api.get_interfaces())
                if p == "/api/connection":
                    return self._api(api.get_connection())
                if p == "/api/labels":
                    return self._api(api.labels_get())
                if p == "/api/labels/export.csv":
                    # ?cols=names: the names / location CSV (mac,name,room,row,col)
                    names = q.get("cols", [""])[0] == "names"
                    body = canopy.labels.export_names_csv() if names else canopy.labels.export_csv()
                    return self._text("﻿" + body, "text/csv; charset=utf-8",
                                      headers={"Content-Disposition": 'attachment; filename="%s"' % (
                                          "canopy-names.csv" if names else "canopy-labels.csv")})
                if p == "/api/groups":
                    return self._api(api.groups_get(q.get("members", ["0"])[0] not in ("", "0", "false")))
                if p == "/api/fw":
                    return self._api(api.fw_list())
                if p.startswith("/api/fw/"):
                    return self._api(api.fw_get(unquote(p[len("/api/fw/"):])))
                if p == "/api/planner":
                    return self._api(api.planner_get())
                if p == "/api/sessions":
                    return self._api(api.sessions_get())
                if p == "/api/data/usage":
                    return self._api(api.data_usage())
                if p.startswith("/api/sessions/") and (q.get("view") or [""])[0] == "lines":
                    # a stretch of a recording read in place (the Log view's past sessions)
                    return self._api(api.session_lines(unquote(p[len("/api/sessions/"):]), q))
                if p.startswith("/api/sessions/"):
                    # a recording (every line of a session, JSON lines) as a file
                    fp = api.session_path(unquote(p[len("/api/sessions/"):]))
                    if fp is None:
                        return self._json({"error": "not found"}, 404)
                    with open(fp, "rb") as f:
                        data = f.read()
                    return self._raw_out(data, "application/x-ndjson", 200, {
                        "Content-Disposition": 'attachment; filename="%s"' % os.path.basename(fp)})
                if p == "/api/log/export":
                    text, name = api.log_export(q)
                    return self._text(text, headers={"Content-Disposition": 'attachment; filename="%s"' % name})
                if p.startswith("/api/"):
                    return self._json({"error": "not found"}, 404)
                return self._static(p)
            except (BrokenPipeError, ConnectionResetError):
                pass
            except Exception as e:  # noqa: BLE001
                try:
                    self._json({"error": "%s: %s" % (type(e).__name__, e)}, 500)
                except Exception:  # noqa: BLE001
                    pass

        # -- POST
        def _route_post(self):
            u = urlparse(self.path)
            p = u.path
            try:
                if p.startswith("/api/auth/"):
                    return self._auth_post(p[len("/api/auth/"):])
                if p.startswith("/api/users/"):
                    return self._api(api.user_post(unquote(p[len("/api/users/"):]), self._body_json(), self._who))
                if p == "/api/restore":
                    return self._restore(u)
                if p.startswith("/api/sites/"):
                    return self._api(api.site_post(unquote(p[len("/api/sites/"):]), self._body_json()))
                if p == "/api/connect":
                    return self._api(api.connect(self._body_json()))
                if p == "/api/planner":
                    return self._api(api.planner_post(self._body_json()))
                if p == "/api/snapshots":
                    return self._api(api.snapshot_save(self._body_json()))
                if p.startswith("/api/floorplans/") and p.endswith("/import"):
                    q = parse_qs(u.query)
                    name = unquote(p[len("/api/floorplans/"):-len("/import")])
                    if "application/json" in self.headers.get("Content-Type", ""):
                        b = self._body_json()
                        return self._api(api.floor_import(name, str(b.get("csv") or ""), b.get("mode"),
                                                          bool(b.get("dry_run"))))
                    return self._api(api.floor_import(name, self._body().decode("utf-8", "replace"),
                                                      q.get("mode", [""])[0],
                                                      q.get("dry_run", ["0"])[0] not in ("", "0", "false")))
                if p.startswith("/api/floorplans/"):
                    return self._api(api.floor_post(unquote(p[len("/api/floorplans/"):]), self._body_json()))
                if p.startswith("/api/node/") and p.endswith("/parent"):
                    return self._api(api.node_parent(unquote(p[len("/api/node/"):-len("/parent")]), self._body_json()))
                if p.startswith("/api/node/") and p.endswith("/cfg"):
                    return self._api(api.node_cfg_read(unquote(p[len("/api/node/"):-len("/cfg")]), self._body_json()))
                if p.startswith("/api/node/") and p.endswith("/neighbors"):
                    return self._api(api.node_neighbors(unquote(p[len("/api/node/"):-len("/neighbors")])))
                if p == "/api/events/center/read":
                    return self._api(api.events_read(self._body_json()))
                if p == "/api/alerts/rules":
                    return self._api(api.alert_post(None, self._body_json()))
                if p.startswith("/api/alerts/rules/"):
                    return self._api(api.alert_post(unquote(p[len("/api/alerts/rules/"):]), self._body_json()))
                if p == "/api/alerts/smtp":
                    return self._api(api.alerts_smtp(self._body_json()))
                if p == "/api/alerts/test":
                    return self._api(api.alerts_test(self._body_json()))
                if p == "/api/disconnect":
                    return self._api(api.disconnect())
                if p == "/api/console":
                    return self._api(api.console(self._body_json()))
                if p == "/api/logport":
                    return self._api(api.logport_post(self._body_json()))
                if p == "/api/root/settings":
                    return self._api(api.root_settings_post(self._body_json()))
                if p == "/api/root/csa":
                    return self._api(api.root_csa(self._body_json()))
                if p == "/api/root/wsiocfg":
                    return self._api(api.root_wsiocfg(self._body_json()))
                if p.startswith("/api/node/") and p.endswith("/stat"):
                    return self._api(api.node_stat_read(unquote(p[len("/api/node/"):-len("/stat")]), self._body_json()))
                if p.startswith("/api/node/") and p.endswith("/ping"):
                    return self._api(api.node_ping(unquote(p[len("/api/node/"):-len("/ping")]), self._body_json()))
                if p == "/api/aprule":
                    return self._api(api.aprule_post(self._body_json()))
                if p.startswith("/api/root/"):
                    return self._api(api.root(p[len("/api/root/"):], self._body_json()))
                if p == "/api/sim":
                    return self._api(api.start_sim(float(self._body_json().get("period") or 15)))
                if p == "/api/sim/rootreboot":
                    src = canopy.source
                    if not isinstance(src, AtSimSource):
                        return self._json({"error": "simulator only"}, 400)
                    src.root_reboot()
                    return self._json({"ok": True})
                if p == "/api/fota/job":
                    return self._api(api.fota_job_post(self._body_json()))
                if p == "/api/rootfw":
                    return self._api(api.rootfw_post(self._body_json()))
                if p == "/api/send":
                    return self._api(api.send_post(self._body_json()))
                if p == "/api/poll":
                    return self._api(api.poll_post(self._body_json()))
                if p == "/api/data/retention":
                    return self._api(api.retention_post(self._body_json()))
                if p == "/api/settings":
                    return self._api(api.settings_post(self._body_json()))
                if p.startswith("/api/profiles/"):
                    return self._api(api.profile_post(p[len("/api/profiles/"):], self._body_json()))
                if p == "/api/labels/import":
                    # text/csv as the body (?mode=merge|replace&dry_run=1), or JSON {csv, mode, dry_run}
                    q = parse_qs(u.query)
                    if "application/json" in self.headers.get("Content-Type", ""):
                        b = self._body_json()
                        return self._api(api.labels_import(str(b.get("csv") or ""), b.get("mode"), bool(b.get("dry_run"))))
                    return self._api(api.labels_import(self._body().decode("utf-8", "replace"), q.get("mode", [""])[0],
                                                       q.get("dry_run", ["0"])[0] not in ("", "0", "false")))
                if p.startswith("/api/labels/"):
                    return self._api(api.label_post(unquote(p[len("/api/labels/"):]), self._body_json()))
                if p == "/api/fw":
                    return self._fw_upload()
                if p.startswith("/api/fw/"):
                    return self._api(api.fw_note(unquote(p[len("/api/fw/"):]), self._body_json()))
                if p == "/api/whitelist":
                    ctype = self.headers.get("Content-Type", "")
                    raw = self._body()
                    if "application/json" in ctype:
                        text = json.loads(raw.decode("utf-8")).get("csv", "")
                    else:
                        text = raw.decode("utf-8", "replace")
                        if "multipart/form-data" in ctype:  # crude: take content between the first blank line and boundary
                            boundary = ctype.split("boundary=")[-1]
                            seg = text.split("--" + boundary)[1]
                            text = seg.split("\r\n\r\n", 1)[1].rsplit("\r\n", 1)[0]
                    n = canopy.load_whitelist_csv(text)
                    return self._json({"ok": True, "count": n})
                return self._json({"error": "not found"}, 404)
            except (BrokenPipeError, ConnectionResetError):
                pass
            except Exception as e:  # noqa: BLE001
                try:
                    self._json({"error": "%s: %s" % (type(e).__name__, e)}, 500)
                except Exception:  # noqa: BLE001
                    pass

        # -- PUT
        def _route_put(self):
            p = urlparse(self.path).path
            try:
                if p.startswith("/api/fw/"):
                    return self._fw_upload(unquote(p[len("/api/fw/"):]))
                if p.startswith("/api/floorplans/") and p.endswith("/image"):
                    if self._too_large(FLOOR_MAX_IMAGE):
                        return None
                    return self._api(api.floor_image_put(unquote(p[len("/api/floorplans/"):-len("/image")]),
                                                         self._body()))
                return self._json({"error": "not found"}, 404)
            except (BrokenPipeError, ConnectionResetError):
                pass
            except Exception as e:  # noqa: BLE001
                try:
                    self._json({"error": "%s: %s" % (type(e).__name__, e)}, 500)
                except Exception:  # noqa: BLE001
                    pass

        # -- DELETE
        def _route_delete(self):
            p = urlparse(self.path).path
            try:
                if p.startswith("/api/users/"):
                    return self._api(api.user_delete(unquote(p[len("/api/users/"):]), self._who))
                if p.startswith("/api/sites/"):
                    return self._api(api.site_delete(unquote(p[len("/api/sites/"):])))
                if p.startswith("/api/labels/"):
                    return self._api(api.label_delete(unquote(p[len("/api/labels/"):])))
                if p.startswith("/api/alerts/rules/"):
                    return self._api(api.alert_delete(unquote(p[len("/api/alerts/rules/"):])))
                if p.startswith("/api/fw/"):
                    return self._api(api.fw_delete(unquote(p[len("/api/fw/"):])))
                if p.startswith("/api/floorplans/"):
                    return self._api(api.floor_delete(unquote(p[len("/api/floorplans/"):])))
                if p.startswith("/api/snapshots/"):
                    return self._api(api.snapshot_delete(unquote(p[len("/api/snapshots/"):])))
                return self._json({"error": "not found"}, 404)
            except (BrokenPipeError, ConnectionResetError):
                pass
            except Exception as e:  # noqa: BLE001
                try:
                    self._json({"error": "%s: %s" % (type(e).__name__, e)}, 500)
                except Exception:  # noqa: BLE001
                    pass

    return Handler
