"""The WebUI API next to the console's own (docs/api.md): interfaces, connection, root control, raw console lines,
the tree settings and their profiles.

Each method returns (http_status, json_object); httpd.py routes to them.
"""
import json
import math
import os
import re
import threading
import time

from . import aprule, audit as audit_mod, auth as auth_mod, backup, cfgkeys, diag, history, paths, planner, recorder, rootap
from . import retention
from . import console as console_mod
from . import rootauto
from . import sites as sites_mod
from .alerts import Alerts, RuleError
from .control import RESEND_RANGE, Control, SendError, actions_for, load_poll
from .evcenter import EventCenter
from .floorplan import FloorError, Floorplans
from .snapshots import MAX_SNAPSHOTS, SnapError, Snapshots
from .fota_job import FotaJob, JobError
from .fwlib import MAX_BYTES as FW_MAX_BYTES, FwError, FwLibrary
from .rootfw import RootFwError, RootFwUpdate
from .labels import KEEP
from .targets import MAC_RE as TARGET_MAC_RE
from .adapters import ADAPTERS, Adapter, NotSupported, describe_source, interfaces, make_adapter
from .adapters.at_common import mask_secrets
from .compat import serial
from .model import SourceBusy
from .protocol import APP_CTRL_NBR, DEFAULT_BAUD, ROOT_NO_CANOPY, ROOT_NO_CANOPY_TEXT, WSIO_TREE_HOP_MAX, norm_mac


def app_nbr_frame(seq):
    """sample_wsio_tree's CTRL NBR (multi_role_wsio_app.h MR_CTRL_OP_NBR): [type CTRL][op][seq BE16][0][NOACK] - its
    EVENT NBR is the answer, no ACK before it."""
    return bytes([0x05, APP_CTRL_NBR, (seq >> 8) & 0xFF, seq & 0xFF, 0, 0x02])
from .sources.replay import ReplaySource
from .sources.atsim import AtSimSource

# machine codes next to the sentences ("code" on an error, "codes" next to "warnings"; docs/api.md "Codes"): the
# UI picks its own words by code, the sentence stays for logs and scripts
NOT_SUPPORTED_BY_DIALECT = "NOT_SUPPORTED_BY_DIALECT"   # the firmware behind this adapter has no command for it
NO_SOURCE = "NO_SOURCE"                                 # nothing connected that could do it
BUSY_FOTA = "BUSY_FOTA"                                 # a FOTA image load owns the UART
ROOT_FAILED = "ROOT_FAILED"                             # the root was asked and refused / did not answer
INVALID = "INVALID"                                     # a request field is wrong ("errors" says which)
NOT_FOUND = "NOT_FOUND"
NO_PORT = "NO_PORT"
NO_PYSERIAL = "NO_PYSERIAL"
OPEN_FAILED = "OPEN_FAILED"                             # the adapter could not be opened
WRITE_FAILED = "WRITE_FAILED"                           # a file under data_dir could not be written
BUSY = "BUSY"                                           # another connect / disconnect is in progress
EXISTS = "EXISTS"                                       # a firmware image of that name is there already
TOO_LARGE = "TOO_LARGE"                                 # an upload over the firmware library's limit
MONITOR_ONLY = "MONITOR_ONLY"                           # the node has no Canopy app: monitor it, do not command it
CONFIRM_REQUIRED = "CONFIRM_REQUIRED"                   # a raw line that resets / reconfigures: again with confirm
FW_STATUS = {INVALID: 400, NOT_FOUND: 404, EXISTS: 409, TOO_LARGE: 413}
SESSION_LINES_DEFAULT, SESSION_LINES_MAX = 500, 2000   # GET /api/sessions/<name>?view=lines: lines in one answer
SESSION_SCAN_MAX = 200000                               # ... and the lines read for it at most (a search's next page)
NODE_KEY = "NODE_KEY"                                # a node's setting: the root cannot set it on the nodes
NEXT_START = "NEXT_START"                               # warning: acts at the next start
NOT_SAVED = "NOT_SAVED"                                 # warning: a root reset gives the default back

# the audit log's action prefixes (the filter in Settings -> Audit; canopy/audit.py action_of)
AUDIT_ACTIONS = ("auth", "user", "root", "connect", "disconnect", "sim", "console", "send", "poll",
                 "settings", "profile", "node.parent", "fota", "fw", "label", "whitelist", "floor", "snapshot", "alert",
                 "events.read", "backup", "site", "read", "aprule", "logport")
PARENT_MODES = ("once", "pin", "unpin")
REMOVED_KEYS = ("psk",)          # settings keys of before: ignored in a saved profile
AUDIT_TIME_MAX = 2 ** 31 - 1
PARENT_GAP = ("no command sets a node's parent through this root's firmware (mode %s): an ATCMD root has "
              "AT+CANOPYPARENT; the simulator does it to try the flow")
PARENT_NODE_GAP = ("%s: does not take a parent now (its node info: no parent control - a firmware without it, or its "
                   "Smart Connection not running)")
PARENT_NODE_UNKNOWN = "%s: not known yet whether it takes a parent (no node info yet; the node poll asks)"
# a move asked right after the node joined: its tree service does not answer yet (bench 11-09: a once 3-7 s after the
# join -> "no answer from the node", at +11 s taken). Such a move is sent again once, after PARENT_RETRY_S
PARENT_FRESH_S = 15.0
PARENT_RETRY_S = 10.0
NODE_JUST_JOINED = "NODE_JUST_JOINED"
ROOT_ACTIONS = ("start", "stop", "restart")
STOP_MODES = ("softap_only", "deauth_all")
CONSOLE_TIMEOUT_MAX_S = 60.0
SETTINGS_READ_S = 4.0
SETTINGS_WRITE_S = 3.0
REAPPLY_AFTER_START_S = 10.0    # a ROOT_UP this soon after Canopy's own Start / Restart is that start's
REAPPLY_DEDUP_S = 15.0          # the link's status and a ROOT_UP this close together: one root up
PROFILE_NAME_RE = re.compile(r"^[A-Za-z0-9_-][A-Za-z0-9_.-]{0,63}$")
ADAPTER_OPTS = ("log_port", "log_baud", "console", "console_args", "fifo", "log", "tree_poll_s", "node_poll_s",
                "node_poll_delay_s", "root_stat_poll_s", "sta_info_poll_s")
# what a connect request may set itself; at_spi's console / args / FIFO / log name a program to run and files to
# open: only the config's [interface] sets them, never an HTTP body
BODY_OPTS = ("log_port", "log_baud", "tree_poll_s", "node_poll_s", "node_poll_delay_s", "root_stat_poll_s",
             "sta_info_poll_s")
# options a connect request leaves out are taken from the config (not port / baud / log_port: those name a device,
# and a request names its own)
POLL_OPTS = ("tree_poll_s", "node_poll_s", "node_poll_delay_s", "root_stat_poll_s", "sta_info_poll_s")
CONFIG_FALLBACK = {"cli": ("log_baud",) + POLL_OPTS, "at_uart": ("log_baud",) + POLL_OPTS,
                   "at_spi": ("console", "console_args", "fifo", "log", "log_baud") + POLL_OPTS}


def _cfg_num(v, default):
    try:
        f = float(v)
    except (TypeError, ValueError):
        return default
    return f if f > 0 else default


