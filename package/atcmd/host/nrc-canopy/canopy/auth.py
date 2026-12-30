"""Optional login: [auth] mode = none (default: every request is admin, as before) | basic.

basic: users in data_dir/users.json (PBKDF2-SHA256 with a salt per user; API tokens as SHA-256 only), three roles
(viewer < operator < admin, need() below says which request needs which), a session cookie after
POST /api/auth/login (HttpOnly, SameSite=Lax, [auth] session_hours, 12 by default; in memory: a restart logs everyone
out) or HTTP Basic / a Bearer token on every request (scripts, another Canopy's site proxy). Until the first user
exists, POST /api/auth/setup creates the admin (the UI's first-run form) and nothing else is open; from another
host it needs the one-time setup token the service prints to its journal at start (whoever reaches the port first must
not become the admin). `python3 -m canopy --add-user NAME` does it from a shell.
"""
import binascii
import hashlib
import hmac
import ipaddress
import os
import re
import secrets
import threading
import time

from . import paths

ROLES = ("viewer", "operator", "admin")
MODES = ("none", "basic")
ITERATIONS = 100000
NAME_RE = re.compile(r"^[A-Za-z0-9_.-]{1,32}$")
PASSWORD_MIN = 8
COOKIE = "canopy_session"
DEFAULT_SESSION_HOURS = 12.0
BASIC_CACHE_S = 300.0              # a verified Basic header is not hashed again for this long
FAIL_MAX, FAIL_WINDOW_S, FAIL_LOCK_S = 10, 300.0, 60.0
TOKEN_PREFIX = "cnp_"
ANON = {"user": None, "role": "admin", "via": "none"}

# requests open without a login (the login itself, the page's first question)
PUBLIC = {("GET", "/api/auth"), ("POST", "/api/auth/login"), ("POST", "/api/auth/logout"), ("POST", "/api/auth/setup")}
ADMIN_GET = ("/api/backup", "/api/users", "/api/audit")
OPERATOR_POST = ("/api/send", "/api/poll", "/api/events/center/read", "/api/alerts/test")


def rank(role):
    return ROLES.index(role) if role in ROLES else -1


def is_local(ip):
    """The request comes from this machine (a loopback address, IPv4-mapped too)."""
    try:
        a = ipaddress.ip_address(str(ip or "").split("%", 1)[0])
    except ValueError:
        return False
    if a.version == 6 and a.ipv4_mapped is not None:
        a = a.ipv4_mapped
    return a.is_loopback


ROOT_OPS = ("/api/root/csa", "/api/root/wsiocfg")


def need(method, path, body=None):
    """The least role a request needs (None: open). body(): the request's JSON body (for dry runs), read on demand.

    viewer   every GET (but backup, users, audit), the Planner, the own password
    operator sends / light / polls, the settings and parent-move previews (dry_run), labels one by one,
             snapshots, floor plans, read marks, an alert rule's test
    admin    everything else: settings applied, FOTA, the firmware library, root control, connect, raw console lines and
             raw frames (POST /api/send action raw),
             label import, whitelist, alert rules and SMTP, backup / restore, users, sites
    """
    if (method, path) in PUBLIC:
        return None
    if method == "GET":
        return "admin" if path.startswith(ADMIN_GET) else "viewer"
    if path in ("/api/planner", "/api/auth/password"):
        return "viewer"
    if path == "/api/send":
        # a raw frame (hex built by hand, a dry run too): an admin's; the other sends an operator's
        b = body() if body else None
        # a node settings write (cfg set): an admin's, as the root's settings are (its dry run an operator's)
        if isinstance(b, dict) and b.get("action") == "cfg" and str(b.get("cfg_op")).lower() == "set" and \
                not b.get("dry_run"):
            return "admin"
        return "admin" if isinstance(b, dict) and b.get("action") == "raw" else "operator"
    if path in OPERATOR_POST:
        return "operator"
    if path.startswith("/api/labels/") and path != "/api/labels/import":
        return "operator"
    if path.startswith("/api/node/") and (path.endswith("/ping") or path.endswith("/neighbors") or
                                          path.endswith("/cfg") or path.endswith("/stat")):
        return "operator"
    if path.startswith("/api/snapshots") or path.startswith("/api/floorplans/"):
        return "operator"
    b = (body() if body else None) if path in ("/api/settings", "/api/root/settings", "/api/aprule") + ROOT_OPS or \
        path.startswith("/api/profiles/") or (path.startswith("/api/node/") and path.endswith("/parent")) else None
    b = b if isinstance(b, dict) else {}
    if path in ("/api/settings", "/api/root/settings"):
        return "operator" if b.get("dry_run") and "changes" in b else "admin"
    if path in ROOT_OPS:
        # the root's channel switch, its tree settings saved / loaded / erased: an admin's (a dry run an operator's)
        return "operator" if b.get("dry_run") else "admin"
    if path.startswith("/api/node/") or path == "/api/aprule":
        return "operator" if b.get("dry_run") else "admin"
    if path.startswith("/api/profiles/"):
        return "operator" if b.get("action") == "apply" and b.get("dry_run") else "admin"
    return "admin"


