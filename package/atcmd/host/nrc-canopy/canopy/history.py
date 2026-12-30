"""Link history: every node's parent, hop, RSSI and status over days, kept as the changes (P5).

Live, the recorder watches the event center's tick (every 5 s, canopy/evcenter.py) and appends to
data_dir/history/YYYYMMDD.jsonl (local day) only what changed:

    {"k": "c", "ts": .., "mac": "..", "st": "gone", "rssi": -81, "prev": {"st": "online", "rssi": -74}}
            a change: the fields that changed (st, par, hop, rssi) and their values before ("prev"; {} for a node
            seen for the first time). st: online / stale / gone (disconnected) / left (left the root's SoftAP) /
            unreported (only the root's node table lists it); par: the parent's STA MAC or "ph:<bssid>" (the root,
            or a relay that never reported); rssi is written when it moved RSSI_STEP_DB or more from the value last
            written, or together with another change.
    {"k": "key", "ts": .., "why": "start|day|hour", "nodes": {mac: [st, par, hop, rssi, rmin, ravg, rmax, n]}}
            a keyframe: the whole state, and the RSSI of the reports since the last keyframe (min / avg / max / n).
            First in every file, then every hour: a fold needs no file before the day it starts in.
    {"k": "e", "ts": .., "kind": "reboot", "sev": "warning", "mac": "..", "text": ".."}
            an event-center record that is not a status / parent change (join, reboot, alert, fota, root, link, rule).

Retention: files older than `days` (14) go, then the oldest until the directory is under `max_mb` (200); should
today's file alone pass the cap, recording stops until the next day (`suspended`, `dropped`). The writes are one
append per tick (no fsync), so an SD card sees a few hundred bytes every 5 s.

The same records, kept in memory, come from a session recording (sessions/*.jsonl) run through a private model
(SessionReplays): one fold / frame / diff code for both sources.
"""
import json
import os
import re
import threading
import time
from collections import OrderedDict

from . import paths
from .protocol import norm_mac

STATUS_OF = {"online": "online", "stale": "stale", "disconnected": "gone", "unreported": "unreported"}
STATUSES = ("online", "stale", "gone", "left", "unreported")
FIELDS = ("st", "par", "hop", "rssi")
KIND_OF = {"st": "status", "par": "parent", "hop": "hop", "rssi": "rssi"}
KINDS = ("parent", "status", "hop", "rssi", "event")
EVENT_KINDS = ("join", "reboot", "alert", "fota", "root_up", "root_down", "link_up", "link_down", "rule")
DEFAULT_DAYS = 14
DEFAULT_MAX_MB = 200
DEFAULT_RSSI_STEP_DB = 3
KEY_EVERY_S = 3600
RETAIN_EVERY_S = 600
FILE_RE = re.compile(r"^(\d{8})\.jsonl$")
PAGE_MAX = 2000
FRAMES_MAX = 3000
EVENTS_MAX = 5000
SESSION_STEPS_MAX = 1500
SESSION_CACHE = 2
SERIES_SPAN_MAX_S = 366 * 86400     # GET /api/history/series: from .. to at most a year apart ...
SERIES_BUCKETS_MAX = 10000          # ... in at most this many buckets
SERIES_BUCKET_MIN_S = 60


class HistoryError(Exception):
    def __init__(self, code, text, status=400):
        Exception.__init__(self, text)
        self.code, self.status = code, status


def day_of(ts):
    return time.strftime("%Y%m%d", time.localtime(ts))


def day_start(day):
    """Epoch of 00:00 local of a YYYYMMDD day."""
    return time.mktime(time.strptime(day, "%Y%m%d"))


def _num(v, name, default=None):
    if v in (None, ""):
        return default
    try:
        f = float(v)
    except (TypeError, ValueError):
        raise HistoryError("INVALID", "%s: a number (Unix seconds)" % name)
    if f != f or f in (float("inf"), float("-inf")):
        raise HistoryError("INVALID", "%s: a finite number" % name)
    return f


def apply_rec(state, rec):
    """Fold one record into state {mac: [st, par, hop, rssi]}."""
    k = rec.get("k")
    if k == "key":
        state.clear()
        for m, v in (rec.get("nodes") or {}).items():
            state[m] = list(v[:4])
    elif k == "c":
        cur = state.get(rec["mac"])
        if cur is None:
            cur = state[rec["mac"]] = [None, None, None, None]
        for i, f in enumerate(FIELDS):
            if f in rec:
                cur[i] = rec[f]


def rec_kinds(rec):
    if rec.get("k") == "e":
        return ["event"]
    return [KIND_OF[f] for f in FIELDS if f in rec and rec.get("k") == "c"]


# ------------------------------------------------------------------------------------------------ stores
class MemStore(object):
    """Records in memory, one chunk (a session's replay)."""

    def __init__(self):
        self.recs = []
        self.lock = threading.Lock()

    def append(self, recs):
        with self.lock:
            self.recs.extend(recs)

    def chunks(self):
        return ["mem"]

    def load(self, chunk):
        return self.recs

    def bounds(self, chunk):
        return (self.recs[0]["ts"], self.recs[-1]["ts"]) if self.recs else (None, None)

    def span(self):
        return self.bounds("mem")


