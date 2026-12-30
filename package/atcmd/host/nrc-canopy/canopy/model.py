"""The tree model: node records and the Canopy state (ingest, snapshot)."""
import contextlib
import io
import json
import os
import sys
import threading
import time
from collections import deque

from . import aprule, csvutil
from . import paths
from .labels import Labels
from .protocol import (
    DISC_MULT, EVENTS_PER_NODE, GLOBAL_EVENTS, LINE_PREFIX, NODE_HIST_MAX, NODE_HIST_S, PERIOD_TBL, REPORT_KEYS,
    REPORT_KEYS_EXT, STALE_MULT, WSIO_TREE_ROW_RE, norm_mac, normalize_console_line, parse_console_line, parse_macs,
    rssi_band)

# the @C kinds Canopy reads (protocol.parse_console_line): what the adapters build from the root's URCs
# (ingest_event) and what a recording of them holds. The old Canopy root's own kinds (its FOTA session "fota",
# FOTA_NACK "nack", its scan answer "scan") are only logged, as plain lines.
EVENT_KINDS = ("rep", "ev", "ack", "nbr", "cfg", "nstat")
# data_dir/canopy_state.json of before (the old Canopy root's CTRL counters) is neither read nor written nor removed


class SourceBusy(Exception):
    """Another connect / disconnect holds the source switch (HTTP 409 BUSY)."""


# ----------------------------------------------------------------------------
# state model
# ----------------------------------------------------------------------------
def as_flag(v):
    """A yes / no value as a bool (True/False, 1/0, "1"/"0", "true"/"false", "yes"/"no"); None for anything else."""
    if isinstance(v, bool):
        return v
    if isinstance(v, int):
        return v != 0 if v in (0, 1) else None
    if isinstance(v, str):
        s = v.strip().lower()
        if s in ("1", "true", "yes", "on", "y"):
            return True
        if s in ("0", "false", "no", "off", "n"):
            return False
    return None


def canopy_flag(fw, override, reported):
    """(canopy, canopy_from) of a node: the firmware's own flag (a report's `canopy`, kept as ext.canopy: the SDK
    node info's caps bit 0) wins, then the operator's override (labels.json canopy_override), then the evidence (a
    node that sent any @C REPORT / EVENT / ACK - an application frame, not the SDK node info every firmware answers -
    runs the app); else unknown (None) - e.g. a node only the root's node table lists, or one only the SDK node info
    of an older firmware (no caps) was heard from."""
    v = as_flag(fw)
    if v is not None:
        return v, "fw"
    if override is not None:
        return bool(override), "override"
    if reported:
        return True, "report"
    return None, None


class NodeRec:
    __slots__ = ("mac", "report", "last_seen", "first_seen", "events", "reports", "last_seq", "seq_loss",
                 "last_parent", "last_ack", "hist", "app_seen", "rep_ts", "nbr", "nbr_ts", "nbr_via", "cfg",
                 "cfg_ts", "nstat")

    def __init__(self, mac):
        self.mac = mac
        self.report = {}
        self.last_seen = None
        self.first_seen = None
        self.events = deque(maxlen=EVENTS_PER_NODE)
        self.reports = 0
        self.last_seq = None
        self.seq_loss = 0
        self.last_parent = None
        self.last_ack = None
        self.hist = deque(maxlen=NODE_HIST_MAX)    # [ts, rssi, snr, bssid] per REPORT / EVENT, NODE_HIST_S long
        self.app_seen = False       # a line of the node's application came (not only the SDK node info)
        self.rep_ts = None          # when its report (REPORT / EVENT / node info) last came
        # its neighbors (protocol.decode_nbr_block: the SDK node info's +WSIONBR, a LINKSTAT, EVENT NBR) as the
        # latest of them gave them, when, and which carried them
        self.nbr = None
        self.nbr_ts = None
        self.nbr_via = None
        # its tree settings as its last CTRL CFG answers (EVENT CFG) gave them: name -> {v, res, ts, sub}, res the
        # item's result (live / next: in force / at the next start; range / ro / nvs / na ...); None: never read
        self.cfg = None
        self.cfg_ts = None
        # the test build's field diagnostics as its last answers gave them (EVENT STAT / SCINFO, asked by POST
        # /api/node/<mac>/stat): kind -> the decoded answer with its ts; None: never asked
        self.nstat = None


