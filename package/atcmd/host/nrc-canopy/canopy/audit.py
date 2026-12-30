"""The audit log: every request that changes something (root control, settings applied, sends, FOTA, labels, groups,
floor plans, snapshots, alert rules, users, logins, backup / restore, sites) and every refused one (401 / 403 / 415,
a read too) as one line in data_dir/audit/YYYYMM.jsonl: time, user, remote IP, action, target, a short summary
(passwords, PSKs and tokens masked) and the answer (HTTP status, code). Dry runs and allowed reads are not written.
12 months and 50 MB at most (the oldest months go first), the current month at most 20 MB (then nothing more is
written that month: the reader sees `error`); refusals at most REFUSED_PER_MIN an address a minute (the rest counted,
named in the next one). GET /api/audit reads it back (filters, pages, CSV).
"""
import io
import json
import os
import re
import threading
import time
from urllib.parse import unquote

from . import csvutil
from . import paths

DEFAULT_KEEP_MONTHS = 12
DEFAULT_MAX_MB = 50
MONTH_MAX_MB = 20                # the current month's file at most this (or max_mb, when less)
REFUSED_PER_MIN = 10             # 401 / 403 / 415 records an address a minute
REFUSED = (401, 403, 415)
USER_MAX = 64
SUMMARY_MAX = 400
LIMIT_MAX = 1000
CSV_MAX = 100000
SIZE_CHECK_EVERY = 200
FILE_RE = re.compile(r"^(\d{6})\.jsonl$")
SECRET_RE = re.compile(r"password|passphrase|passwd|secret|token|psk|^pass$|^pw$|^old$|^new$", re.I)
MASK = "****"
CSV_COLS = ("time", "user", "ip", "action", "target", "status", "code", "summary")


def mask(obj, depth=0):
    """A copy with the value of every key that names a secret replaced (dicts and lists, 4 levels)."""
    if depth > 4:
        return "…"
    if isinstance(obj, dict):
        out = {}
        for k, v in obj.items():
            if SECRET_RE.search(str(k)) and v not in (None, ""):
                out[k] = MASK
            else:
                out[k] = mask(v, depth + 1)
        return out
    if isinstance(obj, list):
        return [mask(v, depth + 1) for v in obj[:50]]
    return obj


def clean_user(user):
    """The user as written: a string, control characters out, at most USER_MAX characters (a login's user comes from
    the request body and may be anything)."""
    if user is None:
        return None
    s = re.sub(r"[\x00-\x1f\x7f]", "?", user if isinstance(user, str) else json.dumps(user, default=str))
    return s[:USER_MAX]


def summarize(body):
    """The request body as a short masked JSON string (a binary body: its size)."""
    if body is None or body == {}:
        return ""
    if isinstance(body, (bytes, bytearray)):
        return "%d bytes" % len(body)
    try:
        s = json.dumps(mask(body), ensure_ascii=False, separators=(",", ":"), default=str)
    except (TypeError, ValueError):
        s = str(body)
    return s if len(s) <= SUMMARY_MAX else s[:SUMMARY_MAX - 1] + "…"