def hash_password(password, salt=None, iterations=ITERATIONS):
    salt = salt or os.urandom(16)
    h = hashlib.pbkdf2_hmac("sha256", password.encode("utf-8"), salt, iterations)
    return binascii.hexlify(salt).decode("ascii"), binascii.hexlify(h).decode("ascii")


def check_password(password, rec):
    try:
        salt = binascii.unhexlify(rec["salt"])
        _, h = hash_password(password, salt, int(rec.get("iter") or ITERATIONS))
    except (KeyError, ValueError, TypeError, binascii.Error):
        return False
    return hmac.compare_digest(h, rec.get("hash") or "")


def token_hash(token):
    return hashlib.sha256(token.encode("utf-8")).hexdigest()


class AuthError(Exception):
    def __init__(self, code, text, status=400):
        Exception.__init__(self, text)
        self.code = code
        self.status = status


class Users(object):
    """data_dir/users.json: {"users": {name: {role, salt, hash, iter, created, updated, tokens: [{id, hash, created,
    note}]}}}. Never anything a password could be read back from."""

    def __init__(self, path=None):
        self.path = path or os.path.join(paths.DATA_DIR, "users.json")
        self.lock = threading.RLock()
        raw, self.writable = paths.load_json_guarded(self.path, dict)
        self.d = {}
        for name, r in ((raw or {}).get("users") or {}).items():
            if NAME_RE.match(name or "") and isinstance(r, dict) and r.get("role") in ROLES and r.get("hash"):
                r.setdefault("tokens", [])
                self.d[name] = r

    def reload(self):
        fresh = Users(self.path)
        with self.lock:
            self.d, self.writable = fresh.d, fresh.writable

    def _save(self):
        if not self.writable:
            raise OSError("%s is damaged and could not be set aside: not overwriting it" % self.path)
        paths.write_json(self.path, {"version": 1, "users": self.d})
        try:
            os.chmod(self.path, 0o600)
        except OSError:
            pass

    def count(self):
        with self.lock:
            return len(self.d)

    def admins(self):
        with self.lock:
            return [n for n, r in self.d.items() if r["role"] == "admin"]

    def get(self, name):
        with self.lock:
            r = self.d.get(name)
            return dict(r) if r else None

    @staticmethod
    def view(name, r):
        return {"name": name, "role": r["role"], "created": r.get("created"), "updated": r.get("updated"),
                "tokens": [{"id": t["id"], "created": t.get("created"), "note": t.get("note", ""),
                            "last_used": t.get("last_used")} for t in r.get("tokens") or []]}

    def list(self):
        with self.lock:
            return [self.view(n, self.d[n]) for n in sorted(self.d)]

    def set(self, name, role=None, password=None):
        """Create (role and password needed) or change a user. -> (view, "created" | "updated")."""
        if not NAME_RE.match(name or ""):
            raise AuthError("INVALID", "user: 1..32 of A-Z a-z 0-9 _ . -")
        if role is not None and role not in ROLES:
            raise AuthError("INVALID", "role: viewer | operator | admin")
        if password is not None and len(password) < PASSWORD_MIN:
            raise AuthError("INVALID", "password: at least %d characters" % PASSWORD_MIN)
        now = time.time()
        with self.lock:
            r = self.d.get(name)
            how = "updated"
            if r is None:
                if role is None or password is None:
                    raise AuthError("INVALID", "a new user needs role and password")
                r = {"role": role, "created": now, "tokens": []}
                how = "created"
            elif role is not None and role != "admin" and r["role"] == "admin" and self.admins() == [name]:
                raise AuthError("LAST_ADMIN", "%s is the only admin" % name, 409)
            r = dict(r)
            if role is not None:
                r["role"] = role
            if password is not None:
                r["salt"], r["hash"] = hash_password(password)
                r["iter"] = ITERATIONS
            r["updated"] = now
            old = self.d.get(name)
            self.d[name] = r
            try:
                self._save()
            except OSError:
                if old is None:
                    del self.d[name]
                else:
                    self.d[name] = old
                raise
            return self.view(name, r), how

    def create_first(self, name, password):
        """The first admin: that no user exists is checked and the admin written under one hold of the lock (two
        setups at once: one is created, the other gets 409 EXISTS)."""
        with self.lock:
            if self.d:
                raise AuthError("EXISTS", "the first admin exists: log in", 409)
            return self.set(name, "admin", password)

    def delete(self, name):
        with self.lock:
            if name not in self.d:
                raise AuthError("NOT_FOUND", "no user %s" % name, 404)
            if self.d[name]["role"] == "admin" and self.admins() == [name]:
                raise AuthError("LAST_ADMIN", "%s is the only admin" % name, 409)
            old = self.d.pop(name)
            try:
                self._save()
            except OSError:
                self.d[name] = old
                raise

    def verify(self, name, password):
        """-> the role, or None."""
        with self.lock:
            r = self.d.get(name)
        if r is None:
            check_password(password, {"salt": "00" * 16, "hash": "", "iter": ITERATIONS})  # the same time either way
            return None
        return r["role"] if check_password(password, r) else None

    def new_token(self, name, note=""):
        """-> (the token, shown once; its record view)."""
        tok = TOKEN_PREFIX + secrets.token_urlsafe(24)
        with self.lock:
            r = self.d.get(name)
            if r is None:
                raise AuthError("NOT_FOUND", "no user %s" % name, 404)
            rec = {"id": secrets.token_hex(4), "hash": token_hash(tok), "created": time.time(),
                   "note": str(note or "")[:100]}
            r["tokens"] = list(r.get("tokens") or []) + [rec]
            self._save()
        return tok, {"id": rec["id"], "created": rec["created"], "note": rec["note"]}

    def revoke_token(self, name, tid):
        with self.lock:
            r = self.d.get(name)
            if r is None or not any(t["id"] == tid for t in r.get("tokens") or []):
                raise AuthError("NOT_FOUND", "no token %s for %s" % (tid, name), 404)
            r["tokens"] = [t for t in r["tokens"] if t["id"] != tid]
            self._save()

    def by_token(self, tok):
        """-> (name, role) of the token's user, or (None, None)."""
        h = token_hash(tok)
        with self.lock:
            for n, r in self.d.items():
                for t in r.get("tokens") or []:
                    if hmac.compare_digest(t.get("hash") or "", h):
                        t["last_used"] = time.time()
                        return n, r["role"]
        return None, None


