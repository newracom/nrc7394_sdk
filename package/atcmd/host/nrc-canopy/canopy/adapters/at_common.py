"""What the two AT adapters share: the ATCMD WSIO root's commands (NRC_MACSW docs/atcmd_wsio.md), its URCs as
Canopy events, the node-table poll, the SDK node info / control and root control."""
import random
import re
import threading
import time

from .. import rootap
from .base import ROOT_ERROR, Adapter, LineWaiter, NotSupported
from .wsio_app import TREE_ROW_RE, TREE_TRUNC_RE, norm, parse_wsionode, wsionode_root_canopy
from ..protocol import (CANOPY_CMD_UNKNOWN, NODE_INFO_TIMEOUT_S, ROOT_NO_CANOPY, ROOT_NO_CANOPY_TEXT, SDK_CTRL_MCS,
                        SDK_CTRL_PARENT, SDK_CTRL_RES, SDK_PARENT_MODES, WSIONODE_PREFIX)

WSIO_STATUS_RE = re.compile(r"^\+WSIO:(\d+),(\d+),(\d+),(\d+),(\d+),(\d+)")
AT_REPLY_S = 3.0
# AT+WSOFTAP returns after the root's services are up (ROOT_UP comes before its OK): 45 s measured with 200 stations,
# a host gateway waits 120 s (ATLINK_SOFTAP_TIMEOUT_SEC) - a shorter wait calls a start that is still coming up failed
AT_SOFTAP_S = 120.0
# the two polls (start_poller): the root's table (AT+WSIOTREE?, the root's own memory, no air time) often; the nodes'
# SDK info (AT+WSIOTREE="<mac>", one air round trip each) spread over its own, longer period, and held off after the
# link comes up or the root restarts - a power return must not get every node asked at once (a host's poll
# start_delay_s). Canopy sends one tree request at a time, its own rule (the root does not ask for it: the table read
# AT+WSIOTREE? reads the root's memory and is never busy; +WSIOTREE:2 to a node query is a request that could not be
# sent - no route, no relay to flood it to or the flood budget spent, no TX buffer, no memory): a table read waits for
# the node query out (_info_lock), and the node poll lets a table read that waits go first (_tree_want)
TREE_POLL_MIN_S = 5
TREE_POLL_DEFAULT_S = 10
NODE_POLL_DEFAULT_S = 300
NODE_POLL_DELAY_DEFAULT_S = 300
# the root stat poll (its own thread): AT+WSIOSTAT? (the root's heap, minimum heap, forward counters; four lines)
# every root_stat_poll_s, AT+WSTAINFO (one line per station of the root's SoftAP: the root side's RSSI / SNR / MCS of
# each direct child; ~45 B a line, ~9 KB for 204 stations) every sta_info_poll_s - both the root's memory, no air
# time; 0 = off
ROOT_STAT_POLL_DEFAULT_S = 60
ROOT_STAT_POLL_MIN_S = 10
STA_INFO_POLL_DEFAULT_S = 300
STA_INFO_POLL_MIN_S = 60
STA_INFO_REPLY_S = 15.0     # AT+WSTAINFO's reply: every station's line before its OK
STAT_TICK_S = 5.0
TREE_LOCK_WAIT_S = 30.0    # a table read waits this long at most for a node query or a ping out
# a node the table shows under another parent BSSID than its report: its node info asked again (its AID path is the
# old parent's until then), at most this many a table read, the same node not again within MOVED_ASK_GAP_S
MOVED_ASK_MAX = 2
MOVED_ASK_GAP_S = 60.0
POLLER_JOIN_S = 10.0        # > AT+WSIO? + AT+WSIOTREE? timeouts: the old poller's last poll ends within it
PING_COUNT_MAX = 10
# a ping's answers: the root's raw URCs (at_uart) and wsio-console's lines (at_spi)
PING_RE = (re.compile(r'\+WSIOPING:"?([0-9A-Fa-f:]{17})"?,(\d+),(-?\d+)'),
           re.compile(r"\bping ([0-9A-Fa-f:]{17}) seq (\d+): (-?\d+) ms"))
PING_DONE_RE = (re.compile(r'"PING_DONE","?([0-9A-Fa-f:]{17})"?,(\d+),(\d+),(\d+)(?:,(\d+))?'),
                re.compile(r"\bping ([0-9A-Fa-f:]{17}) done: (\d+) sent, (-?\d+) received, avg (\d+) ms"))
ROOT_CONF_KEYS = ("freq", "ssid", "security", "country")
SECRET_MASK = "****"
AT_UNQUOTABLE = ('"', "\r", "\n", "\0")
FREQ_RE = re.compile(r"^\d+(\.\d+)?@\d+$")      # AT+WSOFTAP <freq MHz>@<bw MHz>, e.g. 918.0@4
# AT+WSOFTAP=<freq>,<ssid>,<security>,<password>: the 4th argument, quoted or not, wherever the command appears in a
# line (our own command, the root's echo, wsio-console's [CMD ] / [AT  ] lines)
NODE_GAP_S, NODE_GAP_DEEP_S = 0.05, 0.10   # between two nodes' queries (as control.GAP_S: 0.10 s from hop 2)
REPORT_SPREAD_MIN_MS, REPORT_SPREAD_MAX_MS, REPORT_SPREAD_PER_NODE_MS = 3000, 60000, 50
# B5: the AT link can stop answering after a root-only reset (bench 11-06, twice: only a restart of nrc-canopy - a
# new wsio-console - brought it back). The adapter restarts its own link (relink()) when LINK_STALL_TIMEOUTS AT
# commands in a row got no reply, or when the root does not answer AT BOOT_PROBE_S after its +BOOT; at most once
# per RELINK_MIN_GAP_S
LINK_STALL_TIMEOUTS = 3
BOOT_PROBE_S = 8.0
BOOT_PROBE_TRIES = 3
RELINK_MIN_GAP_S = 60.0
# the tree-wide broadcast, AT+WSIOBC=<proto>,"<hex>"[,<copies>] (docs/atcmd_wsio.md, atcmd_wsio_tx.c
# _atcmd_wsio_bc_set()): +WSIOBC:<id> OK, then +WSIOEVENT:"BC_DONE",<id>,<status> once the root's copies are out - 1..4
# copies 1..30 ms apart, so it comes within ~0.2 s (a copy short of a TX buffer is tried again a few times); with one
# copy it can come before the OK. A failed one: +WSIOBC:<code> ERROR (ATCMD_ERROR_*); a root without the command: a
# bare ERROR (atcmd_core.c, an unknown command)
BC_DONE_WAIT_S = 5.0
BC_DONE_PROBE_S = 2.0       # ... on a link no BC_DONE came through yet (broadcast())
BC_REPLY_RE = re.compile(r"^\+WSIOBC:(\d+)\s*$")
BC_ERRORS = {1: "bad parameter (+WSIOBC:1)", 2: "busy (+WSIOBC:2)", 3: "the root is not up (+WSIOBC:3)",
             5: "no buffer (+WSIOBC:5)"}