class Canopy:
    def __init__(self, period=300.0, record=True):
        self.lock = threading.RLock()
        self.cond = threading.Condition(self.lock)
        self.period = float(period)
        self.nodes = {}
        self.whitelist = {}
        self.events = deque(maxlen=GLOBAL_EVENTS)
        self.rep_win = deque()               # timestamps of REPORT/EVENT frames, last 10 min (reports/min KPI)
        self.samples = deque(maxlen=240)     # [ts, online, stale, disconnected, reports_per_min, seq_loss] every 15 s
        self._last_sample = 0.0
        self.ev_id = 0
        self.lines_total = 0
        self.parsed_total = 0
        self.rate_win = deque()
        self.source = None
        self.source_info = {"type": "none", "connected": False, "detail": ""}
        self.labels = Labels(paths.LABELS_FILE)
        # nodes the root lists (`wsio tree`, AT+WSIOTREE?) that may not have sent a Canopy REPORT /
        # EVENT yet: mac -> {ts, src, hop, parent|bssid, path, rssi}; unicast to them is allowed ("unreported")
        self.tree_known = {}
        self.ap_hint = {}                    # STA MAC -> its SoftAP MAC learnt outside a report (a node table row)
        # the latest read of the root's node table (an AT root's AT+WSIOTREE?): {ts, macs, truncated}; None: no read
        # from this source. The tree map draws the nodes it lists only (snapshot(): in_table) - the root's table
        # holds the nodes whose word reached it since its boot, what Canopy remembers besides is offline
        self.table_read = None
        # a relay's SoftAP MAC -> its STA MAC when nothing else says (canopy/aprule.py; Settings -> Relay MAC)
        self.ap_rule, self.ap_rule_saved = aprule.load()
        self._taps = []                      # LineWaiter-like callables fed every received line (adapter replies)
        self._taps_lock = threading.Lock()
        self.switch_lock = threading.Lock()  # set_source(): one connect / disconnect at a time (switching())
        # the root's SoftAP stations as its last AT+WSTAINFO read had them (adapters/at_common.py, the root stat
        # poll): STA MAC -> {aid, rssi, snr, tx_mcs, rx_mcs, ts} - the root side of each direct child's link (a relay's
        # children are its stations, not the root's); replaced by every read, emptied at a root restart
        self.sta_info = {}
        self.sta_info_ts = None
        self.root_bssid = None               # the root's SoftAP MAC (its ROOT_UP, else hop-1 reports)
        self.root_bssid_from = None
        # a FOTA chain job (canopy/fota_job.py) holds an AT root's link: the node-table poller, settings, raw lines,
        # root control and sends stay off it (409 BUSY_FOTA) until the job ends
        self.fota_job_link = False
        self.link_owner = None      # the FOTA job's thread while it holds the AT link (adapters/base.py)
        # a Root FOTA (canopy/rootfw.py) from its start to its end, the root's reboot and the confirm included:
        # the operator's and the pollers' work on the root waits (link_busy()); the radio side runs on
        self.rootfw_busy = False
        self.fota_job = None                 # canopy/fota_job.py, set by the API
        self.send_job = None                 # canopy/control.py, set by the API
        self.ack_hooks = []                  # callables fed every CTRL_ACK (data dict) as it is ingested
        self.cfg_hooks = []                  # ... every EVENT CFG (a node's tree settings: the `cfg` event)
        # callables fed every event pushed to the stream (and derived roams), under self.lock: the event center
        # (canopy/evcenter.py). They must be quick and must not wait on anything.
        self.event_hooks = []
        # callables fn(adapter, why, restored) once an AT root's SoftAP is up and answers (adapters/at_common.py:
        # the link's first status, and a while after each ROOT_UP), off the reader thread: they may send commands
        self.root_ready_hooks = []
        # callables fn(adapter, what, info) when an AT root may be up without its SoftAP: "boot" (+BOOT) or
        # "no_softap" (the link up, AT+WSIO? no SoftAP or no answer), "lost" (a table read failed after one that
        # worked, AT+WSIO? no SoftAP); quick, no commands ("boot" comes on the reader
        # thread): canopy/rootauto.py only takes note there
        self.root_state_hooks = []
        self.started_at = time.time()        # this Canopy's start (the runtime card: Canopy's own uptime)
        self.session_path = None
        self.session_fh = None
        if record:
            self._open_session()
        self.load_whitelist_file()

    # -- the session recording (sessions/*.jsonl; its upkeep: canopy/recorder.py) -------------------------------
    def _open_session(self):
        os.makedirs(paths.SESSION_DIR, exist_ok=True)
        base = os.path.join(paths.SESSION_DIR, time.strftime("%Y%m%d-%H%M%S"))
        path, n = base + ".jsonl", 1
        while os.path.exists(path):
            path = "%s-%d.jsonl" % (base, n)
            n += 1
        self.session_fh = open(path, "a", encoding="utf-8")
        self.session_path = path

    def _close_session(self):
        if self.session_fh:
            try:
                self.session_fh.close()
            except OSError:
                pass
        self.session_fh = None
        self.session_path = None

    def set_recording(self, on):
        """Start writing the console lines to a new sessions/*.jsonl, or stop. -> the file written now (or None)."""
        with self.lock:
            if on and not self.session_fh:
                try:
                    self._open_session()
                except OSError:
                    self._close_session()
            elif not on:
                self._close_session()
            return self.session_path

    def rollover_session(self):
        """Go on in a new file (the old one becomes an ordinary recording the upkeep may remove)."""
        with self.lock:
            if self.session_fh:
                self._close_session()
                try:
                    self._open_session()
                except OSError:
                    self._close_session()
            return self.session_path

    # -- settings ------------------------------------------------------------
    def set_period(self, p):
        with self.lock:
            self.period = min(float(PERIOD_TBL[-1]), max(1.0, float(p)))     # root CLI: period 1..86400 s

    # -- whitelist -------------------------------------------------------------
    def load_whitelist_csv(self, text, save=True):
        wl = {}
        rdr = csvutil.reader(io.StringIO(text))
        for row in rdr:
            if not row or not row[0].strip() or row[0].strip().startswith("#"):
                continue
            first = row[0].strip().lower()
            if first in ("mac", "sta", "sta_mac"):
                continue
            mac = norm_mac(first)
            if not mac or len(mac.split(":")) != 6:
                continue
            row = [c.strip() for c in row] + ["", "", ""]
            wl[mac] = {"label": row[1] or "", "location": row[2] or "", "group": row[3] or ""}
        with self.lock:
            self.whitelist = wl
        if save:
            try:
                with open(paths.WHITELIST_FILE, "w", encoding="utf-8") as f:
                    f.write(text if text.endswith("\n") else text + "\n")
            except OSError:
                pass
        return len(wl)

    def load_whitelist_file(self):
        try:
            with open(paths.WHITELIST_FILE, "r", encoding="utf-8") as f:
                self.load_whitelist_csv(f.read(), save=False)
        except OSError:
            pass

    def whitelist_csv(self):
        out = io.StringIO()
        w = csvutil.writer(out)
        w.writerow(["mac", "label", "location", "group"])
        with self.lock:
            for mac, e in sorted(self.whitelist.items()):
                w.writerow([mac, e["label"], e["location"], e["group"]])
        return out.getvalue()

    # -- ingest ----------------------------------------------------------------
    def _push_event(self, kind, raw, data, ts):
        self.ev_id += 1
        ev = {"id": self.ev_id, "ts": ts, "kind": kind, "raw": raw}
        if data is not None:
            ev["data"] = data
        self.events.append(ev)
        self.cond.notify_all()
        self._hook(ev)
        return ev

    def _hook(self, ev):
        for fn in self.event_hooks:
            try:
                fn(ev)
            except Exception as e:  # noqa: BLE001 - a hook's bug must not stop the ingest
                paths.warn("event hook failed: %s: %s" % (type(e).__name__, e))

    def _node(self, mac, ts):
        n = self.nodes.get(mac)
        if n is None:
            n = NodeRec(mac)
            n.first_seen = ts
            self.nodes[mac] = n
        return n

    def ingest(self, line, ts=None, src=None, tap=True):
        """One received line. `src`: the source it came from; a line of a source that is no longer the current one
        (a replaced adapter's reader finishing) is dropped. None: Canopy's own notes, always kept. The line taps of
        `src` (a command waiting for its reply) see it only when it is from that source's own stream: tap=False for
        what is not the root's answer (a log port's line, an event turned into an `@C` line)."""
        if src is not None and src is not self.source:
            return
        ts = ts or time.time()
        # prompt and colour codes go before any matcher
        line = normalize_console_line(line)
        if not line.strip():
            return
        if tap and src is not None and self._taps and not line.startswith("[console] "):
            with self._taps_lock:
                taps = [fn for origin, fn in self._taps if origin is src]
            for fn in taps:
                fn(line)
        kind, data = parse_console_line(line)
        with self.lock:
            if src is not None and src is not self.source:
                return                       # replaced while this line was on its way
            self.lines_total += 1
            self.rate_win.append(ts)
            while self.rate_win and self.rate_win[0] < ts - 5:
                self.rate_win.popleft()
            if self.session_fh:
                rec = {"ts": round(ts, 3), "raw": line}
                if data is not None:
                    rec["t"] = kind
                try:
                    self.session_fh.write(json.dumps(rec, separators=(",", ":")) + "\n")
                    self.session_fh.flush()
                except OSError:
                    pass
            if data is None:
                # a plain console line: a `wsio tree` row (a sample root's console, its log port) feeds the node
                # table; anything else (the old Canopy root's `canopy stats` / nonce / FOTA text too) is only logged
                m = WSIO_TREE_ROW_RE.search(line)
                if m:
                    par = m.group(5).lower()
                    self._note_tree_node(m.group(3), ts, "tree", hop=int(m.group(4)), rssi=int(m.group(6)),
                                         parent=par if par == "root" else norm_mac(par), path=m.group(1),
                                         kids=int(m.group(7)) if m.group(7) else None)
                self._push_event("log", line, None, ts)
                return
            self.parsed_total += 1
            n = self._node(data["mac"], ts)
            n.last_seen = ts
            if data.get("src") != "sdk":
                n.app_seen = True
            # header seq is per sender and on every line (rep/ev/ack): gaps = frames the root missed
            seq = data.get("seq")
            if isinstance(seq, int):
                if n.last_seq is not None:
                    gap = (seq - n.last_seq) & 0xFFFF
                    if 1 < gap < 0x8000:
                        n.seq_loss += gap - 1
                n.last_seq = seq
            if isinstance(data.get("nbr"), list):
                n.nbr, n.nbr_ts, n.nbr_via = data["nbr"], ts, data.get("via")
            if kind in ("rep", "ev"):
                # an EVENT carries the REPORT TLVs too, so both refresh the node's report
                n.reports += 1
                n.rep_ts = ts
                self.rep_win.append(ts)
                while self.rep_win and self.rep_win[0] < ts - 600:
                    self.rep_win.popleft()
                prev_bssid = n.report.get("bssid")
                had_bssid = "bssid" in n.report
                n.report.update({k: v for k, v in data.items() if k in REPORT_KEYS or k in REPORT_KEYS_EXT or k == "seq"})
                if isinstance(data.get("nstat"), dict):
                    self._note_nstat(n, data["nstat"], ts)                # EVENT STAT: its whole answer too
                if "bssid" in data or data.get("hop") == -1:
                    n.report["bssid"] = data.get("bssid")       # absent/zero BSSID or hop -1 = detached
                if n.report.get("bssid"):
                    n.last_parent = n.report["bssid"]
                    if data.get("hop") == 1:
                        self._note_root_bssid(n.report["bssid"], "hop-1 bssid")
                if isinstance(data.get("rssi"), int):
                    n.hist.append([ts, data["rssi"], data.get("snr"), n.report.get("bssid")])
                    while n.hist and n.hist[0][0] < ts - NODE_HIST_S:
                        n.hist.popleft()
                if kind == "ev":
                    n.events.append(dict(data, ts=ts))
                    if data.get("ev") == "reboot":
                        n.report["up"] = data.get("up", 0)
                elif had_bssid and prev_bssid and n.report.get("bssid") and prev_bssid != n.report["bssid"]:
                    # parent changed between two plain reports (the ROAM event was lost)
                    roam = {"ts": ts, "t": "ev", "ev": "roam", "mac": data["mac"], "pbssid": prev_bssid,
                            "bssid": n.report["bssid"], "rssi": n.report.get("rssi"), "derived": True}
                    n.events.append(roam)
                    self._hook({"id": None, "ts": ts, "kind": "ev", "raw": line, "data": roam})
            elif kind == "ack":
                n.last_ack = dict(data, ts=ts)
                for k in ("report_mode", "report_period", "nbr_n"):     # a CTRL RCFG's: what the node runs now
                    if k in data:
                        n.report[k] = data[k]
                n.events.append(dict(data, ts=ts))
                for fn in self.ack_hooks:
                    fn(data)
            elif kind == "cfg":
                self._note_cfg(n, data, ts)
                for fn in self.cfg_hooks:
                    fn(data)
                # the stream keeps its line (the items in it) and a summary, not ~40 item dicts per event: kept on
                # the node above, and GLOBAL_EVENTS of them would be ~16 KB each
                data = dict({k: v for k, v in data.items() if k != "items"}, n=len(data.get("items") or ()))
            elif kind == "nstat" and isinstance(data.get("nstat"), dict):
                self._note_nstat(n, data["nstat"], ts)                    # EVENT SCINFO
            self._push_event(kind, line, data, ts)

    @staticmethod
    def _note_nstat(n, d, ts):
        """A field diagnostic's answer (EVENT STAT / SCINFO) kept on the node by its kind, with when it came."""
        kind = d.get("kind")
        if kind in ("stat", "scinfo"):
            st = dict(n.nstat or {})
            st[kind] = dict(d, ts=ts)
            n.nstat = st

    def note_sta_info(self, src, rows, ts=None):
        """An AT root's AT+WSTAINFO read (adapters/at_common.py): its stations' rows [{mac, aid, rssi, snr, tx_mcs,
        rx_mcs}] replace what the last one gave. A read of a replaced source is dropped."""
        ts = ts or time.time()
        with self.lock:
            if src is not None and src is not self.source:
                return
            self.sta_info = {norm_mac(r["mac"]): dict({k: v for k, v in r.items() if k != "mac"}, ts=ts)
                             for r in rows if r.get("mac")}
            self.sta_info_ts = ts

    @staticmethod
    def _note_cfg(n, data, ts):
        """An EVENT CFG: each item's value in force and its result kept on the node (a SET's: what it runs after it).
        An id the node does not know, or one it had no memory for, carries no value: not kept. Recorded with the
        session like every event (sessions/*.jsonl), so a replay rebuilds it as it rebuilds the reports."""
        items = data.get("items")
        if not isinstance(items, list):
            return
        # kept as (v, res, ts, sub) tuples, the names and results interned: ~40 per node on a full read, 204 nodes
        cfg = dict(n.cfg or {})
        sub = sys.intern(str(data.get("sub")))
        for x in items:
            if not isinstance(x, dict) or not x.get("key") or x.get("res") in ("key", "nomem"):
                continue
            cfg[sys.intern(str(x["key"]))] = (x.get("v"), sys.intern(str(x.get("res"))), ts, sub)
        n.cfg, n.cfg_ts = cfg, ts

    # -- adapters ----------------------------------------------------------------------
    def add_tap(self, fn, origin):
        """Feed `fn` every line `origin` (a source) ingests from its own stream (ingest(src=origin, tap=True))."""
        with self._taps_lock:
            self._taps.append((origin, fn))

    def remove_tap(self, fn):
        with self._taps_lock:
            self._taps = [(o, f) for o, f in self._taps if f is not fn]

    def ingest_event(self, ev, raw=None, ts=None, src=None):
        """A normalised event from an adapter (adapters/base.py). The `@C` kinds go through ingest() as the line the
        root would have printed (recorded, replayable); "tree" / "root" / "macs" update the side tables. `src`: the
        adapter it came from; an event of one that is no longer the current source is dropped (a late ROOT_UP must
        not land on the next root)."""
        ts = ts or time.time()
        t = ev.get("t")
        if t in EVENT_KINDS:
            # made here, not printed by the root: never part of a command's reply
            self.ingest(LINE_PREFIX + json.dumps(ev, separators=(",", ":")), ts, src=src, tap=False)
            return
        with self.lock:
            if src is not None and src is not self.source:
                return
            if t == "tree":
                mac = norm_mac(ev.get("mac"))
                if not mac:
                    return
                par = ev.get("parent")
                self._note_tree_node(mac, ts, ev.get("src") or "at",
                                     hop=ev.get("hop"), rssi=ev.get("rssi"), kids=ev.get("kids"), path=ev.get("path"),
                                     parent=par if par == "root" else norm_mac(par), bssid=norm_mac(ev.get("bssid")),
                                     canopy=as_flag(ev.get("canopy")))      # the proposed FW flag, should a row carry it
                if ev.get("ap"):
                    self.ap_hint[mac] = norm_mac(ev["ap"])
            elif t == "macs":
                if ev.get("mac") and ev.get("ap"):
                    self.ap_hint[norm_mac(ev["mac"])] = norm_mac(ev["ap"])
            elif t == "root":
                if ev.get("state") == "up" and ev.get("mac"):
                    self._note_root_bssid(ev["mac"], "root line")
                prev = self.source_info.get("root") or {}
                self.source_info["root"] = {k: v for k, v in ev.items() if k != "t"}
                self.source_info["root"]["ts"] = ts
                # the root's start as Canopy saw it (its ROOT_UP): kept by AT+WSIO? reads, until the next one
                if ev.get("state") == "up":
                    self.source_info["root"].update(up_ts=ts, up_restored=bool(ev.get("restored")))
                elif prev.get("up_ts") and ev.get("state") != "boot":
                    # a reset ("boot") forgets it: the root is up again at its next ROOT_UP
                    self.source_info["root"].update(up_ts=prev["up_ts"], up_restored=prev.get("up_restored"))
                self._push_event("root", raw or "[console] root %s" % ev.get("state"), dict(ev), ts)
            elif t == "left":
                # a station left the root's SoftAP (AT: +WEVENT STA_DISCONNECT / wsio-console [LEFT])
                mac = norm_mac(ev.get("mac"))
                if mac:
                    self._push_event("left", raw or "[console] %s left the root" % mac, {"t": "left", "mac": mac}, ts)
                    self.sta_info.pop(mac, None)
            elif t == "wsio":
                # the root's TX_RESULT / RX_DROP / TREE_FAIL (adapters/wsio_app.py wsio_event): the event stream
                # (kind "root_wsio"; the event center, a send job's rows by the TX id) - not a node's line
                data = {k: v for k, v in ev.items() if k != "t"}
                if data.get("mac"):
                    data["mac"] = norm_mac(data["mac"])
                self._push_event("root_wsio", raw or "[console] root %s" % ev.get("ev"), data, ts)

    def note_table_read(self, src, macs, truncated=False, ts=None, ages=None):
        """An AT root's node table as read (AT+WSIOTREE? OK): the set the tree map draws. TRUNCATED (the table
        shrank while it was read, a row may have been skipped): the rows read are added, none dropped this time.
        ages: mac -> the row's age_ms (the time since the root last heard the node: any WSIO frame of it, its report,
        an answer), of this read's rows only - a node's last word at the root is ts - age (tree_known heard_ts, kept
        for when the table no longer lists it)."""
        ts = ts or time.time()
        macs = {m for m in (norm_mac(x) for x in macs) if m}
        rows = {}
        for m, a in (ages or {}).items():
            m = norm_mac(m)
            if m and isinstance(a, (int, float)) and a >= 0:
                rows[m] = float(a)
        with self.lock:
            if src is not None and src is not self.source:
                return
            prev = self.table_read
            if truncated and prev:
                macs |= prev["macs"]
            self.table_read = {"ts": ts, "macs": macs, "truncated": bool(truncated), "ages": rows,
                               "reset_ts": (prev or {}).get("reset_ts")}     # the last restart, kept
            for m, a in rows.items():
                k = self.tree_known.get(m)
                if k is not None:
                    k["heard_ts"] = max(k.get("heard_ts") or 0.0, ts - a / 1000.0)

    def note_table_reset(self, src, why, ts=None):
        """The root restarted (its +BOOT, a ROOT_UP, a SoftAP found gone): its node table starts empty, so the tree
        map draws no node until a read lists it again - each node as its report reaches the restarted root, not the
        table of before the restart until the first read that works."""
        ts = ts or time.time()
        with self.lock:
            if src is not None and src is not self.source:
                return
            self.sta_info = {}      # the restarted root's stations: none until its next AT+WSTAINFO read
            if self.table_read is None:
                return              # no table read from this source yet: nothing drawn from one
            n = len(self.table_read["macs"])
            self.table_read = {"ts": ts, "macs": set(), "truncated": False, "ages": {}, "reset": why, "reset_ts": ts}
        if n:
            self.ingest("[console] root %s: its node table starts empty (%d node(s) drawn again as they report)" %
                        ({"boot": "reset", "up": "up"}.get(why, why), n), ts, src=src, tap=False)

    def _note_tree_node(self, mac, ts, src, **kw):
        mac = norm_mac(mac)
        if not mac:
            return
        k = self.tree_known.setdefault(mac, {"first_ts": ts, "srcs": []})
        k.update({kk: v for kk, v in kw.items() if v is not None}, ts=ts, src=src)
        if src not in k["srcs"]:
            k["srcs"].append(src)

    def _note_root_bssid(self, mac, how):
        """The root never reports itself: its SoftAP MAC comes from a root line or a hop-1 node's parent BSSID.
        A root line wins; otherwise the latest hop-1 BSSID (the root was replaced)."""
        mac = norm_mac(mac)
        if not mac or mac == self.root_bssid or (self.root_bssid_from == "root line" and how != "root line"):
            return
        self.root_bssid, self.root_bssid_from = mac, how

    # -- events API ------------------------------------------------------------
    def events_since(self, since, wait=0.0, limit=500):
        deadline = time.monotonic() + wait
        with self.lock:
            while True:
                evs = [e for e in self.events if e["id"] > since]
                if evs or wait <= 0:
                    break
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    break
                self.cond.wait(min(remaining, 1.0))
            if len(evs) > limit:
                evs = evs[-limit:]
            return {"next": self.ev_id, "events": evs, "dropped": bool(evs) and evs[0]["id"] > since + 1}

    # -- snapshot ---------------------------------------------------------------
    def node_status(self, n, now, tree=None, table=None, mac=None):
        """online / stale / disconnected by the last time the node was heard of: its own lines (n.last_seen: a
        report, event, ack, the SDK node info) or the root listing it (tree: its tree_known row - an AT root's
        AT+WSIOTREE? read every few s, a STA_CONNECT, `wsio tree`). A node the root keeps listing stays online
        though it sends nothing; one gone from the root's reads ages out like a silent one. n None: a node only the
        root's table knows: online while the root lists it as well - the root (36fddf12b on) makes a table row only from
        the node's own report / query answer, so a listed node has an uplink; "unreported" is no longer a status
        (`direct` in the node record says whether the node's own lines reached Canopy).

        table (an AT root's latest table read, Canopy.table_read; None: no table read from this source - a CLI root,
        the simulator, a replay - and the listing time above counts): the root's own word instead - the row's age_ms,
        when the root last heard the node (heard_ts); a row stays in the root's table up to its age limit (2.1 x the
        nodes' heartbeat_s) or until the node leaves its parent, so a node switched off stays listed long after it
        went quiet. And a node the latest read does not list is at best stale (the root has not heard it since its
        table restarted, or aged it out): it is not drawn either."""
        heard = self.heard_ts(n, tree, table, mac)
        seen = [t for t in ((n.last_seen if n else None), heard) if t is not None]
        if not seen:
            return "unseen"
        age = now - max(seen)
        if age > DISC_MULT * self.period:
            return "disconnected"
        if age > STALE_MULT * self.period:
            return "stale"
        if table is not None and mac not in table["macs"]:
            return "stale"
        return "online"

    @staticmethod
    def heard_ts(n, tree, table, mac):
        """When the root last heard the node, by its table (table: Canopy.table_read; the latest read's row age,
        else the last one that listed it), or when the root last listed it (no table read: a CLI root's `wsio tree`,
        the simulator). None: never."""
        k = tree or {}
        if table is None:
            return k.get("ts")
        a = table.get("ages", {}).get(mac)
        if a is not None:
            return table["ts"] - a / 1000.0
        if mac in table["macs"]:
            # listed without an age of this read (kept by a TRUNCATED read, a row without one): as listed then
            return k.get("heard_ts") or k.get("ts")
        return k.get("heard_ts")

    @staticmethod
    def root_row(table, mac, now):
        """(root_age_s, root_row_ts) of GET /api/state's node: the root's last AT+WSIOTREE? row of it - age_ms / 1000
        plus the time since that read, and the read's time - or (None, None) when the latest read has no row of it
        (none since a root restart, a read that skipped it, no table read at all)."""
        if table is None:
            return None, None
        a = table.get("ages", {}).get(mac)
        if a is None:
            return None, None
        return round(a / 1000.0 + max(0.0, now - table["ts"]), 1), table["ts"]

    def _root_fields(self, d, n, k, tbl, mac, now):
        """A node's word at the root (snapshot()): root_age_s / root_row_ts - the latest AT+WSIOTREE? row of it
        (GET /api/state contract: root_age_s = the row's age_ms / 1000 + the time since that read, root_row_ts = that
        read's time; both null when the latest read has no row of it, never an older read's) - and heard_ts /
        heard_age: the last word of it Canopy knows of, its own line or the root's row, what the status counts from."""
        d["root_age_s"], d["root_row_ts"] = self.root_row(tbl, mac, now)
        heard = [t for t in ((n.last_seen if n else None), self.heard_ts(n, k, tbl, mac)) if t is not None]
        d["heard_ts"] = max(heard) if heard else None
        d["heard_age"] = round(now - d["heard_ts"], 1) if heard else None

    @staticmethod
    def _topo(r, k, rep_ts=None):
        """A reported node's place (hop, path, bssid, rssi, snr, kids) from its report r, each field it lacks from
        its node table row k (None: none); par: the table's parent ("root" / a STA MAC) when the report places the
        node nowhere (no hop, bssid or path). A table row read after the report (rep_ts) that names another parent
        BSSID: the node moved since its report (a roam, a parent set) - the row's BSSID and hop, and no path (the
        report's is the old parent's) until the node's next report (the AT adapter asks it, at_common)."""
        p = r.get("path")
        t = {"hop": r.get("hop"), "path": p if isinstance(p, str) and p else None, "bssid": r.get("bssid"),
             "rssi": r.get("rssi"), "snr": r.get("snr"), "kids": r.get("kids"), "par": None}
        if not k:
            return t
        if (k.get("bssid") and t["bssid"] and k["bssid"] != t["bssid"] and t["hop"] != -1 and
                rep_ts is not None and k.get("ts") is not None and k["ts"] > rep_ts):
            t["bssid"], t["path"] = k["bssid"], None
            if k.get("hop") is not None:
                t["hop"] = k["hop"]
        placed = t["hop"] is not None or t["bssid"] or t["path"]
        for key in ("hop", "path", "bssid", "rssi", "snr", "kids"):
            if t[key] is None and k.get(key) is not None:
                t[key] = k[key]
        if not placed:
            t["par"] = k.get("parent")
        return t

    def snapshot(self, now=None, rule=None):
        """The state now. `now` given: on that clock instead (a recording run through a private model,
        canopy/history.py); the KPI samples are then left alone. `rule`: another relay MAC rule than the one in
        force (the preview of Settings -> Relay MAC)."""
        live = now is None
        now = time.time() if live else now
        rule = self.ap_rule if rule is None else rule
        with self.lock:
            tbl = self.table_read
            ap_owner = {}
            path_owner = {}
            # a reported node's place: its report's, each field the report lacks from the root's node table (an
            # ack / event-only node, the app CTRL's ACK of a send: an empty report; LINKSTAT: no path; the SDK node
            # info: no snr). The report's own values stay first: it carries the AID path, the table rows do not
            topo = {mac: self._topo(n.report, self.tree_known.get(mac), n.rep_ts) for mac, n in self.nodes.items()}
            for mac, n in self.nodes.items():
                m = parse_macs(n.report.get("macs"))
                if m["ap"]:
                    ap_owner[m["ap"]] = mac
            for sta, ap in self.ap_hint.items():
                if sta in self.nodes or sta in self.tree_known:     # a relay only the table lists too
                    ap_owner.setdefault(ap, sta)
            for mac, t in topo.items():
                if t["path"] and t["hop"] != -1:
                    path_owner[t["path"]] = mac
            # the relay MAC rule: a parent SoftAP MAC no report owns -> the known node the rule names (never the
            # root's SoftAP, never for a hop-1 node - its parent is the root -, never the child itself)
            known = set(self.nodes) | set(self.tree_known)
            rule_owner = {}

            def owner(bssid, child, hop):
                o = ap_owner.get(bssid)
                if o or hop == 1 or not bssid or bssid == self.root_bssid:
                    return o
                sta = aprule.sta_of(rule, bssid)
                if sta and sta != child and sta in known:
                    rule_owner[bssid] = sta
                    return sta
                return None
            out = {}
            # a parent placed by its child's AID path: the child's BSSID is that parent's SoftAP MAC (an ATCMD
            # root's node info carries no SoftAP MAC of its own) - the relay's AP MAC below, where nothing else
            # gave one
            path_ap = {}
            for mac, n in self.nodes.items():
                r = n.report
                k = self.tree_known.get(mac)
                t = topo[mac]
                wl = self.whitelist.get(mac, {})
                m = parse_macs(r.get("macs"))
                m["sta"] = m["sta"] or mac
                bssid = t["bssid"]
                hop = t["hop"]
                path = t["path"]
                if hop == -1:                       # HOP TLV -1 = detached
                    bssid = None
                    path = None
                parent = None
                parent_from = None
                if path:
                    # fa1: AID path is authoritative; parent = path minus its last element, "" = the root
                    parent_path = path.rsplit(".", 1)[0] if "." in path else ""
                    if parent_path == "":
                        parent = "ph:" + (bssid or self.root_bssid or "root")
                        parent_from = "path"
                    elif parent_path in path_owner and path_owner[parent_path] != mac:
                        parent = path_owner[parent_path]
                        parent_from = "path"
                        if bssid and bssid != self.root_bssid:
                            path_ap.setdefault(parent, bssid)
                if parent is None and bssid:
                    # older firmware (no PATH), or the path's parent has not reported: BSSID -> AP MAC
                    parent = owner(bssid, mac, hop) or ("ph:" + bssid)
                    parent_from = "bssid"
                if parent is None and hop != -1 and t["par"]:
                    # the table's parent (a STA_CONNECT row: "root"; an older `wsio tree`: the parent's STA MAC)
                    if t["par"] == "root":
                        parent = "ph:" + (self.root_bssid or "root")
                    elif t["par"] in self.nodes or t["par"] in self.tree_known:
                        parent = t["par"]
                    parent_from = "/".join(k["srcs"]) if parent else None
                ext = {kk: r[kk] for kk in REPORT_KEYS_EXT if kk in r}
                if "canopy" not in ext and k and k.get("canopy") is not None:
                    ext["canopy"] = k["canopy"]
                out[mac] = {
                    "mac": mac, "label": wl.get("label") or short_label(mac), "labeled": bool(wl.get("label")),
                    "location": wl.get("location", ""), "group": wl.get("group", ""), "whitelisted": mac in self.whitelist,
                    "status": self.node_status(n, now, k, tbl, mac), "direct": True, "hop": hop, "detached": hop == -1, "bssid": bssid,
                    "parent": parent, "path": path, "parent_from": parent_from,
                    "rssi": t["rssi"], "snr": t["snr"], "chan": r.get("ch"), "kids": t["kids"],
                    # the version and the heap: a Canopy REPORT's / a LINKSTAT's, else the SDK node info's (its
                    # firmware id, its free heap in KB) - an ATCMD root's nodes report only that one
                    "roam": r.get("roam"), "up": r.get("up"),
                    "heap": r.get("heap") if r.get("heap") is not None else r.get("heap_free"),
                    "ver": r.get("ver") or r.get("fw") or None,
                    "ver_from": "report" if r.get("ver") else "info" if r.get("fw") else None,
                    "ip": r.get("ip"), "macs": m, "seq": r.get("seq"),
                    "last_seen": n.last_seen, "age": (now - n.last_seen) if n.last_seen else None,
                    "first_seen": n.first_seen, "reports": n.reports, "seq_loss": n.seq_loss,
                    "last_parent": n.last_parent or bssid, "band": rssi_band(t["rssi"]), "placeholder": False,
                    "children": [], "events_count": len(n.events),
                    "roams_1h": sum(1 for e in n.events if e.get("ev") == "roam" and e["ts"] > now - 3600),
                    "last_ack": n.last_ack, "last_event": (n.events[-1] if n.events else None),
                    "tree_seen": k["ts"] if k else None, "tree_age": (now - k["ts"]) if k else None,
                    "tree_src": "/".join(k["srcs"]) if k else None,
                    "ext": ext,
                }
                self._root_fields(out[mac], n, k, tbl, mac, now)
            # nodes the root lists (`wsio tree` / `canopy stats`) that have not sent a REPORT/EVENT here: in the tree,
            # status "unreported" while the root lists them (then stale / disconnected as a reported node: one gone
            # from the root's reads); the parent comes from the tree's AID path, the parent STA / BSSID, as for a
            # report
            unrep = {m: k for m, k in self.tree_known.items() if m not in out}
            for m, k in unrep.items():
                if k.get("path"):
                    path_owner.setdefault(k["path"], m)
            for mac, k in unrep.items():
                wl = self.whitelist.get(mac, {})
                path, par, bssid = k.get("path"), k.get("parent"), k.get("bssid")
                hop = k.get("hop")
                parent = None
                if hop != -1:
                    pp = (path.rsplit(".", 1)[0] if "." in path else "") if path else None
                    if pp == "" or par == "root":
                        parent = "ph:" + (self.root_bssid or "root")
                    elif pp is not None and pp in path_owner and path_owner[pp] != mac:
                        parent = path_owner[pp]
                    elif par and (par in out or par in unrep):
                        parent = par                            # older `wsio tree`: the parent's STA MAC
                    elif par or bssid:
                        bssid = bssid or par                    # eddbfc8e8 `wsio tree`: the parent's BSSID
                        parent = owner(bssid, mac, hop) or ("ph:" + bssid)
                out[mac] = {
                    "mac": mac, "label": wl.get("label") or short_label(mac), "labeled": bool(wl.get("label")),
                    "location": wl.get("location", ""), "group": wl.get("group", ""), "whitelisted": mac in self.whitelist,
                    "status": self.node_status(None, now, k, tbl, mac), "direct": False, "hop": hop, "detached": hop == -1, "bssid": bssid,
                    "parent": parent,
                    "path": path, "parent_from": "/".join(k["srcs"]), "rssi": k.get("rssi"),
                    "snr": k.get("snr"), "chan": None, "kids": k.get("kids"), "roam": None, "up": None, "heap": None, "ver": None,
                    "ip": None, "macs": {"sta": mac, "ap": None, "br": None}, "seq": None, "last_seen": None,
                    "age": None, "first_seen": None, "reports": 0, "seq_loss": 0, "last_parent": bssid,
                    "band": rssi_band(k.get("rssi")), "placeholder": False, "children": [], "events_count": 0,
                    "roams_1h": 0, "last_ack": None, "last_event": None,
                    "tree_seen": k["ts"], "tree_age": now - k["ts"], "tree_src": "/".join(k["srcs"]),
                    "ext": {"canopy": k["canopy"]} if k.get("canopy") is not None else {},
                }
                self._root_fields(out[mac], None, k, tbl, mac, now)
            # whitelist entries never seen
            for mac, wl in self.whitelist.items():
                if mac not in out:
                    out[mac] = {
                        "mac": mac, "label": wl.get("label") or short_label(mac), "labeled": bool(wl.get("label")),
                        "location": wl.get("location", ""), "group": wl.get("group", ""), "whitelisted": True,
                        "status": "unseen", "hop": None, "detached": False, "bssid": None, "parent": None,
                        "path": None, "parent_from": None, "rssi": None,
                        "snr": None, "chan": None, "kids": None, "roam": None, "up": None, "heap": None, "ver": None,
                        "ip": None, "macs": {"sta": mac, "ap": None, "br": None}, "seq": None, "last_seen": None,
                        "age": None, "first_seen": None, "reports": 0, "seq_loss": 0, "last_parent": None,
                        "band": "unknown", "placeholder": False, "children": [], "events_count": 0, "roams_1h": 0,
                        "last_ack": None, "last_event": None,
                    }
            # placeholders for parents that never report themselves (the root, or an unseen relay);
            # a whitelist row keyed by that AP MAC gives it a label. The root is the parent of a hop-1 node (or of a
            # length-1 path); its MAC is its SoftAP BSSID, learned from a root line or the hop-1 reports
            root_ph = {"ph:root"} | ({"ph:" + self.root_bssid} if self.root_bssid else set())
            root_ph |= {d["parent"] for d in out.values()
                        if d["hop"] == 1 and d["parent"] and d["parent"].startswith("ph:")}
            for mac in list(out):
                if mac not in out:          # removed below as a whitelist row for an AP MAC
                    continue
                p = out[mac]["parent"]
                if p and p.startswith("ph:") and p not in out:
                    b = p[3:]
                    is_root = p in root_ph
                    ap = self.root_bssid if b == "root" else b     # "root" = empty AID path with no bssid reported
                    wl = self.whitelist.get(ap, {}) if ap else {}
                    out[p] = {"mac": p, "label": wl.get("label") or ("ROOT" if is_root else "? " + short_label(b)),
                              "labeled": bool(wl.get("label")), "is_root": is_root,
                              "location": wl.get("location", ""), "group": wl.get("group", ""), "whitelisted": bool(wl),
                              "status": "placeholder", "hop": 0 if is_root else None, "detached": False, "bssid": None,
                              "parent": None, "path": "" if is_root else None, "parent_from": None,
                              "rssi": None, "snr": None, "chan": None, "kids": None, "roam": None, "up": None, "heap": None,
                              "ver": None, "ip": None, "macs": {"sta": None, "ap": ap, "br": None}, "seq": None,
                              "last_seen": None, "age": None, "first_seen": None, "reports": 0, "seq_loss": 0,
                              "last_parent": None, "band": "unknown", "placeholder": True, "children": [],
                              "events_count": 0, "roams_1h": 0, "last_ack": None, "last_event": None}
                    if ap and ap in self.whitelist:
                        out.pop(ap, None)  # the whitelist row was for this AP, not an unseen station
                    if not is_root and ap:
                        out[p]["rule_sta"] = aprule.sta_of(rule, ap)    # what the rule names (not a known node)
            # a relay placed by the rule: its SoftAP MAC is the one its children report
            for ap, sta in rule_owner.items():
                if sta in out and not out[sta]["macs"].get("ap"):
                    out[sta]["macs"] = dict(out[sta]["macs"], ap=ap)
                    out[sta]["ap_from"] = "rule"
            # ... a relay placed by its children's AID path: their BSSID; one with stations on its SoftAP (its
            # node info's children) and no child seen yet: the rule's inverse - what a move to it is sent with
            for sta, ap in path_ap.items():
                if sta in out and not out[sta]["macs"].get("ap"):
                    out[sta]["macs"] = dict(out[sta]["macs"], ap=ap)
                    out[sta]["ap_from"] = "child"
            for sta, d in out.items():
                if d["placeholder"] or d["macs"].get("ap") or not d.get("kids"):
                    continue
                ap = aprule.ap_of(rule, sta)
                if ap and ap != self.root_bssid:
                    d["macs"] = dict(d["macs"], ap=ap)
                    d["ap_from"] = "rule"
            self._neighbors(out, rule)
            # the root side of a station's link (AT+WSTAINFO, the root's own stations only): {rssi, snr, tx_mcs,
            # rx_mcs, ts} of the latest read that listed it
            if self.sta_info:
                for mac, d in out.items():
                    s = self.sta_info.get(mac)
                    if s is not None and not d.get("placeholder"):
                        d["root_link"] = s
            # user labels / groups (labels.json): a node by its STA MAC, a placeholder (the root) by its AP MAC; the
            # label wins over the whitelist's
            labels = self.labels.all()
            for d in out.values():
                for key in ("root_age_s", "root_row_ts", "heard_ts", "heard_age"):
                    d.setdefault(key, None)         # a whitelist row never seen, a placeholder
                rec = labels.get(d["macs"]["ap"] if d["placeholder"] else d["mac"]) or {}
                d["user_label"], d["groups"], d["note"] = rec.get("label", ""), rec.get("groups", []), rec.get("note", "")
                d["room"], d["row"], d["col"] = rec.get("room", ""), rec.get("row", ""), rec.get("col", "")
                if d["user_label"]:
                    d["label"], d["labeled"] = d["user_label"], True
                # Canopy app on the node: FW flag > operator override > "sent an @C line" > unknown; a node known
                # not to run it is monitor-only (no CTRL, no send, no FOTA, left out of the targets by default)
                d["canopy_override"] = rec.get("canopy_override")
                if d["placeholder"]:
                    d["canopy"], d["canopy_from"] = None, None
                else:
                    rec = self.nodes.get(d["mac"])
                    d["canopy"], d["canopy_from"] = canopy_flag((d.get("ext") or {}).get("canopy"),
                                                                d["canopy_override"], bool(rec and rec.app_seen))
                d["monitor_only"] = d["canopy"] is False
            for mac, d in out.items():
                p = d["parent"]
                if p and p in out:
                    out[p]["children"].append(mac)
                    d["parent_label"] = out[p]["label"]
                    if out[p]["placeholder"] and d["path"] and "." not in d["path"]:
                        out[p]["path"] = ""          # a length-1 path hangs off the root: this placeholder is it
                else:
                    d["parent_label"] = None
            for d in out.values():
                d["children"].sort(key=lambda m: (out[m]["label"].lower(), m))
                d["ch_seen"] = len(d["children"])

            # in_table: the latest read of the root's node table lists the node (None: no table read from this
            # source - a CLI root, a replay, the simulator - or a placeholder). The tree draws the listed nodes
            # only; one the table no longer lists stays in `nodes` (its status, its record) and in summary.unlisted
            for mac, d in out.items():
                d["in_table"] = None if tbl is None or d["placeholder"] else mac in tbl["macs"]
            hidden = {m for m, d in out.items() if d["in_table"] is False}
            # a placeholder (the root, an unseen relay) is drawn while a node it parents is
            shown_ph = set()
            for m, d in out.items():
                if m in hidden or d["placeholder"] or d["status"] == "unseen":
                    continue
                p, guard = d["parent"], 0
                while p and p in out and out[p]["placeholder"] and p not in shown_ph and guard < 64:
                    shown_ph.add(p)
                    p, guard = out[p]["parent"], guard + 1

            def drawn(m):
                d = out[m]
                if m in hidden or d["status"] == "unseen":
                    return False
                return not d["placeholder"] or m in shown_ph or tbl is None

            # tree (cycle-safe), roots = no parent and not unseen
            roots = [m for m, d in out.items() if not d["parent"] and drawn(m)]
            roots.sort(key=lambda m: ((out[m]["hop"] if out[m]["hop"] is not None else 99), out[m]["label"].lower()))
            visited = set()

            def build(mac, depth):
                visited.add(mac)
                d = out[mac]
                d["depth"] = depth
                kids = [build(c, depth + 1) for c in d["children"] if c not in visited and drawn(c)]
                return {"mac": mac, "children": kids}

            tree_children = [build(r, 0) for r in roots]
            # nodes caught in cycles (parent chains that never reach a root), and listed nodes under a parent the
            # tree does not draw (one the table no longer lists): at the top
            for m, d in out.items():
                if m not in visited and drawn(m):
                    tree_children.append(build(m, 0))
            tree = {"mac": "__root__", "virtual": True, "children": tree_children}

            # summary
            live = [d for d in out.values() if not d["placeholder"] and d["status"] not in ("unseen", "unreported")]
            counts = {"online": 0, "stale": 0, "disconnected": 0, "unseen": 0, "unreported": 0, "placeholder": 0,
                      "total": 0}
            counts["monitor_only"] = 0
            counts["unlisted"] = len(hidden)
            for d in out.values():
                counts[d["status"]] = counts.get(d["status"], 0) + 1
                if not d["placeholder"]:
                    counts["total"] += 1
                if d["monitor_only"]:
                    counts["monitor_only"] += 1
            worst = sorted([d for d in live if d["rssi"] is not None and d["status"] == "online"],
                           key=lambda d: d["rssi"])[:5]
            roamers = sorted([d for d in live if d["roams_1h"] > 0], key=lambda d: -d["roams_1h"])[:5]
            vers = {}
            # a node whose version is not read yet (the node info poll has not reached it): counted apart
            # (versions_unknown), not as a version "?"; a monitor-only node without one reports none
            vers_unknown = 0
            for d in live:
                if d["ver"]:
                    vers[d["ver"]] = vers.get(d["ver"], 0) + 1
                elif not d["monitor_only"]:
                    vers_unknown += 1
            deepest = None
            for d in live:
                if d["hop"] is not None and (deepest is None or d["hop"] > deepest["hop"]):
                    deepest = d
            longest = []
            if deepest:
                cur, guard = deepest["mac"], 0
                while cur and cur in out and guard < 64:
                    longest.append({"mac": cur, "label": out[cur]["label"], "rssi": out[cur]["rssi"]})
                    cur = out[cur]["parent"]
                    guard += 1
                longest.reverse()
            summary = {
                "counts": counts,
                "worst_links": [{"mac": d["mac"], "label": d["label"], "parent_label": d["parent_label"], "rssi": d["rssi"],
                                 "snr": d["snr"]} for d in worst],
                "top_roamers": [{"mac": d["mac"], "label": d["label"], "roams_1h": d["roams_1h"], "roam": d["roam"]}
                                for d in roamers],
                "longest_path": longest,
                "versions": sorted(vers.items(), key=lambda kv: -kv[1]), "versions_unknown": vers_unknown,
                "seq_loss_total": sum(d["seq_loss"] for d in live),
                "seq_available": any(n.last_seq is not None for n in self.nodes.values()),
                "max_hop": deepest["hop"] if deepest else None,
                # remembered here, not in the root's latest table read: not drawn in the tree (offline)
                "unlisted": sorted(hidden),
                "reports_per_min": sum(1 for t in self.rep_win if t > now - 60),
            }
            # KPI history for sparklines, one sample every 15 s while the UI polls
            if live and now - self._last_sample >= 15:
                self._last_sample = now
                self.samples.append([round(now, 1), counts["online"], counts["stale"], counts["disconnected"],
                                     summary["reports_per_min"], summary["seq_loss_total"]])
            summary["history"] = list(self.samples)
            rate = len(self.rate_win) / 5.0
            return {
                "now": now, "period": self.period, "stale_after": STALE_MULT * self.period,
                "disc_after": DISC_MULT * self.period, "nodes": out, "tree": tree, "summary": summary,
                "source": dict(self.source_info, lines_per_s=round(rate, 1), lines_total=self.lines_total,
                               parsed_total=self.parsed_total),
                "session": os.path.basename(self.session_path) if self.session_path else None,
                "whitelist_count": len(self.whitelist),
                "root_bssid": self.root_bssid, "root_bssid_from": self.root_bssid_from,
                "table": ({"ts": tbl["ts"], "rows": len(tbl["macs"]), "truncated": tbl["truncated"],
                           "reset": tbl.get("reset"), "reset_ts": tbl.get("reset_ts")} if tbl is not None else None),
                "ap_rule": {"rule": rule, "text": aprule.describe(rule), "saved": self.ap_rule_saved,
                            "merged": sorted(rule_owner)},
            }

    def _neighbors(self, out, rule):
        """Each reported node's neighbors (`neighbors`, `neighbors_ts`): a BSSID -> the node key of the relay / root
        whose SoftAP it is, when known (a node's macs.ap - its report's, its children's, the rule's -, the root's
        SoftAP, else the relay MAC rule naming a node shown here), None otherwise. Under self.lock."""
        ap_key = {}
        for key, d in out.items():
            ap = (d.get("macs") or {}).get("ap")
            if ap:
                ap_key.setdefault(ap, key)
        if self.root_bssid and "ph:" + self.root_bssid in out:
            ap_key[self.root_bssid] = "ph:" + self.root_bssid

        def key_of(b, own):
            k = ap_key.get(b)
            if k is None and b != self.root_bssid:
                sta = aprule.sta_of(rule, b)
                if sta and sta != own and sta in out and not out[sta]["placeholder"]:
                    k = sta
            return k
        for mac, d in out.items():
            n = self.nodes.get(mac)
            if d.get("placeholder") or n is None or n.nbr is None:
                continue
            d["neighbors"] = [{"bssid": e["bssid"], "node": key_of(e["bssid"], mac), "rssi": e.get("rssi"),
                               "hop": e.get("hop"), "score": e.get("score")} for e in n.nbr]
            d["neighbors_ts"] = n.nbr_ts
            d["neighbors_via"] = n.nbr_via

    def node_detail(self, mac):
        mac = norm_mac(mac)
        with self.lock:
            n = self.nodes.get(mac)
            if n is None:
                k = self.tree_known.get(mac)
                if k is None:
                    return None
                return {"mac": mac, "report": {}, "events": [], "last_ack": None, "reports": 0,
                        "seq_loss": 0, "first_seen": None, "last_seen": None, "unreported": True, "tree": dict(k)}
            k = self.tree_known.get(mac)
            return {"mac": mac, "report": dict(n.report), "events": list(n.events),
                    "last_ack": n.last_ack, "reports": n.reports, "seq_loss": n.seq_loss, "first_seen": n.first_seen,
                    "last_seen": n.last_seen, "tree": dict(k) if k else None,
                    "cfg": {kk: {"v": v[0], "res": v[1], "ts": v[2], "sub": v[3]} for kk, v in n.cfg.items()}
                    if n.cfg else None, "cfg_ts": n.cfg_ts,
                    "nstat": {kk: dict(v) for kk, v in n.nstat.items()} if n.nstat else None,
                    "root_link": dict(self.sta_info[mac]) if mac in self.sta_info else None}

    # -- sources -------------------------------------------------------------------
    @contextlib.contextmanager
    def switching(self, blocking=True):
        """Hold the source switch: a connect, a disconnect or any other set_source() runs whole (the old source
        stopped, the new one started) before the next. blocking=False raises SourceBusy instead of waiting."""
        if not self.switch_lock.acquire(blocking):
            raise SourceBusy("a connect / disconnect is in progress")
        try:
            yield
        finally:
            self.switch_lock.release()

    def set_source(self, src, info, blocking=True):
        with self.switching(blocking):
            self.swap_source(src, info)

    def swap_source(self, src, info):
        """set_source() for a caller that holds switching() already."""
        now = time.time()
        with self.lock:
            old = self.source
            was_up = bool(self.source_info.get("connected"))
            self.source = src
            self.source_info = dict(info)
            self.source_info["ts"] = now
            if old is not src:
                self.table_read = None           # another root, or none: its table is not read yet
                self.sta_info, self.sta_info_ts = {}, None
            self.source_info["since"] = now if self.source_info.get("connected") else None
            if was_up and not self.source_info.get("connected"):
                self._push_event("link", "[console] link down: %s" % (info.get("detail") or "source replaced"),
                                 {"t": "link", "connected": False, "detail": info.get("detail") or "source replaced",
                                  "adapter": info.get("adapter") or info.get("type")}, now)
        if old is not None and old is not src:
            old.stop()
        if src is not None:
            src.start()

    ROOTFW_BUSY = "Root FOTA in progress (GET /api/rootfw): other actions on the root wait until it ends"

    def link_busy(self, operator=True):
        """Why the root takes no other work now (None: it does). operator False: the link's own upkeep (settings put
        back at a ROOT_UP, the SoftAP auto-start) - a Root FOTA's reboot and confirm let it run, only its transfer
        (the link held, fota_job_link) does not."""
        if self.rootfw_busy and (operator or self.fota_job_link):
            return self.ROOTFW_BUSY
        if self.fota_job_link:
            return "the root's link is busy: a FOTA chain job runs"
        return None

    def update_source_info(self, src, **kw):
        """`src` reports its own link state. Only the current source is heard: one being replaced runs its thread to
        the end after the next one has started, and its last word (connected=False) must not land on the new one.
        ts = the last change of connected / detail, since = when connected became true. False when ignored."""
        with self.lock:
            if src is None or src is not self.source:
                return False
            si = self.source_info
            now = time.time()
            flip = "connected" in kw and bool(kw["connected"]) != bool(si.get("connected"))
            if flip:
                si["since"] = now if kw["connected"] else None
                si["ts"] = now
            elif "detail" in kw and kw["detail"] != si.get("detail"):
                si["ts"] = now
            si.update(kw)
            if flip:
                up = bool(kw["connected"])
                self._push_event("link", "[console] link %s%s" % ("up" if up else "down",
                                                                  ": " + si["detail"] if si.get("detail") else ""),
                                 {"t": "link", "connected": up, "detail": si.get("detail") or "",
                                  "adapter": si.get("adapter") or si.get("type")}, now)
            return True


def short_label(mac):
    if not mac:
        return "?"
    return mac[-8:]