class FileStore(object):
    """data_dir/history/YYYYMMDD.jsonl, one chunk per day. Parsed files are cached (2, by size and mtime)."""

    def __init__(self, dirpath):
        self.dir = dirpath
        self._cache = OrderedDict()
        self.lock = threading.Lock()

    def files(self):
        try:
            names = os.listdir(self.dir)
        except OSError:
            return []
        out = []
        for n in names:
            m = FILE_RE.match(n)
            if m:
                out.append((m.group(1), os.path.join(self.dir, n)))
        out.sort()
        return out

    def chunks(self):
        return [d for d, _ in self.files()]

    def path(self, day):
        return os.path.join(self.dir, day + ".jsonl")

    def lines(self, day):
        try:
            with open(self.path(day), "r", encoding="utf-8", errors="replace") as f:
                return f.read().splitlines()
        except OSError:
            return []

    def load(self, day):
        p = self.path(day)
        try:
            st = os.stat(p)
        except OSError:
            return []
        key = (st.st_size, st.st_mtime)
        with self.lock:
            hit = self._cache.get(day)
            if hit and hit[0] == key:
                self._cache.move_to_end(day)
                return hit[1]
        recs = []
        for line in self.lines(day):
            try:
                r = json.loads(line)
            except ValueError:
                continue            # a torn last line (power cut) is skipped, the rest is good
            if isinstance(r, dict) and isinstance(r.get("ts"), (int, float)):
                recs.append(r)
        with self.lock:
            self._cache[day] = (key, recs)
            self._cache.move_to_end(day)
            while len(self._cache) > 2:
                self._cache.popitem(last=False)
        return recs

    def bounds(self, day):
        s = day_start(day)
        return s - 7200, s + 86400 + 7200       # DST / a clock change: a little margin either side

    def span(self):
        fs = self.chunks()
        if not fs:
            return None, None
        first = self.load(fs[0])
        last = self.load(fs[-1])
        return (first[0]["ts"] if first else None), (last[-1]["ts"] if last else None)


def _chunks_in(store, t0, t1):
    out = []
    for c in store.chunks():
        lo, hi = store.bounds(c)
        if lo is None or (hi >= t0 and lo <= t1):
            out.append(c)
    return out


def iter_records(store, t0, t1):
    """Every record with t0 < ts <= t1, in order."""
    for c in _chunks_in(store, t0, t1):
        for r in store.load(c):
            if t0 < r["ts"] <= t1:
                yield r


def fold(store, t):
    """The state {mac: [st, par, hop, rssi]} at t: the last keyframe at or before t and the changes after it.
    -> (state, info) with info = {"keyframe": ts | None, "first": the first record's ts}."""
    chunks = [c for c in store.chunks() if store.bounds(c)[0] is None or store.bounds(c)[0] <= t]
    loaded = []
    kf_idx = None
    for c in reversed(chunks):
        recs = store.load(c)
        loaded.insert(0, recs)
        for i in range(len(recs) - 1, -1, -1):
            if recs[i].get("k") == "key" and recs[i]["ts"] <= t:
                kf_idx = i
                break
        if kf_idx is not None:
            break
    state = {}
    info = {"keyframe": None}
    if kf_idx is None:
        # no keyframe before t: start empty and fold whatever there is (a store without one)
        start = [(recs, 0) for recs in loaded]
    else:
        info["keyframe"] = loaded[0][kf_idx]["ts"]
        start = [(loaded[0], kf_idx)] + [(recs, 0) for recs in loaded[1:]]
    for recs, i0 in start:
        for r in recs[i0:]:
            if r["ts"] > t:
                break
            apply_rec(state, r)
    return state, info


