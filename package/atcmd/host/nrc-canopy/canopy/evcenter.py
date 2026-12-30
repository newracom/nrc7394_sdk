"""The event center: every event that matters to an operator, normalised to one kind and one severity.

Fed by Canopy's event stream (model.Canopy.event_hooks, under its lock) and by tick(snapshot) every few seconds
(status changes: a node gone / back). Kept in memory (MAX_EVENTS; a restart of Canopy starts empty), with a read mark
for the bell badge. The alert rules (canopy/alerts.py) listen to it and add their own events (kind "rule").

    kind        severity            from
    join        info / warning      EVENT join (warning: reason 2 beacon loss, 3 deauth)
    left        warning             AT: +WEVENT STA_DISCONNECT, wsio-console [LEFT] (a station left the root)
    gone        warning             tick(): a node's status became disconnected
    quiet       warning             tick(): an online node became stale - quiet past the limit, or the root's table
                                    no longer lists it (switched off, a root restart)
    back        info                tick(): a disconnected or stale node is online again
    alert       warning             EVENT alert (code 1 = parent lost, val = outage s)
    roam        info                EVENT roam, or a parent change between two reports (derived)
    reboot      warning             EVENT reboot (reason = reset cause, pup = previous uptime)
    fota        info/warning/error  FOTA chain job end (done / aborted / failed)
    root_up     info                AT ROOT_UP (a root reboot)
    root_down   critical            AT ROOT_FAIL
    link_up     info                the adapter's link came up
    link_down   error               the adapter's link went down (or the source was replaced)
    rule        the rule's          an alert rule fired (canopy/alerts.py)
    storage     warning / info      the session recording stopped for lack of space / started again (canopy/recorder.py)
    ping        info / warning      a node's tree echo through an AT root (POST /api/node/<mac>/ping): replies or none
    root_settings info / warning    the saved Root AP settings sent again after the root came up by itself
                                    (canopy/api.py _on_root_ready; warning: refused, or the SoftAP runs other
                                    SoftAP fields than the saved ones - a restart needed)
    root_auto   info / warning /    the root up without its SoftAP (canopy/rootauto.py): auto-started (info), left
                critical            stopped (info), auto-start off / nothing recorded / a failed try (warning), no
                                    usable settings or N failed tries in a row (critical)
    root_wsio   warning             the root's +WSIOEVENT "RX_DROP" (its RX queue dropped frames: the running total)
                                    and "TREE_FAIL" (an AT+WSIOTREE query could not be sent); its TX_RESULTs go to the
                                    event stream and a send's rows only (one per frame while AT+WSIOTXRES is on)

Each record: id, ts, kind, severity, mac (or null), text (English; the UI words it from kind + params), params,
parent (the node's parent BSSID at the time), rssi (at the time), read, notify (rule events: toast / browser).
"""
import io
import threading
import time
from collections import deque

from . import csvutil
from .protocol import norm_mac

SEVERITIES = ("info", "warning", "error", "critical")
KINDS = ("join", "left", "gone", "quiet", "back","alert", "roam", "reboot", "fota", "root_up", "root_down", "link_up",
         "link_down", "rule", "storage", "root_settings", "ping", "root_auto", "root_wsio")
MAX_EVENTS = 5000
TICK_S = 5.0
JOIN_REASONS = {0: "unknown", 1: "boot", 2: "beacon loss", 3: "deauth", 4: "roam"}
CSV_COLS = ("id", "time", "kind", "severity", "mac", "label", "parent", "rssi", "text", "read")
DISCONNECT_KINDS = ("gone", "left", "alert")


def sev_rank(s):
    return SEVERITIES.index(s) if s in SEVERITIES else 0


def _split(v):
    if v in (None, ""):
        return []
    if isinstance(v, (list, tuple)):
        return [str(x).strip() for x in v if str(x).strip()]
    return [x.strip() for x in str(v).split(",") if x.strip()]