def _cookie_value(header, name):
    for part in (header or "").split(";"):
        k, _, v = part.strip().partition("=")
        if k == name:
            return v
    return None


class Auth(object):
    def __init__(self, mode="none", session_hours=DEFAULT_SESSION_HOURS, users=None):
        mode = (mode or "none").strip().lower()
        if mode not in MODES:
            raise ValueError("[auth] mode: none | basic")
        self.mode = mode
        try:
            self.session_s = max(60.0, float(session_hours) * 3600.0)
        except (TypeError, ValueError):
            self.session_s = DEFAULT_SESSION_HOURS * 3600.0
        self.users = users or Users()
        self.lock = threading.Lock()
        self.sessions = {}              # token -> {"user", "role", "expires", "ip", "created"}
        self.basic_cache = {}           # sha256(Authorization) -> (who, until)
        self.fails = {}                 # ip -> [timestamps]
        self._setup_tok = None          # the first admin's one-time token from another host (setup_token())

    @property
    def on(self):
        return self.mode != "none"

    def setup_needed(self):
        return self.on and self.users.count() == 0

    def setup_token(self):
        """The one-time token POST /api/auth/setup needs from another host (main.py prints it to the journal); made
        on first use, None once a user exists."""
        need = self.setup_needed()
        with self.lock:
            if not need:
                self._setup_tok = None
            elif self._setup_tok is None:
                self._setup_tok = secrets.token_urlsafe(12)
            return self._setup_tok

    def setup(self, name, password, ip=None, token=None):
        """POST /api/auth/setup: the first admin and its session -> (cookie token, who). From this machine, or with the
        setup token (a wrong one counts as a failed login); 409 EXISTS once a user exists."""
        if not self.on:
            raise AuthError("INVALID", "[auth] mode is none: no login needed")
        if not self.setup_needed():
            raise AuthError("EXISTS", "the first admin exists: log in", 409)
        if not is_local(ip):
            if self.locked(ip):
                raise AuthError("RATE_LIMITED", "too many failed attempts from %s; wait a minute" % ip, 429)
            with self.lock:
                tok = self._setup_tok
            if not tok or not hmac.compare_digest(str(token or "").strip().encode("utf-8"), tok.encode("utf-8")):
                self.fail(ip)
                raise AuthError("SETUP_TOKEN", "the first admin from another host needs the setup token the service "
                                "printed at start (journalctl -u nrc-canopy), or set it up on the Pi itself", 403)
        self.users.create_first(name, password)
        with self.lock:
            self._setup_tok = None
        return self.open_session(name, "admin", ip)

    # -- who is asking ---------------------------------------------------------------------------------------
    def identify(self, headers, ip=None):
        """-> {"user", "role", "via": cookie|basic|token|none, "session"?} or None (nobody logged in)."""
        if not self.on:
            return dict(ANON)
        now = time.time()
        tok = _cookie_value(headers.get("Cookie"), COOKIE)
        if tok:
            with self.lock:
                s = self.sessions.get(tok)
                if s and s["expires"] > now:
                    return {"user": s["user"], "role": s["role"], "via": "cookie", "session": tok,
                            "expires": s["expires"]}
                if s:
                    del self.sessions[tok]
        h = headers.get("Authorization") or ""
        if h[:6].lower() == "basic ":
            key = hashlib.sha256(h.encode("utf-8")).hexdigest()
            with self.lock:
                c = self.basic_cache.get(key)
            if c and c[1] > now:
                return dict(c[0])
            try:
                name, _, pw = binascii.a2b_base64(h[6:].strip()).decode("utf-8").partition(":")
            except (binascii.Error, ValueError, UnicodeDecodeError):
                return None
            if self.locked(ip):
                return None
            role = self.users.verify(name, pw)
            if role is None:
                self.fail(ip)
                return None
            who = {"user": name, "role": role, "via": "basic"}
            with self.lock:
                self.basic_cache[key] = (who, now + BASIC_CACHE_S)
            return dict(who)
        if h[:7].lower() == "bearer ":
            name, role = self.users.by_token(h[7:].strip())
            if name:
                return {"user": name, "role": role, "via": "token"}
        return None

    # -- failed logins ----------------------------------------------------------------------------------------
    def locked(self, ip):
        now = time.monotonic()
        with self.lock:
            f = [t for t in self.fails.get(ip, []) if t > now - FAIL_WINDOW_S]     # monotonic
            self.fails[ip] = f
            return len(f) >= FAIL_MAX and f[-1] > now - FAIL_LOCK_S

    def fail(self, ip):
        with self.lock:
            self.fails.setdefault(ip, []).append(time.monotonic())

    # -- sessions ---------------------------------------------------------------------------------------------
    def login(self, name, password, ip=None):
        """-> (cookie token, who); AuthError UNAUTHORIZED / RATE_LIMITED otherwise."""
        if not self.on:
            raise AuthError("INVALID", "[auth] mode is none: no login needed")
        if self.locked(ip):
            raise AuthError("RATE_LIMITED", "too many failed logins from %s; wait a minute" % ip, 429)
        role = self.users.verify(str(name or ""), str(password or ""))
        if role is None:
            self.fail(ip)
            raise AuthError("UNAUTHORIZED", "wrong user or password", 401)
        return self.open_session(name, role, ip)

    def open_session(self, name, role, ip=None):
        tok = secrets.token_urlsafe(32)
        now = time.time()
        with self.lock:
            for t in [t for t, s in self.sessions.items() if s["expires"] <= now]:
                del self.sessions[t]
            self.sessions[tok] = {"user": name, "role": role, "expires": now + self.session_s, "ip": ip,
                                  "created": now}
        return tok, {"user": name, "role": role, "via": "cookie", "session": tok, "expires": now + self.session_s}

    def logout(self, tok):
        with self.lock:
            self.sessions.pop(tok, None)

    def forget(self, name, keep=None, role=None):
        """A user removed / its password changed: its sessions and cached Basic headers end (but `keep`); a role
        changed: its sessions take the new role."""
        with self.lock:
            for t in list(self.sessions):
                s = self.sessions[t]
                if s["user"] != name:
                    continue
                if role is not None:
                    s["role"] = role
                elif t != keep:
                    del self.sessions[t]
            for k in [k for k, (w, _) in self.basic_cache.items() if w["user"] == name]:
                del self.basic_cache[k]

    def cookie(self, tok, clear=False):
        """The Set-Cookie value."""
        if clear:
            return "%s=; Path=/; HttpOnly; SameSite=Lax; Max-Age=0" % COOKIE
        return "%s=%s; Path=/; HttpOnly; SameSite=Lax; Max-Age=%d" % (COOKIE, tok, int(self.session_s))

    def describe(self, who):
        return {"mode": self.mode, "user": who and who.get("user"), "role": who and who.get("role"),
                "via": who and who.get("via"), "expires": who and who.get("expires"),
                "setup": self.setup_needed(), "roles": list(ROLES), "session_hours": self.session_s / 3600.0,
                "password_min": PASSWORD_MIN}