def action_of(method, path, body=None):
    """-> (action, target) of a request that changes something, or None (a read, a dry run, a computation)."""
    b = body if isinstance(body, dict) else {}
    if method == "GET":
        if path == "/api/backup":
            return "backup.download", None
        return None
    if b.get("dry_run"):
        return None
    seg = [unquote(x) for x in path.split("/")[2:]]      # /api/<seg...>
    if not seg:
        return None
    head, rest = seg[0], seg[1:]
    one = rest[0] if rest else None
    if head in ("planner",):
        return None
    if head == "auth":
        return "auth." + (one or "?"), b.get("user")
    if head == "users":
        return ("user.delete" if method == "DELETE" else "user.set"), one
    if head == "root":
        return "root." + (one or "?"), None
    if head in ("connect", "disconnect", "console", "logport", "send", "poll", "whitelist", "restore"):
        send = "cancel" if b.get("cancel") else (
            "mcs %s" % b.get("mcs") if b.get("action") == "mcs" else
            "report %s%s" % (b.get("report_mode"), " %ss" % b["report_period_s"] if b.get("report_period_s") else "")
            if b.get("action") == "report" else b.get("action"))    # the setting asked, in the log
        tgt = {"connect": b.get("adapter"), "send": send,
               "console": None}.get(head)
        return {"restore": "backup.restore", "whitelist": "whitelist.upload"}.get(head, head), tgt
    if head == "sim":
        return ("sim.root_reboot" if one == "rootreboot" else "sim.start"), None
    if head == "settings":
        ch = b.get("changes")
        return "settings.apply", ",".join(sorted(ch)) if isinstance(ch, dict) else "period"
    if head == "profiles":
        return "profile." + str(b.get("action") or "save"), one
    if head == "node" and len(rest) >= 2 and rest[1] == "parent":
        return "node.parent", one
    if head == "node" and len(rest) >= 2 and rest[1] == "ping":
        return "node.ping", one
    if head == "fota":
        if one == "job":
            return "fota.job." + str(b.get("action") or "start"), None
        return "fota." + (one or "?"), None
    if head == "fw":
        if method == "DELETE":
            return "fw.delete", one
        return ("fw.note" if method == "POST" and one else "fw.upload"), one
    if head == "labels":
        if one == "import":
            return "label.import", b.get("mode")
        return ("label.delete" if method == "DELETE" else "label.set"), one
    if head == "floorplans":
        if len(rest) >= 2 and rest[1] == "image":
            return "floor.image", one
        if len(rest) >= 2 and rest[1] == "import":
            return "floor.import", one
        return ("floor.delete" if method == "DELETE" else "floor.set"), one
    if head == "snapshots":
        return ("snapshot.delete" if method == "DELETE" else "snapshot.save"), one or b.get("name")
    if head == "alerts":
        if one == "rules":
            return ("alert.rule.delete" if method == "DELETE" else "alert.rule.set"), rest[1] if len(rest) > 1 else None
        return "alert." + (one or "?"), b.get("id")
    if head == "events":
        return "events.read", None
    if head == "data" and one == "retention":
        v = b.get("values") if isinstance(b.get("values"), dict) else {}
        return "data.retention", ",".join("%s=%s" % (k, v[k]) for k in sorted(v)) or None
    if head == "aprule":
        return "aprule.set", "reset" if b.get("reset") else (b.get("rule") or {}).get("kind")
    if head == "sites":
        return ("site.delete" if method == "DELETE" else "site.set"), one
    return head + "." + method.lower(), one


