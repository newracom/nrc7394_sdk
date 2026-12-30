"""Alert rules: conditions on the tree -> actions (a UI toast, a browser notification, a webhook POST, an e-mail).

Kept in data_dir/alerts.json: {"rules": [rule, ...], "smtp": {...}}. A rule:

    {"id": "node-gone", "name": "Node gone 10 min", "type": "node_gone", "enabled": true, "params": {"minutes": 10},
     "severity": "warning", "cooldown_s": 300,
     "actions": {"toast": true, "browser": false, "webhook": "http://10.0.0.5/hook", "email": ["ops@example.com"]}}

    type          params (default)              fires (per subject, again only after it cleared + the cooldown)
    node_gone     minutes (10)                  a node disconnected longer than that (subject: the node)
    online_below  count (1)                     fewer nodes online than that while a root is connected
    root_down     -                             the link to the root down > 10 s, or the root failed to start
    fota_failed   -                             a FOTA job ended failed / aborted
    reboot_burst  count (5), minutes (10)       that many reboot events in the window, tree-wide
    rssi_below    dbm (-85)                     an online node's RSSI below that (cleared 3 dB above it)

A rule that fires adds an event-center event (kind "rule", the rule's severity, "notify" = toast / browser for the
UI) and runs its webhook (POST JSON, timeout 5 s, 3 retries at 2 / 4 / 8 s) and e-mail (smtp settings; skipped
when none) on one delivery worker (a queue of QUEUE_MAX, in order); every attempt goes to the action log
(GET /api/alerts "log"). Separate from the session recording.

Storms: the subjects a rule finds new in one tick (200 nodes gone at once) make one event and one delivery, and a
rule fires at most `rate_per_min` times a minute (6): the rest is counted ("suppressed") and named in the next one.
A rule's test runs at most TEST_PER_MIN times a minute (429 RATE_LIMITED).
"""
import json
import os
import queue
import re
import smtplib
import socket
import threading
import time
import urllib.error
import urllib.request
from collections import deque
from email.message import EmailMessage

from . import paths
from .evcenter import SEVERITIES

RULE_TYPES = {
    "node_gone": {"params": {"minutes": {"type": "int", "range": [1, 1440], "default": 10}}},
    "online_below": {"params": {"count": {"type": "int", "range": [0, 10000], "default": 1}}},
    "root_down": {"params": {}},
    "fota_failed": {"params": {}},
    "reboot_burst": {"params": {"count": {"type": "int", "range": [1, 1000], "default": 5},
                                "minutes": {"type": "int", "range": [1, 1440], "default": 10}}},
    "rssi_below": {"params": {"dbm": {"type": "int", "range": [-120, 0], "default": -85}}},
}
DEFAULT_RULES = [
    {"id": "root-down", "name": "Root down", "type": "root_down", "enabled": True, "params": {},
     "severity": "critical", "cooldown_s": 300, "actions": {"toast": True, "browser": True, "webhook": "", "email": []}},
    {"id": "node-gone", "name": "Node gone 10 min", "type": "node_gone", "enabled": True, "params": {"minutes": 10},
     "severity": "warning", "cooldown_s": 300, "actions": {"toast": True, "browser": False, "webhook": "", "email": []}},
    {"id": "fota-failed", "name": "FOTA failed", "type": "fota_failed", "enabled": True, "params": {},
     "severity": "error", "cooldown_s": 60, "actions": {"toast": True, "browser": True, "webhook": "", "email": []}},
]
ROOT_DOWN_GRACE_S = 10.0
RSSI_HYST_DB = 3
WEBHOOK_TIMEOUT_S = 5.0
WEBHOOK_RETRIES = 3
RETRY_BACKOFF_S = (2, 4, 8)
LOG_KEEP = 200
RATE_PER_MIN = 6                 # a rule's fires a minute (rule field rate_per_min, 1..60)
TEST_PER_MIN = 3                 # POST /api/alerts/test a rule a minute
QUEUE_MAX = 200                  # deliveries waiting for the worker; more are dropped (logged)
GROUP_SHOW = 10                  # a grouped event's text names this many subjects
ID_RE = re.compile(r"^[A-Za-z0-9_-]{1,40}$")
EMAIL_RE = re.compile(r"^[^@\s,;]+@[^@\s,;]+$")
SMTP_KEYS = ("host", "port", "user", "password", "from", "starttls", "ssl")