BC_NO_COMMAND = ("the root's firmware has no AT+WSIOBC (it answered a bare ERROR): an ATCMD root image with the "
                 "tree-wide broadcast is needed - send to each node (mode unicast)")
SOFTAP_SECRET_RE = re.compile(r'(AT\+WSOFTAP=[^,\r\n]*,(?:"[^"\r\n]*"|[^,\r\n]*),(?:"[^"\r\n]*"|[^,\r\n]*),)'
                              r'(?:"[^"\r\n]*"|[^\s,]*)', re.I)


def at_quote(v, field="value"):
    """A quoted AT string argument. A value that cannot be quoted (a quote, CR, LF or NUL in it) is refused, never
    altered: a silently changed SSID or password would set up a different AP than the one asked for."""
    s = str(v)
    if any(c in s for c in AT_UNQUOTABLE):
        raise ValueError('%s: no " (double quote), CR, LF or NUL' % field)
    return '"%s"' % s


def node_info_cmd(mac, op=0, arg=0):
    """The SDK node info (op 0: the tree's AT+WSIOTREE="<MAC>") or a node control, the Canopy module's
    AT+CANOPYNCTRL="<MAC>",<op>[,<arg>]: a reboot (1), the clean procedure (2) or the MCS setting (3, its arg always
    given: MCS 0 is an argument too). Both answer with the node's +WSIONODE."""
    if not op:
        return 'AT+WSIOTREE="%s"' % norm(mac).upper()
    return 'AT+CANOPYNCTRL="%s",%d' % (norm(mac).upper(), op) + (",%d" % arg if arg or op == SDK_CTRL_MCS else "")


def parent_cmd(mac, bssid, mode):
    """AT+CANOPYPARENT="<MAC>","<BSSID>",<mode>: the node's parent (mode once / pin / unpin; unpin names no BSSID)."""
    return 'AT+CANOPYPARENT="%s","%s",%d' % (norm(mac).upper(), (norm(bssid) or "00:00:00:00:00:00").upper()
                                          if bssid else "00:00:00:00:00:00", SDK_PARENT_MODES[mode])


def report_request_frame(n_nodes):
    """sample_wsio_tree's CTRL GET REPORT|NOACK with a spread (multi_role_wsio_app.h): every node sends a LINKSTAT
    within the spread, no ACK (what the FOTA census and a host's poll send)."""
    spread = max(REPORT_SPREAD_MIN_MS, min(REPORT_SPREAD_MAX_MS, REPORT_SPREAD_PER_NODE_MS * n_nodes))
    seq = random.randint(1, 0xFFFF)
    return bytes([0x05, 0x02, seq >> 8, seq & 0xFF, 0x03, spread >> 8, spread & 0xFF])


def mask_secrets(line):
    """The line with an AT+WSOFTAP password replaced by "****" (for responses, the log and the session file)."""
    if not line or "WSOFTAP" not in line.upper():
        return line
    return SOFTAP_SECRET_RE.sub(r'\1"%s"' % SECRET_MASK, line)