class Api(object):
    def __init__(self, canopy, defaults=None):
        """defaults: {"interface": {...}, "root": {...}} from the config (adapter options, the AT root's SoftAP)."""
        self.c = canopy
        self.defaults = defaults or {"interface": {}, "root": {}}
        # the last root start's SoftAP (never the password); a damaged file is set aside, not overwritten
        rc, self.root_conf_writable = paths.load_json_guarded(paths.ROOT_CONF_FILE, dict)
        self.root_conf = rc
        # the saved Root AP settings sent again when the root comes up by itself (_on_root_ready): Canopy's own
        # Start / Restart sends them already (_root_ctl), one root up is served once (_reapplied)
        self._root_ctl, self._root_ctl_end = False, -1e9      # monotonic
        self._reapply_lock = threading.Lock()
        self._reapplied = None
        self.root_reapply = None              # the last one: {ts, why, restored, sent, failed, mismatch, skipped}
        # the last start's fast connect step: {ts, want, was, sent, result}
        self.root_fc_sync = None
        canopy.root_ready_hooks.append(self._on_root_ready)
        self.fw = FwLibrary()
        self.job = FotaJob(canopy, self.fw)
        canopy.fota_job = self.job
        self.rootfw = RootFwUpdate(canopy, self.fw)
        self.ctl = Control(canopy, self.defaults.get("app"))
        self.evc = EventCenter(canopy)
        self.alerts = Alerts(canopy, self.evc)
        # how long the files are kept (canopy/retention.py): the config's values, an admin's from the UI over them
        self.defaults = dict(self.defaults)
        self.retention_conf = retention.conf_values(self.defaults)
        self.retention_saved = retention.load()
        retention.overlay(self.defaults, self.retention_saved)
        # link history (canopy/history.py): the event center's tick writes the changes, its records the events
        hc = self.defaults.get("history") or {}
        flag = str(hc.get("enabled", "yes")).strip().lower() not in ("0", "no", "false", "off")
        self.hist = history.HistoryRecorder(paths.HISTORY_DIR, _cfg_num(hc.get("days"), history.DEFAULT_DAYS),
                                            _cfg_num(hc.get("max_mb"), history.DEFAULT_MAX_MB),
                                            _cfg_num(hc.get("rssi_step_db"), history.DEFAULT_RSSI_STEP_DB),
                                            enabled=flag)
        self.daily = history.DailyStats(self.hist.store)
        self.sessions = history.SessionReplays(canopy, self.hist.rssi_step)
        self.evc.tick_hooks.append(self._hist_tick)
        self.evc.listeners.append(self.hist.on_event)
        self.floors = Floorplans()
        self.snaps = Snapshots()
        # login and roles (canopy/auth.py), the audit log (canopy/audit.py)
        ac = self.defaults.get("auth") or {}
        self.auth = auth_mod.Auth(ac.get("mode") or "none", ac.get("session_hours") or auth_mod.DEFAULT_SESSION_HOURS)
        uc = self.defaults.get("audit") or {}
        self.audit = audit_mod.AuditLog(None, uc.get("keep_months") or audit_mod.DEFAULT_KEEP_MONTHS,
                                        uc.get("max_mb") or audit_mod.DEFAULT_MAX_MB)
        self.sites = sites_mod.Sites(self.defaults.get("sites"))     # other roots' Canopy (canopy/sites.py)
        self.restore_lock = threading.Lock()                          # one restore at a time
        rc = self.defaults.get("record") or {}
        self.keeper = recorder.SessionKeeper(canopy, self.evc, rc.get("keep_days", recorder.DEFAULT_KEEP_DAYS),
                                             rc.get("max_mb", recorder.DEFAULT_MAX_MB),
                                             rc.get("min_free_mb", recorder.DEFAULT_MIN_FREE_MB),
                                             enabled=canopy.session_fh is not None)
        # one root start / stop / restart at a time (the operator's and the auto-start's never interleave)
        self._root_op_lock = threading.Lock()
        self.parent_retry_s = PARENT_RETRY_S      # a move to a node that just joined: the second try's wait
        self.auto = rootauto.RootAuto(self, self.defaults.get("root"))

    def start_background(self):
        """The event center's tick (status changes, alert rules); main.py, not the tests."""
        self.evc.start()
        self.keeper.start()

    # -- interfaces / connection ----------------------------------------------------------------------
    def get_interfaces(self):
        d = interfaces()
        d["current"] = describe_source(self.c.source)[0]
        return 200, d

    def get_connection(self):
        src = self.c.source
        name, dialect, caps = describe_source(src)
        with self.c.lock:
            info = dict(self.c.source_info)
        cfg = {}
        if isinstance(src, Adapter):
            cfg = {k: v for k, v in src.cfg.items() if k != "root" and v not in (None, "")}
        connected = bool(info.get("connected"))
        return 200, {"adapter": name, "dialect": dialect, "capabilities": caps, "connected": connected,
                     "console_dialect": getattr(src, "console_dialect", dialect),
                     "gaps": src.live_gaps() if isinstance(src, Adapter) else dict(getattr(src, "GAPS", None) or {}),
                     "busy": self.c.link_busy(), "rootfw_busy": bool(self.c.rootfw_busy),
                     "detail": info.get("detail"), "ts": info.get("ts"), "since": info.get("since") if connected else None,
                     "source": info, "config": cfg, "root": info.get("root"), "root_conf": self.root_conf_public(),
                     "root_auto": self.auto.status(),
                     "runtime": self.runtime(src, info, connected)}

    def _root_up_before_start(self):
        """The root's last start an earlier Canopy run saw (history.last_root(): a root_up not followed by a
        root_down, from before this run's start), read once - a ROOT_UP this run sees is the source's own."""
        if not hasattr(self, "_root_hint"):
            self._root_hint = None
            try:
                last = self.hist.last_root()
            except Exception:  # noqa: BLE001 - a history it cannot read: no hint, as before
                last = None
            if last and last["kind"] == "root_up" and last.get("ts") and last["ts"] < self.c.started_at:
                self._root_hint = last
        return self._root_hint

    def runtime(self, src=None, info=None, connected=None):
        """How long things have been up, and how fresh the tree is: Canopy's own start, the root link's (connected
        since), the root's start as Canopy saw it (its ROOT_UP; null: not seen since Canopy runs - the root was up
        before, its uptime is not known), the last table read and the last node poll (AT roots)."""
        src = self.c.source if src is None else src
        if info is None:
            with self.c.lock:
                info = dict(self.c.source_info)
        connected = bool(info.get("connected")) if connected is None else connected
        root = info.get("root") or {}
        lp, ln = getattr(src, "last_poll", None), getattr(src, "last_node_poll", None)
        # a root up since before this Canopy started: its last ROOT_UP an earlier run kept in the history, unless a
        # root failure came after it or this run saw the root reset since ("root_up_from": "history"; a reset while
        # Canopy was off is not known - the UI says so)
        up_ts, up_from = root.get("up_ts"), "seen" if root.get("up_ts") else None
        if not up_ts and connected and root.get("state") != "boot":
            prev = self._root_up_before_start()
            if prev:
                up_ts, up_from = prev["ts"], "history"
        return {"now": time.time(), "canopy_started": self.c.started_at,
                "link_since": info.get("since") if connected else None,
                "root_up": up_ts, "root_up_from": up_from,
                "root_up_restored": root.get("up_restored") if up_from == "seen" else None,
                "tree_read": lp.get("ts") if lp else None, "tree_read_ok": lp.get("ok") if lp else None,
                "tree_rows": lp.get("rows") if lp else None,
                "node_poll": ln.get("ts") if ln else None, "node_poll_progress": getattr(src, "node_poll_progress", None),
                "node_hold_until": getattr(src, "_node_hold_until", None) or None}     # wall time (the adapter's)

    # -- a node's ping through an AT root (AT+WSIOPING: the tree service's echo) ------------------------------------
    def node_ping(self, mac, b):
        """POST /api/node/<mac>/ping {count}: the AT root's tree echo (the SDK's, any node application) - the Canopy
        CTRL ping of the old Canopy root is gone. -> {ok, sent, received, avg_ms, max_ms, rtts}; an event."""
        m = norm_mac(mac)
        if not m or not TARGET_MAC_RE.match(m):
            return 400, {"ok": False, "code": INVALID, "error": "mac: aa:bb:cc:dd:ee:ff"}
        try:
            count = int(b.get("count") or 3)
        except (TypeError, ValueError):
            count = 0
        if not 1 <= count <= 10:
            return 400, {"ok": False, "code": INVALID, "error": "count: 1..10"}
        src = self.c.source
        name, dialect, caps = describe_source(src)
        if not caps.get("node_ping") or not hasattr(src, "ping"):
            return 501, {"ok": False, "adapter": name, "code": NO_SOURCE if src is None else NOT_SUPPORTED_BY_DIALECT,
                         "reason": "%s: no tree echo (an ATCMD root's AT+WSIOPING)" % name}
        busy = self._root_busy()
        if busy:
            return 409, {"ok": False, "adapter": name, "code": BUSY_FOTA, "error": busy}
        res = src.ping(m, count)
        res["adapter"] = name
        text = "ping %s: %d/%d replies%s" % (m, res.get("received") or 0, res.get("sent") or count,
                                            ", avg %s ms, max %s ms" % (res["avg_ms"], res["max_ms"])
                                            if res.get("received") else " (%s)" % (res.get("error") or "none"))
        self.c.ingest("[console] " + text)
        self.evc.add("ping", "info" if res.get("ok") else "warning", text, m,
                     {k: res.get(k) for k in ("sent", "received", "avg_ms", "max_ms", "error")})
        if not res.get("ok"):
            res["code"] = ROOT_FAILED
            return (502 if res.get("error") and "busy" in str(res.get("error")) else 200), res
        return 200, res

    def node_neighbors(self, mac):
        """POST /api/node/<mac>/neighbors (the node panel's refresh; selecting a node shows the list kept): the node's
        neighbors asked now. An AT root first asks its SDK node info (+WSIONBR with it: a root and a node that carry
        them); when that brought none, sample_wsio_tree's CTRL NBR goes too (its EVENT NBR answers a few hundred ms
        later - an older node counts the op unknown: none). The list lands in GET /api/state (neighbors,
        neighbors_ts). -> {ok, sent, via: "info" | "app", neighbors_ts}."""
        m = norm_mac(mac)
        if not m or not TARGET_MAC_RE.match(m):
            return 400, {"ok": False, "code": INVALID, "error": "mac: aa:bb:cc:dd:ee:ff"}
        src = self.c.source
        name, dialect, caps = describe_source(src)
        if dialect != "at" or not hasattr(src, "node_info"):
            return 501, {"ok": False, "sent": False, "adapter": name,
                         "code": NO_SOURCE if src is None else NOT_SUPPORTED_BY_DIALECT,
                         "reason": "%s: no node info (an ATCMD root's AT+WSIOTREE)" % name}
        busy = self._root_busy()
        if busy:
            return 409, {"ok": False, "sent": False, "adapter": name, "code": BUSY_FOTA, "error": busy}
        rec = self.c.nodes.get(m)
        before = rec.nbr_ts if rec else None
        t0 = time.time()
        rep = src.node_info(m)

        def fresh():
            r = self.c.nodes.get(m)
            return r is not None and r.nbr_ts is not None and r.nbr_ts >= t0 and r.nbr_ts != before
        # +WSIONBR comes just before the +WSIONODE the query waited for: give its ingest a moment
        for _ in range(5):
            if fresh():
                break
            time.sleep(0.1)
        if fresh():
            return 200, {"ok": True, "sent": True, "via": "info", "adapter": name,
                         "neighbors_ts": self.c.nodes[m].nbr_ts}
        sent = False
        if caps.get("app_frames") and hasattr(src, "app_send"):
            seq = int.from_bytes(os.urandom(2), "big") or 1
            sent = bool(src.app_send(m, app_nbr_frame(seq)))
        if not sent and rep is None:
            return 502, {"ok": False, "sent": False, "adapter": name, "code": ROOT_FAILED,
                         "error": "no answer from the node, and the neighbors query could not be sent"}
        return 200, {"ok": True, "sent": sent, "via": "app" if sent else "info", "adapter": name,
                     "neighbors_ts": before}

    def node_cfg_read(self, mac, b=None):
        """POST /api/node/<mac>/cfg (the node panel's "read now"): sample_wsio_tree's CTRL CFG GET to the node - every
        key and status value (no ids), or body "keys" [names / ids] - ACKed, no jitter: its EVENT CFG answers at once
        and lands in GET /api/node?mac= (cfg {key: {v, res, ts, sub}}, cfg_ts). Fire and return, as the neighbors
        refresh does (the panel polls cfg_ts); a whole group / tree or a SET goes through POST /api/send action cfg.
        -> {ok, sent, adapter, seq, frame, cfg_ts (the one before)}."""
        from .control import SendError, cfg_frames, parse_cfg
        m = norm_mac(mac)
        if not m or not TARGET_MAC_RE.match(m):
            return 400, {"ok": False, "code": INVALID, "error": "mac: aa:bb:cc:dd:ee:ff"}
        b = b if isinstance(b, dict) else {}
        try:
            cfg = parse_cfg({"cfg_op": "get", "keys": b.get("keys")})
        except SendError as e:
            return 400, {"ok": False, "code": e.code, "error": str(e), "errors": e.extra.get("errors")}
        src = self.c.source
        name, dialect, caps = describe_source(src)
        if not caps.get("app_frames") or not hasattr(src, "app_send"):
            return 501, {"ok": False, "sent": False, "adapter": name,
                         "code": NO_SOURCE if src is None else NOT_SUPPORTED_BY_DIALECT,
                         "reason": "%s: no app frames to the node (an ATCMD root's AT+WSIOSEND)" % name}
        busy = self._root_busy()
        if busy:
            return 409, {"ok": False, "sent": False, "adapter": name, "code": BUSY_FOTA, "error": busy}
        rec = self.c.nodes.get(m)
        seq = int.from_bytes(os.urandom(2), "big") or 1
        frames = cfg_frames(cfg, lambda i: (seq + i - 1) % 0xFFFF + 1)
        if len(frames) > 1:
            # a node keeps one request pending: more than one frame is a send job's (each waited for)
            return 400, {"ok": False, "code": INVALID, "error": "keys: at most %d - more through Send" % len(
                frames[0][1])}
        fr = frames[0][0]
        sent = bool(src.app_send(m, fr))
        if not sent:
            return 502, {"ok": False, "sent": False, "adapter": name, "code": ROOT_FAILED,
                         "error": "the settings query could not be sent"}
        return 200, {"ok": True, "sent": True, "adapter": name, "seq": seq, "frame": fr.hex(),
                     "cfg_ts": rec.cfg_ts if rec else None}

    def node_stat_read(self, mac, b=None):
        """POST /api/node/<mac>/stat {kind: "stat" | "scinfo"} (the node panel's "read"): the test build's field
        diagnostic to one node - CTRL STAT (uplink losses, the last loss's reason, minimum heap, ...) or CTRL SCINFO
        (the parent selection's scores) - ACKed, no jitter: its EVENT answers at once and lands in GET /api/node?mac=
        (nstat {kind: {..., ts}}). Fire and return as the settings read (the panel polls nstat[kind].ts); only when
        asked, never polled: a node of another build does not know the op and does not answer.
        -> {ok, sent, adapter, kind, seq, frame, ts (the answer's before)}."""
        from .adapters.wsio_app import DIAG_OPS, diag_frame
        m = norm_mac(mac)
        if not m or not TARGET_MAC_RE.match(m):
            return 400, {"ok": False, "code": INVALID, "error": "mac: aa:bb:cc:dd:ee:ff"}
        b = b if isinstance(b, dict) else {}
        kind = str(b.get("kind") or "stat").strip().lower()
        if kind not in DIAG_OPS:
            return 400, {"ok": False, "code": INVALID, "error": "kind: %s" % " | ".join(sorted(DIAG_OPS))}
        src = self.c.source
        name, dialect, caps = describe_source(src)
        if not caps.get("app_frames") or not hasattr(src, "app_send"):
            return 501, {"ok": False, "sent": False, "adapter": name,
                         "code": NO_SOURCE if src is None else NOT_SUPPORTED_BY_DIALECT,
                         "reason": "%s: no app frames to the node (an ATCMD root's AT+WSIOSEND)" % name}
        busy = self._root_busy()
        if busy:
            return 409, {"ok": False, "sent": False, "adapter": name, "code": BUSY_FOTA, "error": busy}
        rec = self.c.nodes.get(m)
        before = ((rec.nstat or {}).get(kind) or {}).get("ts") if rec else None
        seq = int.from_bytes(os.urandom(2), "big") or 1
        fr = diag_frame(kind, seq)
        if not src.app_send(m, fr):
            return 502, {"ok": False, "sent": False, "adapter": name, "code": ROOT_FAILED,
                         "error": "the %s request could not be sent" % kind}
        return 200, {"ok": True, "sent": True, "adapter": name, "kind": kind, "seq": seq, "frame": fr.hex(),
                     "ts": before}

    @staticmethod
    def busy():
        return 409, {"ok": False, "code": BUSY, "error": "a connect / disconnect is in progress"}

    def job_busy(self, name):
        why = self.c.link_busy() or "the root's link is busy: a FOTA chain job runs"
        if why == self.c.ROOTFW_BUSY:
            return {"ok": False, "adapter": name, "code": BUSY_FOTA, "error": why}
        return {"ok": False, "adapter": name, "code": BUSY_FOTA, "error": why + " (GET /api/fota/job)"}

    def connect(self, b, remember=True):
        """The whole connect (old source stopped, new one opened) under the source switch: a second connect or a
        disconnect meanwhile gets 409 BUSY instead of interleaving with it. A connect that opened (from the UI:
        remember) is kept in data_dir/interface.json, and the next start connects the same way when neither the
        command line nor the config's [interface] adapter names one (main.py): after a reboot the UI shows the
        root it was looking at, no Connect to press."""
        if self.c.rootfw_busy:
            # a new link (or none) would cut the root's firmware update off its host
            return 409, {"ok": False, "code": BUSY_FOTA, "error": self.c.ROOTFW_BUSY}
        try:
            with self.c.switching(blocking=False):
                code, out = self._connect(b)
        except SourceBusy:
            return self.busy()
        if remember and code == 200:
            self.remember_iface(b)
        return code, out

    @staticmethod
    def remember_iface(b):
        """Keep a UI connect for the next start: the adapter and what names its device (a replay is not kept)."""
        name = str(b.get("adapter") or "cli").strip()
        if name not in ADAPTERS and name != "sim":
            return
        keep = {"adapter": name}
        for k in ("port", "baud", "sim_nodes", "period") + BODY_OPTS:
            if b.get(k) not in (None, ""):
                keep[k] = b.get(k)
        try:
            paths.write_json(paths.IFACE_FILE, keep)
        except OSError as e:
            paths.warn("%s not saved: %s" % (paths.IFACE_FILE, e))

    @staticmethod
    def remembered_iface():
        """The connect a start resumes (remember_iface), or None."""
        v, _ = paths.load_json_guarded(paths.IFACE_FILE, dict)
        name = str((v or {}).get("adapter") or "")
        return v if name in ADAPTERS or name == "sim" else None

    @staticmethod
    def forget_iface():
        try:
            os.remove(paths.IFACE_FILE)
        except FileNotFoundError:
            pass
        except OSError as e:
            paths.warn("%s not removed: %s" % (paths.IFACE_FILE, e))

    def _connect(self, b):
        name = (b.get("adapter") or "cli").strip()
        if name == "sim":
            src = AtSimSource(self.c, self._sim_cfg(b))
            self.c.swap_source(src, src.source_info())
            return 200, {"ok": True, "adapter": "sim"}
        if name == "replay":
            f = os.path.basename(str(b.get("file") or ""))
            fp = os.path.join(paths.SESSION_DIR, f)
            if not f or not os.path.isfile(fp):
                return 400, {"ok": False, "code": INVALID, "error": "file: a name from GET /api/sessions"}
            self.c.swap_source(ReplaySource(self.c, fp, float(b.get("rate") or 50.0), bool(b.get("loop"))),
                               {"type": "replay", "adapter": "replay", "file": f, "connected": False, "detail": ""})
            return 200, {"ok": True, "adapter": "replay", "file": f}
        if name not in ADAPTERS:
            return 400, {"ok": False, "code": INVALID,
                         "error": "adapter: one of %s, sim, replay" % ", ".join(sorted(ADAPTERS))}
        iface = self.defaults.get("interface") or {}
        port = str(b.get("port") or "").strip()
        if name in ("cli", "at_uart"):
            if not port:
                return 400, {"ok": False, "code": NO_PORT, "error": "port required"}
            if serial is None:
                return 500, {"ok": False, "code": NO_PYSERIAL, "error": "pyserial not installed"}
        try:
            baud = int(b.get("baud") or DEFAULT_BAUD)
        except (TypeError, ValueError):
            return 400, {"ok": False, "code": INVALID, "error": "baud: a number"}
        cfg = {"port": port, "baud": baud, "root": dict(self.defaults.get("root") or {}),
               "app": dict(self.defaults.get("app") or {})}
        saved_poll = load_poll() if name in ("cli", "at_uart", "at_spi") else {}
        for k in ADAPTER_OPTS:
            v = b.get(k) if k in BODY_OPTS else None
            if v in (None, "") and k in saved_poll:
                v = saved_poll[k]                # set from the UI (Control -> Node poll): before the config
            if v in (None, "") and k in CONFIG_FALLBACK.get(name, ()):
                v = iface.get(k)
            if v not in (None, ""):
                cfg[k] = v
        ad = make_adapter(name, self.c, cfg)
        try:
            self.c.swap_source(ad, ad.source_info())
        except (ValueError, RuntimeError, OSError) as e:
            self.c.swap_source(None, {"type": "none", "adapter": "none", "connected": False, "detail": str(e)})
            return 400, {"ok": False, "adapter": name, "code": OPEN_FAILED, "error": str(e)}
        out = {"ok": True, "adapter": name, "port": port, "baud": baud}
        out["connection"] = self.get_connection()[1]
        return 200, out

    def disconnect(self):
        """A Disconnect from the UI is kept too: the next start stays disconnected (forget_iface)."""
        if self.c.rootfw_busy:
            return 409, {"ok": False, "code": BUSY_FOTA, "error": self.c.ROOTFW_BUSY}
        try:
            self.c.set_source(None, {"type": "none", "adapter": "none", "connected": False, "detail": "disconnected"},
                              blocking=False)
        except SourceBusy:
            return self.busy()
        self.forget_iface()
        return 200, {"ok": True}

    def _sim_cfg(self, b):
        """The simulator's settings from a connect body: its nodes (the config's sim_nodes, 30), the report period
        (15 s) and the poll options given."""
        try:
            n = int(b.get("sim_nodes") or self.defaults.get("sim_nodes") or 30)
        except (TypeError, ValueError):
            n = 30
        try:
            period = float(b.get("period") or 15)
        except (TypeError, ValueError):
            period = 15.0
        cfg = {"sim_nodes": n, "period": period}
        for k in POLL_OPTS:
            if b.get(k) not in (None, ""):
                cfg[k] = b.get(k)
        return cfg

    def start_sim(self, period):
        """POST /api/sim (the console's of before): a connect like the others."""
        src = AtSimSource(self.c, self._sim_cfg({"period": period}))
        try:
            self.c.set_source(src, src.source_info(), blocking=False)
        except SourceBusy:
            return self.busy()
        return 200, {"ok": True}

    # -- move a node under another relay (POST /api/node/<mac>/parent) -------------------------------------
    def _parent_of(self, nodes, root_bssid, raw, rule=None):
        """The node key and SoftAP MAC of what a move names: a relay's SoftAP MAC (bssid), its STA MAC, a placeholder
        key (ph:..) or the root's SoftAP MAC. A relay whose SoftAP MAC Canopy does not know (no child of it seen, no
        stations on it: an ATCMD root's node info carries no SoftAP MAC) by the relay MAC rule, both ways - the node
        refuses a BSSID it does not hear; not for a node whose report said its SoftAP MAC (zero: a leaf).
        -> (key, bssid) or (None, None)."""
        def told(m):
            rec = self.c.nodes.get(m)
            return bool(rec and rec.report.get("macs"))

        raw = str(raw or "").strip().lower()
        if raw.startswith("ph:") and raw in nodes:
            d = nodes[raw]
            return raw, d["macs"].get("ap") or (root_bssid if d.get("is_root") else None)
        t = norm_mac(raw)
        if not t:
            return None, None
        if t in nodes and not nodes[t]["placeholder"]:
            return t, nodes[t]["macs"].get("ap") or (None if told(t) else aprule.ap_of(rule, t))
        for k, d in nodes.items():
            if d["macs"].get("ap") == t:
                return k, t
        if t == root_bssid:
            for k, d in nodes.items():
                if d.get("is_root"):
                    return k, t
        sta = aprule.sta_of(rule, t)
        if sta in nodes and not nodes[sta]["placeholder"] and not nodes[sta]["macs"].get("ap") and not told(sta):
            return sta, t
        return None, None

    def _hop_max(self):
        """The tree's hop max: [app] hop_max in the config, else the WSIO tree's (NRC_WSIO_TREE_HOP_MAX)."""
        try:
            v = int((self.defaults.get("app") or {}).get("hop_max"))
        except (TypeError, ValueError):
            return WSIO_TREE_HOP_MAX
        return v if 1 <= v <= 16 else WSIO_TREE_HOP_MAX

    @staticmethod
    def _parent_node_gap(d, dialect, caps=None):
        """Why the node itself cannot take a parent (None: it can, or the source decides). An AT root's node says it
        in its node info (caps bit 2 -> ext.parent_ctl): False = its firmware has no parent control, None = no node
        info yet (the node poll asks; a Diagnose ping / an info read too). -> (why: "node" | "node_unknown", the
        sentence) or (None, None)."""
        if dialect != "at" or (caps is not None and not caps.get("set_parent")):
            return None, None                 # the root itself has none (a sample root's console): its gap says it
        pc = (d.get("ext") or {}).get("parent_ctl")
        if pc is True:
            return None, None
        if pc is False:
            return "node", PARENT_NODE_GAP % d["mac"]
        return "node_unknown", PARENT_NODE_UNKNOWN % d["mac"]

    def _joined_ago(self, m):
        """Seconds since the node joined as Canopy saw it (its first line, its last join / roam event); None: never."""
        rec = self.c.nodes.get(m)
        if rec is None:
            return None
        ts = [rec.first_seen] + [e.get("ts") for e in list(rec.events) if e.get("ev") in ("join", "roam")]
        ts = [x for x in ts if x is not None]
        return time.time() - max(ts) if ts else None

    def _parent_fresh(self, m, had_info):
        """Why a move to this node may meet a node not ready to answer yet: "no_info" (no node info of it before this
        request), "joined" (it joined under PARENT_FRESH_S ago), None."""
        if not had_info:
            return "no_info"
        ago = self._joined_ago(m)
        return "joined" if ago is not None and ago < PARENT_FRESH_S else None

    def _parent_send(self, out, name, m, bssid, mode, what, fresh=None):
        """The dry run's answer, or the move sent through the source -> (status, body). A node that joined moments
        ago (fresh) and did not answer: sent once more after PARENT_RETRY_S; still no answer -> NODE_JUST_JOINED."""
        if out["dry_run"]:
            return 200, out
        if self.c.link_busy():
            return 409, dict(self.job_busy(name), plan=out["plan"])
        res = self.c.source.set_parent(m, bssid, mode)
        no_answer = not res.get("ok") and res.get("sent") and res.get("res") is None
        if no_answer and fresh and mode != "unpin":
            self.c.ingest("[console] parent %s %s -> %s (%s): %s; the node joined moments ago, again in %d s" % (
                mode, m, bssid or "-", what, res.get("error"), self.parent_retry_s))
            time.sleep(self.parent_retry_s)
            if self.c.link_busy():
                return 409, dict(self.job_busy(name), plan=out["plan"])
            out["first_result"] = res
            out["retried"] = True
            res = self.c.source.set_parent(m, bssid, mode)
            no_answer = not res.get("ok") and res.get("sent") and res.get("res") is None
        self.c.ingest("[console] parent %s %s -> %s (%s): %s" % (mode, m, bssid or "-", what,
                                                                  "taken" if res.get("ok") else res.get("error")))
        out["result"] = res
        if not res.get("ok"):
            out.update(ok=False, code=ROOT_FAILED, error=res.get("error") or "not sent")
            if no_answer and fresh and mode != "unpin":
                out.update(code=NODE_JUST_JOINED, fresh=fresh,
                           error="%s joined moments ago and did not answer (asked twice, %d s apart): try again in a "
                                 "little while" % (m, self.parent_retry_s))
            return 502, out
        return 200, out

    def node_parent(self, mac, b):
        """{bssid, mode: once|pin|unpin, dry_run}: the move's plan (current parent -> new one, hops, the nodes below
        it that move with it); sent where the source can (an ATCMD root: AT+CANOPYPARENT, to a node whose firmware
        takes it; the simulator). unpin names no parent: the node's pin dropped."""
        m = norm_mac(mac)
        if not m or not TARGET_MAC_RE.match(m):
            return 400, {"ok": False, "code": INVALID, "error": "mac: aa:bb:cc:dd:ee:ff"}
        mode = str(b.get("mode") or "once")
        if mode not in PARENT_MODES:
            return 400, {"ok": False, "code": INVALID, "error": "mode: once | pin | unpin"}
        snap = self.c.snapshot()
        nodes = snap["nodes"]
        d = nodes.get(m)
        if d is None or d["placeholder"] or d["status"] == "unseen":
            return 404, {"ok": False, "code": NOT_FOUND, "error": "%s: not in the tree" % m}
        if d.get("monitor_only"):
            return 409, {"ok": False, "code": MONITOR_ONLY,
                         "error": "%s has no Canopy app (monitor-only): it cannot take the CTRL" % m}
        src = self.c.source
        name, dialect, caps = describe_source(src)
        gap_why, node_gap = self._parent_node_gap(d, dialect, caps)
        # a root found without the Canopy module (its node info's 13 fields): no AT+CANOPYPARENT - its own reason,
        # not the one of a root dialect without a parent command; a dialect that never has one (a sample root's
        # console) keeps "root", Canopy or not
        root_why = ROOT_NO_CANOPY if getattr(src, "root_canopy", None) is False and \
            (getattr(type(src), "CAPS", None) or {}).get("set_parent") else "root"
        root_gap = ROOT_NO_CANOPY_TEXT if root_why == ROOT_NO_CANOPY else None
        fresh = self._parent_fresh(m, gap_why != "node_unknown")
        if gap_why == "node_unknown" and hasattr(src, "node_info") and not self.c.link_busy():
            # no node info of it yet (the node poll comes 300 s after a link up): ask it now and decide on the
            # answer itself - the answer's event may reach the model after the wait ends (bench 11-09: the node
            # answered in 37 ms, the request still said node_unknown)
            rep = src.node_info(m)
            if rep:
                ext = dict(d.get("ext") or {})
                ext.update({k: rep[k] for k in ("parent_ctl", "pin", "canopy") if k in rep})
                d = dict(d, ext=ext)
            gap_why, node_gap = self._parent_node_gap(d, dialect, caps)
        if mode == "unpin":
            pin = (d.get("ext") or {}).get("pin") or {}
            plan = {"mac": m, "label": d["label"], "mode": mode, "pinned": pin.get("bssid"),
                    "command": "parent unpin %s" % m}
            supported = bool(caps.get("set_parent_pin")) and node_gap is None
            out = {"ok": True, "adapter": name, "dry_run": bool(b.get("dry_run")), "supported": supported,
                   "plan": plan}
            if not supported:
                out.update(code=NO_SOURCE if src is None else NOT_SUPPORTED_BY_DIALECT,
                           reason=node_gap or root_gap or PARENT_GAP % mode, why=gap_why or root_why)
                if out["dry_run"]:
                    return 200, out
                out["ok"] = False
                return 501, out
            return self._parent_send(out, name, m, None, mode, "unpin")
        key, bssid = self._parent_of(nodes, snap.get("root_bssid"), b.get("bssid") or b.get("parent"), self.c.ap_rule)
        if key is None:
            return 400, {"ok": False, "code": INVALID, "error": "bssid: no relay or root with that SoftAP / MAC"}
        if not bssid:
            return 400, {"ok": False, "code": INVALID, "error": "%s is a leaf (no SoftAP): nothing can join it" % key}
        p, guard = key, 0
        while p and guard < 64:
            if p == m:
                return 400, {"ok": False, "code": INVALID, "error": "%s is below %s: a node cannot move under its own "
                                                                     "subtree" % (key, m)}
            p = (nodes.get(p) or {}).get("parent")
            guard += 1
        # pin: where it is is a parent to keep; once: no move
        if key == d.get("parent") and mode != "pin":
            return 400, {"ok": False, "code": INVALID, "error": "%s is already its parent" % key}
        # the nodes below it and the subtree's height (its deepest node's hops below it)
        below, height, stack = 0, 0, [(c, 1) for c in d["children"]]
        while stack:
            c, h = stack.pop()
            below += 1
            height = max(height, h)
            stack.extend((x, h + 1) for x in (nodes.get(c) or {}).get("children") or [])
        pn, cur = nodes[key], nodes.get(d.get("parent") or "") or {}
        hop_after = 1 if pn.get("is_root") else (pn["hop"] + 1 if isinstance(pn.get("hop"), int) and pn["hop"] >= 0
                                                 else None)
        hop_before = d["hop"] if isinstance(d.get("hop"), int) and d["hop"] >= 0 else None
        plan = {"mac": m, "label": d["label"], "mode": mode,
                "from": {"key": d.get("parent"), "bssid": d.get("bssid"), "label": cur.get("label")},
                "to": {"key": key, "bssid": bssid, "label": pn["label"], "is_root": bool(pn.get("is_root"))},
                "hop_before": hop_before, "hop_after": hop_after,
                "hop_change": hop_after - hop_before if hop_after is not None and hop_before is not None else None,
                "children": below, "height": height,
                "pinned": ((d.get("ext") or {}).get("pin") or {}).get("bssid"),
                "command": "parent set %s -> %s (%s)" % (m, bssid, mode)}
        # the deepest node of the moved subtree past the tree's hop_max: the node refuses a parent past it itself,
        # but a node below it is cut off by its path rule R4 after the move
        hop_max = self._hop_max()
        if hop_after is not None and hop_after + height > hop_max:
            plan["warnings"] = ["too_deep"]
            plan["depth_after"] = hop_after + height
            plan["hop_max"] = hop_max
        supported = bool(caps.get("set_parent") and (mode == "once" or caps.get("set_parent_pin"))) and \
            node_gap is None
        out = {"ok": True, "adapter": name, "dry_run": bool(b.get("dry_run")), "supported": supported, "plan": plan}
        if not supported:
            out.update(code=NO_SOURCE if src is None else NOT_SUPPORTED_BY_DIALECT,
                       reason=node_gap or root_gap or PARENT_GAP % mode, why=gap_why or root_why)
            if out["dry_run"]:
                return 200, out
            out["ok"] = False
            return 501, out
        return self._parent_send(out, name, m, bssid, mode, pn["label"], fresh)

    # -- raw lines ------------------------------------------------------------------------------------
    def send_line(self, line, timeout=3.0):
        """One line to the root in its own dialect -> Result (or None without a device)."""
        src = self.c.source
        if isinstance(src, Adapter):
            return src.send(line, timeout)
        return None

    def console(self, b):
        line = str(b.get("line") or "").strip()
        if not line or "\n" in line or "\r" in line or "\0" in line:
            return 400, {"ok": False, "code": INVALID, "error": "line: one command, no line ending"}
        t = b.get("timeout")
        try:
            timeout = 3.0 if t in (None, "") else float(t)
        except (TypeError, ValueError):
            timeout = float("nan")
        # nan / inf / <= 0 would wait forever or not at all (and hold the adapter's command lock): refused
        if not math.isfinite(timeout) or timeout <= 0:
            return 400, {"ok": False, "code": INVALID,
                         "error": "timeout: seconds, 0 < timeout <= %g" % CONSOLE_TIMEOUT_MAX_S}
        timeout = min(timeout, CONSOLE_TIMEOUT_MAX_S)
        name, dialect, caps = describe_source(self.c.source)
        if not caps.get("raw_console"):
            return 409, {"ok": False, "adapter": name, "code": NO_SOURCE, "error": "no device to send to (%s)" % name}
        if self.c.link_busy():
            return 409, self.job_busy(name)
        why = console_mod.danger(line, getattr(self.c.source, "console_dialect", dialect))
        if why and not b.get("confirm"):
            return 409, {"ok": False, "adapter": name, "dialect": dialect, "code": CONFIRM_REQUIRED, "reason": why,
                         "error": "%s: send it again with confirm true" % why}
        try:
            urc_s = min(max(float(b.get("urc_s") or 0), 0.0), console_mod.URC_MAX_S)
        except (TypeError, ValueError):
            return 400, {"ok": False, "code": INVALID, "error": "urc_s: seconds, 0..%g" % console_mod.URC_MAX_S}
        src = self.c.source
        tap = console_mod.UrcTap() if urc_s > 0 and src is not None else None
        if tap is not None:
            self.c.add_tap(tap, src)          # before the command: a URC may come before its OK
        try:
            r = self.send_line(line, timeout)
            if tap is not None and r is not None:
                time.sleep(urc_s)
        finally:
            if tap is not None:
                self.c.remove_tap(tap)
        if r is None:
            return 409, {"ok": False, "adapter": name, "code": NO_SOURCE, "error": "no device to send to (%s)" % name}
        d = r.to_dict()
        d["cmd"] = mask_secrets(d.get("cmd"))
        d["adapter"], d["dialect"] = name, dialect
        d["confirmed"] = bool(why)
        if tap is not None:
            d["urcs"] = [{"ts": u["ts"], "line": mask_secrets(u["line"])} for u in console_mod.urcs_of(
                tap.lines, r.lines, line, keep_tree=line.strip().upper() == "AT+WSIOTREE?")]
        return 200, d

    def logport_post(self, b):
        """POST /api/logport {line, timeout, confirm}: one line to the root's debug UART (the adapter's log_port: the
        root's CLI) and the lines it printed until it was quiet for QUIET_S (or the timeout)."""
        line = str(b.get("line") or "").strip()
        if not line or "\n" in line or "\r" in line or "\0" in line:
            return 400, {"ok": False, "code": INVALID, "error": "line: one command, no line ending"}
        try:
            timeout = min(max(float(b.get("timeout") or 3.0), 0.2), CONSOLE_TIMEOUT_MAX_S)
        except (TypeError, ValueError):
            return 400, {"ok": False, "code": INVALID, "error": "timeout: seconds"}
        lp = getattr(self.c.source, "logport", None)
        if lp is None:
            return 409, {"ok": False, "code": NO_SOURCE,
                         "error": "no debug UART: connect with a log port ([interface] log_port)"}
        if self.c.rootfw_busy:
            return 409, {"ok": False, "code": BUSY_FOTA, "error": self.c.ROOTFW_BUSY}
        why = console_mod.danger(line, "cli")
        if why and not b.get("confirm"):
            return 409, {"ok": False, "code": CONFIRM_REQUIRED, "reason": why,
                         "error": "%s: send it again with confirm true" % why}
        res = lp.command(line, timeout)
        res.update(port=lp.port, confirmed=bool(why))
        return (200 if res.get("ok") else 502), res

    def log_export(self, q):
        """GET /api/log/export[?since=<epoch>][&only=parsed] -> (text, file name)"""
        since = None
        try:
            v = q.get("since", [""])[0]
            since = float(v) if v not in ("", None) else None
        except (TypeError, ValueError):
            since = None
        only = q.get("only", [""])[0] == "parsed"
        name = "canopy-log-%s.txt" % time.strftime("%Y%m%d-%H%M%S")
        return console_mod.log_text(self.c, since, only), name

    def session_path(self, name):
        """A recording's path for its download (GET /api/sessions/<name>): only a name GET /api/sessions lists."""
        files = os.listdir(paths.SESSION_DIR) if os.path.isdir(paths.SESSION_DIR) else []
        if name not in files or "/" in name or name.startswith("."):
            return None
        return os.path.join(paths.SESSION_DIR, name)

    def session_lines(self, name, q):
        """GET /api/sessions/<name>?view=lines[&from=<epoch>][&to=<epoch>][&q=<text>][&after=<byte>][&limit=<n>]: a
        stretch of a recording read in place (the Log view's past sessions), not the whole file. A recording is JSON
        lines {ts, raw} in time order: `from` is found by a bisection over the file, then the lines are read up to
        `to`, those holding `q` (any case) kept, at most `limit` (1..SESSION_LINES_MAX, default 500). `after`: the
        `next` of the answer before (go on from there). -> {ok, name, lines: [[ts, raw]], next (byte offset or null),
        scanned, first_ts, last_ts}"""
        fp = self.session_path(name)
        if fp is None:
            return 404, {"ok": False, "code": NOT_FOUND, "error": "%s: not a recording GET /api/sessions lists" % name}

        def num(key, cast, lo=None, hi=None):
            v = (q.get(key) or [""])[0]
            if v in ("", None):
                return None
            try:
                v = cast(v)
            except (TypeError, ValueError):
                raise ValueError("%s: a number" % key)
            if (lo is not None and v < lo) or (hi is not None and v > hi):
                raise ValueError("%s: %s..%s" % (key, lo, hi))
            return v
        try:
            t_from, t_to = num("from", float), num("to", float)
            after = num("after", int, 0)
            limit = num("limit", int, 1, SESSION_LINES_MAX) or SESSION_LINES_DEFAULT
        except ValueError as e:
            return 400, {"ok": False, "code": INVALID, "error": str(e)}
        text = ((q.get("q") or [""])[0] or "").strip().lower()

        def line_at(fh, pos, cut=True):
            """(ts, raw, its offset, the next line's offset) of the first whole line at or after pos (cut: pos may
            fall inside a line, its rest skipped); None at the end."""
            fh.seek(pos)
            if pos and cut:
                fh.readline()
            while True:
                start = fh.tell()
                ln = fh.readline()
                if not ln:
                    return None
                try:
                    r = json.loads(ln)
                    return float(r.get("ts")), str(r.get("raw", "")), start, fh.tell()
                except (ValueError, TypeError, AttributeError):
                    continue                       # a torn last line, a bad one: the next
        out, scanned, nxt = [], 0, None
        size = os.path.getsize(fp)
        with open(fp, "rb") as fh:
            first = line_at(fh, 0)
            cut = False                            # `after` from an answer: a line's start
            if after is None:
                after = 0
                if t_from is not None and first and t_from > first[0]:
                    lo, hi = 0, size                # the last offset whose first whole line is still before `from`
                    while hi - lo > 4096:
                        mid = (lo + hi) // 2
                        r = line_at(fh, mid)
                        if r is None or r[0] >= t_from:
                            hi = mid
                        else:
                            lo = mid
                    after, cut = lo, True
            fh.seek(after)
            if after and cut:
                fh.readline()
            while True:
                pos = fh.tell()
                ln = fh.readline()
                if not ln:
                    break
                try:
                    r = json.loads(ln)
                    ts, raw = float(r.get("ts")), str(r.get("raw", ""))
                except (ValueError, TypeError, AttributeError):
                    continue
                scanned += 1
                if t_from is not None and ts < t_from:
                    continue
                if t_to is not None and ts > t_to:
                    break
                if text and text not in raw.lower():
                    if scanned >= SESSION_SCAN_MAX:
                        nxt = fh.tell()
                        break
                    continue
                if len(out) >= limit:
                    nxt = pos
                    break
                out.append([round(ts, 3), raw])
                if scanned >= SESSION_SCAN_MAX:
                    nxt = fh.tell()
                    break
        last = None
        if size:
            with open(fp, "rb") as fh:
                r = line_at(fh, max(0, size - 8192))
                while r:
                    last = r[0]
                    r = line_at(fh, r[3], cut=False) if r[3] < size else None
        return 200, {"ok": True, "name": name, "lines": out, "next": nxt, "scanned": scanned,
                     "first_ts": first[0] if first else None, "last_ts": last}

    # -- root control -------------------------------------------------------------------------------------
    def _root_body(self, b):
        """The request's own fields, never the internal ones; then what Settings -> Root AP saved, before [root]: the
        SoftAP fields a request leaves out, and the saved run-time settings sent again around AT+WSOFTAP."""
        b = {k: v for k, v in (b or {}).items() if not str(k).startswith("_")}
        user = self.root_user()
        for k in rootap.START_FIELDS:
            if b.get(k) in (None, "") and user.get(k) not in (None, ""):
                b[k] = user[k]
        b["_before"], b["_after"] = rootap.start_extras(user)
        return b

    def root_start_plan(self):
        """What POST /api/root/start with an empty body would start -> (conf, None) - never the password - or
        (None, why it cannot: no SoftAP fields, no password for a secured one)."""
        src = self.c.source
        if not isinstance(src, Adapter) or not hasattr(src, "start_commands"):
            return None, "no AT root connected"
        b = self._root_body({})
        try:
            src.start_commands(b)
            conf = src.root_conf(b)
            p = src._root_params(b)
        except (ValueError, NotSupported) as e:
            return None, str(e)
        if conf.get("security") != "open" and not p.get("password"):
            return None, "no password for %s (none saved, none in the config)" % conf.get("security")
        return conf, None

    def audit_auto(self, action, summary, status):
        """Canopy's own root action (the auto-start) in the audit log, as user "canopy"."""
        try:
            self.audit.record("canopy", None, "root.auto_" + action, None, summary, status)
        except Exception:  # noqa: BLE001 - the audit never stops the action
            pass

    def root(self, action, b, origin="api", wait=True):
        """POST /api/root/<action>; origin "auto": the auto-start (canopy/rootauto.py), wait False: 409 BUSY when
        another root action runs."""
        if action not in ROOT_ACTIONS:
            return 404, {"ok": False, "code": NOT_FOUND, "error": "not found"}
        b = self._root_body(b)
        if b.get("dry_run"):
            return self._root(action, b, origin)
        if not self._root_op_lock.acquire(wait):
            return 409, {"ok": False, "action": action, "code": BUSY, "error": "another root action is in progress"}
        try:
            code, out = self._root(action, b, origin)
        finally:
            self._root_op_lock.release()
        if out.get("ok"):
            mode = b.get("mode") or ("softap_only" if action == "stop" else "softap")
            if action == "start" or (action == "restart" and mode == "softap"):
                self.auto.started()
                self.auto.set_desired(rootauto.STARTED, "auto_start" if origin == "auto" else action,
                                      out.get("conf"))
            elif action == "stop" and mode == "softap_only":
                self.auto.set_desired(rootauto.STOPPED, "stop")
        return code, out

    def _root(self, action, b, origin):
        src = self.c.source
        name, dialect, caps = describe_source(src)
        if action == "stop" and (b.get("mode") or "softap_only") not in STOP_MODES:
            return 400, {"ok": False, "code": INVALID, "error": "mode: softap_only | deauth_all"}
        if not isinstance(src, Adapter):
            return 501, {"ok": False, "adapter": name, "action": action,
                         "code": NO_SOURCE if src is None else NOT_SUPPORTED_BY_DIALECT,
                         "reason": "%s: no root control (connect an AT adapter)" % name}
        if self.c.link_busy() and not b.get("dry_run"):
            return 409, dict(self.job_busy(name), action=action)
        mode = b.get("mode") or "softap"
        starts = action == "start" or (action == "restart" and mode == "softap")
        # a start of Canopy's own sends the saved settings itself: the ROOT_UP it brings re-sends nothing
        own = not b.get("dry_run") and starts
        fc = None
        try:
            if own:
                self._root_ctl = True
                fc = self._root_fast_connect_sync(src, b)
            out = src.root_control(action, b)
        except NotSupported as e:
            return 501, {"ok": False, "adapter": name, "action": action, "code": NOT_SUPPORTED_BY_DIALECT,
                         "reason": str(e)}
        except ValueError as e:
            return 400, {"ok": False, "adapter": name, "action": action, "code": INVALID, "error": str(e)}
        finally:
            if own:
                self._root_ctl, self._root_ctl_end = False, time.monotonic()
        if fc is not None:
            out["fast_connect"] = fc
        elif starts and out.get("dry_run") and getattr(src, "dialect", None) == "at":
            want = self.root_fast_connect_wanted()
            out["fast_connect"] = {"want": want, "query": rootap.FASTCONN_QUERY,
                                   "set": rootap.fast_connect_cmd(want), "when": "the root differs"}
        if out.get("ok") and not out.get("dry_run") and out.get("conf"):
            self.save_root_conf(out["conf"], name)
        if not out.get("ok"):
            out["code"] = ROOT_FAILED
        return (200 if out.get("ok") else 502), out

    # -- the root's fast connect: Canopy's setting made the root's at each start -----------------
    def root_fast_connect_wanted(self):
        """Canopy's fast connect setting for the root: 0 / 1. Saved in data_dir/root_conf.json
        "fast_connect" when Settings applies the key (POST /api/settings); until then the key
        table's default (1: on, as wsio-console -r and the earlier roots). The firmware's own
        default is off."""
        rc = self.root_conf if isinstance(self.root_conf, dict) else {}
        v = rc.get("fast_connect")
        if v in (0, 1) and not isinstance(v, bool):
            return v
        m = cfgkeys.meta("fast_connect") or {}
        return 1 if m.get("default", 1) else 0

    def _save_fast_connect(self, v):
        rc = dict(self.root_conf) if isinstance(self.root_conf, dict) else {}
        rc["fast_connect"] = v
        return self._write_root_conf(rc)

    def _root_fast_connect_sync(self, src, b):
        """Before Canopy's own SoftAP start (Start, Restart (SoftAP), the auto-start): the root's
        fast connect made equal to Canopy's setting. The root arms it inside AT+WSOFTAP (the SDK's
        atcmd_wifi_fast_connect_arm()), so it is set before that start: AT+WFASTCONN? first,
        AT+WFASTCONN=<v> only when the root differs. A root that does not answer or refuses (an
        older firmware; a build without fast connect: NOTSUPP) does not stop the start: logged,
        and an event. -> {ts, want, was, sent, result} (result: same, set, refused, not_supported,
        unknown); None when nothing was asked (not an AT root, or a start that cannot be made)."""
        if getattr(src, "dialect", None) != "at" or not hasattr(src, "start_commands"):
            return None
        try:
            src.start_commands(b)     # a start that cannot be made (400) changes nothing here
        except (ValueError, NotSupported):
            return None
        want = self.root_fast_connect_wanted()
        rec = {"ts": time.time(), "want": want, "was": None, "sent": None, "result": None}
        onoff = "on" if want else "off"
        query = rootap.FASTCONN_QUERY
        r = src.send(query, SETTINGS_READ_S)
        was = rootap.parse_fast_connect(r.lines) if r is not None and r.ok else None
        if was is None:
            if r is None or r.end in (None, "timeout", "quiet"):
                why = "no answer"
            else:
                why = r.error or r.end
            rec["result"] = "unknown"
            text = "root fast connect not checked (%s: %s): left as the root has it" % (query, why)
        elif was == want:
            rec.update(was=was, result="same")
            text = "root fast connect %s, as Canopy's setting: nothing sent" % onoff
        else:
            cmd = rootap.fast_connect_cmd(want)
            rec.update(was=was, sent=cmd)
            r = src.send(cmd, SETTINGS_WRITE_S)
            if r is not None and r.ok:
                rec["result"] = "set"
                text = "root fast connect turned %s (%s) for Canopy's setting%s" % (
                    onoff, cmd, ": from this SoftAP start" if want else ", its records erased")
            else:
                said = [str(x) for x in r.lines] + [str(r.error or r.end or "")] if r else []
                said = " ".join(said).strip()
                notsupp = any(s.lower() in said.lower() for s in rootap.FASTCONN_NOTSUPP)
                rec["result"] = "not_supported" if notsupp else "refused"
                why = "not in this root's build" if notsupp else (said or "no answer")
                text = "root fast connect not turned %s (%s: %s): the start goes on" % (
                    onoff, cmd, why)
        self.root_fc_sync = rec
        self.c.ingest("[console] " + text, src=src, tap=False)
        if rec["result"] != "same":
            sev = "info" if rec["result"] == "set" else "warning"
            self.evc.add("root_settings", sev, text, None,
                         {k: rec[k] for k in ("want", "was", "sent", "result")})
        return rec

    # -- the root up by itself: the saved Root AP settings again ------------------------------------------------
    def _on_root_ready(self, ad, why, restored):
        """model.Canopy.root_ready_hooks: an AT root's SoftAP is up and answers - after a ROOT_UP (a reset, a power
        return, a fast connect restore) or at the link's first status (Canopy started after the root). The saved
        run-time settings go to it again (rootap.start_extras: what the root's start put back to the build's), once
        per root up; the SoftAP fields are never applied here (that is a SoftAP restart): a running SoftAP that
        differs from them is reported (event + Settings -> Root AP). Never a password in the log or the event."""
        if getattr(ad, "dialect", None) != "at" or not ad.capabilities().get("root_control"):
            return                            # a sample root's console: its SoftAP is its build's
        user = self.root_user()
        if not user:
            return
        now = time.monotonic()
        with self._reapply_lock:
            if self._root_ctl or now - self._root_ctl_end < REAPPLY_AFTER_START_S:
                return                        # Canopy's own Start / Restart sent them
            last = self._reapplied
            if last and last[0] is ad and now - last[1] < REAPPLY_DEDUP_S:
                return                        # the link's status and a ROOT_UP of the same root up
            self._reapplied = (ad, now)
        rec = {"ts": now, "why": why, "restored": bool(restored), "sent": [], "failed": [], "mismatch": [],
               "skipped": None}
        busy = self._root_busy(operator=False)
        if busy:
            rec["skipped"] = busy
        else:
            before, after = rootap.start_extras(user)
            for cmd in before + after:
                r = ad.send(cmd, SETTINGS_WRITE_S)
                (rec["sent"] if r.ok else rec["failed"]).append(cmd)
            if any(f in user for f in ("ssid", "security", "freq", "country")):
                dev = {}
                for cmd in ("AT+WSOFTAP?", "AT+WCOUNTRY?"):
                    r = ad.send(cmd, SETTINGS_READ_S)
                    if r.ok:
                        dev.update(rootap.parse(cmd, r.lines))
                rec["mismatch"] = rootap.start_mismatch(user, dev)
        self.root_reapply = rec
        what = "root up%s (%s)" % (" restored" if restored else "", why)
        if rec["skipped"]:
            text = "root settings not re-sent after %s: %s" % (what, busy)
        else:
            text = "root settings re-sent after %s: %s" % (what, ", ".join(rec["sent"]) or "none")
            if rec["failed"]:
                text += "; refused: %s" % ", ".join(rec["failed"])
        if rec["mismatch"]:
            text += "; the SoftAP runs %s - a SoftAP restart brings the saved ones" % ", ".join(
                "%s %s (saved %s)" % (m["field"], m["running"], m["saved"]) for m in rec["mismatch"])
        self.c.ingest("[console] " + text, src=ad, tap=False)
        self.evc.add("root_settings", "warning" if rec["failed"] or rec["mismatch"] or rec["skipped"] else "info",
                     text, None, {k: rec[k] for k in ("why", "restored", "sent", "failed", "mismatch", "skipped")})

    def save_root_conf(self, conf, adapter):
        """What a start set up (never the password), next to the Root AP settings the user saved ("user")."""
        rc = {k: conf.get(k) for k in ("freq", "ssid", "security", "country")}
        rc.update(adapter=adapter, ts=time.time())
        if isinstance(self.root_conf, dict):
            if isinstance(self.root_conf.get("user"), dict):
                rc["user"] = self.root_conf["user"]
            # canopy/rootauto.py's; the fast connect setting (Settings)
            for k in ("desired", "auto_start", "fast_connect"):
                if k in self.root_conf:
                    rc[k] = self.root_conf[k]
        err = self._write_root_conf(rc)
        if err:
            self.c.ingest("[console] root_conf not saved: %s" % err)

    def _write_root_conf(self, rc):
        """data_dir/root_conf.json, 0600 (it holds the saved SoftAP password) -> None, or why it was not written."""
        self.root_conf = rc
        if not self.root_conf_writable:
            return "%s is damaged and could not be set aside" % paths.ROOT_CONF_FILE
        try:
            paths.write_json(paths.ROOT_CONF_FILE, rc, mode=0o600)
        except OSError as e:
            return str(e)
        return None

    def root_user(self):
        """The Root AP settings the user saved (data_dir/root_conf.json "user"), {} when none."""
        rc = self.root_conf if isinstance(self.root_conf, dict) else {}
        u = rc.get("user")
        return {k: v for k, v in u.items() if k in rootap.FIELDS} if isinstance(u, dict) else {}

    def root_conf_public(self):
        """root_conf for GET /api/connection: the last start, and the names of the fields the user saved."""
        if not isinstance(self.root_conf, dict):
            return self.root_conf
        out = {k: v for k, v in self.root_conf.items() if k != "user"}
        out["user_fields"] = sorted(self.root_user())
        return out

    # -- Settings -> Root AP (canopy/rootap.py) -------------------------------------------------------------------
    def _root_ap_source(self):
        """-> (adapter name, dialect, supported, code, reason): an AT root (at_uart / at_spi) only."""
        src = self.c.source
        name, dialect, caps = describe_source(src)
        if isinstance(src, Adapter) and dialect == "at" and caps.get("root_control"):
            return name, dialect, True, None, None
        if src is None:
            return name, dialect, False, NO_SOURCE, "no root connected: connect an AT root (at_uart / at_spi)"
        gap = (getattr(src, "GAPS", None) or {}).get("root_ap")
        if gap:
            return name, dialect, False, NOT_SUPPORTED_BY_DIALECT, gap
        return name, dialect, False, NOT_SUPPORTED_BY_DIALECT, "%s has no root AP (connect an AT root)" % name

    def _root_busy(self, operator=True):
        """model.Canopy.link_busy(): an image load, a FOTA chain job, a Root FOTA (operator False: the link's own
        upkeep, which a Root FOTA's reboot and confirm let through)"""
        return self.c.link_busy(operator)

    def _root_ap_up(self):
        with self.c.lock:
            return (self.c.source_info.get("root") or {}).get("ap_up")

    def root_settings_get(self):
        """The root AP's settings: as the root has them now ("device", the ATCMD queries), as saved here ("saved"),
        as the config's [root] has them ("config"), and what the next Start uses ("next"). Never the password: only
        whether one is set."""
        name, dialect, supported, code, reason = self._root_ap_source()
        device, used, errors = {}, [], {}
        busy = self._root_busy() if supported else None
        if supported and not busy:
            for cmd in rootap.READ_COMMANDS:
                if cmd in rootap.READ_NEED_SOFTAP and device.get("softap") is False:
                    continue                  # the running SoftAP's only (ERROR without one)
                r = self.send_line(cmd, SETTINGS_READ_S)
                used.append(cmd)
                if r is None:
                    errors[cmd] = "no device"
                    break
                if not r.ok:
                    errors[cmd] = r.error or r.end or "failed"
                    continue
                device.update(rootap.parse(cmd, r.lines))
        device = rootap.finish(device)
        user, cfgv = self.root_user(), rootap.config_values(self.defaults.get("root"))
        fields = {}
        for f in rootap.FIELDS:
            e = {"applies": rootap.APPLIES[f], "start_field": f in rootap.START_FIELDS}
            if f == "password":
                e.update(saved=bool(user.get(f)), config=bool(cfgv.get(f)), set=bool(user.get(f) or cfgv.get(f)))
            else:
                e.update(device=device.get(f), saved=user.get(f), config=cfgv.get(f))
                e["next"] = user[f] if f in user else cfgv.get(f)
            fields[f] = e
        err = busy or ("; ".join("%s: %s" % kv for kv in errors.items()) if errors else None)
        rc = self.root_conf if isinstance(self.root_conf, dict) else {}
        u = rc.get("user") if isinstance(rc.get("user"), dict) else {}
        return 200, {"ok": True, "adapter": name, "dialect": dialect, "supported": supported, "code": code,
                     "reason": reason, "error": err,
                     "error_code": BUSY_FOTA if busy else (ROOT_FAILED if errors else None),
                     "read": used, "read_errors": errors, "softap": device.get("softap"),
                     "ap_up": self._root_ap_up() if supported else None,
                     "tx_power_now": device.get("_tx_power_now"), "presp_more": device.get("_presp_more"),
                     "fields": fields, "saved_ts": u.get("ts"),
                     # the saved SoftAP fields the running SoftAP does not have: a SoftAP restart is needed
                     "start_mismatch": rootap.start_mismatch(user, device),
                     "last_reapply": self.root_reapply,
                     # canopy/rootauto.py: on/off, the desired state, the last auto-start
                     "auto_start": self.auto.status(),
                     # Canopy's fast connect setting (made the root's at each start), the
                     # last such step
                     "fast_connect": {"setting": self.root_fast_connect_wanted(),
                                      "last": self.root_fc_sync},
                     "writable": self.root_conf_writable, "limits": rootap.LIMITS}

    # -- Settings -> Relay MAC (canopy/aprule.py) ------------------------------------------------------------------
    def _aprule_matches(self, rule):
        """What a rule does to the tree now: the relays it places (SoftAP -> a known node, with the children that
        then hang under it) and the parents it leaves unknown (its STA MAC is no node known here)."""
        snap = self.c.snapshot(now=time.time(), rule=rule)
        nodes = snap["nodes"]
        merged = [{"ap": d["macs"]["ap"], "sta": m, "label": d["label"], "children": len(d["children"])}
                  for m, d in nodes.items() if d.get("ap_from") == "rule"]
        unknown = [{"ap": d["macs"]["ap"], "sta": d.get("rule_sta"), "label": d["label"],
                    "children": len(d["children"])}
                   for d in nodes.values() if d["placeholder"] and not d.get("is_root") and d["macs"].get("ap")]
        key = lambda x: x["ap"] or ""      # noqa: E731
        return sorted(merged, key=key), sorted(unknown, key=key)

    def aprule_get(self):
        rule = self.c.ap_rule
        merged, unknown = self._aprule_matches(rule)
        return 200, {"rule": rule, "text": aprule.describe(rule), "saved": self.c.ap_rule_saved,
                     "default": aprule.DEFAULT, "kinds": list(aprule.KINDS), "merged": merged, "unknown": unknown,
                     "root_bssid": self.c.root_bssid}

    def aprule_post(self, b):
        """{rule: {kind, value}, dry_run} -> the matches it gives (dry run: nothing saved); {reset: true}: back to the
        default (the file removed)."""
        b = b if isinstance(b, dict) else {}
        if b.get("reset"):
            rule = dict(aprule.DEFAULT)
        else:
            try:
                rule = aprule.validate(b.get("rule"))
            except aprule.RuleError as e:
                return 400, {"ok": False, "code": INVALID, "errors": {"rule": str(e)}, "error": str(e)}
        merged, unknown = self._aprule_matches(rule)
        out = {"ok": True, "dry_run": bool(b.get("dry_run")), "rule": rule, "text": aprule.describe(rule),
               "merged": merged, "unknown": unknown}
        if out["dry_run"]:
            return 200, out
        try:
            if b.get("reset"):
                try:
                    os.remove(paths.AP_RULE_FILE)
                except FileNotFoundError:
                    pass
            else:
                aprule.save(rule)
        except OSError as e:
            return 500, {"ok": False, "code": WRITE_FAILED, "error": "%s not saved: %s" % (paths.AP_RULE_FILE, e)}
        with self.c.lock:
            self.c.ap_rule, self.c.ap_rule_saved = rule, not b.get("reset")
        self.c.ingest("[console] relay MAC rule: %s (%d relay(s) placed)" % (aprule.describe(rule), len(merged)))
        return 200, out

    # -- Settings -> Root AP: the channel switch, the root's tree settings in NVS ---------------------------------------
    def _tree_depth(self):
        with self.c.lock:
            hops = [n.report.get("hop") for n in self.c.nodes.values()]
        return max([h for h in hops if isinstance(h, int)] or [1])

    def root_csa(self, b):
        """POST /api/root/csa {freq "<MHz>@<bw>", count (1..255; none: 3 beacons a hop of the tree, 15 at least),
        dry_run}: the running root SoftAP moves to another channel of its country with its tree, associated - an
        announced channel switch (rootap.csa_command) instead of a SoftAP restart, which drops every node to scan and
        join again. The new channel is saved as the next Start's (the root's fast connect record follows by itself).
        -> {ok, dry_run, freq, from, country, channel, count, command, reply, saved}."""
        b = b if isinstance(b, dict) else {}
        dry = bool(b.get("dry_run"))
        try:
            freq = rootap.norm_freq(b.get("freq"))
        except rootap.Invalid as e:
            return 400, {"ok": False, "code": INVALID, "errors": {"freq": str(e)}, "error": "freq: %s" % e}
        depth = self._tree_depth()
        if b.get("count") in (None, ""):
            count = rootap.csa_count_for(depth)
        else:
            try:
                count = rootap._int(b.get("count"), rootap.CSA_COUNT_MIN, rootap.CSA_COUNT_MAX)
            except rootap.Invalid as e:
                return 400, {"ok": False, "code": INVALID, "errors": {"count": str(e)}, "error": "count: %s" % e}
        name, dialect, supported, code, reason = self._root_ap_source()
        out = {"adapter": name, "dialect": dialect, "supported": supported, "dry_run": dry, "freq": freq,
               "count": count, "depth": depth, "warnings": []}
        if not supported:
            out.update(ok=False, code=code, reason=reason, error=reason)
            return (501 if code == NOT_SUPPORTED_BY_DIALECT else 409), out
        busy = self._root_busy()
        if busy:
            out.update(ok=False, code=BUSY_FOTA, error=busy)
            return 409, out
        dev = {}
        for cmd in ("AT+WSOFTAP?", "AT+WCOUNTRY?"):
            r = self.send_line(cmd, SETTINGS_READ_S)
            if r is not None and r.ok:
                dev.update(rootap.parse(cmd, r.lines))
        if not dev.get("softap"):
            out.update(ok=False, code=ROOT_FAILED, error="the root SoftAP does not run: a channel switch needs it "
                                                         "(Start it on the new channel instead)")
            return 409, out
        user, cfgv = self.root_user(), rootap.config_values(self.defaults.get("root"))
        cc = dev.get("country") or user.get("country") or cfgv.get("country")
        out.update({"from": dev.get("freq"), "country": cc})
        if dev.get("freq") == freq:
            out.update(ok=False, code=INVALID, errors={"freq": "the SoftAP runs on it already"},
                       error="freq: the SoftAP runs on %s already" % freq)
            return 400, out
        ch, why = rootap.csa_channel(cc, freq)
        if ch is None:
            out.update(ok=False, code=INVALID, errors={"freq": why}, error="freq: %s" % why)
            return 400, out
        cmd = rootap.csa_command(count, ch)
        out.update(channel=ch, command=cmd)
        if count < rootap.CSA_BEACONS_PER_HOP * depth:
            out["warnings"].append("count %d is under %d beacons a hop for a tree %d hops deep: a relay far down may "
                                   "not pass it on in time (it finds the tree again by its rejoin)" % (
                                       count, rootap.CSA_BEACONS_PER_HOP, depth))
        if dry:
            out["ok"] = True
            return 200, out
        r = self.send_line(cmd, SETTINGS_WRITE_S)
        out["reply"] = r.lines if r else []
        if r is None or not r.ok:
            out.update(ok=False, code=ROOT_FAILED,
                       error="%s: %s" % (cmd, (r.error or r.end) if r else "no device"))
            return 502, out
        user["freq"] = freq
        err = self._save_user(user)
        out.update(ok=True, saved=not err)
        if err:
            out["warnings"].append("root_conf not saved: %s - the next Start uses the frequency of before" % err)
        text = "root channel switch %s -> %s (channel %d) in %d beacons, the tree with it" % (
            dev.get("freq"), freq, ch, count)
        self.c.ingest("[console] " + text, src=self.c.source, tap=False)
        self.evc.add("root_settings", "info", text, None, {"csa": True, "from": dev.get("freq"), "freq": freq,
                                                            "count": count, "channel": ch})
        return 200, out

    def root_wsiocfg(self, b):
        """POST /api/root/wsiocfg {op "save" | "load" | "reset", dry_run}: the root's tree settings in its NVS -
        save the root keys as in force, load the saved ones now, or reset: every saved setting erased (a node's keys
        saved earlier on this module too) and the root's keys back to their defaults now (rootap WSIOCFG_OPS).
        -> {ok, dry_run, op, command, keys, reply}."""
        b = b if isinstance(b, dict) else {}
        op = str(b.get("op") or "").strip().lower()
        if op not in rootap.WSIOCFG_OPS:
            return 400, {"ok": False, "code": INVALID, "error": "op: %s" % " | ".join(rootap.WSIOCFG_OPS)}
        name, dialect, supported, code, reason = self._root_ap_source()
        cmd = rootap.wsiocfg_command(op)
        out = {"adapter": name, "dialect": dialect, "supported": supported, "dry_run": bool(b.get("dry_run")),
               "op": op, "command": cmd}
        if out["dry_run"]:
            out["ok"] = True
            return 200, out
        if not supported:
            out.update(ok=False, code=code, reason=reason, error=reason)
            return (501 if code == NOT_SUPPORTED_BY_DIALECT else 409), out
        busy = self._root_busy()
        if busy:
            out.update(ok=False, code=BUSY_FOTA, error=busy)
            return 409, out
        r = self.send_line(cmd, SETTINGS_WRITE_S)
        out["reply"] = r.lines if r else []
        out["keys"] = rootap.parse_wsiocfg_op(r.lines) if r else None
        if r is None or not r.ok:
            out.update(ok=False, code=ROOT_FAILED, error="%s: %s" % (cmd, (r.error or r.end) if r else "no device"))
            return 502, out
        out["ok"] = True
        text = "root tree settings %s: %s key(s)" % (op, out["keys"] if out["keys"] is not None else "?")
        self.c.ingest("[console] " + text, src=self.c.source, tap=False)
        self.evc.add("root_settings", "warning" if op == "reset" else "info", text, None,
                     {"wsiocfg": op, "keys": out["keys"]})
        return 200, out

    @staticmethod
    def root_channels():
        """GET /api/root/channels: the S1G channel plan per country (canopy/data/s1g_channels.json)."""
        return 200, rootap.channel_plan()

    def _save_user(self, user):
        rc = dict(self.root_conf) if isinstance(self.root_conf, dict) else {}
        if user:
            rc["user"] = dict(user, ts=time.time())
        else:
            rc.pop("user", None)
        return self._write_root_conf(rc)

    def root_settings_post(self, b):
        """{changes: {field: value}, dry_run} or {forget: [fields] | "all", dry_run}. A SoftAP field is saved for the
        next Start / Restart; a run-time one is set on the root now (its AT command) and saved when the root took
        it - while the SoftAP is down it is only saved, and sent at the next start."""
        b = b if isinstance(b, dict) else {}
        dry = bool(b.get("dry_run"))
        if "auto_start" in b:
            # the Root AP switch: {"auto_start": true | false | null (back to the config's [root] auto_start)}
            v = b.get("auto_start")
            if v is not None and not isinstance(v, bool):
                return 400, {"ok": False, "code": INVALID, "errors": {"auto_start": "true / false / null"}}
            out = {"ok": True, "dry_run": dry}
            if not dry:
                err = self.auto.set_enabled(v)
                if err:
                    out.update(ok=False, code=WRITE_FAILED, error="root_conf not saved: %s" % err)
                    return 500, out
                self.c.ingest("[console] root SoftAP auto-start %s" % (
                    "on" if self.auto.enabled else "off") + (" (the config's)" if v is None else ""))
            out["auto_start"] = self.auto.status()
            return 200, out
        if "forget" in b:
            fg = b.get("forget")
            names = list(rootap.FIELDS) if fg == "all" else fg
            if not isinstance(names, list) or not names or any(n not in rootap.FIELDS for n in names):
                return 400, {"ok": False, "code": INVALID,
                             "error": 'forget: "all" or a list of %s' % ", ".join(rootap.FIELDS)}
            user = self.root_user()
            gone = [n for n in names if n in user]
            out = {"ok": True, "dry_run": dry, "forgot": gone}
            if dry or not gone:
                return 200, out
            for n in gone:
                user.pop(n)
            err = self._save_user(user)
            if err:
                out.update(ok=False, code=WRITE_FAILED, error="root_conf not saved: %s" % err)
                return 500, out
            out["saved_fields"] = sorted(self.root_user())
            return 200, out
        if "changes" not in b:
            return 400, {"ok": False, "code": INVALID, "error": "changes: an object {field: value} (or forget)"}
        norm, errs = rootap.validate(b.get("changes"))
        user, cfgv = self.root_user(), rootap.config_values(self.defaults.get("root"))
        if not errs:
            sec = norm.get("security") or user.get("security") or cfgv.get("security") or "open"
            if sec != "open" and not (norm.get("password") or user.get("password") or cfgv.get("password")):
                errs["password"] = "required for %s (none saved, none in the config)" % sec
            # the frequency has to be a channel of the country (the root's channel plan, rootap.channel_plan); a
            # value kept as it is (a custom one from before) is not checked again
            cc = norm.get("country") or user.get("country") or cfgv.get("country")
            kept = user.get("freq") or cfgv.get("freq")
            freq = norm.get("freq") if "freq" in norm else (kept if "country" in norm else None)
            if cc and freq and not ("freq" in norm and freq == kept and "country" not in norm):
                why = rootap.check_channel(cc, freq)
                if why:
                    errs["freq"] = "%s: %s" % (freq, why)
        if errs:
            return 400, {"ok": False, "code": INVALID, "errors": errs}    # the reasons never carry the value
        name, dialect, supported, code, reason = self._root_ap_source()
        ap_up = self._root_ap_up() if supported else None
        send_now = supported and ap_up is not False
        plan, warnings, codes = [], [], []
        for f in rootap.FIELDS:
            if f not in norm:
                continue
            cmds = rootap.set_commands(f, norm[f])
            e = {"field": f, "value": "****" if f == "password" else norm[f], "applies": rootap.APPLIES[f],
                 "commands": cmds if send_now else [], "deferred": bool(cmds) and not send_now,
                 "preview": cmds}
            plan.append(e)
            if rootap.APPLIES[f] == "start" or e["deferred"]:
                warnings.append("%s: takes effect at the next SoftAP start (Start / Restart)" % f)
                codes.append({"code": NEXT_START, "key": f})
        restart = any(rootap.APPLIES[p["field"]] == "start" or p["deferred"] for p in plan)
        out = {"adapter": name, "dialect": dialect, "supported": supported, "ap_up": ap_up, "plan": plan,
               "commands": [c for p in plan for c in p["commands"]], "warnings": warnings, "codes": codes,
               "restart_needed": restart, "dry_run": dry}
        if not supported:
            out.update(code=code, reason=reason)
        if dry:
            out["ok"] = True
            return 200, out
        if not supported:
            out.update(ok=False, error=reason)
            return (501 if code == NOT_SUPPORTED_BY_DIALECT else 409), out
        busy = self._root_busy()
        if busy and out["commands"]:
            out.update(ok=False, code=BUSY_FOTA, error=busy)
            return 409, out
        results, saved, ok = [], [], True
        for p in plan:
            p_ok = True
            for cmd in p["commands"]:
                r = self.send_line(cmd, SETTINGS_WRITE_S)
                res = {"field": p["field"], "cmd": cmd, "ok": bool(r and r.ok), "reply": r.lines if r else [],
                       "error": None if r and r.ok else ((r.error or r.end) if r else "no device")}
                results.append(res)
                if not res["ok"]:
                    p_ok = False
                    break                     # its next command (AT+WMCS after AT+WRATECTRL=0) not without it
            if p_ok:
                user[p["field"]] = norm[p["field"]]
                saved.append(p["field"])
            ok = ok and p_ok
        err = self._save_user(user) if saved else None
        self.c.ingest("[console] root AP settings: %s saved%s" % (
            ", ".join(saved) or "nothing", "" if ok else "; refused: %s" % ", ".join(
                sorted({r["field"] for r in results if not r["ok"]}))))
        out.update(ok=ok and not err, results=results, saved=saved)
        if err:
            out.update(code=WRITE_FAILED, error="root_conf not saved: %s" % err)
            return 500, out
        if not ok:
            out.update(code=ROOT_FAILED, error="the root refused: %s" % "; ".join(
                "%s (%s)" % (r["cmd"], r["error"]) for r in results if not r["ok"]))
            return 502, out
        return 200, out

    # -- settings -------------------------------------------------------------------------------------------
    # Settings are the root's: a node's key (scope "node") is neither shown nor set here - the root's AT+WSIOCFG does
    # not reach the nodes (POST: 400 NODE_KEY); the nodes take them over sample_wsio_tree's CTRL CFG (POST /api/send
    # action "cfg"). "node_keys" carries them (the Planner's units / texts, the node panel's Settings, Node values'
    # editor: ids, ranges, remote_ro); "status_ids" the node status values a CTRL CFG GET answers.
    def _cfg_dialect(self, dialect):
        """The dialect the root's settings are read and written in: the adapter's own (a sample root's console:
        `wsio cfg`, "cli"), else the one it speaks."""
        return getattr(self.c.source, "cfg_dialect", None) or dialect

    def settings_keys(self):
        doc = dict(cfgkeys.load())
        doc["keys"] = cfgkeys.root_keys()
        doc["node_keys"] = [m for m in cfgkeys.all_keys() if cfgkeys.node_key(m)]
        name, dialect, caps = describe_source(self.c.source)
        dialect = self._cfg_dialect(dialect)
        doc["current"] = {"adapter": name, "dialect": dialect, "cfg": bool(caps.get("cfg"))}
        return 200, doc

    def _console_value(self, key):
        if key == "period":
            return self.c.period
        return None

    def read_device(self, only=None):
        """{key: {"value", "live"}} as the root has them, the error (None when read) and its code, the commands
        used. only: the keys wanted (None: all) - the root is asked what answers them, nothing when none is its."""
        name, dialect, caps = describe_source(self.c.source)
        dialect = self._cfg_dialect(dialect)
        if not dialect or not caps.get("cfg"):
            return {}, None, None, []
        if only is not None and not cfgkeys.read_commands(dialect, only):
            return {}, None, None, []
        busy = self.c.link_busy()
        if busy:
            return {}, busy, BUSY_FOTA, []
        device, err, code, used = {}, None, None, []
        for cmd, keys in cfgkeys.read_commands(dialect, only):
            r = self.send_line(cmd, SETTINGS_READ_S)
            used.append(cmd)
            if r is None:
                return {}, "no device", NO_SOURCE, used
            if not r.ok and keys is None:
                err, code = "%s: %s" % (cmd, r.error or "failed"), ROOT_FAILED
            device.update(cfgkeys.parse_values(dialect, r.lines, keys))
        return device, err, code, used

    def settings_get(self, keys=None):
        """keys (GET /api/settings?keys=a,b): those keys only - the root is read for what answers them (a card of
        one key: not the whole table's other reads; Canopy's own keys: no read at all)."""
        name, dialect, caps = describe_source(self.c.source)
        dialect = self._cfg_dialect(dialect)
        metas = [m for m in cfgkeys.root_keys() if keys is None or m["key"] in keys]
        device, err, code, used = self.read_device(None if keys is None else {m["key"] for m in metas})
        values = {}
        for m in metas:
            k = m["key"]
            avail = m["source"] == "console" or (dialect in (m.get("dialects") or []) and bool(caps.get("cfg")))
            if m["source"] == "console":
                v, frm, live = self._console_value(k), "console", True
            elif k in device:
                v, frm, live = device[k]["value"], "device", device[k].get("live")
            else:
                v, frm, live = m["default"], "default", None
            e = {"value": v, "default": m["default"], "differs": v != m["default"], "from": frm,
                 "live": m.get("live") if live is None else live, "available": avail}
            values[k] = e
        return 200, {
            "adapter": name, "dialect": dialect, "source": "device" if device else "defaults", "error": err,
            "code": code, "read": used, "values": values,
            "unknown_device_keys": {k: d["value"] for k, d in device.items() if d.get("unknown")},
            "missing_on_device": [m["key"] for m in metas
                                  if device and m["source"] == "wsio_cfg" and m["key"] not in device],
        }

    @staticmethod
    def _warnings(norm):
        """(sentences, codes): codes[i] = {"code", "key"} of sentences[i] ("key" null for NOT_SAVED)."""
        w, codes = [], []
        for k in sorted(norm):
            m = cfgkeys.meta(k)
            if m["source"] != "console" and not m.get("live"):
                w.append("%s: takes effect at the next start (AT+WSOFTAP / role restart / reset)" % k)
                codes.append({"code": NEXT_START, "key": k})
        if any(cfgkeys.meta(k)["source"] == "wsio_cfg" for k in norm):
            w.append("tree settings are not saved: a reset of the root brings back its saved values "
                     "(`wsio cfg save` / AT+WSIOCFG=\"save\" stores the live ones)")
            codes.append({"code": NOT_SAVED, "key": None})
        return w, codes

    @staticmethod
    def _cfg_errors(errs):
        """A refused change: NODE_KEY when it names a node's key (the root cannot set it on the nodes), else
        INVALID; "errors" by key either way."""
        nodes = sorted(k for k, e in errs.items() if e == cfgkeys.NODE_KEY_ERROR)
        out = {"ok": False, "code": NODE_KEY if nodes else INVALID, "errors": errs}
        if nodes:
            out.update(node_keys=nodes, error="%s: %s" % (", ".join(nodes), cfgkeys.NODE_KEY_ERROR))
        return out

    def settings_post(self, b):
        if "changes" not in b:
            # the console's settings of before: {period}
            if "period" in b and b["period"] not in (None, ""):
                self.c.set_period(b["period"])
            return 200, {"ok": True, "period": self.c.period}
        norm, errs = cfgkeys.validate(b.get("changes"))
        if errs:
            return 400, self._cfg_errors(errs)
        name, dialect, caps = describe_source(self.c.source)
        dialect = self._cfg_dialect(dialect)
        plan = []
        for k, v in norm.items():
            m = cfgkeys.meta(k)
            if m["source"] == "console":
                plan.append({"key": k, "value": v, "target": "console", "cmd": None})
                continue
            p = {"key": k, "value": v, "target": "root", "cmd": cfgkeys.command(dialect, m, v) if dialect else None}
            if dialect and p["cmd"] is None:
                p["error"] = "no %s command for %s on this root (FW gap)" % (dialect, k)
                p["code"] = NOT_SUPPORTED_BY_DIALECT
            plan.append(p)
        warnings, wcodes = self._warnings(norm)
        out = {"adapter": name, "dialect": dialect, "plan": plan, "warnings": warnings, "codes": wcodes,
               "commands": [p["cmd"] for p in plan if p["cmd"]]}
        if not dialect:
            out["preview"] = {d: [cfgkeys.command(d, cfgkeys.meta(k), v) for k, v in norm.items()
                                  if cfgkeys.command(d, cfgkeys.meta(k), v)] for d in ("cli", "at")}
        if b.get("dry_run"):
            out.update(ok=True, dry_run=True)
            return 200, out
        root_keys = [p for p in plan if p["target"] == "root"]
        if root_keys and (not dialect or not caps.get("cfg")):
            out.update(ok=False, code=NO_SOURCE, error="no root to send to (%s)" % name)
            return 409, out
        if root_keys and self.c.link_busy():
            out.update(ok=False, code=BUSY_FOTA, error=self.c.link_busy())
            return 409, out
        gaps = [p for p in plan if p.get("error")]
        if gaps:
            out.update(ok=False, code=NOT_SUPPORTED_BY_DIALECT, error="; ".join(p["error"] for p in gaps))
            return 501, out
        results, ok = [], True
        for p in plan:
            res = {"key": p["key"], "value": p["value"], "cmd": p["cmd"]}
            if p["target"] == "console":
                if p["key"] == "period":
                    self.c.set_period(p["value"])
                res.update(ok=True)
            else:
                r = self.send_line(p["cmd"], SETTINGS_WRITE_S)
                fail = r.error if not r.ok else None
                if fail is None and dialect == "cli":
                    fail = cfgkeys.cli_set_failed(r.lines, p["key"])
                res.update(ok=fail is None, reply=r.lines, error=fail)
                if res["ok"] and p["key"] == "fast_connect" and p["value"] in (0, 1):
                    # Canopy's own setting too: the next Start / Restart makes the root's the same
                    err = self._save_fast_connect(p["value"])
                    if err:
                        res["warning"] = "root_conf not saved: %s" % err
            ok = ok and res["ok"]
            results.append(res)
        out.update(ok=ok, results=results)
        if not ok:
            out["code"] = ROOT_FAILED
        return (200 if ok else 502), out

    # -- labels / groups (canopy/labels.py) -----------------------------------------------------------------------
    def labels_get(self):
        d = self.c.labels.all()
        return 200, {"labels": d, "count": len(d), "file": self.c.labels.path}

    def label_post(self, mac, b):
        try:
            rec, how = self.c.labels.set(mac, b.get("label"), b.get("groups"), b.get("note"),
                                         b["canopy_override"] if "canopy_override" in b else KEEP,
                                         *[b[k] if k in b else KEEP for k in ("room", "row", "col")])
        except ValueError as e:
            return 400, {"ok": False, "code": INVALID, "error": str(e)}
        except OSError as e:
            return 500, {"ok": False, "code": WRITE_FAILED, "error": "labels not saved: %s" % e}
        return 200, {"ok": True, "mac": norm_mac(mac), "result": how, "label": rec}

    def label_delete(self, mac):
        try:
            gone = self.c.labels.delete(mac)
        except ValueError as e:
            return 400, {"ok": False, "code": INVALID, "error": str(e)}
        except OSError as e:
            return 500, {"ok": False, "code": WRITE_FAILED, "error": "labels not saved: %s" % e}
        if not gone:
            return 404, {"ok": False, "code": NOT_FOUND, "error": "no label for %s" % norm_mac(mac)}
        return 200, {"ok": True, "mac": norm_mac(mac), "result": "removed"}

    def labels_import(self, text, mode="merge", dry_run=False):
        try:
            s = self.c.labels.import_csv(text, mode or "merge", dry_run)
        except ValueError as e:
            return 400, {"ok": False, "code": INVALID, "error": str(e)}
        except OSError as e:
            return 500, {"ok": False, "code": WRITE_FAILED, "error": "labels not saved: %s" % e}
        if s["errors"]:
            s["code"] = INVALID
            return 400, s
        return 200, s

    def groups_get(self, members=False):
        """{name: member count}; with members, {name: [macs]} too, and how many of them are online now."""
        g = self.c.labels.groups()
        out = {"groups": {k: len(v) for k, v in g.items()}}
        if members:
            snap = self.c.snapshot()["nodes"]
            out["members"] = g
            out["online"] = {k: sum(1 for m in v if (snap.get(m) or {}).get("status") == "online") for k, v in g.items()}
        return 200, out

    # -- profiles -----------------------------------------------------------------------------------------------
    @staticmethod
    def _profile_path(name):
        if not PROFILE_NAME_RE.match(name or ""):
            raise ValueError("profile name: 1..64 of A-Z a-z 0-9 _ . - (not starting with a dot)")
        return os.path.join(paths.PROFILE_DIR, name + ".json")

    def profiles_list(self):
        out = []
        if os.path.isdir(paths.PROFILE_DIR):
            for fn in sorted(os.listdir(paths.PROFILE_DIR)):
                if not fn.endswith(".json"):
                    continue
                try:
                    with open(os.path.join(paths.PROFILE_DIR, fn), "r", encoding="utf-8") as f:
                        p = json.load(f)
                    out.append({"name": fn[:-5], "saved_at": p.get("saved_at"), "note": p.get("note", ""),
                                "keys": len(p.get("values") or {})})
                except (OSError, ValueError):
                    out.append({"name": fn[:-5], "error": "unreadable"})
        return 200, {"profiles": out, "dir": paths.PROFILE_DIR}

    def profile_get(self, name):
        try:
            fp = self._profile_path(name)
        except ValueError as e:
            return 400, {"ok": False, "code": INVALID, "error": str(e)}
        if not os.path.isfile(fp):
            return 404, {"ok": False, "code": NOT_FOUND, "error": "no profile %s" % name}
        with open(fp, "r", encoding="utf-8") as f:
            return 200, json.load(f)

    def profile_post(self, name, b):
        action = b.get("action") or "save"
        try:
            fp = self._profile_path(name)
        except ValueError as e:
            return 400, {"ok": False, "code": INVALID, "error": str(e)}
        if action == "delete":
            if not os.path.isfile(fp):
                return 404, {"ok": False, "code": NOT_FOUND, "error": "no profile %s" % name}
            os.remove(fp)
            return 200, {"ok": True, "deleted": name}
        if action == "apply":
            code, p = self.profile_get(name)
            if code != 200:
                return code, p
            # a profile saved before node keys left Settings: those are skipped, the rest applied; the psk of before
            # (a console key no longer there) is dropped
            vals = {k: v for k, v in (p.get("values") or {}).items() if k not in REMOVED_KEYS}
            skipped = sorted(k for k in vals if cfgkeys.meta(k) and cfgkeys.node_key(cfgkeys.meta(k)))
            vals = {k: v for k, v in vals.items() if k not in skipped}
            if not vals:
                return 400, {"ok": False, "code": NODE_KEY if skipped else INVALID, "profile": name,
                             "skipped_node_keys": skipped,
                             "error": "nothing to apply: %s" % ("only node settings" if skipped else "no values")}
            code, out = self.settings_post({"changes": vals, "dry_run": b.get("dry_run")})
            out["profile"] = name
            if skipped:
                out["skipped_node_keys"] = skipped
            return code, out
        if action != "save":
            return 400, {"ok": False, "code": INVALID, "error": "action: save | apply | delete"}
        if "values" in b:
            norm, errs = cfgkeys.validate(b.get("values"))
            if errs:
                return 400, self._cfg_errors(errs)
            snap = "body"
        else:
            # what differs from the defaults now (the root's settings, the console's period)
            _, cur = self.settings_get()
            norm = {k: e["value"] for k, e in cur["values"].items()
                    if e["differs"] and e["value"] is not None and e["available"]}
            snap = cur["source"]
        p = {"name": name, "saved_at": time.strftime("%Y-%m-%dT%H:%M:%S%z"), "note": str(b.get("note") or ""),
             "from": snap, "values": norm}
        os.makedirs(paths.PROFILE_DIR, exist_ok=True)
        tmp = fp + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(p, f, ensure_ascii=False, indent=1)
        os.replace(tmp, fp)
        return 200, {"ok": True, "profile": p}

    # -- the FOTA chain job (canopy/fota_job.py) ----------------------------------------------------------------------
    def fota_job_get(self):
        return 200, self.job.state()

    # -- the AT root's own firmware (canopy/rootfw.py) ----------------------------------------------------------------
    def rootfw_get(self):
        return 200, self.rootfw.state()

    def rootfw_post(self, b):
        if not b.get("dry_run") and self.job.state().get("state") == "running":
            return 409, {"ok": False, "code": "CONFLICT", "error": "a FOTA chain job runs (GET /api/fota/job)"}
        try:
            return 200, self.rootfw.request(b)
        except RootFwError as e:
            out = {"ok": False, "adapter": describe_source(self.c.source)[0], "code": e.code}
            out["reason" if e.status == 501 else "error"] = str(e)
            return e.status, out
        except FwError as e:
            return self._fw_err(e)

    def fota_job_post(self, b):
        if self.c.rootfw_busy and (b.get("action") or "start") == "start" and not b.get("dry_run"):
            return 409, {"ok": False, "adapter": describe_source(self.c.source)[0], "code": BUSY_FOTA,
                         "error": self.c.ROOTFW_BUSY}
        try:
            return 200, self.job.request(b)
        except JobError as e:
            name = describe_source(self.c.source)[0]
            out = {"ok": False, "adapter": name, "code": e.code}
            out["reason" if e.status == 501 else "error"] = str(e)
            return e.status, out

    # -- send / poll (canopy/control.py) ------------------------------------------------------------------------------
    def _ctl_err(self, e):
        name = describe_source(self.c.source)[0]
        out = dict(e.extra, ok=False, adapter=name, code=e.code)
        out["reason" if e.status == 501 else "error"] = str(e)
        return e.status, out

    def send_get(self):
        name, dialect, caps = describe_source(self.c.source)
        src = self.c.source
        gaps = src.live_gaps() if isinstance(src, Adapter) else {}
        return 200, {"job": self.ctl.state(), "adapter": name, "dialect": dialect,
                     "actions": actions_for(dialect, self.ctl.controls,
                                            no_canopy=getattr(src, "root_canopy", None) is False, caps=caps,
                                            gaps=gaps),
                     "resend_default": self.ctl.resend_default(), "resend_range": list(RESEND_RANGE)}

    def send_post(self, b):
        try:
            return 200, self.ctl.request(b)
        except SendError as e:
            return self._ctl_err(e)

    def poll_get(self):
        return 200, self.ctl.poll_state()

    def report_get(self):
        return 200, self.ctl.report_state()

    def poll_post(self, b):
        try:
            return 200, self.ctl.poll_set(b)
        except SendError as e:
            return self._ctl_err(e)

    # -- event center (canopy/evcenter.py) and alert rules (canopy/alerts.py) -------------------------------------------
    @staticmethod
    def _filters(q):
        one = lambda k: (q.get(k) or [None])[0]   # noqa: E731
        return {"since": one("since") or 0, "severity": one("severity"), "kind": one("kind"), "mac": one("mac"),
                "q": one("q"), "unread": one("unread") not in (None, "", "0", "false"),
                "min_severity": one("min_severity")}

    def events_center(self, q):
        f = self._filters(q)
        return 200, self.evc.query(limit=(q.get("limit") or [500])[0], **f)

    def events_csv(self, q):
        f = self._filters(q)
        f.pop("since", None)
        return self.evc.csv(**f)

    def events_read(self, b):
        if not (b.get("all") or b.get("ids") or b.get("upto") is not None):
            return 400, {"ok": False, "code": INVALID, "error": "ids, upto or all"}
        try:
            unread = self.evc.mark_read(b.get("ids") if isinstance(b.get("ids"), list) else None,
                                        b.get("upto"), bool(b.get("all")))
        except (TypeError, ValueError):
            return 400, {"ok": False, "code": INVALID, "error": "upto: an event id"}
        return 200, {"ok": True, "unread": unread}

    def _rule_err(self, e):
        return e.status, {"ok": False, "code": e.code, "error": str(e)}

    def alerts_get(self, who=None):
        """Rules, SMTP (its password never) and the action log; a webhook URL in full for an admin only."""
        role = (who or {}).get("role", "admin")
        return 200, self.alerts.describe(mask_hooks=auth_mod.rank(role) < auth_mod.rank("admin"))

    def alert_post(self, rid, b):
        try:
            r = self.alerts.upsert(rid, b)
        except RuleError as e:
            return self._rule_err(e)
        except OSError as e:
            return 500, {"ok": False, "code": WRITE_FAILED, "error": "alerts not saved: %s" % e}
        return 200, {"ok": True, "rule": r}

    def alert_delete(self, rid):
        try:
            self.alerts.delete(rid)
        except RuleError as e:
            return self._rule_err(e)
        except OSError as e:
            return 500, {"ok": False, "code": WRITE_FAILED, "error": "alerts not saved: %s" % e}
        return 200, {"ok": True, "deleted": rid}

    def alerts_smtp(self, b):
        try:
            self.alerts.set_smtp(b)
        except RuleError as e:
            return self._rule_err(e)
        except OSError as e:
            return 500, {"ok": False, "code": WRITE_FAILED, "error": "alerts not saved: %s" % e}
        return 200, {"ok": True, "smtp": self.alerts.describe()["smtp"]}

    def alerts_test(self, b):
        try:
            rec = self.alerts.test(str(b.get("id") or ""))
        except RuleError as e:
            return self._rule_err(e)
        return 200, {"ok": True, "event": rec}

    # -- diagnose / health (canopy/diag.py) ----------------------------------------------------------------------------
    def node_diag(self, mac, minutes=60):
        d = diag.node_diag(self.c, self.evc, mac, minutes)
        if d is None:
            return 404, {"ok": False, "code": NOT_FOUND, "error": "%s: not in the tree" % norm_mac(mac)}
        return 200, d

    def health(self, window_s=None):
        return 200, diag.health(self.c, self.evc, window_s or diag.HEALTH_WINDOW_S)

    # -- link history, replay (canopy/history.py) ------------------------------------------------------------------
    def _hist_tick(self, snap):
        """The event center's tick: a replayed recording is not the live tree, so it is not written."""
        if (snap.get("source") or {}).get("type") == "replay":
            return
        self.hist.observe(snap)

    @staticmethod
    def _hist_err(e):
        return e.status, {"ok": False, "code": e.code, "error": str(e)}

    def labeler(self, snap=None):
        return history.Labeler(snap or self.c.snapshot(), self.c.labels.all())

    @staticmethod
    def _one(q, k, default=None):
        v = (q.get(k) or [default])[0]
        return v

    def history_get(self, q):
        one = lambda k, d=None: self._one(q, k, d)   # noqa: E731
        try:
            kinds = [k.strip() for k in (one("kind") or "").split(",") if k.strip()]
            res = history.query(self.hist.store, self.labeler(), one("mac"), history._num(one("from"), "from"),
                                history._num(one("to"), "to"), kinds, one("limit", 200), one("cursor"))
        except history.HistoryError as e:
            return self._hist_err(e)
        res["store"] = self.hist.status()
        return 200, res

    def history_daily(self, q):
        try:
            n = int(self._one(q, "days", history.DEFAULT_DAYS))
        except (TypeError, ValueError):
            return 400, {"ok": False, "code": INVALID, "error": "days: 1..366"}
        days = self.daily.days(n)
        for d in days:
            d["date"] = "%s-%s-%s" % (d["day"][:4], d["day"][4:6], d["day"][6:])
        return 200, {"days": days, "store": self.hist.status()}

    def history_series(self, q):
        one = lambda k, d=None: self._one(q, k, d)   # noqa: E731
        mac = norm_mac(one("mac"))
        if not mac:
            return 400, {"ok": False, "code": INVALID, "error": "mac: required"}
        try:
            t1 = history._num(one("to"), "to", time.time())
            t0 = history._num(one("from"), "from", t1 - 86400)
            t0, t1, bucket = history.series_window(t0, t1, history._num(one("bucket_s"), "bucket_s"))
        except history.HistoryError as e:
            return self._hist_err(e)
        with self.c.lock:
            rec = self.c.nodes.get(mac)
            mem = [list(h) for h in rec.hist] if rec is not None else []
        res = history.series(self.hist.store, mac, t0, t1, bucket, mem)
        lab = self.labeler()
        res["label"] = lab(mac)
        for m in res["marks"]:
            if m["kind"] == "parent":
                m["from_label"], m["to_label"] = lab(m["from"]), lab(m["to"])
        return 200, res

    def _source(self, src):
        """The store a replay / snapshot reads: the history files, or a session recording (built on first use).
        -> (store, None) or (None, (status, answer)) while it builds / when it failed."""
        src = (src or "history").strip()
        if src == "history":
            return self.hist.store, None
        if src.startswith("session:"):
            try:
                e = self.sessions.get(src[len("session:"):])
            except history.HistoryError as ex:
                return None, self._hist_err(ex)
            if e["state"] == "building":
                return None, (202, dict(history.SessionReplays.info(e), ok=True, building=True, source=src))
            if e["state"] == "error":
                return None, (422, dict(history.SessionReplays.info(e), ok=False, code=INVALID, error=e["error"],
                                        source=src))
            return e["store"], None
        return None, (400, {"ok": False, "code": INVALID, "error": "source: history or session:<name>"})

    def replay_sources(self):
        t0, t1 = self.hist.store.span()
        sessions = []
        if os.path.isdir(paths.SESSION_DIR):
            for n in sorted(os.listdir(paths.SESSION_DIR)):
                p = os.path.join(paths.SESSION_DIR, n)
                if not n.endswith(".jsonl") or not os.path.isfile(p):
                    continue
                a, b = history.session_bounds(p)
                e = self.sessions.get(n, start=False)
                sessions.append({"name": n, "bytes": os.path.getsize(p), "from": a, "to": b,
                                 "current": bool(self.c.session_path) and os.path.basename(self.c.session_path) == n,
                                 "state": e["state"] if e else None})
        return 200, {"history": {"from": t0, "to": t1, "store": self.hist.status()}, "sessions": sessions,
                     "frames_max": history.FRAMES_MAX}

    def replay_get(self, q):
        one = lambda k, d=None: self._one(q, k, d)   # noqa: E731
        store, err = self._source(one("source"))
        if err:
            return err
        lo, hi = store.span()
        if lo is None:
            return 404, {"ok": False, "code": NOT_FOUND, "error": "nothing recorded yet"}
        try:
            t1 = history._num(one("to"), "to", hi)
            t0 = history._num(one("from"), "from", max(lo, t1 - 3600))
            n = int(history._num(one("frames"), "frames", 600))
        except (history.HistoryError, ValueError) as e:
            return self._hist_err(e if isinstance(e, history.HistoryError) else history.HistoryError(INVALID, str(e)))
        if t0 >= t1:
            return 400, {"ok": False, "code": INVALID, "error": "from: before to"}
        res = history.frames(store, t0, t1, n, self.labeler())
        res.update(ok=True, source=one("source") or "history", span=[lo, hi])
        return 200, res

    def snapshot_get(self, q):
        """GET /api/snapshot?at=<epoch>|now[&source=]: the tree at that time, folded from the history."""
        one = lambda k, d=None: self._one(q, k, d)   # noqa: E731
        at = one("at")
        snap = self.c.snapshot()
        lab = self.labeler(snap)
        if at in (None, "", "now"):
            v = history.state_view(history.live_state(snap), lab, snap["now"])
            v.update(ok=True, source="live", coverage={"partial": False})
            return 200, v
        store, err = self._source(one("source"))
        if err:
            return err
        try:
            t = history._num(at, "at")
        except history.HistoryError as e:
            return self._hist_err(e)
        state, info = history.fold(store, t)
        lo, hi = store.span()
        v = history.state_view(state, lab, t)
        v.update(ok=True, source=one("source") or "history",
                 coverage={"first": lo, "last": hi, "keyframe": info["keyframe"],
                           "partial": lo is None or t < lo, "after_last": hi is not None and t > hi})
        return 200, v

    # -- saved snapshots and the diff (canopy/snapshots.py) --------------------------------------------------------------
    def _resolve(self, ref, source=None, snap=None):
        """A diff side: now | <epoch> | t:<epoch> | ago:<minutes> | snap:<name>. -> (state, meta, labels)."""
        ref = str(ref or "now").strip()
        snap = snap or self.c.snapshot()
        if ref == "now":
            return history.live_state(snap), {"ref": ref, "kind": "live", "ts": snap["now"], "partial": False}, {}
        if ref.startswith("snap:"):
            d = self.snaps.get(ref[5:])
            return ({m: list(v) for m, v in d["nodes"].items()},
                    {"ref": ref, "kind": "snapshot", "name": d["name"], "ts": d.get("ts"), "note": d.get("note", ""),
                     "partial": False}, d.get("labels") or {})
        if ref.startswith("ago:"):
            mins = history._num(ref[4:], "ago")
            if not (0 < mins <= 366 * 24 * 60):
                raise history.HistoryError(INVALID, "ago: minutes, 1..%d" % (366 * 24 * 60))
            t = snap["now"] - mins * 60
        else:
            t = history._num(ref[2:] if ref.startswith("t:") else ref, "time")
        store, err = self._source(source)
        if err:
            if err[0] == 202:
                raise history.HistoryError(BUSY, "the recording is being read (GET /api/replay); try again", 409)
            raise history.HistoryError(err[1].get("code") or INVALID, err[1].get("error") or "source", err[0])
        state, info = history.fold(store, t)
        lo, hi = store.span()
        return state, {"ref": ref, "kind": "history", "ts": t, "keyframe": info["keyframe"],
                       "partial": lo is None or t < lo}, {}

    def snapshot_diff(self, q):
        one = lambda k, d=None: self._one(q, k, d)   # noqa: E731
        try:
            rssi_db = history._num(one("rssi_db"), "rssi_db", 10)
            if not (1 <= rssi_db <= 60):
                raise history.HistoryError(INVALID, "rssi_db: 1..60")
            snap = self.c.snapshot()
            a, ma, la = self._resolve(one("a", "ago:60"), one("source"), snap)
            b, mb, lb = self._resolve(one("b", "now"), one("source"), snap)
        except history.HistoryError as e:
            return self._hist_err(e)
        except SnapError as e:
            return e.status, {"ok": False, "code": e.code, "error": str(e)}
        extra = dict(la)
        extra.update(lb)
        lab = history.Labeler(snap, self.c.labels.all(), extra)
        d = history.diff_states(a, b, lab, rssi_db)
        ma["count"], mb["count"] = len(a), len(b)
        keys = set(a) | set(b) | {v[1] for v in a.values() if v[1]} | {v[1] for v in b.values() if v[1]}
        d.update(ok=True, a=ma, b=mb, rssi_db=rssi_db, states={"a": a, "b": b}, labels={k: lab(k) for k in keys},
                 roots=[k for k in keys if lab.is_root(k)])
        return 200, d

    def snapshots_list(self):
        return 200, {"snapshots": self.snaps.list(), "dir": self.snaps.dir, "max": MAX_SNAPSHOTS}

    def snapshot_saved(self, name):
        try:
            return 200, self.snaps.get(name)
        except SnapError as e:
            return e.status, {"ok": False, "code": e.code, "error": str(e)}

    def snapshot_save(self, b):
        try:
            at = b.get("at")
            snap = self.c.snapshot()
            if at in (None, "", "now"):
                state, ts, src = history.live_state(snap), snap["now"], "live"
            else:
                state, meta, _ = self._resolve("t:%s" % at, b.get("source"), snap)
                ts, src = meta["ts"], "history"
            lab = self.labeler(snap)
            labels = {m: lab(m) for m in set(state) | {v[1] for v in state.values() if v[1]}}
            d = self.snaps.save(b.get("name"), state, labels, ts, b.get("note"), src, bool(b.get("overwrite", True)))
        except history.HistoryError as e:
            return self._hist_err(e)
        except SnapError as e:
            return e.status, {"ok": False, "code": e.code, "error": str(e)}
        except OSError as e:
            return 500, {"ok": False, "code": WRITE_FAILED, "error": "snapshot not saved: %s" % e}
        return 200, {"ok": True, "snapshot": {k: d[k] for k in ("name", "ts", "saved_at", "note", "source", "counts")},
                     "count": len(d["nodes"])}

    def snapshot_delete(self, name):
        try:
            return 200, self.snaps.delete(name)
        except SnapError as e:
            return e.status, {"ok": False, "code": e.code, "error": str(e)}
        except OSError as e:
            return 500, {"ok": False, "code": WRITE_FAILED, "error": "not deleted: %s" % e}

    # -- floor plans (canopy/floorplan.py) ---------------------------------------------------------------------------
    @staticmethod
    def _floor_err(e):
        return e.status, {"ok": False, "code": e.code, "error": str(e)}

    def _floor(self, fn, *a, **kw):
        try:
            return 200, fn(*a, **kw)
        except FloorError as e:
            return self._floor_err(e)
        except OSError as e:
            return 500, {"ok": False, "code": WRITE_FAILED, "error": "floor plan not saved: %s" % e}

    def floors_list(self):
        return self._floor(self.floors.list)

    def floor_get(self, name):
        return self._floor(self.floors.get, name)

    def floor_post(self, name, b):
        return self._floor(self.floors.update, name, b)

    def floor_image_put(self, name, data):
        return self._floor(self.floors.set_image, name, data)

    def floor_delete(self, name):
        return self._floor(self.floors.delete, name)

    def floor_csv(self, name):
        labels = {m: d.get("label") for m, d in self.c.snapshot()["nodes"].items()}
        return self.floors.export_csv(name, labels)

    def floor_import(self, name, text, mode, dry_run):
        try:
            return self.floors.import_csv(name, text, mode, dry_run)
        except FloorError as e:
            return self._floor_err(e)
        except OSError as e:
            return 500, {"ok": False, "code": WRITE_FAILED, "error": "floor plan not saved: %s" % e}

    # -- sites (canopy/sites.py) -----------------------------------------------------------------------------------
    def sites_get(self):
        return 200, {"sites": [{"name": "local", "url": None, "from": "local", "token_set": False, "note": ""}] +
                     self.sites.list(), "bad_config": self.sites.bad_config, "ttl_s": sites_mod.SUMMARY_TTL_S}

    def local_summary(self):
        snap = self.c.snapshot()
        snap["events_center"] = self.evc.badge()
        out = sites_mod.summarize(snap, self.job.state())
        out.update(name="local", url=None, ok=True, ts=time.time(), cached=False, age_s=0.0, ms=0)
        return out

    def site_summary(self, name, refresh=False):
        if name == "local":
            return 200, self.local_summary()
        try:
            return 200, self.sites.summary(name, refresh)
        except sites_mod.SiteError as e:
            return e.status, {"ok": False, "code": e.code, "error": str(e)}

    def site_post(self, name, b):
        try:
            view, how = self.sites.set(name, b)
        except sites_mod.SiteError as e:
            return e.status, {"ok": False, "code": e.code, "error": str(e)}
        except OSError as e:
            return 500, {"ok": False, "code": WRITE_FAILED, "error": "sites not saved: %s" % e}
        return 200, {"ok": True, "result": how, "site": view}

    def site_delete(self, name):
        try:
            self.sites.delete(name)
        except sites_mod.SiteError as e:
            return e.status, {"ok": False, "code": e.code, "error": str(e)}
        except OSError as e:
            return 500, {"ok": False, "code": WRITE_FAILED, "error": "sites not saved: %s" % e}
        return 200, {"ok": True, "deleted": name}

    # -- backup / restore (canopy/backup.py; admin) -------------------------------------------------------------------
    def backup_get(self, q):
        """-> (status, zip bytes or an error object, file name)."""
        flag = lambda k: (q.get(k) or ["1"])[0] not in ("0", "false", "no", "")   # noqa: E731
        try:
            data, man = backup.build(self.defaults.get("config_path"), flag("mask"), flag("images"))
        except backup.BackupError as e:
            return e.status, {"ok": False, "code": e.code, "error": str(e)}, None
        except OSError as e:
            return 500, {"ok": False, "code": WRITE_FAILED, "error": str(e)}, None
        name = "canopy-backup-%s-%s.zip" % (re.sub(r"[^A-Za-z0-9_.-]", "_", man["host"]),
                                            time.strftime("%Y%m%d-%H%M%S"))
        return 200, data, name

    def _restore_check(self, chosen):
        if "users" in chosen and self.auth.on:
            raw = chosen["users"][0][2]
            try:
                users = (json.loads(raw.decode("utf-8")).get("users") or {})
            except (ValueError, UnicodeDecodeError, AttributeError):
                users = {}
            if not any(isinstance(u, dict) and u.get("role") == "admin" for u in users.values()):
                raise backup.BackupError("LAST_ADMIN", "users.json in the backup has no admin: login would be lost",
                                         409)

    def restore_post(self, data, dry_run=False, select=None, skip_auto_backup=False):
        """One restore at a time (409 BUSY); whatever was written is read again, also when a later write failed."""
        try:
            if dry_run:
                man, _, items, skipped = backup.plan(data)
                return 200, {"ok": True, "dry_run": True, "manifest": man, "items": items, "skipped": skipped}
        except backup.BackupError as e:
            return e.status, {"ok": False, "code": e.code, "error": str(e)}
        if not self.restore_lock.acquire(False):
            return 409, {"ok": False, "code": BUSY, "error": "another restore is running"}
        written = set()
        try:
            res = backup.restore(data, select, self._restore_check, self.defaults.get("config_path"),
                                 skip_auto_backup, written)
        except backup.BackupError as e:
            return e.status, {"ok": False, "code": e.code, "error": str(e), "restored": sorted(written)}
        except OSError as e:
            return 500, {"ok": False, "code": WRITE_FAILED, "error": "restore: %s" % e, "restored": sorted(written)}
        finally:
            try:
                self._reload(written)
            finally:
                self.restore_lock.release()
        return 200, dict(res, ok=True, dry_run=False)

    def _reload(self, items):
        """What a restore wrote, read again by whoever keeps it in memory (one failing does not stop the others)."""
        def users():
            before = {u["name"] for u in self.auth.users.list()}
            self.auth.users.reload()
            now = {u["name"]: u["role"] for u in self.auth.users.list()}
            for n in before:
                if n not in now:
                    self.auth.forget(n)
            for n, r in now.items():
                self.auth.forget(n, role=r)

        def root_conf():
            rc, self.root_conf_writable = paths.load_json_guarded(paths.ROOT_CONF_FILE, dict)
            self.root_conf = rc

        def ap_rule():
            r, saved = aprule.load()
            with self.c.lock:
                self.c.ap_rule, self.c.ap_rule_saved = r, saved
        steps = (("labels", self.c.labels.reload), ("alerts", self.alerts.reload), ("users", users),
                 ("whitelist", self.c.load_whitelist_file), ("root_conf", root_conf),
                 ("sites", lambda: self.sites.reload()), ("ap_rule", ap_rule))
        for item, fn in steps:
            if item in items:
                try:
                    fn()
                except Exception as e:  # noqa: BLE001 - the others are read again all the same
                    self.c.ingest("[console] restore: %s not read again: %s: %s" % (item, type(e).__name__, e))

    # -- users (canopy/auth.py; admin) ---------------------------------------------------------------------------------
    @staticmethod
    def _auth_err(e):
        return e.status, {"ok": False, "code": e.code, "error": str(e)}

    def users_get(self):
        return 200, {"users": self.auth.users.list(), "mode": self.auth.mode, "roles": list(auth_mod.ROLES),
                     "file": self.auth.users.path, "password_min": auth_mod.PASSWORD_MIN}

    def user_post(self, name, b, who=None):
        """{role, password} creates / changes a user; {token: "new", note} makes an API token (shown once in the answer),
        {revoke: <token id>} removes one."""
        try:
            if b.get("token") == "new":
                tok, rec = self.auth.users.new_token(name, b.get("note"))
                return 200, {"ok": True, "user": name, "token": tok, "token_info": rec}
            if b.get("revoke"):
                self.auth.users.revoke_token(name, str(b["revoke"]))
                return 200, {"ok": True, "user": name, "revoked": str(b["revoke"])}
            role = b.get("role") or None
            pw = b.get("password")
            pw = str(pw) if pw not in (None, "") else None
            view, how = self.auth.users.set(name, role, pw)
        except auth_mod.AuthError as e:
            return self._auth_err(e)
        except OSError as e:
            return 500, {"ok": False, "code": WRITE_FAILED, "error": "users not saved: %s" % e}
        if pw is not None:
            self.auth.forget(name, keep=(who or {}).get("session") if (who or {}).get("user") == name else None)
        elif role is not None:
            self.auth.forget(name, role=role)
        return 200, {"ok": True, "result": how, "user": view}

    def user_delete(self, name, who=None):
        if who and who.get("user") == name:
            return 400, {"ok": False, "code": INVALID, "error": "you cannot remove yourself"}
        try:
            self.auth.users.delete(name)
        except auth_mod.AuthError as e:
            return self._auth_err(e)
        except OSError as e:
            return 500, {"ok": False, "code": WRITE_FAILED, "error": "users not saved: %s" % e}
        self.auth.forget(name)
        return 200, {"ok": True, "deleted": name}

    # -- the audit log (canopy/audit.py; admin) -------------------------------------------------------------------------
    def _audit_args(self, q):
        one = lambda k: (q.get(k) or [None])[0]   # noqa: E731
        t0 = history._num(one("from"), "from") if one("from") not in (None, "") else None
        t1 = history._num(one("to"), "to") if one("to") not in (None, "") else None
        for name, t in (("from", t0), ("to", t1)):
            # localtime() of a time past this fails (a 32-bit Pi: 2038); 0 .. 2^31-1 covers every record
            if t is not None and not 0 <= t <= AUDIT_TIME_MAX:
                raise history.HistoryError(INVALID, "%s: Unix seconds, 0..%d" % (name, AUDIT_TIME_MAX))
        return t0, t1, (one("user") or None), (one("action") or None)

    def audit_get(self, q):
        try:
            t0, t1, user, action = self._audit_args(q)
            res = self.audit.query(t0, t1, user, action, (q.get("limit") or [200])[0], (q.get("cursor") or [0])[0])
        except (history.HistoryError, ValueError) as e:
            return 400, {"ok": False, "code": INVALID, "error": str(e)}
        res["actions"] = AUDIT_ACTIONS
        return 200, res

    def audit_csv(self, q):
        try:
            t0, t1, user, action = self._audit_args(q)
        except (history.HistoryError, ValueError) as e:
            return 400, {"ok": False, "code": INVALID, "error": str(e)}
        return 200, self.audit.csv(t0, t1, user, action)

    # -- data and logs (GET /api/data/usage): where Canopy keeps its files and how much they take --------------------
    @staticmethod
    def _dir_usage(d):
        n = b = 0
        for top, _dirs, files in os.walk(d):
            for f in files:
                try:
                    b += os.path.getsize(os.path.join(top, f))
                    n += 1
                except OSError:
                    pass
        return {"path": d, "exists": os.path.isdir(d), "files": n, "bytes": b}

    def data_usage(self):
        dirs = {"sessions": paths.SESSION_DIR, "history": paths.HISTORY_DIR, "audit": self.audit.dir,
                "snapshots": paths.SNAPSHOT_DIR, "fw": paths.FW_DIR, "floorplan": paths.FLOORPLAN_DIR}
        free = None
        try:
            st = os.statvfs(paths.DATA_DIR)
            free = round(st.f_bavail * st.f_frsize / 1048576.0, 1)
        except (OSError, AttributeError):
            pass
        hs = self.hist.status()
        return 200, {"data_dir": paths.DATA_DIR, "free_mb": free,
                     "dirs": dict((k, self._dir_usage(v)) for k, v in dirs.items()),
                     "record": self.keeper.status(),
                     "history": {"enabled": hs.get("enabled"), "days": hs.get("days"), "max_bytes": hs.get("max_bytes")},
                     "audit": {"keep_months": self.audit.keep_months, "max_mb": self.audit.max_bytes / 1048576.0},
                     "retention": retention.describe(self.retention_conf, self.retention_saved, self._retention_now())}

    # -- how long the files are kept (POST /api/data/retention, canopy/retention.py) ---------------------------------
    def _retention_now(self):
        k, h, a = self.keeper, self.hist, self.audit
        return {"record.keep_days": int(k.keep_days), "record.max_mb": int(k.max_mb),
                "record.min_free_mb": int(k.min_free_mb), "history.days": h.days,
                "history.max_mb": int(round(h.max_bytes / 1048576.0)), "audit.keep_months": a.keep_months,
                "audit.max_mb": int(round(a.max_bytes / 1048576.0))}

    def retention_apply(self):
        """The values in force (the config's, the saved over them) into the keepers, then a clean-up pass each."""
        v = dict(self.retention_conf, **self.retention_saved)
        k = self.keeper
        k.keep_days, k.max_mb, k.min_free_mb = (float(v["record.keep_days"]), float(v["record.max_mb"]),
                                                float(v["record.min_free_mb"]))
        h = self.hist
        with h.lock:
            h.days, h.max_bytes = int(v["history.days"]), int(v["history.max_mb"]) * 1024 * 1024
        a = self.audit
        with a.lock:
            a.keep_months, a.max_bytes = int(v["audit.keep_months"]), float(v["audit.max_mb"]) * 1024 * 1024
            a.month_max = min(a.max_bytes, audit_mod.MONTH_MAX_MB * 1024 * 1024)
        for fn in ((k.cleanup if k.enabled else None), h.retain, a.prune):
            if fn is None:
                continue
            try:
                fn()
            except Exception as e:  # noqa: BLE001 - the values are in force; the next pass cleans up
                paths.warn("retention clean-up: %s: %s" % (type(e).__name__, e))

    def retention_post(self, b):
        """{values: {key: number | null}} (null: back to the config's value): saved in data_dir/retention.json and in
        force at once."""
        ch = b.get("values") if isinstance(b.get("values"), dict) else {x: y for x, y in b.items() if x != "dry_run"}
        clean, errs = retention.validate(ch)
        if errs:
            return 400, {"ok": False, "code": INVALID, "errors": errs,
                         "error": "; ".join("%s: %s" % kv for kv in sorted(errs.items()))}
        saved = dict(self.retention_saved)
        for k2, v2 in clean.items():
            if v2 is None:
                saved.pop(k2, None)
            else:
                saved[k2] = v2
        if b.get("dry_run"):
            return 200, {"ok": True, "dry_run": True,
                         "retention": retention.describe(self.retention_conf, saved, dict(self.retention_conf, **saved))}
        try:
            retention.save(saved)
        except OSError as e:
            return 500, {"ok": False, "code": NOT_SAVED, "error": "retention.json not written: %s" % e}
        self.retention_saved = saved
        self.retention_apply()
        return 200, {"ok": True, "applied": True,
                     "retention": retention.describe(self.retention_conf, saved, self._retention_now())}

    # -- recordings (GET /api/sessions) -----------------------------------------------------------------------------
    def sessions_get(self):
        files = sorted(os.listdir(paths.SESSION_DIR)) if os.path.isdir(paths.SESSION_DIR) else []
        return 200, {"sessions": files,
                     "current": self.c.session_path and os.path.basename(self.c.session_path),
                     "record": self.keeper.status()}

    # -- the Planner (canopy/planner.py) -------------------------------------------------------------------------
    def planner_get(self):
        return 200, planner.describe()

    def planner_post(self, b):
        inputs = b.get("inputs") if isinstance(b.get("inputs"), dict) else b
        try:
            return 200, planner.plan(inputs)
        except planner.PlanError as e:
            return 400, {"ok": False, "code": INVALID, "errors": e.errors, "error": str(e)}

    # -- firmware library (canopy/fwlib.py) -------------------------------------------------------------------------
    @staticmethod
    def _fw_err(e):
        return FW_STATUS.get(e.code, 400), {"ok": False, "code": e.code, "error": str(e)}

    def fw_list(self):
        return 200, {"files": self.fw.list(), "dir": self.fw.dir, "max_bytes": FW_MAX_BYTES}

    def fw_get(self, name):
        try:
            return 200, self.fw.get(name)
        except FwError as e:
            return self._fw_err(e)

    def fw_upload(self, name, data, note=None, overwrite=False):
        try:
            e = self.fw.save(name, data, note, overwrite)
        except FwError as e:
            return self._fw_err(e)
        except OSError as e:
            return 500, {"ok": False, "code": WRITE_FAILED, "error": "image not saved: %s" % e}
        return 200, {"ok": True, "file": e}

    def fw_note(self, name, b):
        if "note" not in b:
            return 400, {"ok": False, "code": INVALID, "error": "note: required"}
        try:
            e = self.fw.set_note(name, b.get("note"))
        except FwError as e:
            return self._fw_err(e)
        except OSError as e:
            return 500, {"ok": False, "code": WRITE_FAILED, "error": "note not saved: %s" % e}
        return 200, {"ok": True, "file": e}

    def fw_delete(self, name):
        try:
            self.fw.delete(name)
        except FwError as e:
            return self._fw_err(e)
        except OSError as e:
            return 500, {"ok": False, "code": WRITE_FAILED, "error": "not deleted: %s" % e}
        return 200, {"ok": True, "deleted": name}