def mask_url(url):
    """A webhook URL for a reader who may not see its key: scheme://host[:port]/**** (empty stays empty)."""
    url = str(url or "")
    if not url:
        return url
    m = re.match(r"^(https?://)(?:[^/@]*@)?([^/?#]*)", url)
    return (m.group(1) + m.group(2) + "/****") if m else "****"


class RuleError(ValueError):
    def __init__(self, msg, code="INVALID", status=400):
        super().__init__(msg)
        self.code = code
        self.status = status


def _int(v, name, lo, hi):
    try:
        if isinstance(v, bool):
            raise ValueError
        x = int(v)
    except (TypeError, ValueError):
        raise RuleError("%s: an integer %d..%d" % (name, lo, hi))
    if not lo <= x <= hi:
        raise RuleError("%s: %d..%d" % (name, lo, hi))
    return x


def clean_rule(r, rid=None):
    """A rule validated and completed with the defaults; RuleError names the field."""
    if not isinstance(r, dict):
        raise RuleError("rule: an object")
    typ = r.get("type")
    if typ not in RULE_TYPES:
        raise RuleError("type: one of %s" % ", ".join(sorted(RULE_TYPES)))
    rid = rid or r.get("id")
    if rid is not None and not ID_RE.match(str(rid)):
        raise RuleError("id: 1..40 of A-Z a-z 0-9 _ -")
    name = str(r.get("name") or "").strip() or typ
    if len(name) > 64 or "\n" in name:
        raise RuleError("name: one line, at most 64 characters")
    params = {}
    given = r.get("params") or {}
    if not isinstance(given, dict):
        raise RuleError("params: an object")
    for k, m in RULE_TYPES[typ]["params"].items():
        v = given.get(k, m["default"])
        params[k] = _int(v, "params." + k, m["range"][0], m["range"][1])
    sev = r.get("severity") or "warning"
    if sev not in SEVERITIES:
        raise RuleError("severity: %s" % " | ".join(SEVERITIES))
    cooldown = _int(r.get("cooldown_s", 300), "cooldown_s", 0, 86400)
    rate = _int(r.get("rate_per_min", RATE_PER_MIN), "rate_per_min", 1, 60)
    a = r.get("actions") or {}
    if not isinstance(a, dict):
        raise RuleError("actions: an object")
    hook = str(a.get("webhook") or "").strip()
    if hook and not re.match(r"^https?://[^\s]+$", hook):
        raise RuleError("actions.webhook: an http:// or https:// URL")
    mails = a.get("email") or []
    if isinstance(mails, str):
        mails = [x for x in re.split(r"[,;\s]+", mails) if x]
    if not isinstance(mails, list) or len(mails) > 10 or any(not EMAIL_RE.match(str(x)) for x in mails):
        raise RuleError("actions.email: up to 10 addresses")
    return {"id": rid, "name": name, "type": typ, "enabled": bool(r.get("enabled", True)), "params": params,
            "severity": sev, "cooldown_s": cooldown, "rate_per_min": rate,
            "actions": {"toast": bool(a.get("toast", True)), "browser": bool(a.get("browser")), "webhook": hook,
                        "email": [str(x) for x in mails]}}


def clean_smtp(s, old=None):
    if not isinstance(s, dict):
        raise RuleError("smtp: an object")
    old = old or {}
    out = {}
    host = str(s.get("host") or "").strip()
    if host and not re.match(r"^[A-Za-z0-9.\-:\[\]]{1,253}$", host):
        raise RuleError("smtp.host: a host name or address")
    out["host"] = host
    out["port"] = _int(s.get("port") or (465 if s.get("ssl") else 587 if s.get("starttls", True) else 25),
                       "smtp.port", 1, 65535)
    out["user"] = str(s.get("user") or "").strip()
    pw = s.get("password")
    out["password"] = old.get("password", "") if pw in (None, "****") else str(pw)     # "****" = keep the stored one
    frm = str(s.get("from") or "").strip()
    if frm and not EMAIL_RE.match(frm):
        raise RuleError("smtp.from: an address")
    out["from"] = frm
    out["starttls"] = bool(s.get("starttls", True))
    out["ssl"] = bool(s.get("ssl"))
    return out