class AuditLog(object):
    def __init__(self, dirpath=None, keep_months=DEFAULT_KEEP_MONTHS, max_mb=DEFAULT_MAX_MB):
        self.dir = dirpath or os.path.join(paths.DATA_DIR, "audit")
        try:
            self.keep_months = max(1, int(float(keep_months)))
        except (TypeError, ValueError):
            self.keep_months = DEFAULT_KEEP_MONTHS
        try:
            self.max_bytes = max(1.0, float(max_mb)) * 1024 * 1024
        except (TypeError, ValueError):
            self.max_bytes = DEFAULT_MAX_MB * 1024 * 1024
        self.month_max = min(self.max_bytes, MONTH_MAX_MB * 1024 * 1024)
        self.lock = threading.Lock()
        self._month = None
        self._writes = 0
        self._month_bytes = None         # the current month's file size, known after the first write
        self.refused = {}                # ip -> [times of recorded refusals in the last minute]
        self.held = {}                   # ip -> refusals not recorded (named in the next one)
        self.dropped = 0                 # records not written: the month's file was full
        self.error = None

    def files(self):
        """[(YYYYMM, name, bytes)] oldest first."""
        out = []
        if os.path.isdir(self.dir):
            for n in os.listdir(self.dir):
                m = FILE_RE.match(n)
                if m:
                    try:
                        out.append((m.group(1), n, os.path.getsize(os.path.join(self.dir, n))))
                    except OSError:
                        pass
        return sorted(out)

    def prune(self, now=None):
        """Months past keep_months, then the oldest months while over max_mb (never the current month)."""
        lt = time.localtime(now or time.time())
        cur = "%04d%02d" % (lt.tm_year, lt.tm_mon)
        y, m = lt.tm_year, lt.tm_mon - (self.keep_months - 1)
        while m <= 0:
            m += 12
            y -= 1
        first = "%04d%02d" % (y, m)
        files = self.files()
        removed = []
        for ym, n, size in files:
            if ym < first and ym != cur:
                removed.append(n)
        total = sum(f[2] for f in files if f[1] not in removed)
        for ym, n, size in files:
            if total <= self.max_bytes:
                break
            if n in removed or ym == cur:
                continue
            removed.append(n)
            total -= size
        for n in removed:
            try:
                os.remove(os.path.join(self.dir, n))
            except OSError:
                pass
        return removed

    def _refusal_ok(self, ip, ts):
        """A refusal of `ip` may be written (under REFUSED_PER_MIN a minute); else it is counted in self.held."""
        t = [x for x in self.refused.get(ip, []) if x > ts - 60.0]
        if len(t) >= REFUSED_PER_MIN:
            self.refused[ip] = t
            self.held[ip] = self.held.get(ip, 0) + 1
            return False
        self.refused[ip] = t + [ts]
        if len(self.refused) > 1000:          # many addresses: forget the quiet ones
            for k in [k for k, v in self.refused.items() if not v or v[-1] <= ts - 60.0][:500]:
                self.refused.pop(k, None)
        return True

    def record(self, user, ip, action, target, summary, status, code=None, ts=None):
        ts = ts or time.time()
        lt = time.localtime(ts)
        month = "%04d%02d" % (lt.tm_year, lt.tm_mon)
        with self.lock:
            if status in REFUSED and not self._refusal_ok(ip, ts):
                return None
            held = self.held.pop(ip, 0) if status in REFUSED else 0
        if held:
            summary = ("%s (+%d refusals from this address not recorded)" % (summary or "", held)).strip()
        rec = {"ts": round(ts, 3), "user": clean_user(user), "ip": ip, "action": action, "target": target,
               "summary": summary or "", "status": status, "code": code}
        line = json.dumps(rec, ensure_ascii=False, separators=(",", ":")) + "\n"
        data = line.encode("utf-8")
        p = os.path.join(self.dir, month + ".jsonl")
        with self.lock:
            try:
                os.makedirs(self.dir, exist_ok=True)
                if month != self._month or self._month_bytes is None:
                    self._month_bytes = os.path.getsize(p) if os.path.exists(p) else 0
                if self._month_bytes + len(data) > self.month_max:
                    self.dropped += 1
                    self.error = "the month's audit file is full (%d MB): %d record(s) not written" % (
                        self.month_max // 1048576, self.dropped)
                    self._month = month
                    return None
                with open(p, "ab") as f:
                    f.write(data)
                self._month_bytes += len(data)
                self.error = None
            except OSError as e:
                self.error = str(e)
                return None
            self._writes += 1
            if month != self._month or self._writes % SIZE_CHECK_EVERY == 0:
                if month != self._month:
                    self.dropped = 0
                self._month = month
                self.prune(ts)
        return rec

    def _iter(self, t0=None, t1=None):
        """Records newest first within [t0, t1]."""
        for ym, n, _ in reversed(self.files()):
            if t0 is not None:
                lt = time.localtime(t0)
                if ym < "%04d%02d" % (lt.tm_year, lt.tm_mon):
                    break
            if t1 is not None:
                lt = time.localtime(t1)
                if ym > "%04d%02d" % (lt.tm_year, lt.tm_mon):
                    continue
            try:
                with open(os.path.join(self.dir, n), "r", encoding="utf-8") as f:
                    lines = f.readlines()
            except OSError:
                continue
            for ln in reversed(lines):
                try:
                    r = json.loads(ln)
                except ValueError:
                    continue
                ts = r.get("ts") or 0
                if (t0 is not None and ts < t0) or (t1 is not None and ts > t1):
                    continue
                yield r

    def query(self, t0=None, t1=None, user=None, action=None, limit=200, cursor=0):
        """{"records": newest first, "next": cursor of the next page or None, "files", "bytes"}."""
        try:
            limit = max(1, min(LIMIT_MAX, int(limit)))
            cursor = max(0, int(cursor or 0))
        except (TypeError, ValueError):
            raise ValueError("limit / cursor: numbers")
        out, skipped, more = [], 0, False
        for r in self._iter(t0, t1):
            if user and r.get("user") != user:
                continue
            if action and not str(r.get("action") or "").startswith(action):
                continue
            if skipped < cursor:
                skipped += 1
                continue
            if len(out) >= limit:
                more = True
                break
            out.append(r)
        files = self.files()
        return {"records": out, "next": cursor + len(out) if more else None,
                "files": len(files), "bytes": sum(f[2] for f in files), "error": self.error,
                "keep_months": self.keep_months, "max_mb": self.max_bytes / 1048576.0}

    def csv(self, t0=None, t1=None, user=None, action=None):
        buf = io.StringIO()
        w = csvutil.writer(buf)
        w.writerow(CSV_COLS)
        n = 0
        for r in self._iter(t0, t1):
            if user and r.get("user") != user:
                continue
            if action and not str(r.get("action") or "").startswith(action):
                continue
            w.writerow((
                time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(r.get("ts") or 0)), r.get("user") or "",
                r.get("ip") or "", r.get("action") or "", r.get("target") or "", r.get("status") or "",
                r.get("code") or "", r.get("summary") or ""))
            n += 1
            if n >= CSV_MAX:
                break
        return buf.getvalue()