class AtAdapterBase(Adapter):
    dialect = "at"
    CAPS = {"root_fwup": True, "cfg": True, "root_control": True,
            "raw_console": True, "tree_query": True, "app_frames": True, "fota_chain": True, "send_unicast": True,
            # AT+WSIOBC (a root without it: off once it answered a bare ERROR, root_wsiobc)
            "send_broadcast": True, "poll": True, "node_ping": True,
            # AT+CANOPYPARENT: a root with it (an older one answers ERROR); a node by its caps bit 2 (api.node_parent)
            "set_parent": True, "set_parent_pin": True}
    root_settle_s = 2.0       # after a ROOT_UP, before the root ready hooks
    root_canopy = None        # the root's build has the Canopy module (__init__ below)
    root_wsiobc = None        # the root has AT+WSIOBC: None not known (taken as yes), False after a bare ERROR to it
    BC_DONE_SEEN = True       # the root's +WSIOEVENT:"BC_DONE" reaches the adapter (at_spi: wsio-console drops it)
    bc_done_wait_s = BC_DONE_WAIT_S

    def __init__(self, canopy, cfg=None):
        super().__init__(canopy, cfg)
        # the root SoftAP's own stations: mac -> when last seen as one (+WEVENT STA_CONNECT, hop-1 table rows); a
        # successful AT+WSIOTREE? replaces it. Reader thread and HTTP threads: only under _st_lock.
        self.stations = {}
        self.stations_ts = None       # when the set last changed or was read from the root's table
        self._st_lock = threading.Lock()
        self._stop_evt = threading.Event()
        self._poller = None
        self._poller_lock = threading.Lock()
        self.ready = False
        self.last_poll = None         # the last AT+WSIOTREE? read: {ts, ok, rows, truncated}
        self.tree_rows = []           # ... its rows: [(mac, hop)]
        self.last_node_poll = None    # the last per-node sweep: {ts, how, asked, answered}
        # the root stat poll (poll_root_stat): the last AT+WSIOSTAT? {ts, ok, at, txres, l2, sys} and AT+WSTAINFO
        # {ts, ok, rows, sig} reads; their monotonic times (due checks)
        self.last_root_stat = None
        self.last_sta_info = None
        self._stat_mono = self._sta_mono = None
        # one node info / control in flight at a time (the root answers ERROR to a second while one waits); not the
        # command lock: other AT commands go on while a node's answer is awaited
        self._info_lock = threading.Lock()
        self._tree_want = threading.Event()     # a table read waits for _info_lock: the node poll lets it first
        # the node poll waits until then (link up, a root restart): time.monotonic() - the Pi's clock steps (a
        # stale fake-hwclock at boot, then NTP) must not end the hold early; _node_hold_until is its wall time
        self._node_hold_mono = 0.0
        self._node_cycle_mono = None            # the last node poll cycle's start (monotonic)
        self.node_poll_progress = None          # the cycle under way: {ts, asked, answered, of, period_s}
        self._tree_ok = False                   # the last table read worked (the safety net, _tree_read_result())
        self._tree_lost = False                 # ... a reset / no SoftAP taken note of since
        self.last_ping = None
        self._at_timeouts = 0                   # AT commands in a row without a reply (at())
        self._relink_mono = -1e9                # the last relink (monotonic)
        self._relink_later = False              # a relink waits for RELINK_MIN_GAP_S to pass
        self._stalled = None                    # why the link is taken as stopped, until it answers again
        self.relinks = []                       # [{ts, why, done}] the link restarts (GET /api/connection)
        # the root's build has the Canopy module (its node controls, AT+CANOPYPARENT): None not known yet - taken as
        # yes, as before -, True / False from the field count of the +WSIONODE answers it prints anyway (no command of
        # its own asks it). Back to None at a link up and a root reset (another image may run now)
        self.root_canopy = None
        self.root_wsiobc = None
        # +WSIOEVENT:"BC_DONE" seen: id -> (status, time.time()) - a broadcast waits for its id (broadcast())
        self._bc_done = {}
        self._bc_cv = threading.Condition()

    @property
    def _node_hold_until(self):
        """The node poll's hold as wall time (the API's node_hold_until), from what is left of it; 0.0: none."""
        left = self._node_hold_mono - time.monotonic()
        return time.time() + left if left > 0 else 0.0

    @_node_hold_until.setter
    def _node_hold_until(self, wall):
        left = (wall or 0.0) - time.time()
        self._node_hold_mono = time.monotonic() + left if left > 0 else 0.0

    def node_held(self):
        return time.monotonic() < self._node_hold_mono

    # -- the root's build: with the Canopy module or without ---------------------------------------------
    def capabilities(self):
        caps = super().capabilities()
        if self.root_canopy is False:
            caps.update(set_parent=False, set_parent_pin=False)
        if self.root_wsiobc is False:
            caps["send_broadcast"] = False
        return caps

    def live_gaps(self):
        """GAPS and, once known, a root without the Canopy module (its node controls and parent control off) or
        without AT+WSIOBC (no tree-wide broadcast)."""
        gaps = super().live_gaps()
        if self.root_canopy is False:
            gaps[ROOT_NO_CANOPY] = ROOT_NO_CANOPY_TEXT
            gaps.setdefault("set_parent", ROOT_NO_CANOPY_TEXT)
        if self.root_wsiobc is False:
            gaps.setdefault("send_broadcast", BC_NO_COMMAND)
        return gaps

    def _note_root_build(self, raw):
        """A +WSIONODE line the root printed (a cli root: the URC its console line makes): its field count says whether
        the root's build has the Canopy module. A yes stays until the root resets or the link comes up again (a later
        line cut short does not undo it); a no is taken while nothing said yes."""
        has = wsionode_root_canopy(raw)
        if has is None or has == self.root_canopy or (has is False and self.root_canopy is True):
            return
        self.root_canopy = has
        if has is False:
            self.c.ingest("[console] %s: the root's node info ends at the tree's 13 fields - %s" % (
                self.name, ROOT_NO_CANOPY_TEXT), src=self, tap=False)

    def canopy_unknown(self):
        """A link up, a root reset: the root's build is not known again until its next node info answer (and its
        AT+WSIOBC until the next broadcast)."""
        self.root_canopy = None
        self.root_wsiobc = None

    def canopy_error(self, r):
        """A bare ERROR to an AT+CANOPY* command (no "+CANOPY...:<code>" line: the root's parser does not know it) on a
        root not known to have the module -> the sentence for it, else None (the command's own error stands)."""
        if r is None or r.ok or r.end != "error" or self.root_canopy is True:
            return None
        if any("+CANOPY" in str(x).upper() for x in (r.lines or [])):
            return None
        name = str(r.cmd or "").split("=")[0].split("?")[0].strip()
        return "%s: %s" % (name, CANOPY_CMD_UNKNOWN) if name else CANOPY_CMD_UNKNOWN

    # -- events ----------------------------------------------------------------------------------
    def handle_events(self, evs, raw=None):
        if raw and WSIONODE_PREFIX in raw:
            self._note_root_build(raw)
        for ev in evs:
            t = ev.get("t")
            if t == "sta":
                mac = ev["mac"]
                self._station(mac, ev["joined"])
                if ev["joined"]:
                    # a station of the root: known as a hop-1 node (its place, "unreported"); the tree map draws it
                    # once the root's table lists it (its report reached the root: model.Canopy.table_read)
                    self.emit({"t": "tree", "src": "at-sta", "mac": mac, "hop": 1, "parent": "root"}, raw)
                else:
                    self.emit({"t": "left", "mac": mac}, raw)          # the event center's LEFT
                continue
            if t == "tree" and ev.get("hop") == 1:
                self._station(ev["mac"], True)
            if t == "root" and ev.get("state") == "up":
                self._table_reset("up")
                self.hold_node_poll()
                self.on_root_up()
                self._root_ready_later(bool(ev.get("restored")))
            if t == "_boot":
                # a root reset (power, WDT, ATZ; +BOOT, or wsio-console's "target booted"): its SoftAP comes back
                # only from a fast connect record (a ROOT_UP a few s later) - the root state hooks decide what
                # happens without one
                self.root_reset_seen("boot", {"reason": ev.get("reason")}, raw)
                continue
            if t == "_binary":
                self.on_binary_rx(ev)
                continue
            if t == "bc_done":
                self._note_bc_done(ev)
                continue
            if t in ("rep", "ev", "ack"):
                ev.setdefault("via", self.name)
            self.emit(ev, raw)

    def root_reset_seen(self, why, info=None, raw=None):
        """The root restarted (why "boot") or was found without its SoftAP (the safety net, "lost"): Canopy's
        root state is unknown until a ROOT_UP or AT+WSIO? says, the node poll waits node_poll_delay_s, the root
        state hooks (the SoftAP auto-start) arm their check."""
        info = dict(info or {})
        self._tree_lost = True               # the safety net does not arm it a second time
        self._table_reset(why)
        self.hold_node_poll()
        if why == "boot":
            self.on_root_up()
            self.emit({"t": "root", "state": "boot", "reason": info.get("reason")}, raw)
            threading.Thread(target=self._boot_probe, daemon=True, name="%s-bootprobe" % self.name).start()
        self.root_state(why, info)

    # -- the link's health (B5) ------------------------------------------------------------------------
    def _note_reply(self, r):
        """at()'s reply: LINK_STALL_TIMEOUTS timeouts in a row (no OK, no ERROR) - the link has stopped."""
        if r.end == "timeout":
            self._at_timeouts += 1
            if self._at_timeouts >= LINK_STALL_TIMEOUTS:
                self._at_timeouts = 0
                self.link_stalled("%d AT commands in a row without a reply (the last: %s)" %
                                  (LINK_STALL_TIMEOUTS, mask_secrets(r.cmd or "?")))
        elif r.end in ("ok", "error", "quiet"):
            self._at_timeouts = 0
            self.link_healthy()

    def _boot_probe(self):
        """The root reset: it answers AT again within a few seconds (its fast connect restore runs on its own); when
        it does not, the link is restarted - a root-only reset left the Pi's side of the link stalled (B5)."""
        time.sleep(BOOT_PROBE_S)
        for _ in range(BOOT_PROBE_TRIES):
            if self.c.source is not self or not self.opened:
                return
            r = self.send("AT", 2.0)
            if r.end != "timeout":
                return              # an answer, or the link busy / not open: not a stall
        self.link_stalled("no answer to AT %d s after the root's reset" % int(BOOT_PROBE_S))

    def link_stalled(self, why):
        """Restart this adapter's link (relink(): a new wsio-console, the serial port opened again) - the
        `systemctl restart nrc-canopy` of before, for the link only; noted in the log and the event center. The
        connection shows not connected (stalled) at once and until the link answers again (link_healthy()); a stall
        within RELINK_MIN_GAP_S of the last restart is restarted again when the gap is over, if still stalled."""
        if self.c.source is not self or not self.opened:
            return
        self._stalled = why
        self.c.update_source_info(self, connected=False, stalled=True, detail="stalled: %s" % why)
        now = time.monotonic()
        left = RELINK_MIN_GAP_S - (now - self._relink_mono)
        if left > 0:
            if not self._relink_later:
                self._relink_later = True

                def later():
                    time.sleep(left)
                    self._relink_later = False
                    if self._stalled:
                        self.link_stalled(self._stalled)
                threading.Thread(target=later, daemon=True, name="%s-relink-later" % self.name).start()
            return
        self._relink_mono = now
        rec = {"ts": time.time(), "why": why, "done": None}
        self.relinks = (self.relinks + [rec])[-20:]
        self.c.update_source_info(self, relinks=len(self.relinks), last_relink=rec)
        self.c.ingest("[console] %s: the root's AT link stalled - %s: restarting the link" % (self.name, why),
                      src=self, tap=False)

        def run():
            try:
                rec["done"] = self.relink(why)
            except Exception as e:  # noqa: BLE001
                rec["done"] = False
                self.c.ingest("[console] %s: link restart failed: %s" % (self.name, e), src=self, tap=False)
        threading.Thread(target=run, daemon=True, name="%s-relink" % self.name).start()

    def relink(self, why):
        """Restart the link (the adapter's own way); True when restarted."""
        return False

    def link_healthy(self):
        """The root answered on this link (an AT reply, a link up): no longer stalled - connected again."""
        if self._stalled is None:
            return
        self._stalled = None
        if self.ready and self.c.source is self:
            self.c.update_source_info(self, connected=True, stalled=False, detail="")

    def _table_reset(self, why):
        """The root's node table restarted with it (a reset, a ROOT_UP, its SoftAP found gone): what Canopy drew
        from the last read goes (model.Canopy.note_table_reset), the nodes come back read by read."""
        self.tree_rows = []
        self.canopy_unknown()
        reset = getattr(self.c, "note_table_reset", None)
        if reset:
            reset(self, why)

    def _tree_read_result(self, ok):
        """The safety net: a table read that fails after one that worked - the root restarted without a boot line
        Canopy saw, its WSIO root not running - asks AT+WSIO?; no SoftAP: the path of a seen reset (once, until a
        read works again)."""
        was_ok, self._tree_ok = self._tree_ok, ok
        if ok:
            self._tree_lost = False
            return
        if not was_ok or self._tree_lost or self.c.source is not self:
            return

        def check():
            st = self.query_status()
            if st is None or st.get("ap_up") or self._tree_lost or self.c.source is not self:
                return
            self.c.ingest("[console] root: the table read failed and AT+WSIO? shows no SoftAP (a reset not seen?)",
                          src=self, tap=False)
            self.root_reset_seen("lost", {"status": st})
        threading.Thread(target=check, daemon=True, name="%s-rootcheck" % self.name).start()

    def _station(self, mac, present):
        now = time.time()
        with self._st_lock:
            if present:
                self.stations[mac] = now
            elif self.stations.pop(mac, None) is None:
                return
            self.stations_ts = now

    def station_list(self):
        """(sorted MACs, as-of time) - a copy, safe against the reader changing the set."""
        with self._st_lock:
            return sorted(self.stations), self.stations_ts

    def on_root_up(self):
        pass

    def _root_ready_later(self, restored):
        """A ROOT_UP (a reset, a power return, a fast connect restore, a start): the root's own setup is done before
        the URC (atcmd_wsio.c _atcmd_wsio_root_setup(), its build rate on the restore path too); a while later and
        once AT+WSIO? says the SoftAP runs, the root ready hooks (canopy/api.py: the saved Root AP settings)."""
        def run():
            time.sleep(self.root_settle_s)
            if self.c.source is not self or not self.ready:
                return
            st = self.query_status()
            if st and st.get("ap_up"):
                self.root_ready("root_up", restored)
        threading.Thread(target=run, daemon=True, name="%s-rootup" % self.name).start()

    def root_ready(self, why, restored=False):
        """The root ready hooks (model.Canopy.root_ready_hooks), for the current source only."""
        if self.c.source is not self:
            return
        for fn in list(getattr(self.c, "root_ready_hooks", ())):
            try:
                fn(self, why, bool(restored))
            except Exception as e:  # noqa: BLE001 - a hook's failure must not stop the poller
                self.c.ingest("[console] root ready: %s: %s" % (type(e).__name__, e), src=self, tap=False)

    def root_state(self, what, info=None):
        """The root state hooks (model.Canopy.root_state_hooks): "boot" (+BOOT / wsio-console's "target booted"),
        "lost" (a table read failed after one that worked, and AT+WSIO? shows no SoftAP) or "no_softap" (the link up and
        AT+WSIO? shows no SoftAP, or does not answer), for the current source only. Quick: they only take note."""
        if self.c.source is not self:
            return
        for fn in list(getattr(self.c, "root_state_hooks", ())):
            try:
                fn(self, what, dict(info or {}))
            except Exception as e:  # noqa: BLE001
                self.c.ingest("[console] root state: %s: %s" % (type(e).__name__, e), src=self, tap=False)

    def on_binary_rx(self, ev):
        pass

    # -- AT commands -------------------------------------------------------------------------------
    def at(self, cmd, timeout=AT_REPLY_S):
        """send() for an AT command, refused before the link is up; its reply counts for the link's health."""
        r = self.send(cmd, timeout)
        self._note_reply(r)
        return r

    def query_status(self):
        r = self.at("AT+WSIO?")
        for ln in r.lines:
            m = WSIO_STATUS_RE.match(ln)
            if m:
                v = [int(x) for x in m.groups()]
                st = {"wsio_on": v[0], "role": "root" if v[1] == 1 else "none", "ap_up": bool(v[2]),
                      "restored": bool(v[4]), "stations": v[5]}
                with self.c.lock:
                    if self.c.source is self:        # not a replaced adapter's last poll
                        root = dict(self.c.source_info.get("root") or {})
                        root.update(st)
                        self.c.source_info["root"] = root
                return st
        return None

    def poll_tree(self):
        """Read the root's node table - never while a node query or a ping is out (Canopy's own one-request rule; the
        firmware's table read is never busy): it waits for _info_lock, and the node poll lets it go first. A complete answer (OK, not TRUNCATED) is
        the root's own list of its stations: it replaces the set (a station that left without a STA_DISCONNECT seen
        is gone); one that joined while the table was being read is kept."""
        self._tree_want.set()
        try:
            got = self._info_lock.acquire(timeout=TREE_LOCK_WAIT_S)
            try:
                out = self._read_tree()
            finally:
                if got:
                    self._info_lock.release()
        finally:
            self._tree_want.clear()
        self._ask_moved()
        return out

    def _ask_moved(self):
        """After a table read (out of _info_lock): a node whose row names another parent BSSID than its report
        moved (a roam, a parent set): its node info again, so that its AID path is the new parent's."""
        rows = getattr(self, "tree_bssid", None) or {}
        if not rows:
            return
        now = time.time()
        asked = self.__dict__.setdefault("_moved_asked", {})
        due = []
        with self.c.lock:
            for mac, bssid in rows.items():
                n = self.c.nodes.get(mac)
                rb = n.report.get("bssid") if n else None
                if rb and bssid and rb != bssid and now - asked.get(mac, 0) >= MOVED_ASK_GAP_S:
                    due.append(mac)
        for mac in due[:MOVED_ASK_MAX]:
            asked[mac] = now
            self.node_info(mac)

    def _read_tree(self):
        t0 = time.time()
        r = self.at("AT+WSIOTREE?", timeout=5.0)
        rows = 0
        hop1 = set()
        listed = []
        ages = {}
        bssids = {}
        truncated = False
        for ln in r.lines:
            if TREE_TRUNC_RE.match(ln):
                truncated = True
            m = TREE_ROW_RE.match(ln)
            if m:
                rows += 1
                listed.append((norm(m.group(1)), int(m.group(2))))
                ages[norm(m.group(1))] = int(m.group(4))
                bssids[norm(m.group(1))] = norm(m.group(3))
                if int(m.group(2)) == 1:
                    hop1.add(norm(m.group(1)))
        # the read's time: when the root answered (its rows' age_ms count from then), not when it was asked
        self.last_poll = {"ts": time.time(), "ok": r.ok, "rows": rows, "truncated": truncated}
        self._tree_read_result(bool(r.ok))
        self.tree_bssid = bssids if r.ok else {}
        if r.ok:
            self.tree_rows = listed
            # the set the tree map draws (model.Canopy.table_read): the nodes the root heard from since its boot,
            # and each one's age there (when the root last heard it)
            note = getattr(self.c, "note_table_read", None)
            if note:
                note(self, [m for m, _ in listed], truncated, ts=self.last_poll["ts"], ages=ages)
        if r.ok and not truncated:
            now = time.time()
            with self._st_lock:
                new = dict.fromkeys(hop1, now)
                for mac, ts in self.stations.items():
                    if ts >= t0 and mac not in new:
                        new[mac] = ts
                self.stations = new
                self.stations_ts = now
        return r, rows

    def poll_periods(self):
        """(table read s, node poll s, node poll hold-off s) from the adapter's options; 0 = off."""
        def num(k, dflt, lo=0):
            v = self.cfg.get(k)
            try:
                f = float(dflt if v in (None, "") else v)
            except (TypeError, ValueError):
                f = float(dflt)
            return 0.0 if f <= 0 and lo == 0 else max(f, lo)
        tree = num("tree_poll_s", TREE_POLL_DEFAULT_S)
        return (max(tree, TREE_POLL_MIN_S) if tree else 0.0, num("node_poll_s", NODE_POLL_DEFAULT_S),
                num("node_poll_delay_s", NODE_POLL_DELAY_DEFAULT_S))

    def stat_periods(self):
        """(AT+WSIOSTAT? s, AT+WSTAINFO s) from the adapter's options (root_stat_poll_s, sta_info_poll_s); 0 = off."""
        def num(k, dflt, lo):
            v = self.cfg.get(k)
            try:
                f = float(dflt if v in (None, "") else v)
            except (TypeError, ValueError):
                f = float(dflt)
            return 0.0 if f <= 0 else max(f, lo)
        return (num("root_stat_poll_s", ROOT_STAT_POLL_DEFAULT_S, ROOT_STAT_POLL_MIN_S),
                num("sta_info_poll_s", STA_INFO_POLL_DEFAULT_S, STA_INFO_POLL_MIN_S))

    def poll_root_stat(self, stat=True, sta=True):
        """The root's counters (AT+WSIOSTAT?: into the root's state, GET /api/connection root.stat) and its stations'
        link as the root sees it (AT+WSTAINFO: model.Canopy.note_sta_info, the node table's root-side RSSI / SNR /
        MCS). A read that fails leaves the last one's values (its ok False says so)."""
        out = {}
        if stat:
            r = self.at(rootap.WSIOSTAT_QUERY)
            st = rootap.parse_wsiostat(r.lines) if r.ok else {}
            rec = dict(st, ts=time.time(), ok=bool(r.ok and st))
            if not rec["ok"]:
                rec["error"] = r.error or r.end or "no +WSIOSTAT line"
            self.last_root_stat = out["stat"] = rec
            if rec["ok"]:
                with self.c.lock:
                    if self.c.source is self:
                        root = dict(self.c.source_info.get("root") or {})
                        root["stat"] = rec
                        self.c.source_info["root"] = root
        if sta:
            r = self.at(rootap.STAINFO_QUERY, timeout=STA_INFO_REPLY_S)
            rows = rootap.parse_stainfo(r.lines) if r.ok else []
            rec = {"ts": time.time(), "ok": bool(r.ok), "rows": len(rows),
                   "sig": any(x["rssi"] is not None for x in rows) if rows else None}
            if not r.ok:
                rec["error"] = r.error or r.end or "failed"     # no SoftAP running: ERROR
            self.last_sta_info = out["sta"] = rec
            if r.ok:
                note = getattr(self.c, "note_sta_info", None)
                if note:
                    note(self, rows, rec["ts"])
        return out

    def _stat_cycle(self):
        """The root stat poll's tick: each read when its period has passed (the first one at once after the link
        up), not while the root's link is busy or its SoftAP is down (AT+WSTAINFO answers ERROR then)."""
        every_stat, every_sta = self.stat_periods()
        if not (every_stat or every_sta) or not self._pollable():
            return
        now = time.monotonic()
        due_stat = bool(every_stat) and (self._stat_mono is None or now - self._stat_mono >= every_stat)
        root = (self.c.source_info.get("root") or {}) if self.c.source is self else {}
        due_sta = bool(every_sta) and root.get("ap_up") is not False and \
            (self._sta_mono is None or now - self._sta_mono >= every_sta)
        if not (due_stat or due_sta):
            return
        if due_stat:
            self._stat_mono = now
        if due_sta:
            self._sta_mono = now
        self.poll_root_stat(stat=due_stat, sta=due_sta)

    def hold_node_poll(self, delay_s=None):
        """The node poll waits node_poll_delay_s from now (the link up, a ROOT_UP): the tree re-joining first."""
        d = self.poll_periods()[2] if delay_s is None else delay_s
        self._node_hold_mono = time.monotonic() + d if d > 0 else 0.0

    def _pollable(self):
        return self.ready and not self.c.link_busy()

    def start_poller(self, relink=True):
        """One poller at a time: a link that comes up again (reconnect, wsio-console respawn) ends the previous one
        first. Each poller has its own stop event, so a stop never gets undone by the next start. Two threads: the
        table read every tree_poll_s, the node poll spread over node_poll_s after its hold-off. relink False (new
        periods from the UI): the table read at once, no hold-off and no link-up work again (the root's state, the
        root ready hooks)."""
        every, _, _ = self.poll_periods()
        if relink:
            self.canopy_unknown()
        with self._poller_lock:
            self._stop_poller_locked(join=True)
            stop = threading.Event()

            def run():
                if stop.is_set():
                    return
                if relink:
                    self.hold_node_poll()
                    self.after_link_up()
                elif self._pollable():
                    try:
                        self.poll_tree()
                    except Exception:  # noqa: BLE001
                        pass
                while every > 0 and not stop.wait(every):
                    if self._pollable():
                        try:
                            self.poll_tree()
                        except Exception:  # noqa: BLE001
                            pass

            def run_nodes():
                while not stop.wait(1.0):
                    try:
                        self._node_cycle(stop)
                    except Exception:  # noqa: BLE001
                        pass
            self._stop_evt = stop
            self._poller = threading.Thread(target=run, daemon=True, name=self.poller_name)
            self._poller.start()
            self._node_poller = threading.Thread(target=run_nodes, daemon=True, name=self.poller_name + "-nodes")
            self._node_poller.start()

            def run_stat():
                while not stop.wait(STAT_TICK_S):
                    try:
                        self._stat_cycle()
                    except Exception:  # noqa: BLE001
                        pass
            self._stat_mono = self._sta_mono = None          # the first reads at the first tick
            self._stat_poller = threading.Thread(target=run_stat, daemon=True, name=self.poller_name + "-stat")
            self._stat_poller.start()

    def _node_cycle(self, stop):
        """One node poll cycle when it is due (its period since the last one began, the hold-off over): every node
        of the last table asked once, spread over the period."""
        _, period, _ = self.poll_periods()
        if not period or self.node_held() or not self._pollable():
            return
        if self.last_node_poll and self._node_cycle_mono is not None and \
                time.monotonic() - self._node_cycle_mono < period:
            return
        self.poll_nodes(stop, spread_s=period)

    def stop_poller(self, join=False):
        with self._poller_lock:
            self._stop_poller_locked(join)

    def _stop_poller_locked(self, join):
        self._stop_evt.set()
        for attr in ("_poller", "_node_poller", "_stat_poller"):
            p = getattr(self, attr, None)
            setattr(self, attr, None)
            if join and p is not None and p.is_alive() and p is not threading.current_thread():
                p.join(POLLER_JOIN_S)      # a poll in flight ends at its AT timeout

    @property
    def poller_name(self):
        return "%s-poll-%x" % (self.name, id(self))

    def after_link_up(self):
        """Once the root answers AT: its state (a SoftAP that runs already - Canopy started after the root: the root
        ready hooks) and node table."""
        st = self.query_status()
        if st and st.get("ap_up"):
            self.root_ready("link", st.get("restored"))
        else:
            self.root_state("no_softap", {"status": st})
        self.poll_tree()

    # -- the SDK node info / control ------------------------------------------------------------------
    def app_cfg(self, key, default=None):
        """[app] of the config (api.connect hands it in as cfg["app"])."""
        v = (self.cfg.get("app") or {}).get(key)
        return default if v in (None, "") else v

    def linkstat_poll(self):
        return str(self.app_cfg("linkstat_poll", "0")).strip().lower() in ("1", "yes", "true", "on")

    def node_info_ex(self, mac, op=0, arg=0, timeout=NODE_INFO_TIMEOUT_S, cmd=None):
        """AT+WSIOTREE="<mac>" (op 0) / AT+CANOPYNCTRL="<mac>",op[,arg] and the node's +WSIONODE answer -> (Result of the command, the answer's
        `rep` dict or None, when it came). The answer reaches Canopy as a report on its own (the URC is an event
        like any other); this only waits for it. cmd: another command whose answer is the same URC (AT+CANOPYPARENT,
        op its control's). One query at a time (_info_lock), the AT command itself under the
        command lock like any other."""
        mac = norm(mac)
        got = {}

        def end(line):
            if WSIONODE_PREFIX not in line:
                return None
            rep = parse_wsionode(line)
            if rep is None or rep["mac"] != mac:
                return None
            # a control's answer carries it (ctrl op): a plain info of that node meanwhile - the poll's, a late
            # one of an earlier query - is a report like any other, not this answer (bench 11-05: an MCS set the
            # node took was shown "refused, the answer carries no control")
            if op and (rep.get("ctrl") or {}).get("op") != op:
                # kept for the timeout: a node without the control answers only this (shown "refused")
                got.setdefault("plain", (rep, time.time()))
                return None
            got["rep"], got["ts"] = rep, time.time()
            return "ok"
        with self._info_lock:
            w = LineWaiter(end=end)
            self.c.add_tap(w, self)            # before the command: an answer may beat its OK
            try:
                r = self.at(cmd or node_info_cmd(mac, op, arg))
                if r.ok:
                    w.wait(timeout)
            finally:
                self.c.remove_tap(w)
        if op and r.error in (None, ROOT_ERROR):
            r.error = self.canopy_error(r) or r.error   # AT+CANOPYNCTRL / AT+CANOPYPARENT: a bare ERROR
        if "rep" not in got and "plain" in got:
            got["rep"], got["ts"] = got["plain"]
        return r, got.get("rep"), got.get("ts")

    def node_info(self, mac, op=0, arg=0, timeout=NODE_INFO_TIMEOUT_S):
        """The node's SDK info (and a control's answer, op 1 reboot / 2 clean): the parsed +WSIONODE or None."""
        return self.node_info_ex(mac, op, arg, timeout)[1]

    def set_parent(self, mac, bssid, mode="once"):
        """AT+CANOPYPARENT and the node's answer -> {ok, sent, res ("ok" taken, "refused", "unknown": unknown parent,
        only from a node built without the directed probe), error, pin (the node's state after it)}. ok: the node took
        it - also a parent it has not heard: it probes it first and drops the request when it does not answer (a once
        dropped, a pin lifted; <pin> bit 2 in its next answer); a move taken shows in the tree a few scan cycles
        later. A failed AT+CANOPYPARENT (ERROR, +CANOPYPARENT:2) is a request the root could not send (no route to the
        node and no relay to flood it to, or the flood budget spent, no TX buffer, no memory), not a busy root."""
        if self.root_canopy is False:
            return {"ok": False, "sent": False, "error": ROOT_NO_CANOPY_TEXT}
        r, rep, _ = self.node_info_ex(mac, SDK_CTRL_PARENT, cmd=parent_cmd(mac, bssid, mode))
        if not r.ok:
            return {"ok": False, "sent": False,
                    "error": r.error or ("the root has no AT+CANOPYPARENT, or it is not up" if r.end == "error"
                                         else r.end)}
        ctrl = (rep or {}).get("ctrl") or {}
        if ctrl.get("op") != SDK_CTRL_PARENT:
            return {"ok": False, "sent": True,
                    "error": "no answer from the node" if rep is None else "the node's answer carries no parent "
                                                                            "control (its firmware has none)",
                    "res": None if rep is None else "refused"}
        res = SDK_CTRL_RES.get(ctrl.get("res"), str(ctrl.get("res")))
        out = {"ok": res == "ok", "sent": True, "res": res, "pin": rep.get("pin")}
        if res != "ok":
            out["error"] = ("unknown parent (a node firmware without the directed probe)" if res == "unknown" else
                            "the node refused it (its own subtree, too deep, no path, pinned elsewhere, "
                            "or the control did not come from the root it knows)")
        return out

    def ping(self, mac, count=3, timeout=None):
        """AT+WSIOPING="<mac>",<count>: the tree service's echo, 1 s apart; the replies (+WSIOPING / wsio-console's
        "ping <mac> seq") and the end (PING_DONE / "done:") -> {ok, sent, received, avg_ms, max_ms, rtts, error}.
        Under _info_lock: the root takes one tree request at a time."""
        mac = norm(mac)
        count = max(1, min(PING_COUNT_MAX, int(count)))
        out = {"mac": mac, "count": count, "rtts": [], "sent": 0, "received": 0, "avg_ms": None, "max_ms": None}

        def end(line):
            for rx in PING_RE:
                m = rx.search(line)
                if m and norm(m.group(1)) == mac:
                    out["rtts"].append(int(m.group(3)))
                    return None
            for rx in PING_DONE_RE:
                m = rx.search(line)
                if m and norm(m.group(1)) == mac:
                    out.update(sent=int(m.group(2)), received=max(0, int(m.group(3))), avg_ms=int(m.group(4)))
                    if m.lastindex >= 5 and m.group(5) is not None:
                        out["max_ms"] = int(m.group(5))
                    return "ok"
            return None
        with self._info_lock:
            w = LineWaiter(end=end)
            self.c.add_tap(w, self)
            try:
                r = self.at('AT+WSIOPING="%s",%d' % (mac.upper(), count))
                done = r.ok and w.wait(timeout if timeout is not None else count + 5.0) == "ok"
            finally:
                self.c.remove_tap(w)
        if not r.ok:
            out.update(ok=False, error=r.error or ("busy or the root not up" if r.end == "error" else r.end))
        else:
            if not done:
                out.update(sent=out["sent"] or count, received=out["received"] or len(out["rtts"]))
            if out["max_ms"] is None and out["rtts"]:
                out["max_ms"] = max(out["rtts"])
            if out["avg_ms"] is None and out["rtts"]:
                out["avg_ms"] = int(round(sum(out["rtts"]) / float(len(out["rtts"]))))
            out.update(ok=out["received"] > 0, done=bool(done), error=None if out["received"] else "no reply")
        out["ts"] = time.time()
        self.last_ping = out
        return out

    def app_send(self, mac, frame):
        """One application frame (sample_wsio_tree's) to `mac` or "all"; True when the root took it."""
        dst = "FF:FF:FF:FF:FF:FF" if mac == "all" else norm(mac).upper()
        return self.at('AT+WSIOSEND="%s",%d,"%s"' % (dst, len(frame), frame.hex().upper())).ok

    # -- the tree-wide broadcast ------------------------------------------------------------------------
    def _note_bc_done(self, ev):
        """+WSIOEVENT:"BC_DONE",<id>,<status> (the reader thread): kept for the broadcast that waits for its id."""
        with self._bc_cv:
            self._bc_done[ev["id"]] = (ev["status"], time.time())
            if len(self._bc_done) > 64:
                for k in sorted(self._bc_done, key=lambda i: self._bc_done[i][1])[:32]:
                    del self._bc_done[k]
            self._bc_cv.notify_all()

    def broadcast(self, proto, frame, copies=None, timeout=None):
        """One reliable broadcast to the whole tree: AT+WSIOBC=<proto>,"<hex>"[,<copies>] and its BC_DONE ->
        {ok, cmd, id, bc_done (2 the root's last copy went, 3 one did not, None not seen), done_ts, error,
        why_unknown}. Nothing answers it from the nodes (a group frame, no ACK); nothing is sent again here. A bare
        ERROR (no +WSIOBC:<code>: a root image without the command) turns send_broadcast off until the next link up
        or root reset. A BC_DONE counts only when it came after the command was written (its id is a 16-bit counter
        the root shares with AT+WSIOSEND, and starts again at a boot). timeout: the BC_DONE wait (None:
        bc_done_wait_s)."""
        timeout = self.bc_done_wait_s if timeout is None else timeout
        cmd = 'AT+WSIOBC=%d,"%s"' % (proto, bytes(frame).hex().upper()) + (",%d" % copies if copies else "")
        out = {"ok": False, "cmd": cmd, "id": None, "bc_done": None, "done_ts": None, "error": None,
               "why_unknown": None}
        t0 = time.time()
        r = self.at(cmd)
        code = None
        for ln in r.lines or []:
            m = BC_REPLY_RE.match(str(ln).strip())
            if m:
                code = int(m.group(1))
        if not r.ok:
            if r.end == "error" and code is None:
                self.root_wsiobc = False
                out["error"] = BC_NO_COMMAND
                self.c.ingest("[console] %s: %s" % (self.name, BC_NO_COMMAND), src=self, tap=False)
            elif r.end == "error":
                out["error"] = BC_ERRORS.get(code, "+WSIOBC:%d" % code)
            else:
                out["error"] = r.error or r.end or "no reply"
            return out
        self.root_wsiobc = True
        out.update(ok=True, id=code)
        if code is None:
            out["why_unknown"] = "the root's OK carried no +WSIOBC:<id>: its BC_DONE cannot be told from another's"
            return out
        # a link that has not passed a BC_DONE on yet (at_spi with an older wsio-console): a short wait all the same,
        # so the first broadcast through a console that does pass it on is not left unknown
        unseen = not self.BC_DONE_SEEN
        if unseen:
            timeout = min(timeout, BC_DONE_PROBE_S)
        deadline = time.monotonic() + timeout
        with self._bc_cv:
            while True:
                got = self._bc_done.get(code)
                if got is not None and got[1] >= t0:
                    out.update(bc_done=got[0], done_ts=got[1])
                    break
                left = deadline - time.monotonic()
                if left <= 0:
                    if unseen:
                        out["why_unknown"] = "this link does not pass the root's BC_DONE on (wsio-console): " \
                                             "whether every copy went is not known"
                    else:
                        out["why_unknown"] = "no BC_DONE from the root in %g s: whether its copies went is not " \
                                             "known" % timeout
                    break
                self._bc_cv.wait(min(0.2, left))
        return out

    def poll_nodes(self, stop=None, spread_s=None):
        """The nodes' own state: each node of the last table asked for its SDK node info, one at a time (fw, boots,
        boot reason, uptime, heap, MCS, FOTA state reach the node's report) - spread_s: the queries spread over
        that long, else with the send gaps only; a table read that waits goes between two queries; or, with [app]
        linkstat_poll = 1, one report request to every node (sample_wsio_tree's LINKSTAT, as before)."""
        rows = list(self.tree_rows)
        if not rows:
            return None
        t0, m0 = time.time(), time.monotonic()
        self._node_cycle_mono = m0
        step = max(0.0, float(spread_s) / len(rows)) if spread_s else 0.0
        if self.linkstat_poll():
            ok = self.app_send("all", report_request_frame(len(rows)))
            self.last_node_poll = {"ts": t0, "how": "linkstat", "asked": len(rows), "answered": None, "ok": ok}
            return self.last_node_poll
        answered = 0
        asked = 0
        self.node_poll_progress = {"ts": t0, "asked": 0, "answered": 0, "of": len(rows), "period_s": spread_s}
        for i, (mac, hop) in enumerate(rows):
            if (stop is not None and stop.is_set()) or not self.ready or self.c.link_busy() or (spread_s and self.node_held()):
                break
            while self._tree_want.is_set() and not (stop is not None and stop.is_set()):
                time.sleep(0.05)               # the table read first
            asked += 1
            if self.node_info(mac) is not None:
                answered += 1
            self.node_poll_progress.update(asked=asked, answered=answered)
            gap = NODE_GAP_DEEP_S if (hop or 0) >= 2 else NODE_GAP_S
            wait = max(gap, m0 + (i + 1) * step - time.monotonic()) if step else gap
            if stop is not None:
                if stop.wait(wait):
                    break
            else:
                time.sleep(wait)
        self.node_poll_progress = None
        self.last_node_poll = {"ts": t0, "how": "sdk_info", "asked": asked, "answered": answered, "of": len(rows),
                               "elapsed": round(time.monotonic() - m0, 1)}
        return self.last_node_poll

    # -- root control -------------------------------------------------------------------------------
    def _root_params(self, opts):
        root = dict(self.cfg.get("root") or {})
        for k in ("country", "freq", "ssid", "security", "password"):
            if opts.get(k) not in (None, ""):
                root[k] = str(opts[k])
        if not root.get("freq") or not root.get("ssid"):
            raise ValueError("freq and ssid required (body, or [root] in the config)")
        root["freq"] = str(root["freq"]).strip()
        if not FREQ_RE.match(root["freq"]):
            raise ValueError("freq: <MHz>@<bandwidth MHz>, e.g. 918.0@4")
        return root

    def start_commands(self, opts):
        """The start's commands; opts' _before / _after (the Root AP settings saved in Canopy, api.py root()) go
        around AT+WSOFTAP: before it what the start applies, after it what the start resets."""
        p = self._root_params(opts)
        cmds = []
        if p.get("country"):
            cmds.append("AT+WCOUNTRY=" + at_quote(p["country"], "country"))
        cmds.append("AT+WSIO=1")
        cmds += list(opts.get("_before") or [])
        sec = (p.get("security") or "open").lower()
        line = "AT+WSOFTAP=%s,%s" % (p["freq"], at_quote(p["ssid"], "ssid"))
        if sec != "open":
            line += ",%s,%s" % (at_quote(sec, "security"), at_quote(p.get("password") or "", "password"))
        cmds.append(line)
        cmds += list(opts.get("_after") or [])
        return cmds

    def stop_commands(self, mode, refresh=True):
        if mode == "softap_only":
            return ["AT+WSOFTAP=0"]
        if mode == "deauth_all":
            if refresh:
                self.poll_tree()      # the root's own stations = its hop-1 rows (+ STA_CONNECT seen)
            return ["AT+WDEAUTH=%s" % m.upper() for m in self.station_list()[0]]
        raise ValueError("mode: softap_only | deauth_all")

    def root_conf(self, opts):
        """What a start sets up, without the password (GET /api/connection root_conf)."""
        p = self._root_params(opts)
        conf = {k: p.get(k) or None for k in ROOT_CONF_KEYS}
        conf["security"] = (p.get("security") or "open").lower()
        return conf

    def root_control(self, action, opts):
        dry = bool(opts.get("dry_run"))
        conf = None
        deauth = False
        if action == "start":
            cmds = self.start_commands(opts)
            conf = self.root_conf(opts)
        elif action == "stop":
            mode = opts.get("mode") or "softap_only"
            cmds = self.stop_commands(mode, refresh=not dry)
            deauth = mode == "deauth_all"
        elif action == "restart":
            mode = opts.get("mode") or "softap"
            if mode == "reset":
                cmds = ["ATZ"]
            elif mode == "softap":
                cmds = ["AT+WSOFTAP=0"] + self.start_commands(opts)
                conf = self.root_conf(opts)
            else:
                raise ValueError("mode: softap | reset")
        else:
            raise NotSupported("unknown action %r" % action)
        # what is shown (response, UI) never carries the password; only the line sent to the root does
        out = {"action": action, "adapter": self.name, "commands": [mask_secrets(c) for c in cmds], "dry_run": dry}
        if conf:
            out["conf"] = conf
        if deauth:
            # the station list the commands were made from, and when it was last read / changed (dry run: not
            # re-read, the UI says "as of")
            out["list_as_of"] = self.station_list()[1]
        if dry:
            out["ok"] = True
            return out
        results = []
        failed = []
        # a saved Root AP setting the root refuses does not stop the start: listed in "settings_failed"
        soft = set(opts.get("_before") or []) | set(opts.get("_after") or []) if action != "stop" else set()
        soft_failed = []
        ok = True
        # a SoftAP start: every node joins again (SAE, 200 of them for minutes) - the node poll waits its hold-off
        # from the start, and again from its end (a ROOT_UP holds it too, when the console shows one)
        starts = any(c.startswith("AT+WSOFTAP=") and c != "AT+WSOFTAP=0" for c in cmds)
        if starts:
            self.hold_node_poll()
        for i, cmd in enumerate(cmds):
            r = self.at(cmd, AT_SOFTAP_S if cmd.startswith("AT+WSOFTAP=") and cmd != "AT+WSOFTAP=0" else AT_REPLY_S)
            d = r.to_dict()
            d["cmd"] = mask_secrets(d.get("cmd"))
            results.append(d)
            if cmd == "ATZ":
                ok = True             # the module resets: no OK to wait for
                break
            if r.ok:
                continue
            if cmd in soft:
                soft_failed.append(cmd)
                continue
            if action == "restart" and i == 0:
                # the SoftAP may be down already (or the stop refused): start it anyway, say so
                out["stop_failed"] = True
                continue
            if deauth and r.end != "write":
                failed.append(cmd.split("=", 1)[1])      # every station is tried; the refused ones are listed
                continue
            ok = False
            break
        if starts:
            self.hold_node_poll()
            out["node_poll_hold_until"] = self._node_hold_until
        if failed:
            ok = False
            out["failed"] = failed
        if soft_failed:
            out["settings_failed"] = soft_failed
        out.update(ok=ok, results=results)
        if not cmds:
            out["note"] = "the root has no station to deauthenticate"
        if cmds != ["ATZ"]:
            time.sleep(0.2)
            self.query_status()
        with self.c.lock:
            out["root"] = dict(self.c.source_info.get("root") or {})
        return out