class Alerts(object):
    def __init__(self, canopy, evc, path=None):
        self.c = canopy
        self.evc = evc
        self.path = path or paths.ALERTS_FILE
        self.lock = threading.Lock()
        self.rules, self.smtp = [], {}
        self._load()
        self.state = {}                  # rule id -> {"active": {subject: ts}, "fired": {subject: ts}, "down_since"}
        self.slock = threading.RLock()   # self.state: the tick thread and the ingest threads (event rules)
        self.log = deque(maxlen=LOG_KEEP)
        self.sender = None               # tests: fn(kind, target, payload) instead of the network
        self.q = queue.Queue(QUEUE_MAX)  # (rule, event) to deliver: one worker, in order
        self.worker = None
        self.wlock = threading.Lock()
        self.tests = {}                  # rule id -> [test times] (TEST_PER_MIN)
        evc.listeners.append(self.on_event)
        evc.tick_hooks.append(self.tick)

    # -- persistence / CRUD ----------------------------------------------------------------------------
    def _load(self):
        raw, self.writable = paths.load_json_guarded(self.path, dict)
        rules, smtp = [], {}
        if raw is None:
            rules = [clean_rule(r) for r in DEFAULT_RULES]
        else:
            for r in raw.get("rules") or []:
                try:
                    rules.append(clean_rule(r))
                except RuleError:
                    pass
            try:
                smtp = clean_smtp(raw.get("smtp") or {}) if raw.get("smtp") else {}
            except RuleError:
                smtp = {}
        with self.lock:
            self.rules, self.smtp = rules, smtp

    def reload(self):
        """Read alerts.json again (a restore wrote it)."""
        self._load()

    def _save(self):
        if not self.writable:
            raise OSError("%s is damaged and could not be set aside: not overwriting it" % self.path)
        paths.write_json(self.path, {"rules": self.rules, "smtp": self.smtp})
        try:
            os.chmod(self.path, 0o600)          # the SMTP password, webhook URLs that carry a key
        except OSError:
            pass

    def describe(self, mask_hooks=False):
        """GET /api/alerts; mask_hooks (a role under admin): a webhook URL as its scheme://host/**** only."""
        with self.lock:
            smtp = dict(self.smtp)
            rules = [dict(r, actions=dict(r["actions"])) for r in self.rules]
        if smtp.get("password"):
            smtp["password"] = "****"
        log = [dict(x) for x in list(self.log)[::-1][:50]]
        if mask_hooks:
            for r in rules:
                r["actions"]["webhook"] = mask_url(r["actions"]["webhook"])
            for x in log:
                if x.get("action") == "webhook":
                    x["target"] = mask_url(x.get("target"))
        return {"rules": rules, "smtp": smtp, "types": RULE_TYPES,
                "severities": list(SEVERITIES), "log": log, "file": self.path,
                "smtp_ready": self._smtp_ready(), "queue": self.q.qsize()}

    def _new_id(self, typ):
        n = 1
        ids = {r["id"] for r in self.rules}
        while "%s-%d" % (typ.replace("_", "-"), n) in ids:
            n += 1
        return "%s-%d" % (typ.replace("_", "-"), n)

    def upsert(self, rid, body):
        with self.lock:
            if rid is None:
                if not isinstance(body, dict):
                    raise RuleError("rule: an object")
                want = body.get("id") or (self._new_id(body["type"]) if body.get("type") in RULE_TYPES else "rule")
                r = clean_rule(body, want)
                if any(x["id"] == r["id"] for x in self.rules):
                    raise RuleError("id: %s exists" % r["id"])
                self.rules.append(r)
            else:
                i = next((i for i, x in enumerate(self.rules) if x["id"] == rid), None)
                if i is None:
                    raise RuleError("no rule %s" % rid, "NOT_FOUND", 404)
                merged = dict(self.rules[i], **body) if isinstance(body, dict) else body
                r = clean_rule(merged, rid)
                self.rules[i] = r
                self.state.pop(rid, None)
            self._save()
            return dict(r)

    def delete(self, rid):
        with self.lock:
            i = next((i for i, x in enumerate(self.rules) if x["id"] == rid), None)
            if i is None:
                raise RuleError("no rule %s" % rid, "NOT_FOUND", 404)
            del self.rules[i]
            self.state.pop(rid, None)
            self._save()

    def set_smtp(self, body):
        with self.lock:
            self.smtp = clean_smtp(body, self.smtp)
            self._save()

    def _smtp_ready(self):
        return bool(self.smtp.get("host") and self.smtp.get("from"))

    # -- evaluation --------------------------------------------------------------------------------------
    def _st(self, rid):
        return self.state.setdefault(rid, {"active": {}, "fired": {}, "down_since": None})

    def tick(self, snap):
        """The state conditions, every event-center tick."""
        now = snap.get("now") or time.time()
        with self.lock:
            rules = [r for r in self.rules if r["enabled"]]
        for r in rules:
            with self.slock:
                try:
                    subjects = self._subjects(r, snap, now)
                except Exception:  # noqa: BLE001 - one bad rule must not stop the others
                    continue
                if subjects is None:
                    continue
                st = self._st(r["id"])
                new = {}
                for subj, detail in subjects.items():
                    if subj not in st["active"]:
                        st["active"][subj] = now
                        new[subj] = detail
                for subj in [s for s in st["active"] if s not in subjects]:
                    del st["active"][subj]
            if new:
                self._fire_many(r, new, now)        # this tick's new subjects of the rule: one event

    def _subjects(self, r, snap, now):
        """{subject: detail} for which the rule's condition holds now; None = an event-only rule."""
        t, p = r["type"], r["params"]
        nodes = [d for d in snap["nodes"].values() if not d.get("placeholder")]
        src = snap.get("source") or {}
        if t == "node_gone":
            return {d["mac"]: {"label": d["label"], "age_s": int(d["age"] or 0)} for d in nodes
                    if d["status"] == "disconnected" and (d.get("age") or 0) > p["minutes"] * 60}
        if t == "online_below":
            on = snap["summary"]["counts"].get("online", 0)
            if src.get("connected") and on < p["count"]:
                return {"tree": {"online": on, "count": p["count"]}}
            return {}
        if t == "root_down":
            st = self._st(r["id"])
            root = src.get("root") or {}
            down = (src.get("type") not in (None, "none") and not src.get("connected")) or root.get("state") == "fail"
            if not down:
                st["down_since"] = None
                return {}
            st["down_since"] = st["down_since"] or now
            if now - st["down_since"] >= ROOT_DOWN_GRACE_S or root.get("state") == "fail":
                return {"root": {"detail": src.get("detail") or root.get("state") or "link down"}}
            return {}
        if t == "rssi_below":
            st = self._st(r["id"])
            out = {}
            for d in nodes:
                if d["status"] != "online" or d.get("rssi") is None:
                    continue
                limit = p["dbm"] + (RSSI_HYST_DB if d["mac"] in st["active"] else 0)
                if d["rssi"] < limit:
                    out[d["mac"]] = {"label": d["label"], "rssi": d["rssi"]}
            return out
        if t == "reboot_burst":
            n = len(self.evc.since(now - p["minutes"] * 60, ("reboot",)))
            return {"tree": {"reboots": n, "minutes": p["minutes"]}} if n >= p["count"] else {}
        return None

    def on_event(self, rec):
        """Event rules: fota_failed (a job ended failed / aborted)."""
        if rec["kind"] != "fota" or rec["severity"] == "info":
            return
        with self.lock:
            rules = [r for r in self.rules if r["enabled"] and r["type"] == "fota_failed"]
        for r in rules:
            subj = rec["mac"] or "job:%s" % rec["params"].get("job")
            self._fire(r, subj, {"text": rec["text"]}, rec["ts"])

    def _fire(self, r, subject, detail, now, test=False):
        return self._fire_many(r, {subject: detail}, now, test)

    def _fire_many(self, r, subjects, now, test=False):
        """One event (and one delivery) for the subjects of one rule that are not in their cooldown, unless the rule
        fired rate_per_min times in the last minute (then counted as suppressed). -> the event or None."""
        with self.slock:
            st = self._st(r["id"])
            due = {s: d for s, d in subjects.items()
                   if st["fired"].get(s) is None or now - st["fired"][s] >= r["cooldown_s"]}
            if not due:
                return None
            for s in due:
                st["fired"][s] = now
            sup = 0
            if not test:
                times = st.setdefault("times", deque())
                while times and times[0] <= now - 60.0:
                    times.popleft()
                if len(times) >= r.get("rate_per_min", RATE_PER_MIN):
                    st["suppressed"] = st.get("suppressed", 0) + len(due)
                    self._note(rule=r["id"], action="suppressed", target=", ".join(sorted(due))[:200], attempt=0,
                               ok=False, status=None, error="over %d a minute" % r.get("rate_per_min", RATE_PER_MIN))
                    return None
                times.append(now)
                sup, st["suppressed"] = st.get("suppressed", 0), 0
        notify = [k for k in ("toast", "browser") if r["actions"].get(k)]
        params = {"rule_id": r["id"], "rule": r["name"], "type": r["type"]}
        if len(due) == 1:
            subject, detail = next(iter(due.items()))
            mac = subject if re.match(r"^[0-9a-f]{2}(:[0-9a-f]{2}){5}$", str(subject)) else None
            text = "%s: %s" % (r["name"], "test" if test else self._detail_text(r, subject, detail))
            params.update(subject=subject, detail=detail)
        else:
            names = sorted(due)
            shown = ", ".join("%s" % ((due[s] or {}).get("label") or s) for s in names[:GROUP_SHOW])
            mac = None
            text = "%s: %d subjects - %s%s" % (r["name"], len(names), shown, ", ..." if len(names) > GROUP_SHOW else "")
            params.update(subject=None, subjects=names, count=len(names),
                          details={s: due[s] for s in names[:50]}, shown=shown)
        if sup:
            params["suppressed"] = sup
            text += " (+%d suppressed)" % sup
        if test:
            params["test"] = True
        rec = self.evc.add("rule", r["severity"], text, mac, params, now, notify=notify)
        if r["actions"].get("webhook") or (r["actions"].get("email") and self._smtp_ready()):
            self._enqueue(r, rec)
        return rec

    def _enqueue(self, r, rec):
        """A delivery for the one worker (started on first use); a full queue drops it (logged)."""
        try:
            self.q.put_nowait((r, rec))
        except queue.Full:
            self._note(rule=r["id"], action="dropped", target=None, attempt=0, ok=False, status=None,
                       error="the delivery queue is full (%d)" % QUEUE_MAX)
            return
        with self.wlock:
            if self.worker is None or not self.worker.is_alive():
                self.worker = threading.Thread(target=self._work, daemon=True, name="alert-action")
                self.worker.start()

    def _work(self):
        while True:
            try:
                r, rec = self.q.get(timeout=30.0)
            except queue.Empty:
                with self.wlock:
                    if self.q.empty():
                        self.worker = None
                        return
                continue
            try:
                self._deliver(r, rec)
            except Exception as e:  # noqa: BLE001 - the worker goes on with the next one
                self._note(rule=r["id"], action="deliver", target=None, attempt=0, ok=False, status=None,
                           error="%s: %s" % (type(e).__name__, e))
            finally:
                self.q.task_done()

    @staticmethod
    def _detail_text(r, subject, d):
        t = r["type"]
        if t == "node_gone":
            return "%s (%s) gone for %d s" % (d.get("label"), subject, d.get("age_s", 0))
        if t == "online_below":
            return "%d nodes online (< %d)" % (d["online"], d["count"])
        if t == "root_down":
            return "root down (%s)" % d.get("detail")
        if t == "rssi_below":
            return "%s (%s) RSSI %s dBm" % (d.get("label"), subject, d.get("rssi"))
        if t == "reboot_burst":
            return "%d reboots in %d min" % (d["reboots"], d["minutes"])
        return d.get("text") or subject

    def test(self, rid):
        """Run a rule's actions now with a test event (the event center gets it too)."""
        with self.lock:
            r = next((x for x in self.rules if x["id"] == rid), None)
        if r is None:
            raise RuleError("no rule %s" % rid, "NOT_FOUND", 404)
        now = time.time()
        with self.slock:
            t = [x for x in self.tests.get(rid, []) if x > now - 60.0]
            if len(t) >= TEST_PER_MIN:
                raise RuleError("%s was tested %d times in the last minute: wait" % (rid, len(t)), "RATE_LIMITED", 429)
            self.tests[rid] = t + [now]
            self._st(r["id"])["fired"].pop("test", None)
        return self._fire(dict(r, cooldown_s=0), "test", {"text": "test"}, now, test=True)

    # -- actions --------------------------------------------------------------------------------------------
    def _note(self, **kw):
        kw.setdefault("ts", time.time())
        self.log.append(kw)

    def drain(self, timeout=10.0):
        """Wait until the worker delivered what is queued (tests)."""
        deadline = time.time() + timeout
        while time.time() < deadline and (not self.q.empty() or self.q.unfinished_tasks):
            time.sleep(0.02)

    def _deliver(self, r, rec):
        payload = {"source": "canopy", "host": socket.gethostname(), "rule": {k: r[k] for k in ("id", "name", "type")},
                   "event": {k: rec[k] for k in ("id", "ts", "kind", "severity", "mac", "text", "params")}}
        if r["actions"].get("webhook"):
            self._webhook(r, r["actions"]["webhook"], payload)
        if r["actions"].get("email") and self._smtp_ready():
            self._email(r, r["actions"]["email"], payload)

    def _webhook(self, r, url, payload):
        body = json.dumps(payload).encode("utf-8")
        for attempt in range(1 + WEBHOOK_RETRIES):
            ok, status, err = False, None, None
            try:
                if self.sender:
                    status = self.sender("webhook", url, payload)
                else:
                    req = urllib.request.Request(url, data=body, headers={"Content-Type": "application/json"},
                                                 method="POST")
                    with urllib.request.urlopen(req, timeout=WEBHOOK_TIMEOUT_S) as resp:
                        status = resp.status
                ok = status is not None and 200 <= int(status) < 300
                if not ok:
                    err = "HTTP %s" % status
            except urllib.error.HTTPError as e:
                status, err = e.code, "HTTP %s" % e.code
            except Exception as e:  # noqa: BLE001 - every failure is logged and retried
                err = "%s: %s" % (type(e).__name__, e)
            self._note(rule=r["id"], action="webhook", target=url, attempt=attempt + 1, ok=ok, status=status,
                       error=err)
            if ok:
                return True
            if attempt < WEBHOOK_RETRIES:
                time.sleep(RETRY_BACKOFF_S[min(attempt, len(RETRY_BACKOFF_S) - 1)] * self.backoff_scale)
        return False

    backoff_scale = 1.0              # tests shorten the retries

    def _email(self, r, to, payload):
        s = dict(self.smtp)
        ev = payload["event"]
        msg = EmailMessage()
        msg["Subject"] = "[Canopy] %s %s" % (ev["severity"].upper(), ev["text"][:120])
        msg["From"] = s["from"]
        msg["To"] = ", ".join(to)
        msg.set_content("%s\n\n%s\n" % (ev["text"], json.dumps(payload, indent=1, ensure_ascii=False)))
        try:
            if self.sender:
                self.sender("email", to, payload)
            else:
                cls = smtplib.SMTP_SSL if s.get("ssl") else smtplib.SMTP
                with cls(s["host"], s["port"], timeout=10) as m:
                    if s.get("starttls") and not s.get("ssl"):
                        m.starttls()
                    if s.get("user"):
                        m.login(s["user"], s.get("password") or "")
                    m.send_message(msg)
            self._note(rule=r["id"], action="email", target=", ".join(to), attempt=1, ok=True, status=None, error=None)
            return True
        except Exception as e:  # noqa: BLE001
            self._note(rule=r["id"], action="email", target=", ".join(to), attempt=1, ok=False, status=None,
                       error="%s: %s" % (type(e).__name__, e))
            return False