class EventCenter(object):
    def __init__(self, canopy):
        self.c = canopy
        self.lock = threading.Lock()
        self.events = deque(maxlen=MAX_EVENTS)
        self.n = 0
        self.read_upto = 0               # every id <= read_upto is read
        self.read_ids = set()            # and these above it
        self.status = {}                 # mac -> last status seen by tick()
        self.quiet = set()               # stale with a "quiet" event: its return to online is a "back"
        self.labels = {}                 # mac -> label (refreshed by tick)
        self.listeners = []              # fn(record) after a record is added (alert rules)
        self._thread = None
        self._stop = threading.Event()
        self.tick_hooks = []             # fn(snapshot) after each tick (alert rules)
        canopy.event_hooks.append(self.on_stream)
        canopy.event_center = self

    # -- records -------------------------------------------------------------------------------------
    def add(self, kind, severity, text, mac=None, params=None, ts=None, parent=None, rssi=None, notify=None,
            src=None):
        rec = {"id": 0, "ts": ts or time.time(), "kind": kind, "severity": severity, "mac": mac, "text": text,
               "params": params or {}, "parent": parent, "rssi": rssi, "notify": list(notify or []), "src": src}
        with self.lock:
            self.n += 1
            rec["id"] = self.n
            self.events.append(rec)
        for fn in list(self.listeners):
            try:
                fn(rec)
            except Exception:  # noqa: BLE001 - a listener's failure must not lose the event
                pass
        return rec

    def _node_ctx(self, mac, data=None):
        """The node's parent BSSID and RSSI now (the event's own fields first)."""
        data = data or {}
        n = self.c.nodes.get(mac) if mac else None
        rep = n.report if n is not None else {}
        parent = data.get("bssid") if data.get("bssid") else rep.get("bssid")
        rssi = data.get("rssi") if isinstance(data.get("rssi"), int) else rep.get("rssi")
        if parent is None and mac in self.c.tree_known:
            k = self.c.tree_known[mac]
            parent, rssi = k.get("bssid") or k.get("parent"), rssi if rssi is not None else k.get("rssi")
        return parent, rssi

    # -- Canopy's event stream (called under canopy.lock: quick, no waiting) ------------------------------
    def on_stream(self, ev):
        kind, d, ts = ev.get("kind"), ev.get("data") or {}, ev.get("ts")
        src = ev.get("id")
        if kind == "ev":
            self._node_event(d, ts, src)
        elif kind == "left":
            mac = d.get("mac")
            parent, rssi = self._node_ctx(mac)
            self.add("left", "warning", "left the root's SoftAP", mac, {}, ts, parent, rssi, src=src)
        elif kind == "root":
            if d.get("state") == "up":
                self.add("root_up", "info", "root up%s" % (" (restored)" if d.get("restored") else ""), None,
                         {"mac": d.get("mac"), "restored": bool(d.get("restored"))}, ts, src=src)
            elif d.get("state") == "fail":
                self.add("root_down", "critical", "root failed to start", None, {}, ts, src=src)
        elif kind == "root_wsio":
            if d.get("ev") == "rx_drop":
                self.add("root_wsio", "warning", "the root's RX queue dropped frames: %s so far" % d.get("total"), None,
                         {"ev": "rx_drop", "total": d.get("total")}, ts, src=src)
            elif d.get("ev") == "tree_fail":
                self.add("root_wsio", "warning", "the root could not send a tree query (TREE_FAIL)", None,
                         {"ev": "tree_fail"}, ts, src=src)
        elif kind == "link":
            if d.get("connected"):
                self.add("link_up", "info", "link up (%s)" % (d.get("adapter") or "?"), None,
                         {"adapter": d.get("adapter")}, ts, src=src)
            else:
                self.add("link_down", "error", "link down: %s" % (d.get("detail") or "?"), None,
                         {"adapter": d.get("adapter"), "detail": d.get("detail")}, ts, src=src)
        elif kind == "job" and d.get("t") == "job" and d.get("kind") == "end":
            res = d.get("result") or d.get("state")
            sev = {"done": "info", "aborted": "warning"}.get(res, "error")
            self.add("fota", sev, "FOTA job %s %s" % (d.get("job"), res), None,
                     {"job": d.get("job"), "result": res, "scope": "job"}, ts, src=src)

    def _node_event(self, d, ts, src):
        mac, e = d.get("mac"), d.get("ev")
        parent, rssi = self._node_ctx(mac, d)
        if e == "join":
            r = d.get("reason")
            self.add("join", "warning" if r in (2, 3) else "info",
                     "joined (%s)" % JOIN_REASONS.get(r, "reason %s" % r), mac, {"reason": r}, ts, parent, rssi,
                     src=src)
        elif e == "roam":
            self.add("roam", "info", "roamed %s -> %s" % (d.get("pbssid") or "?", d.get("bssid") or "?"), mac,
                     {"pbssid": d.get("pbssid"), "bssid": d.get("bssid"), "prssi": d.get("prssi"),
                      "derived": bool(d.get("derived"))}, ts, parent, rssi, src=src)
        elif e == "reboot":
            self.add("reboot", "warning", "rebooted (reset cause %s%s)" % (
                d.get("reason", "?"), ", previous uptime %s s" % d["pup"] if d.get("pup") is not None else ""),
                mac, {"reason": d.get("reason"), "pup": d.get("pup")}, ts, parent, rssi, src=src)
        elif e == "alert":
            code = d.get("code")
            text = ("parent lost, outage %s s" % d.get("val")) if code == 1 else "alert %s (val %s)" % (code, d.get("val"))
            self.add("alert", "warning", text, mac, {"code": code, "val": d.get("val")}, ts, parent, rssi, src=src)

    # -- status changes ---------------------------------------------------------------------------------
    def tick(self, snap=None):
        """Status changes since the last tick: gone (-> disconnected) and back (disconnected -> online)."""
        snap = snap or self.c.snapshot()
        now = snap.get("now") or time.time()
        labels = {}
        for mac, d in snap["nodes"].items():
            if d.get("placeholder"):
                continue
            labels[mac] = d.get("label")
            st, prev = d.get("status"), self.status.get(mac)
            self.status[mac] = st
            if prev is None or prev == st:
                continue
            # how long since the last word of it: its own line or the root's table row (snapshot heard_age)
            age = d.get("heard_age") if d.get("heard_age") is not None else d.get("age")
            if st == "disconnected" and prev in ("online", "stale"):
                self.add("gone", "warning", "gone: no report for %d s" % int(age or 0), mac,
                         {"age_s": int(age or 0), "last_seen": d.get("heard_ts") or d.get("last_seen")}, now,
                         d.get("bssid") or d.get("last_parent"), d.get("rssi"))
            elif st == "stale" and prev == "online":
                # quiet past the stale limit, or no longer in the root's table (a node switched off). A root restart
                # empties the table for every node at once: its own event (root_up) says it, not one per node
                reset_ts = (snap.get("table") or {}).get("reset_ts")
                if d.get("in_table") is False and reset_ts and (d.get("heard_ts") or 0) <= reset_ts:
                    continue
                self.quiet.add(mac)
                self.add("quiet", "warning", "quiet: no word for %d s%s" % (
                    int(age or 0), "" if d.get("in_table") is not False else ", not in the root's table"), mac,
                    {"age_s": int(age or 0), "in_table": d.get("in_table"), "last_seen": d.get("heard_ts")}, now,
                    d.get("bssid") or d.get("last_parent"), d.get("rssi"))
            elif st == "online" and (prev == "disconnected" or mac in self.quiet):
                self.add("back", "info", "back online", mac, {"from": prev}, now, d.get("bssid"), d.get("rssi"))
            if st != "stale":
                self.quiet.discard(mac)
        self.labels = labels
        for fn in list(self.tick_hooks):
            try:
                fn(snap)
            except Exception:  # noqa: BLE001
                pass

    def start(self):
        """The tick thread (main.py; the tests call tick() themselves)."""
        if self._thread is not None:
            return

        def run():
            while not self._stop.wait(TICK_S):
                try:
                    self.tick()
                except Exception:  # noqa: BLE001 - keep ticking
                    pass
        self._thread = threading.Thread(target=run, daemon=True, name="event-center")
        self._thread.start()

    def stop(self):
        self._stop.set()

    # -- query / read --------------------------------------------------------------------------------------
    def _is_read(self, e):
        return e["id"] <= self.read_upto or e["id"] in self.read_ids

    def unread(self):
        with self.lock:
            return sum(1 for e in self.events if not self._is_read(e))

    def badge(self):
        with self.lock:
            unread = [e for e in self.events if not self._is_read(e)]
            top = max((sev_rank(e["severity"]) for e in unread), default=0)
            return {"unread": len(unread), "last_id": self.n, "top": SEVERITIES[top] if unread else None}

    def view(self, e):
        out = dict(e)
        out["read"] = self._is_read(e)
        out["label"] = self.labels.get(e["mac"]) if e["mac"] else None
        return out

    def query(self, since=0, severity=None, kind=None, mac=None, q=None, unread=False, limit=500, min_severity=None):
        sevs, kinds = set(_split(severity)), set(_split(kind))
        mac = norm_mac(mac) if mac else None
        q = (q or "").strip().lower()
        try:
            since = int(since or 0)
        except (TypeError, ValueError):
            since = 0
        try:
            limit = max(1, min(int(limit or 500), MAX_EVENTS))
        except (TypeError, ValueError):
            limit = 500
        floor = sev_rank(min_severity) if min_severity in SEVERITIES else 0
        with self.lock:
            out, counts = [], {s: 0 for s in SEVERITIES}
            for e in self.events:
                counts[e["severity"]] = counts.get(e["severity"], 0) + 1
            for e in reversed(self.events):
                if e["id"] <= since:
                    break
                if sevs and e["severity"] not in sevs or sev_rank(e["severity"]) < floor:
                    continue
                if kinds and e["kind"] not in kinds:
                    continue
                if mac and e["mac"] != mac:
                    continue
                if unread and self._is_read(e):
                    continue
                v = self.view(e)
                if q and q not in " ".join(str(x).lower() for x in (v["text"], v["label"], v["mac"], v["kind"],
                                                                     v["parent"]) if x):
                    continue
                out.append(v)
                if len(out) >= limit:
                    break
            unread_n = sum(1 for e in self.events if not self._is_read(e))
            return {"events": out, "next": self.n, "unread": unread_n, "total": len(self.events), "counts": counts,
                    "kinds": list(KINDS), "severities": list(SEVERITIES)}

    def mark_read(self, ids=None, upto=None, all_=False):
        with self.lock:
            if all_:
                self.read_upto, self.read_ids = self.n, set()
            else:
                if upto is not None:
                    self.read_upto = max(self.read_upto, min(int(upto), self.n))
                    self.read_ids = {i for i in self.read_ids if i > self.read_upto}
                for i in ids or []:
                    try:
                        i = int(i)
                    except (TypeError, ValueError):
                        continue
                    if self.read_upto < i <= self.n:
                        self.read_ids.add(i)
            return sum(1 for e in self.events if not self._is_read(e))

    def csv(self, **filters):
        rows = self.query(limit=MAX_EVENTS, **filters)["events"]
        buf = io.StringIO()
        w = csvutil.writer(buf, lineterminator="\r\n")
        w.writerow(CSV_COLS)
        for e in rows:
            w.writerow([e["id"], time.strftime("%Y-%m-%dT%H:%M:%S%z", time.localtime(e["ts"])), e["kind"],
                        e["severity"], e["mac"] or "", e["label"] or "", e["parent"] or "",
                        "" if e["rssi"] is None else e["rssi"], e["text"], "1" if e["read"] else "0"])
        return buf.getvalue()

    # -- counts for Health / Diagnose ---------------------------------------------------------------------------
    def since(self, ts, kinds=None, mac=None):
        with self.lock:
            return [dict(e) for e in self.events if e["ts"] >= ts and (not kinds or e["kind"] in kinds)
                    and (mac is None or e["mac"] == mac)]