# ------------------------------------------------------------------------------------------------ recorder
class HistoryRecorder(object):
    """Turns snapshots (model.Canopy.snapshot(), every tick) and event-center records into change records."""

    def __init__(self, dirpath=None, days=DEFAULT_DAYS, max_mb=DEFAULT_MAX_MB, rssi_step=DEFAULT_RSSI_STEP_DB,
                 mem=None, enabled=True):
        self.mem = mem
        self.store = mem if mem is not None else FileStore(dirpath or paths.HISTORY_DIR)
        self.days = max(1, int(days))
        self.max_bytes = int(max(1.0, float(max_mb)) * 1024 * 1024)
        self.rssi_step = max(1, int(rssi_step))
        self.enabled = bool(enabled)
        self.lock = threading.Lock()
        self.last = None            # mac -> [st, par, hop, rssi] as last written (None: not loaded yet)
        self.agg = {}               # mac -> [min, sum, max, n] of the reports since the last keyframe
        self.seen = {}              # mac -> last_seen of the report counted last
        self.left = {}              # mac -> ts of a "left" event not followed by a report yet
        self.pending = []           # event records waiting for the next tick
        self.day = None
        self.next_key = 0.0
        self.next_retain = 0.0
        self.suspended = False
        self.dropped = 0
        self.written = 0
        self.bytes = None           # the directory's total, kept up to date between retention passes

    def last_root(self, days=3):
        """The newest root start / failure kept ("e" records root_up / root_down, the last `days` day files; the
        ones still waiting for the next tick too): {ts, kind, p} or None. What GET /api/state's runtime shows for a
        root that was up before this Canopy started (its ROOT_UP seen by an earlier run)."""
        with self.lock:
            for e in reversed(self.pending):
                if e.get("kind") in ("root_up", "root_down"):
                    return {"ts": e["ts"], "kind": e["kind"], "p": e.get("p") or {}}
        for chunk in reversed(self.store.chunks()[-max(1, int(days)):]):
            for e in reversed(self.store.load(chunk) or []):
                if e.get("k") == "e" and e.get("kind") in ("root_up", "root_down"):
                    return {"ts": e.get("ts"), "kind": e["kind"], "p": e.get("p") or {}}
        return None

    # -- inputs -------------------------------------------------------------------------------------------
    def on_event(self, rec):
        """An event-center record (canopy/evcenter.py listener): left marks the node; the kinds of EVENT_KINDS are
        kept as "e" records; gone / back / roam are the status and parent changes the ticks write anyway."""
        if not self.enabled:
            return
        kind, mac = rec.get("kind"), rec.get("mac")
        with self.lock:
            if kind == "left" and mac:
                self.left[mac] = rec.get("ts") or time.time()
            elif kind in EVENT_KINDS:
                e = {"k": "e", "ts": round(rec.get("ts") or time.time(), 3), "kind": kind,
                     "sev": rec.get("severity"), "text": rec.get("text")}
                if mac:
                    e["mac"] = mac
                p = rec.get("params") or {}
                small = {k: v for k, v in p.items() if isinstance(v, (int, float, str, bool)) and k != "detail"}
                if small:
                    e["p"] = small
                self.pending.append(e)

    def observe(self, snap, connected=None):
        """One tick: the snapshot's nodes against what was written last. `connected` False (the link to the root is
        down): a node going stale / gone is the monitor being blind, not the node - not written."""
        if not self.enabled:
            return []
        now = snap.get("now") or time.time()
        if connected is None:
            connected = bool((snap.get("source") or {}).get("connected"))
        with self.lock:
            if self.last is None:
                self.last = {}
                if self.mem is None:
                    try:
                        self.last, _ = fold(self.store, now)        # a restart: continue from what the files say
                    except Exception:  # noqa: BLE001 - a damaged store must not stop the recording
                        self.last = {}
            cur = {}
            for mac, d in (snap.get("nodes") or {}).items():
                if d.get("placeholder"):
                    continue
                st = STATUS_OF.get(d.get("status"))
                if st is None:
                    continue
                ls = d.get("last_seen")
                lt = self.left.get(mac)
                if lt is not None:
                    if ls is not None and ls > lt + 0.5:
                        self.left.pop(mac, None)        # it reported again after it left
                    elif st == "gone":
                        self.left.pop(mac, None)
                    else:
                        st = "left"
                rssi = d.get("rssi") if isinstance(d.get("rssi"), int) else None
                cur[mac] = [st, d.get("parent"), d.get("hop") if isinstance(d.get("hop"), int) else None, rssi]
                if ls is not None and ls != self.seen.get(mac):
                    self.seen[mac] = ls
                    if rssi is not None and d.get("status") == "online":
                        a = self.agg.get(mac)
                        if a is None:
                            self.agg[mac] = [rssi, rssi, rssi, 1]
                        else:
                            a[0], a[1], a[2], a[3] = min(a[0], rssi), a[1] + rssi, max(a[2], rssi), a[3] + 1
            recs = []
            ts = round(now, 3)
            for mac, v in cur.items():
                old = self.last.get(mac)
                if old is None:
                    rec = {"k": "c", "ts": ts, "mac": mac, "prev": {}}
                    for i, f in enumerate(FIELDS):
                        rec[f] = v[i]
                    recs.append(rec)
                    self.last[mac] = list(v)
                    continue
                if not connected and v[0] in ("stale", "gone") and old[0] in ("online", "stale"):
                    v = [old[0]] + v[1:]
                ch = {}
                for i, f in enumerate(FIELDS[:3]):
                    if v[i] != old[i]:
                        ch[f] = i
                r_new, r_old = v[3], old[3]
                if (r_new is None) != (r_old is None) or (r_new is not None and (
                        abs(r_new - r_old) >= self.rssi_step or (ch and r_new != r_old))):
                    if not (r_new is None and ch.get("st") is not None and v[0] in ("gone", "left")):
                        ch["rssi"] = 3
                if ch:
                    rec = {"k": "c", "ts": ts, "mac": mac}
                    prev = {}
                    for f, i in ch.items():
                        rec[f] = v[i]
                        prev[f] = old[i]
                        old[i] = v[i]
                    rec["prev"] = prev
                    recs.append(rec)
            events = sorted(self.pending, key=lambda e: e["ts"])
            self.pending = []
            out = []
            day = day_of(now)
            if self.day != day or now >= self.next_key:
                why = "start" if self.day is None else "day" if self.day != day else "hour"
                if self.day is not None and self.day != day:
                    self.suspended = False
                self.day = day
                self.next_key = (int(now // KEY_EVERY_S) + 1) * KEY_EVERY_S
                nodes = {}
                for mac, v in self.last.items():
                    a = self.agg.get(mac)
                    nodes[mac] = list(v) + ([a[0], round(a[1] / float(a[3]), 1), a[2], a[3]] if a else [None, None, None, 0])
                self.agg = {}
                out.append({"k": "key", "ts": ts, "why": why, "nodes": nodes})
            out.extend(events)
            out.extend(recs)
            self._write(out, now)
            return out

    # -- output -------------------------------------------------------------------------------------------
    def _write(self, recs, now):
        if not recs:
            return
        if self.mem is not None:
            self.mem.append(recs)
            self.written += len(recs)
            return
        if now >= self.next_retain:
            self.next_retain = now + RETAIN_EVERY_S
            self.retain(now)
        if self.suspended:
            self.dropped += len(recs)
            return
        data = "".join(json.dumps(r, separators=(",", ":"), ensure_ascii=False) + "\n" for r in recs)
        try:
            os.makedirs(self.store.dir, exist_ok=True)
            with open(self.store.path(day_of(now)), "a", encoding="utf-8") as f:
                f.write(data)
        except OSError as e:
            self.dropped += len(recs)
            paths.warn("history not written: %s" % e)
            return
        self.written += len(recs)
        n = len(data.encode("utf-8"))
        self.bytes = (self.bytes or 0) + n
        if self.bytes > self.max_bytes:
            self.retain(now)

    def retain(self, now=None):
        """Files older than `days`, then the oldest until the total is under the cap; today's file over the cap
        alone suspends the recording until tomorrow. -> the days removed."""
        now = now or time.time()
        if self.mem is not None:
            return []
        cutoff = day_of(now - (self.days - 1) * 86400)
        today = day_of(now)
        removed = []
        files = self.store.files()
        for day, p in files:
            if day < cutoff:
                try:
                    os.remove(p)
                    removed.append(day)
                except OSError:
                    pass
        files = [(d, p) for d, p in files if d not in removed]
        sizes = {}
        for d, p in files:
            try:
                sizes[d] = os.path.getsize(p)
            except OSError:
                sizes[d] = 0
        total = sum(sizes.values())
        for d, p in files:
            if total <= self.max_bytes or d == today:
                break
            try:
                os.remove(p)
                removed.append(d)
                total -= sizes[d]
            except OSError:
                pass
        self.bytes = total
        if total > self.max_bytes:
            if not self.suspended:
                paths.warn("history: %s alone is over the %d MB cap; recording stops until tomorrow"
                           % (today, self.max_bytes // (1024 * 1024)))
            self.suspended = True
        return removed

    def status(self):
        files = self.store.files() if self.mem is None else []
        total = 0
        for _, p in files:
            try:
                total += os.path.getsize(p)
            except OSError:
                pass
        return {"enabled": self.enabled, "dir": getattr(self.store, "dir", None), "files": len(files),
                "bytes": total, "max_bytes": self.max_bytes, "days": self.days, "rssi_step_db": self.rssi_step,
                "oldest": files[0][0] if files else None, "newest": files[-1][0] if files else None,
                "suspended": self.suspended, "dropped": self.dropped, "written": self.written}


# ------------------------------------------------------------------------------------------------ views
class Labeler(object):
    """Names for MACs and parent keys: the live snapshot's labels, labels.json, else the short MAC; a "ph:<bssid>"
    is the root when it is the root's SoftAP (or a hop-1 node's parent), else the relay that owns that AP MAC."""

    def __init__(self, snap, labels=None, extra=None):
        self.nodes = snap.get("nodes") or {}
        self.root = snap.get("root_bssid")
        self.labels = labels or {}
        self.extra = dict(extra or {})          # a saved snapshot's names: for MACs the live tree no longer has
        self.ap = {}
        for m, d in self.nodes.items():
            ap = (d.get("macs") or {}).get("ap")
            if ap and not d.get("placeholder"):
                self.ap[ap] = m

    def __call__(self, key):
        if not key:
            return None
        d = self.nodes.get(key)
        if d is not None:
            return d.get("label")
        if key.startswith("ph:"):
            b = key[3:]
            if b == "root" or b == self.root:
                return "ROOT"
            if b in self.ap:
                return self(self.ap[b])
            return self.extra.get(key) or "? " + b[-8:]
        rec = self.labels.get(key) or {}
        return rec.get("label") or self.extra.get(key) or key[-8:]

    def is_root(self, key, child_hop=None):
        if not key or not key.startswith("ph:"):
            return False
        b = key[3:]
        return b == "root" or b == self.root or child_hop == 1


def state_view(state, lab, at=None):
    """{nodes, tree, counts, kpi} of a folded state, the shape the Replay / Diff views draw."""
    nodes = {}
    for mac, v in state.items():
        st, par, hop, rssi = (list(v) + [None] * 4)[:4]
        nodes[mac] = {"mac": mac, "status": st, "parent": par, "hop": hop, "rssi": rssi, "label": lab(mac),
                      "placeholder": False}
    for mac, d in list(nodes.items()):
        p = d["parent"]
        if p and p not in nodes:
            nodes[p] = {"mac": p, "status": "placeholder", "parent": None, "hop": 0 if lab.is_root(p, d["hop"]) else None,
                        "rssi": None, "label": lab(p), "placeholder": True, "is_root": lab.is_root(p, d["hop"])}
    for d in nodes.values():
        d["parent_label"] = nodes[d["parent"]]["label"] if d["parent"] in nodes else None
    kids = {}
    for m, d in nodes.items():
        if d["parent"] in nodes:
            kids.setdefault(d["parent"], []).append(m)
    for v in kids.values():
        v.sort(key=lambda m: (str(nodes[m]["label"]).lower(), m))
    seen = set()

    def build(m):
        seen.add(m)
        return {"mac": m, "children": [build(c) for c in kids.get(m, []) if c not in seen]}

    roots = sorted([m for m, d in nodes.items() if d["parent"] not in nodes],
                   key=lambda m: (0 if nodes[m].get("is_root") else 1, str(nodes[m]["label"]).lower()))
    tops = [build(r) for r in roots]
    for m in nodes:
        if m not in seen:
            tops.append(build(m))           # a parent cycle
    counts = {s: 0 for s in STATUSES}
    real = [d for d in nodes.values() if not d["placeholder"]]
    for d in real:
        counts[d["status"]] = counts.get(d["status"], 0) + 1
    counts["total"] = len(real)
    online = [d for d in real if d["status"] == "online" and isinstance(d["rssi"], int)]
    worst = min(online, key=lambda d: d["rssi"]) if online else None
    hops = [d["hop"] for d in real if isinstance(d["hop"], int) and d["hop"] >= 0]
    kpi = {"worst": {"mac": worst["mac"], "label": worst["label"], "rssi": worst["rssi"]} if worst else None,
           "max_hop": max(hops) if hops else None,
           "avg_rssi": round(sum(d["rssi"] for d in online) / float(len(online)), 1) if online else None}
    return {"at": at, "nodes": nodes, "tree": {"mac": "__root__", "virtual": True, "children": tops},
            "counts": counts, "kpi": kpi}


def live_state(snap):
    """The live snapshot as a fold state (the same statuses as the recorder writes; left is not known here)."""
    out = {}
    for mac, d in (snap.get("nodes") or {}).items():
        st = STATUS_OF.get(d.get("status"))
        if d.get("placeholder") or st is None:
            continue
        out[mac] = [st, d.get("parent"), d.get("hop") if isinstance(d.get("hop"), int) else None,
                    d.get("rssi") if isinstance(d.get("rssi"), int) else None]
    return out


def frames(store, t0, t1, n, lab, events_max=EVENTS_MAX):
    """The Replay load: the state at t0, then per frame (n over [t0, t1]) the nodes that changed since the frame
    before (their state at the frame's end: flapping inside one frame is folded), the status counts per frame and
    the events of the range (status / parent changes and the "e" records), newest kept when there are more."""
    n = max(1, min(int(n), FRAMES_MAX))
    state, info = fold(store, t0)
    base = {m: list(v) for m, v in state.items()}
    step = (t1 - t0) / float(n)
    out, series, events = [], [], []
    dirty = set()
    edges = 0
    idx = 1
    edge_t = t0 + step

    def flush(ts):
        cnt = {s: 0 for s in STATUSES}
        for v in state.values():
            if v[0] in cnt:
                cnt[v[0]] += 1
        f = {"ts": round(ts, 3), "set": {m: list(state[m]) for m in dirty if m in state}}
        gone = [m for m in dirty if m not in state]
        if gone:
            f["del"] = gone
        out.append(f)
        series.append([round(ts, 3), cnt["online"], cnt["stale"], cnt["gone"], cnt["left"], cnt["unreported"], edges])
        dirty.clear()

    for r in iter_records(store, t0, t1):
        while r["ts"] > edge_t and idx < n:
            flush(edge_t)
            edges = 0
            idx += 1
            edge_t = t0 + step * idx
        k = r.get("k")
        if k == "e":
            events.append({"ts": r["ts"], "kind": r.get("kind"), "sev": r.get("sev"), "mac": r.get("mac"),
                           "text": r.get("text"), "p": r.get("p") or {}})
        elif k == "c":
            prev = r.get("prev") or {}
            if "par" in r and "par" in prev:
                edges += 1
                events.append({"ts": r["ts"], "kind": "parent", "mac": r["mac"], "from": prev.get("par"),
                               "to": r.get("par"), "from_label": lab(prev.get("par")), "to_label": lab(r.get("par"))})
            if "st" in r:
                events.append({"ts": r["ts"], "kind": "status", "mac": r["mac"], "from": prev.get("st"),
                               "to": r.get("st")})
            dirty.add(r["mac"])
        if k == "key":
            # normally the state it already folded to; mark only what differs (a gap in the recording)
            before = {m: list(v) for m, v in state.items()}
            apply_rec(state, r)
            dirty.update(m for m in set(before) | set(state) if before.get(m) != state.get(m))
        else:
            apply_rec(state, r)
    while idx <= n:
        flush(min(edge_t, t1))
        edges = 0
        idx += 1
        edge_t = t0 + step * idx
    truncated = len(events) > events_max
    if truncated:
        events = events[-events_max:]
    macs = set(base)
    for f in out:
        macs.update(f["set"])
    pars = {v[1] for v in base.values() if v[1]} | {v[1] for f in out for v in f["set"].values() if v[1]}
    labels = {m: lab(m) for m in macs | pars}
    for e in events:
        if e.get("mac") and e["mac"] not in labels:
            labels[e["mac"]] = lab(e["mac"])
    roots = [p for p in pars if lab.is_root(p)]
    return {"from": t0, "to": t1, "step": step, "base": base, "frames": out, "series": series,
            "series_cols": ["ts", "online", "stale", "gone", "left", "unreported", "parent_changes"],
            "events": events, "events_truncated": truncated, "labels": labels, "roots": roots,
            "keyframe": info["keyframe"]}


def diff_states(a, b, lab, rssi_db=10):
    """What changed from state a to state b: added, removed, parent / hop / status changes, RSSI moves >= rssi_db."""
    out = {"added": [], "removed": [], "parent": [], "hop": [], "status": [], "rssi": []}
    for m in sorted(set(a) | set(b), key=lambda x: (str(lab(x)).lower(), x)):
        va, vb = a.get(m), b.get(m)
        if va is None:
            out["added"].append({"mac": m, "label": lab(m), "status": vb[0], "parent": vb[1],
                                 "parent_label": lab(vb[1]), "hop": vb[2], "rssi": vb[3]})
            continue
        if vb is None:
            out["removed"].append({"mac": m, "label": lab(m), "status": va[0], "parent": va[1],
                                   "parent_label": lab(va[1]), "hop": va[2], "rssi": va[3]})
            continue
        if va[1] != vb[1]:
            out["parent"].append({"mac": m, "label": lab(m), "from": va[1], "to": vb[1], "from_label": lab(va[1]),
                                  "to_label": lab(vb[1])})
        if va[2] != vb[2] and va[2] is not None and vb[2] is not None:
            out["hop"].append({"mac": m, "label": lab(m), "from": va[2], "to": vb[2], "delta": vb[2] - va[2]})
        if va[0] != vb[0]:
            out["status"].append({"mac": m, "label": lab(m), "from": va[0], "to": vb[0]})
        if isinstance(va[3], int) and isinstance(vb[3], int) and abs(vb[3] - va[3]) >= rssi_db:
            out["rssi"].append({"mac": m, "label": lab(m), "from": va[3], "to": vb[3], "delta": vb[3] - va[3]})
    out["rssi"].sort(key=lambda r: -abs(r["delta"]))
    out["counts"] = {k: len(v) for k, v in out.items()}
    return out


# ------------------------------------------------------------------------------------------------ queries
def query(store, lab, mac=None, t0=None, t1=None, kinds=None, limit=200, cursor=None):
    """GET /api/history: change and event records, newest first, one page. cursor = "<day>:<line>" of the next
    record to look at (files only grow at the end, so a position stays valid)."""
    if not isinstance(store, FileStore):
        raise HistoryError("INVALID", "history queries read the files")
    now = time.time()
    t1 = now if t1 is None else t1
    t0 = t1 - 7 * 86400 if t0 is None else t0
    if t0 > t1:
        raise HistoryError("INVALID", "from: before to")
    try:
        limit = max(1, min(int(limit or 200), PAGE_MAX))
    except (TypeError, ValueError):
        raise HistoryError("INVALID", "limit: 1..%d" % PAGE_MAX)
    want = set(kinds or [])
    bad = want - set(KINDS)
    if bad:
        raise HistoryError("INVALID", "kind: %s (one of %s)" % (",".join(sorted(bad)), ",".join(KINDS)))
    mac = norm_mac(mac) if mac else None
    cur_day, cur_line = None, None
    if cursor:
        try:
            cur_day, cur_line = str(cursor).split(":", 1)
            cur_line = int(cur_line)
            if not re.match(r"^\d{8}$", cur_day):
                raise ValueError
        except ValueError:
            raise HistoryError("INVALID", "cursor: as a page's next_cursor")
    out, nxt = [], None
    days = [d for d in _chunks_in(store, t0, t1)]
    for day in reversed(days):
        if cur_day is not None and day > cur_day:
            continue
        lines = store.lines(day)
        start = len(lines) - 1
        if cur_day == day:
            start = min(start, cur_line)
        for i in range(start, -1, -1):
            line = lines[i]
            if '"k":"key"' in line[:12] or (mac and mac not in line):
                continue
            try:
                r = json.loads(line)
            except ValueError:
                continue
            ts = r.get("ts")
            if not isinstance(ts, (int, float)) or ts > t1:
                continue
            if ts < t0:
                break
            if mac and r.get("mac") != mac:
                continue
            ks = rec_kinds(r)
            if not ks or (want and not want.intersection(ks)):
                continue
            if len(out) >= limit:
                nxt = "%s:%d" % (day, i)
                break
            out.append(view_rec(r, ks, lab))
        if nxt:
            break
    return {"records": out, "next_cursor": nxt, "from": t0, "to": t1, "mac": mac, "kinds": sorted(want),
            "limit": limit}


def view_rec(r, ks, lab):
    v = {"ts": r["ts"], "kinds": ks, "mac": r.get("mac"), "label": lab(r.get("mac")) if r.get("mac") else None}
    if r.get("k") == "e":
        v.update(kind=r.get("kind"), severity=r.get("sev"), text=r.get("text"), params=r.get("p") or {})
        return v
    prev = r.get("prev") or {}
    v["new"] = not prev and all(f in r for f in FIELDS)
    for f in FIELDS:
        if f in r:
            v[f] = r[f]
            if f in prev:
                v["prev_" + f] = prev[f]
    if "par" in r:
        v["par_label"] = lab(r["par"])
        if "par" in prev:
            v["prev_par_label"] = lab(prev["par"])
    return v


class DailyStats(object):
    """GET /api/history/daily: per day the parent changes (topology), status changes, gone / left, records, bytes.
    A past day's numbers are cached by its file's size and mtime."""

    def __init__(self, store):
        self.store = store
        self.cache = {}

    def day(self, day):
        p = self.store.path(day)
        try:
            st = os.stat(p)
        except OSError:
            return None
        key = (st.st_size, st.st_mtime)
        hit = self.cache.get(day)
        if hit and hit[0] == key:
            return hit[1]
        d = {"day": day, "parent": 0, "status": 0, "gone": 0, "left": 0, "rssi": 0, "hop": 0, "events": 0,
             "records": 0, "keyframes": 0, "nodes": 0, "bytes": st.st_size}
        macs = set()
        for line in self.store.lines(day):
            try:
                r = json.loads(line)
            except ValueError:
                continue
            k = r.get("k")
            d["records"] += 1
            if k == "key":
                d["keyframes"] += 1
                macs.update((r.get("nodes") or {}).keys())
            elif k == "e":
                d["events"] += 1
            elif k == "c":
                macs.add(r.get("mac"))
                prev = r.get("prev") or {}
                if "par" in r and "par" in prev:
                    d["parent"] += 1
                if "st" in r and "st" in prev:
                    d["status"] += 1
                    if r["st"] == "gone":
                        d["gone"] += 1
                    elif r["st"] == "left":
                        d["left"] += 1
                if "rssi" in r:
                    d["rssi"] += 1
                if "hop" in r and "hop" in prev:
                    d["hop"] += 1
        d["nodes"] = len(macs)
        self.cache[day] = (key, d)
        return d

    def days(self, n=DEFAULT_DAYS):
        n = max(1, min(int(n), 366))
        out = []
        for day in self.store.chunks()[-n:]:
            d = self.day(day)
            if d:
                out.append(d)
        return out


def series_window(t0, t1, bucket_s=None):
    """The window of GET /api/history/series checked -> (t0, t1, bucket_s): from before to, at most
    SERIES_SPAN_MAX_S apart, and a bucket giving at most SERIES_BUCKETS_MAX buckets (its least value grows with the
    span; the default: 1 h up to 8 days, else 6 h, or that least value when it is more)."""
    if t0 >= t1:
        raise HistoryError("INVALID", "from: before to")
    span = t1 - t0
    if span > SERIES_SPAN_MAX_S:
        raise HistoryError("INVALID", "from / to: at most %d days apart" % (SERIES_SPAN_MAX_S // 86400))
    least = max(SERIES_BUCKET_MIN_S, int(-(-span // SERIES_BUCKETS_MAX)))
    if bucket_s is None:
        bucket_s = max(least, 3600 if span <= 8 * 86400 else 6 * 3600)
    if not least <= bucket_s <= SERIES_SPAN_MAX_S:
        raise HistoryError("INVALID", "bucket_s: %d..%d for this span (at most %d buckets)" % (
            least, SERIES_SPAN_MAX_S, SERIES_BUCKETS_MAX))
    return t0, t1, int(bucket_s)


def series(store, mac, t0, t1, bucket_s, mem_hist=None, now=None):
    """GET /api/history/series: a node's RSSI per bucket (min / avg / max / n) from the keyframes' report statistics,
    the reports kept in memory (P4's 60 min) for the part after the last keyframe, and its parent / status
    changes as markers. The window as series_window() passes it (HistoryError otherwise)."""
    t0, t1, bucket_s = series_window(t0, t1, max(SERIES_BUCKET_MIN_S, int(bucket_s)))
    b = {}

    def put(ts, lo, avg, hi, n):
        if not n:
            return
        k = int((ts - t0) // bucket_s)
        cur = b.get(k)
        if cur is None:
            b[k] = [lo, avg * n, hi, n]
        else:
            cur[0], cur[1], cur[2], cur[3] = min(cur[0], lo), cur[1] + avg * n, max(cur[2], hi), cur[3] + n

    marks = []
    last_kf = None
    prev_kf = None
    for r in iter_records(store, t0 - KEY_EVERY_S, t1):
        k = r.get("k")
        if k == "key":
            v = (r.get("nodes") or {}).get(mac)
            # a keyframe's statistics cover the reports since the keyframe before it: put them in the middle
            mid = r["ts"] if prev_kf is None else (prev_kf + r["ts"]) / 2.0
            prev_kf = r["ts"]
            if r["ts"] > t0:
                last_kf = r["ts"]
            if v and len(v) >= 8 and v[7] and t0 <= mid <= t1:
                put(mid, v[4], v[5], v[6], v[7])
        elif k == "c" and r.get("mac") == mac and r["ts"] > t0:
            prev = r.get("prev") or {}
            if "par" in r:
                marks.append({"ts": r["ts"], "kind": "parent", "from": prev.get("par"), "to": r["par"],
                              "new": "par" not in prev})
            if "st" in r:
                marks.append({"ts": r["ts"], "kind": "status", "from": prev.get("st"), "to": r["st"]})
    # the reports after the last keyframe: the in-memory history (P4) has every one of them
    edge = last_kf if last_kf is not None else t0
    for h in mem_hist or []:
        if h[0] > edge and t0 <= h[0] <= t1 and isinstance(h[1], int):
            put(h[0], h[1], h[1], h[1], 1)
    n_b = int((t1 - t0) // bucket_s) + 1
    rows = []
    for k in range(n_b):
        v = b.get(k)
        if v:
            rows.append([round(t0 + k * bucket_s, 1), v[0], round(v[1] / float(v[3]), 1), v[2], v[3]])
    return {"mac": mac, "from": t0, "to": t1, "bucket_s": bucket_s, "rssi": rows,
            "rssi_cols": ["ts", "min", "avg", "max", "n"], "marks": marks[-2000:]}


# ------------------------------------------------------------------------------------------------ sessions
class SessionReplays(object):
    """A session recording as history: its lines run through a private model (no files written, no source) with
    the event center ticked on the recording's own clock, the changes kept in memory. Built in the background
    (GET /api/replay answers "building" with the progress meanwhile); the last SESSION_CACHE kept."""

    def __init__(self, canopy, rssi_step=DEFAULT_RSSI_STEP_DB):
        self.c = canopy
        self.rssi_step = rssi_step
        self.lock = threading.Lock()
        self.cache = OrderedDict()      # name -> {"key", "state", "progress", "store", "error", ...}

    @staticmethod
    def path(name):
        name = os.path.basename(str(name or ""))
        p = os.path.join(paths.SESSION_DIR, name)
        if not name or not name.endswith(".jsonl") or not os.path.isfile(p):
            raise HistoryError("NOT_FOUND", "session: a name from GET /api/sessions", 404)
        return name, p

    def _key(self, name, p):
        """What makes a built recording stale: its size and mtime; the one being recorded now grows every second,
        so its key is the minute instead (read again at most once a minute)."""
        cur = getattr(self.c, "session_path", None)
        if cur and os.path.basename(cur) == name:
            return ("live", int(time.time() // 60))
        st = os.stat(p)
        return (st.st_size, st.st_mtime)

    def get(self, name, start=True):
        """The entry of a recording, built in the background on first use. One build at a time: another recording
        asked meanwhile is HistoryError BUSY (409); the cache keeps SESSION_CACHE entries, a building one counted."""
        name, p = self.path(name)
        key = self._key(name, p)
        with self.lock:
            e = self.cache.get(name)
            if e is not None and (e["key"] == key or e["state"] == "building"):
                self.cache.move_to_end(name)
                return e
            if not start:
                return None
            busy = [n for n, x in self.cache.items() if x["state"] == "building"]
            if busy:
                raise HistoryError("BUSY", "%s is being read: one recording at a time (try again)" % busy[0], 409)
            e = {"name": name, "key": key, "state": "building", "progress": 0.0, "store": MemStore(), "error": None,
                 "lines": 0, "steps": 0, "t0": None, "t1": None, "started": time.time()}
            self.cache[name] = e
            while len(self.cache) > SESSION_CACHE:
                old = next((n for n, x in self.cache.items() if x["state"] != "building"), None)
                if old is None:
                    break
                del self.cache[old]
        threading.Thread(target=self._build, args=(e, p), daemon=True, name="replay-build").start()
        return e

    def _build(self, e, p):
        try:
            build_session(p, e, self.c.period, self.rssi_step)
            e["state"] = "ready"
        except Exception as ex:  # noqa: BLE001 - shown to the user, not raised in a thread
            e["state"], e["error"] = "error", "%s: %s" % (type(ex).__name__, ex)
        e["progress"] = 1.0

    @staticmethod
    def info(e):
        return {k: e[k] for k in ("name", "state", "progress", "error", "lines", "steps", "t0", "t1", "step_s")
                if k in e}


def session_bounds(p):
    """(first ts, last ts) of a session file without reading all of it."""
    t0 = t1 = None
    try:
        with open(p, "rb") as f:
            for _ in range(50):
                line = f.readline()
                if not line:
                    break
                try:
                    t0 = json.loads(line.decode("utf-8", "replace")).get("ts")
                except (ValueError, AttributeError):
                    continue
                if t0 is not None:
                    break
            f.seek(0, 2)
            size = f.tell()
            f.seek(max(0, size - 8192))
            for line in reversed(f.read().splitlines()):
                try:
                    t1 = json.loads(line.decode("utf-8", "replace")).get("ts")
                except (ValueError, AttributeError):
                    continue
                if t1 is not None:
                    break
    except OSError:
        pass
    return t0, t1


def build_session(p, e, period, rssi_step=DEFAULT_RSSI_STEP_DB, max_steps=SESSION_STEPS_MAX):
    from .evcenter import EventCenter
    from .model import Canopy
    t0, t1 = session_bounds(p)
    if t0 is None or t1 is None:
        raise HistoryError("INVALID", "the session has no timestamps (a plain text capture)")
    e["t0"], e["t1"] = t0, t1
    size = max(1, os.path.getsize(p))
    c = Canopy(period=period, record=False)      # the report period: the live one
    evc = EventCenter(c)
    rec = HistoryRecorder(mem=e["store"], rssi_step=rssi_step)
    evc.listeners.append(rec.on_event)
    step = max(5.0, (t1 - t0) / float(max_steps))
    e["step_s"] = step
    tick = t0 + step

    def do_tick(ts):
        snap = c.snapshot(now=ts)
        evc.tick(snap)
        rec.observe(snap, connected=True)
        e["steps"] += 1

    done = 0
    with open(p, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            done += len(line)
            line = line.rstrip("\r\n")
            if not line.startswith("{"):
                continue
            try:
                r = json.loads(line)
            except ValueError:
                continue
            if not isinstance(r, dict) or "raw" not in r or not isinstance(r.get("ts"), (int, float)):
                continue
            ts = r["ts"]
            while ts >= tick:
                do_tick(tick)
                tick += step
            c.ingest(r["raw"], ts=ts)
            e["lines"] += 1
            if e["lines"] % 500 == 0:
                e["progress"] = min(0.99, done / float(size))
    if tick - step < t1:
        do_tick(t1)
    e["t1"] = max(t1, e["store"].recs[-1]["ts"] if e["store"].recs else t1)
