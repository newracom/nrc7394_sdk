# MIT License - Copyright (c) 2026 Newracom, Inc.
"""The Canopy FOTA session (protocol 0x0002) to sample_wsio_tree nodes, this host as the sender, as a library.

The session (relay slots, level slots,
full passes, union rounds, unicast repair, APPLY, the report census) with these changes only:

  * I/O: the tool's Console (wsio-console's stdin / log file) is a `link` with the same two calls - cmd(line) and
    line(timeout) -> (tag, text) - so the session speaks wsio-console's dialect whatever carries it
    (canopy/fota_link.py: at_spi = wsio-console itself, at_uart = translated to raw AT, the simulator's net).
  * argparse -> Options (the same names and defaults); print -> a log callback; sys.exit -> FotaError.
  * time: the session's clock is `now()` (a virtual clock for the simulator; time.monotonic() on a link);
    pump() checks an abort / skip control between lines.
  * run() is split into prepare / broadcast / repair (run() still does all three), and the passes report their
    position (on_progress) so a job can show it; get_targets() takes MACs instead of a file.
  * the SDK node info (Options.node_info, on by default): the APPLY's reboot watch asks each accepted target for
    its node info (AT+WSIOTREE="<mac>" -> +WSIONODE, the firmware identity in it) once its reboot is due, and the
    census is that query per target instead of the report request - any node application answers it, not only
    sample_wsio_tree's (REBOOT event / LINKSTAT). A REBOOT event or a LINKSTAT seen meanwhile still counts.

The constants, the frames, the air time model, the slot plans and the order of every step are the tool's. Keep
them in step with it (docs/adapters.md "FOTA chain").
"""
import binascii
import math
import random
import re
import time
import zlib

from .fwlib import scan_fwid

PROTO = 2                  # MR_FOTA_PROTO (NRC_CANOPY_PROTO)
CHUNK = 1024                # MR_FOTA_CHUNK
MAX_CHUNKS = 2048           # MR_FOTA_MAX_CHUNKS
F_INFO, F_CHUNK, F_END, F_NACK = 0x20, 0x21, 0x22, 0x23
F_APPLY, F_APPLY_ACK, F_ABORT = 0x26, 0xA6, 0x27
NACK_HDR, NACK_ERASING = 10, 0xFFFF
ST_NAMES = ["idle", "receiving", "complete", "applied", "failed", "same"]
ST_COMPLETE, ST_APPLIED, ST_SAME = 2, 3, 5
INFO_EVERY_S = 10.0         # MR_FOTA_INFO_EVERY_MS
BCAST_ROUNDS = 2            # MR_FOTA_BCAST_ROUNDS
REPAIR_SWEEPS = 3
REPAIR_QUERIES = 12         # NACK queries per node and sweep (Options.repair_queries)
WIN_MIN_MS, WIN_PER_NODE_MS, WIN_MAX_MS = 3000, 40, 20000
SEND_WAIT_S = 1.0           # MR_FOTA_SEND_WAIT_MS (+ the console's own time)
NOACK_LIMIT = 5
# A node closes its session MR_FOTA_IDLE_MS (900 s) after the last frame of it
# heard, and up to ff3cb7d/ee05cff that close also drops an APPLY's pending
# reboot: a node whose delay + spread + hop steps run past it stays on the old
# image. The longest reboot delay is kept well under it (the time from the
# session's last frame to the APPLY counts too).
SESSION_IDLE_S = 900        # MR_FOTA_IDLE_MS
APPLY_MAX_S = 600
BCAST = "FF:FF:FF:FF:FF:FF"
NODE_INFO_WAIT_S = 3.0      # one node's +WSIONODE answer (protocol.NODE_INFO_TIMEOUT_S)
NODE_INFO_EVERY_S = 5.0     # the reboot watch asks a target not yet on the new image again after this
NODE_INFO_BOOT_S = 2.0      # ... first this long after its reboot was due (APPLY_ACK's delay)
NODE_INFO_TRIES = 3         # one query: the root refused it (ERROR: no route to the node yet, busy) - again after ...
NODE_INFO_RETRY_S = 0.5     # ... this, within the query's wait
CENSUS_ROUNDS = 3           # the census asks a target that did not answer again, up to this many rounds ...
CENSUS_ROUND_GAP_S = 10.0   # ... this long apart (nodes still re-joining after their reboot)
FWID_MAX = 24

# wsio-console's log line: "[2026-10-15 ]17:44:11.133 [TAG ] text" (the tool requires the date; a console run
# without -o / an at_uart translation has none)
LINE = re.compile(r"^(?:\d{4}-\d\d-\d\d )?\d\d:\d\d:\d\d\.\d{3} \[(\w+)\s*\] ?(.*)$")
MAC = r"([0-9A-F]{2}(?::[0-9A-F]{2}){5})"
RXP = re.compile(r"^" + MAC + r" proto (\d+) (\d+) B ([0-9a-f]*)")
RXHEX = re.compile(r"^" + MAC + r" {7}([0-9a-f]{2}(?: [0-9a-f]{2})*)( \.\.\.)?$")
TXRES = re.compile(r"^tx result " + MAC + r" id (\d+): (.+)$")
SENDFAIL = re.compile(r"^send FAILED " + MAC + r": (.*)$")
SENDDONE = re.compile(r"^send done " + MAC + r" (\d+) B \(id (\d+)\)$")
TREE = re.compile(r"^" + MAC + r" hop (-?\d+) parent(?: " + MAC + r")?(?: rssi -?\d+ children (\d+))?")
TREE_END = re.compile(r"^(\d+) node\(s\)$")

# relay down-forward slots (multi_role_wsio_app.h CTRL FSLOT, api_wsio_tree.h
# nrc_wsio_tree_fslot_set()): the CTRL application frame, type 0x05
T_CTRL, CTRL_ACK, CTRL_FSLOT = 0x05, 0x81, 0x17
CTRL_ROOTJOIN = 0x18        # test build: root only (multi_role_wsio_app.h)
FSLOT_RES = ["ok", "out of range", "no memory", "no protocol registered"]
FSLOT_TTL_MIN_S = 600      # the default TTL: max(this, 1.5 x a pass + its END round)
FSLOT_TRIES = 3             # the first and 2 retries
FSLOT_F_GROUP = 0x01        # the relay sends group frames as such while the slot is set
FSLOT_F_LEVEL = 0x02        # a level-slot session (api_wsio_tree.h NRC_WSIO_TREE_FSLOT_F_LEVEL)
# level slots (--level-slots): the chunks in the reliable broadcast envelope
# (api_wsio.h "Reliable broadcast", internal/api_wsio_rbc_rule.h): protocol 4,
# type 1, flags 0, seq, inner protocol, age (ms), all big-endian
RBC_PROTO, RBC_HDR, RBC_T_DATA = 4, 8, 1
LEVEL_W_DEFAULT_MS, LEVEL_W_MAX_MS = 50, 500  # NRC_WSIO_TREE_LSLOT_W_*
LEVEL_DUP_DEFAULT, LEVEL_JITTER_MS = 2, 30    # the root's copies of a chunk, their gap 1..30 ms
# a group frame of a chunk at MCS10, 1 MHz: (chunk + 38 B headers) x 8 / 150 kbps,
# plus the relay's channel access and a margin
GRP_KBPS, GRP_HDR, SLOT_MARGIN_MS, GROUP_MARGIN_MS = 150, 38, 15, 10
PACE_MARGIN = 1.15
SLOT_GRID_MS = 20           # the slot grid; a relay takes as many slots as its copies need
FSLOT_SLOT_MAX_MS = 2000    # the node's limit (api_wsio_tree_fslot.c)
FSLOT_MCS0 = 0x80           # FSLOT byte 11 / ACK byte 14: MCS 0 (MR_FSLOT_MCS0); 0 none
GROUP_MCS = [10, 0, 1, 2, 3, 4, 5, 6, 7]
# The LMAC's rate table (system/nrc7394/romlib/lmac_lib-rom.c): data bits per
# 40 us symbol (long GI) by bandwidth (1, 2, 4 MHz) and MCS 0..10, and the
# longest MPDU a PPDU of 511 symbols carries
BITS_PER_SYMBOL = {1: [12, 24, 36, 48, 72, 96, 108, 120, 144, 160, 6],
                   2: [26, 52, 78, 104, 156, 208, 234, 260, 312, 0, 0],
                   4: [54, 108, 162, 216, 324, 432, 486, 540, 648, 720, 0]}
MAX_UL_BYTES = {1: [764, 1531, 2297, 3064, 4597, 6130, 6896, 7663, 9196, 10218, 509],
                2: [1659, 3319, 4980, 6641, 9962, 13284, 14945, 16605, 19927, 0, 0],
                4: [3447, 6896, 10346, 13795, 20693, 27592, 31041, 34490, 41389, 45988, 0]}
SYM_US = 40
PREAMBLE_US = {1: 14 * SYM_US, 2: 6 * SYM_US, 4: 6 * SYM_US}  # 1 MHz / >= 2 MHz short, 1 SS
# a chunk's group MPDU: 4-address QoS header 32, CCMP 8 + MIC 8, LLC/SNAP 8,
# OUI + protocol 5, the CHUNK header 7, FCS 4 (A-MPDU delimiter 4 over 511 B)
MPDU_HDR = 32 + 16 + 8 + 5 + 7 + 4
MPDU_AGG_TH, DELIMITER = 511, 4


class FotaError(Exception):
    """What the tool ended with sys.exit(): a refusal before or during a session."""


class FotaAbort(Exception):
    """The session's control asked to stop (the tool's Ctrl-C)."""


class FotaSkip(Exception):
    """The session's control asked to end the current step (the broadcast part, the repair) early."""


class Options(object):
    """The tool's command-line options with its defaults (send / apply / missing); set() takes a dict."""
    DEFAULTS = {
        "verbose": False,
        # send
        "pace": None, "bcast_passes": 1, "bcast_until_med": 0, "relay_slots": "off", "level_slots": None,
        "level_dup": LEVEL_DUP_DEFAULT, "slot_ms": SLOT_GRID_MS, "relay_group": False, "copy_ms": None,
        "group_mcs": None, "ch_bw": 4, "legacy_airtime": False, "group_frames": 2, "slot_ttl": None,
        "erase_wait": None, "mode": "bcast", "force": False, "session": 0,
        "repair_sweeps": REPAIR_SWEEPS, "repair_queries": REPAIR_QUERIES,
        # apply
        "delay": 5, "spread": 60, "hop_step": 0, "wait": 0, "all": False,
        # missing (census)
        "census_spread": 0, "census_rounds": CENSUS_ROUNDS,
        # the reboot watch and the census by the SDK node info (False: REBOOT events / the report request only)
        "node_info": True,
    }

    def __init__(self, d=None):
        self.__dict__.update(self.DEFAULTS)
        if d:
            self.set(d)

    def set(self, d):
        for k, v in d.items():
            if k not in self.DEFAULTS:
                raise FotaError("unknown option %s" % k)
            setattr(self, k, v)
        return self

    def as_dict(self):
        return {k: getattr(self, k) for k in self.DEFAULTS}


class Control(object):
    """Abort / skip between two lines of the session (FotaJob sets them from the HTTP side)."""

    def __init__(self):
        self.abort = False
        self.skip = False
        self.enabled = True          # off while a session cleans up (the slot clear, ABORT x3)

    def check(self):
        if not self.enabled:
            return
        if self.abort:
            raise FotaAbort()
        if self.skip:
            self.skip = False
            raise FotaSkip()


def be16(b, o):
    return b[o] << 8 | b[o + 1]


def be32(b, o):
    return b[o] << 24 | b[o + 1] << 16 | b[o + 2] << 8 | b[o + 3]


def p16(v):
    return bytes([(v >> 8) & 0xFF, v & 0xFF])


def p32(v):
    return bytes([(v >> 24) & 0xFF, (v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF])


def split_line(s):
    """A wsio-console line -> (tag, text); ("", s) for an untagged one (the tool's Console.line())."""
    m = LINE.match(s)
    return (m.group(1), m.group(2)) if m else ("", s)


# ---- the session ----------------------------------------------------------------

class Fota(object):
    def __init__(self, con, args, log=None, on_progress=None, control=None, speed=1.0):
        self.con = con
        self.args = args
        self.logf = log or (lambda msg: None)
        self.on_progress = on_progress or (lambda kind, **kw: None)
        self.ctl = control or Control()
        # the session's clock: real time, or `speed` x faster (a simulated net answers at once; its windows and
        # waits are the tool's, compressed)
        self.speed = float(speed)
        self._t0 = time.monotonic()
        self.session = 0
        self.in_session = False
        self.info_t = 0.0
        self.img = b""
        self.crc = 0
        self.chunks = 0
        self.id = ""
        self.force = False
        self.targets = {}       # MAC -> {"hop", "done", "answered", "erasing", "silent", "st", "pct"}
        self.uni = set()        # the union of the missing chunks of a round
        self.round = 0
        self.ask = None         # a unicast repair's target ...
        self.asked = None       # ... and its NACK
        self.apply_wait = None
        self.apply_ack = None
        self.applied = {}       # MAC -> (ok, reboot in ms or None): the last apply()
        self.apply_sent = False  # an APPLY went out this session (FotaJob sends no ABORT after it)
        self.reboots = {}       # MAC -> identity booted (REBOOT events)
        self.reports = {}       # MAC -> (identity, fota state, board) (LINKSTAT, or the SDK node info)
        self.infos = {}         # MAC -> the node's last SDK node info (+WSIONODE, wsio_app.parse_wsionode)
        self.infos_at = {}      # MAC -> when it came (session clock)
        # called at points where nothing of the session is in flight (between rounds / queries): the job reads the
        # root's node table there (the tree map's poll is off while a job holds the link); quick, never raises
        self.idle = None
        self.applied_at = {}    # MAC -> when its reboot is due (session clock): the APPLY_ACK's delay from its arrival
        # the send waited on: (dst, length), its id from SEND_DONE, its result
        self.want = None
        self.want_id = None
        self.tx = None
        self.txres_early = {}   # id -> result seen before its send done
        self.tx_chunks = self.tx_err = self.nacks = 0
        self.tree_n = None
        self.tree = {}          # MAC -> (hop, parent MAC or None, children or None): 'tree'
        self.fslot = {}         # relay MAC -> (k_self, k_parent): slots set this session
        self.fslot_n = 0
        self.fslot_wait = None  # the relay whose FSLOT ACK is waited for ...
        self.fslot_seq = 0
        self.fslot_ack = None   # ... and its answer
        self.rj_wait = None     # the node whose ROOTJOIN ACK is waited for ...
        self.rj_seq = 0
        self.rj_ack = None      # ... and its answer (1 on, 0 off)
        self.pace_ms = getattr(args, "pace", None)
        self.paced_t = 0.0      # relay slots: the last broadcast chunk's send time
        self.tree_fill = True   # a 'tree' answer fills the targets (no --targets file)
        self.info_paced = False  # a paced pass: INFO only in a pace slot
        self.fslot_tried = set()  # relays an FSLOT (set) went to: the clear goes to all
        self.fslot_slot = 0     # the slot grid in force, ms
        self.at_resp = []       # the console's [AT] lines since the last AT command
        self.root_mcs_found = None  # --group-mcs: the root's group MCS before, to put back
        self.root_skip0 = 0     # ... and its "3addr skipped" then
        self.root_bcbuf_found = None  # bcast: the root's DTIM buffering before, to put back
        self.level = getattr(args, "level_slots", None)  # --level-slots: W, ms (None: off)
        self.rbc_seq = random.randint(0, 0xFFFF)  # the envelopes' seq (the root's SA)
        self.t_start = None
        self.base = 0           # the round the union rounds count from

    def log(self, msg):
        self.logf(msg)

    def now(self):
        """The session clock: time.monotonic() (x speed) - its waits must not end at a wall clock step."""
        if self.speed == 1.0:
            return time.monotonic()
        return self._t0 + (time.monotonic() - self._t0) * self.speed

    # -- console I/O --

    def pump(self, timeout, until=None):
        """lines for up to timeout s, or until until() is true"""
        end = self.now() + timeout
        while True:
            self.ctl.check()
            if until and until():
                return True
            # a paced pass sends its INFO in a pace slot of its own (pass_bcast)
            if self.in_session and not self.info_paced and \
                    self.now() - self.info_t >= INFO_EVERY_S:
                self.send_info()
            left = end - self.now()
            if left <= 0:
                return bool(until and until())
            ln = self.con.line(min(left, 0.1) / self.speed)
            if ln:
                self.handle(*ln)

    def handle(self, tag, text):
        if tag == "RXP":
            m = RXP.match(text)
            if m and int(m.group(2)) == PROTO:
                self.rx_fota(m.group(1), binascii.unhexlify(m.group(4)))
        elif tag == "RX":
            m = RXHEX.match(text)
            if m:
                self.rx_app(m.group(1), bytes(int(x, 16) for x in m.group(2).split()),
                            bool(m.group(3)))
        elif tag == "EVT":
            # SEND_DONE names the frame's id (dst and length tell ours from
            # an INFO sent meanwhile), its TX_RESULT carries the id
            m = SENDDONE.match(text)
            if m and self.want and self.want_id is None and \
                    (m.group(1), int(m.group(2))) == self.want:
                self.want_id = int(m.group(3))
                # the console prints the TX result before the send done
                # for ~40 % of the frames: taken from what came early
                if self.want_id in self.txres_early:
                    self.tx = self.txres_early.pop(self.want_id)
                return
            m = TXRES.match(text)
            if m:
                fid = int(m.group(2))
                if self.want_id is not None and fid == self.want_id:
                    self.tx = m.group(3)
                elif self.want:
                    self.txres_early[fid] = m.group(3)
                    while len(self.txres_early) > 16:
                        del self.txres_early[next(iter(self.txres_early))]
                return
            m = SENDFAIL.match(text)
            if m and self.want and m.group(1) == self.want[0]:
                self.tx = "send failed: " + m.group(2)
        elif tag == "AT":
            if "+WSIONODE:" in text:
                from .adapters.wsio_app import parse_wsionode
                d = parse_wsionode(text)
                if d is not None:
                    m = d["mac"].upper()
                    self.infos[m] = d
                    self.infos_at[m] = self.now()
                    # any answer counts, the awaited one or a late one (its query timed out, the next node was
                    # asked meanwhile): a node seen on the session's image after the APPLY went out has rebooted
                    # into it (field 11-06: 204 updated by the root's log, the job's own count 173)
                    if self.apply_sent and self.id and d.get("fw") == self.id and m in self.applied:
                        self.reboots[m] = d["fw"]
                    return
            self.at_resp.append(text)
        elif tag == "ERR":
            if self.want and "refused" in text:
                self.tx = "refused: " + text
            if self.args.verbose:
                self.log("console: " + text)
        elif tag == "TREE":
            m = TREE.match(text)
            if m:
                self.tree[m.group(1)] = (int(m.group(2)), m.group(3),
                                         int(m.group(4)) if m.group(4) is not None else None)
                if self.tree_fill:
                    self.targets.setdefault(m.group(1), self.new_target())["hop"] = int(m.group(2))
                return
            m = TREE_END.match(text)
            if m:
                self.tree_n = int(m.group(1))

    @staticmethod
    def new_target():
        return {"hop": 1, "done": False, "answered": False, "erasing": False, "silent": False,
                "st": None, "pct": 0, "rcvd": None}

    def send(self, dst, payload, wait):
        """one frame (protocol 2); with wait the TX result ("acked", "no ACK",
        "unconfirmed", "dropped", a failure; None: none in time)"""
        self.con.cmd("sendp %d %s %s" % (PROTO, "all" if dst == BCAST else dst,
                                         binascii.hexlify(payload).decode()))
        if not wait:
            return None
        self.want, self.want_id, self.tx = (dst, len(payload)), None, None
        self.txres_early = {}
        self.pump(SEND_WAIT_S + 1.0, lambda: self.tx is not None)
        self.want = None
        return self.tx

    def send_rbc(self, dst, inner, wait):
        """level slots: one frame (protocol 2) in a reliable broadcast envelope,
        --level-dup copies of one seq 1..30 ms apart (the root sends each as
        it is: the copies are ours), each copy's age the ms since the first;
        with wait the first copy's TX result as send()"""
        self.rbc_seq = (self.rbc_seq + 1) & 0xFFFF
        d = "all" if dst == BCAST else dst

        def env(age):
            return binascii.hexlify(bytes([RBC_T_DATA, max(0, min(3, self.args.level_dup - 1))]) + p16(self.rbc_seq) +
                                    p16(PROTO) + p16(min(age, 0xFFFF)) + inner).decode()
        if wait:
            self.want, self.want_id, self.tx = (dst, len(inner) + RBC_HDR), None, None
            self.txres_early = {}
        t0 = self.now()
        self.con.cmd("sendp %d %s %s" % (RBC_PROTO, d, env(0)))
        for _ in range(1, self.args.level_dup):
            self.pump(random.randint(1, LEVEL_JITTER_MS) / 1000.0)
            self.con.cmd("sendp %d %s %s" % (RBC_PROTO, d, env(int((self.now() - t0) * 1000))))
        if not wait:
            return None
        self.pump(SEND_WAIT_S + 1.0, lambda: self.tx is not None)
        self.want = None
        return self.tx

    def at(self, cmd):
        self.con.cmd("at " + cmd)
        self.pump(0.3)

    def at_wait(self, cmd):
        """an AT command and its answer lines up to OK / ERROR; (ok, lines)"""
        self.at_resp = []
        self.con.cmd("at " + cmd)
        self.pump(3.0, lambda: any(t in ("OK", "ERROR") for t in self.at_resp))
        return "OK" in self.at_resp, list(self.at_resp)

    def root_bcmc_mcs(self):
        """AT+WBCMCMCS?: (group MCS, 3addr skipped), None on an older root"""
        ok, lines = self.at_wait("AT+WBCMCMCS?")
        for t in lines:
            m = re.match(r"^\+WBCMCMCS:\s*(-?\d+)(?:,(\d+))?", t)
            if ok and m:
                return int(m.group(1)), int(m.group(2) or 0)
        return None

    def root_mcs(self, on):
        """--group-mcs on the root (AT+WBCMCMCS) for the broadcast part; off:
        the MCS found back (idempotent)"""
        want = getattr(self.args, "group_mcs", None)
        if want is None:
            return
        if on:
            if self.root_mcs_found is not None:
                return
            r = self.root_bcmc_mcs()
            if r is None:
                self.log("root: WARNING no AT+WBCMCMCS (older image): the root's group frames "
                         "stay at its MCS, the relays' at %d" % want)
                return
            if not self.at_wait("AT+WBCMCMCS=%d" % want)[0]:
                self.log("root: WARNING AT+WBCMCMCS=%d refused" % want)
                return
            self.root_mcs_found, self.root_skip0 = r
            self.log("root: group mcs %d (was %d; 3addr skipped %u)" % (want, r[0], r[1]))
        elif self.root_mcs_found is not None:
            r = self.root_bcmc_mcs()
            self.at_wait("AT+WBCMCMCS=%d" % self.root_mcs_found)
            self.log("root: group mcs back to %d; group frames without the 3-address copy in the "
                     "broadcast part: %s" % (self.root_mcs_found, "?" if r is None else
                                             "%u" % (r[1] - self.root_skip0)))
            self.root_mcs_found = None

    def root_bcbuf(self, on):
        """mode bcast: the root's DTIM buffering of group frames off for the
        broadcast part (AT+WBCMCBUF=0), a group frame would otherwise wait for
        the DTIM beacon; off: the value found back (idempotent)"""
        if self.args.mode != "bcast":
            return
        if on:
            if self.root_bcbuf_found is not None:
                return
            found = None
            ok, lines = self.at_wait("AT+WBCMCBUF?")
            for t in lines:
                m = re.match(r"^\+WBCMCBUF:\s*([01])", t)
                if ok and m:
                    found = int(m.group(1))
            if found is None:
                self.log("root: WARNING no AT+WBCMCBUF (older image): its DTIM buffering of group "
                         "frames left as it is (a tree root starts with it off)")
                return
            if not self.at_wait("AT+WBCMCBUF=0")[0]:
                self.log("root: WARNING AT+WBCMCBUF=0 refused")
                return
            self.root_bcbuf_found = found
            self.log("root: dtim bcmc buffering off for the broadcast part (was %s)" %
                     ("on" if found else "off"))
        elif self.root_bcbuf_found is not None:
            self.at_wait("AT+WBCMCBUF=%d" % self.root_bcbuf_found)
            self.log("root: dtim bcmc buffering back %s" % ("on" if self.root_bcbuf_found else "off"))
            self.root_bcbuf_found = None

    def grp_air(self):
        """one group frame of a chunk, ms: what the LMAC sends it at
        (group_phy(): --group-mcs, else its robust default on --ch-bw), or with
        --legacy-airtime and no --group-mcs the MCS10 1 MHz model (air_ms())"""
        c = self.chunk_len()
        mcs = getattr(self.args, "group_mcs", None)
        if mcs is None and getattr(self.args, "legacy_airtime", False):
            return air_ms(c)
        bw, eff = group_phy(mcs, getattr(self.args, "ch_bw", 4), group_mpdu(c))
        return phy_air_ms(bw, eff, group_mpdu(c))

    def air_model(self):
        """the air time model in force, for the log"""
        c = self.chunk_len()
        mcs = getattr(self.args, "group_mcs", None)
        if mcs is None and getattr(self.args, "legacy_airtime", False):
            return "--legacy-airtime: MCS10 1 MHz %u kbps" % GRP_KBPS
        ch = getattr(self.args, "ch_bw", 4)
        bw, eff = group_phy(mcs, ch, group_mpdu(c))
        return "%s on a %u MHz channel: the LMAC sends it at %u MHz MCS %u" % (
            "the group MCS left alone" if mcs is None else "--group-mcs %d" % mcs, ch, bw, eff)

    def grp_ms(self):
        """a group re-send (group_ms()): --group-frames frames of grp_air()"""
        return group_ms(self.chunk_len(), self.grp_air(), getattr(self.args, "group_frames", 2))

    def group_wire(self):
        """FSLOT byte 11 for --group-mcs (None: the byte is not sent)"""
        mcs = getattr(self.args, "group_mcs", None)
        if mcs is None:
            return None
        return mcs if mcs else FSLOT_MCS0

    # -- frames --

    def info_frame(self):
        idb = self.id.encode()[:FWID_MAX - 1]
        return bytes([F_INFO]) + p16(self.session) + p32(len(self.img)) + p16(CHUNK) + \
            p16(self.chunks) + p32(self.crc) + bytes([1 if self.force else 0, len(idb)]) + idb

    def send_info(self, dst=BCAST):
        b = self.info_frame()
        self.info_t = self.now()
        self.send(dst, b, False)

    def send_end(self, dst, win):
        self.send(dst, bytes([F_END]) + p16(self.session) + bytes([self.round & 0xFF]) + p16(win),
                  False)

    def send_chunk(self, dst, idx):
        off = idx * CHUNK
        data = self.img[off:off + CHUNK]
        b = bytes([F_CHUNK]) + p16(self.session) + p16(idx) + p16(len(data)) + data
        # level slots: the broadcast chunks in the envelope (INFO / END /
        # ABORT and the unicast repair plain: a node without the session
        # still hears them, NACKs, and is repaired)
        if self.level and dst == BCAST:
            st = self.send_rbc(dst, b, True)
        else:
            st = self.send(dst, b, True)
        self.tx_chunks += 1
        if st is None or st.startswith("send failed") or st.startswith("refused"):
            self.tx_err += 1
        return st

    def send_abort(self, session):
        self.send(BCAST, bytes([F_ABORT]) + p16(session), False)

    # -- frames in --

    def rx_fota(self, mac, b):
        if not b:
            return
        if b[0] == F_NACK and len(b) >= NACK_HDR and be16(b, 1) == self.session:
            self.nacks += 1
            st, rcvd, missing, nr = b[3], be16(b, 4), be16(b, 6), b[9]
            if len(b) < NACK_HDR + 4 * nr:
                return
            t = self.targets.get(mac)
            if t is None:
                if self.args.verbose:
                    self.log("NACK from %s, not a target" % mac)
                return
            t["answered"], t["silent"], t["erasing"] = True, False, False
            t["st"] = st
            t["rcvd"] = None if rcvd == NACK_ERASING else rcvd
            t["pct"] = 0 if rcvd == NACK_ERASING or not self.chunks else rcvd * 100 // self.chunks
            if rcvd == NACK_ERASING:
                t["erasing"] = True
            elif not missing and st in (ST_COMPLETE, ST_SAME, ST_APPLIED):
                t["done"] = True
            else:
                for k in range(nr):
                    a, z = be16(b, NACK_HDR + 4 * k), be16(b, NACK_HDR + 4 * k + 2)
                    self.uni.update(range(a, min(z, self.chunks - 1) + 1))
                if b[8] & 0x01 and not nr:
                    self.uni.update(range(self.chunks))
            if self.ask == mac:
                self.asked = b
        elif b[0] == F_APPLY_ACK and len(b) >= 8 and be16(b, 1) == self.session and \
                self.apply_wait == mac:
            self.apply_ack = (b[3], be32(b, 4))
            self.apply_wait = None

    def rx_app(self, mac, b, cut):
        # the application frame: type byte, body (multi_role_wsio_app.h)
        if len(b) >= 14 and b[0] == T_CTRL and b[1] == CTRL_ACK and b[5] == CTRL_FSLOT and \
                mac == self.fslot_wait and be16(b, 2) == self.fslot_seq:
            # result, k_self, k_parent, n, slot_ms, s left: as in force on the relay
            # flags: a 13-byte ACK (an image before GROUP) has none; the group
            # MCS (FSLOT byte 11 coding): a 14-byte ACK (before it) None
            self.fslot_ack = (b[6], b[7], b[8], b[9], be16(b, 10), be16(b, 12),
                              b[14] if len(b) >= 15 else 0, b[15] if len(b) >= 16 else None)
            self.fslot_wait = None
        elif len(b) >= 7 and b[0] == T_CTRL and b[1] == CTRL_ACK and b[5] == CTRL_ROOTJOIN and \
                mac == self.rj_wait and be16(b, 2) == self.rj_seq:
            self.rj_ack = b[6]
            self.rj_wait = None
        elif len(b) >= 8 and b[0] == 0x06 and b[1] == 0x01:
            idl = b[7] if len(b) > 7 else 0
            ident = b[8:8 + idl].decode(errors="replace") if len(b) >= 8 + idl else ""
            self.reboots[mac] = ident
            if self.args.verbose:
                self.log("%s rebooted into %s" % (mac, ident or "?"))
        elif len(b) > 1 and b[0] == 0x03 and not cut:
            self.reports[mac] = linkstat_fields(b[1:])

    # -- the session (r_session) --

    def window(self):
        return max(WIN_MIN_MS, min(WIN_MAX_MS, len(self.targets) * WIN_PER_NODE_MS))

    def pending(self):
        return [m for m, t in self.targets.items() if not t["done"]]

    def bcmc_group(self, on):
        if self.args.mode == "bcast":
            self.at("AT+WSIOBCMC=%d" % (0 if on else 1))

    def pass_bcast(self, chunks, label):
        t0 = self.now()
        if self.fslot:
            # the TTL from now (idempotent on the relays)
            self.fslot_refresh()
        self.bcmc_group(True)
        self.on_progress("pass", label=label, pos=0, size=len(chunks), pace_ms=self.pace_ms)
        try:
            if self.fslot:
                # relay slots: one group frame per pace, send to send - every
                # relay's slot has passed before the next one goes; the
                # periodic INFO takes a pace of its own
                self.info_paced = True
                i = 0
                while i < len(chunks):
                    self.pump(self.paced_t + self.pace_ms / 1000.0 - self.now())
                    self.paced_t = self.now()
                    if self.now() - self.info_t >= INFO_EVERY_S:
                        self.send_info()
                        continue
                    self.send_chunk(BCAST, chunks[i])
                    i += 1
                    self.on_progress("chunk", pos=i, size=len(chunks))
                    self.idle_point()
            else:
                for n, i in enumerate(chunks):
                    self.send_chunk(BCAST, i)
                    self.idle_point()
                    if self.pace_ms:
                        self.pump(self.pace_ms / 1000.0)
                    self.on_progress("chunk", pos=n + 1, size=len(chunks))
        finally:
            self.info_paced = False
            self.bcmc_group(False)
        self.log("session %u: %s pass, %u chunk(s) in %u s" % (self.session, label, len(chunks),
                                                              self.now() - t0))

    def do_round(self):
        self.round += 1
        self.uni = set()
        for t in self.targets.values():
            t["answered"] = False
        win = self.window()
        self.send_info()
        self.send_end(BCAST, win)
        self.on_progress("round", round=self.round, window_ms=win)
        # with relay slots the END reaches the last relay's children n slots late
        self.pump(win / 1000.0 + 2.0 + (self.fslot_n * self.fslot_slot / 1000.0
                                        if self.fslot else 0))
        silent = erasing = 0
        for t in self.targets.values():
            if t["done"]:
                continue
            if not t["answered"]:
                t["silent"] = True
                silent += 1
            elif t["erasing"]:
                erasing += 1
        n = len(self.targets)
        self.log("session %u: round %u - %u of %u node(s) complete, %u missing chunk(s) in the union, "
                 "%u erasing, %u silent" % (self.session, self.round, n - len(self.pending()), n,
                                            len(self.uni), erasing, silent))
        self.log("session %u: round %u received by hop %s" % (self.session, self.round,
                                                             self.hop_stats()))
        self.on_progress("round_done", round=self.round, union=len(self.uni), erasing=erasing, silent=silent)

    def hop_values(self):
        """per hop, sorted: the chunks (%) the nodes that answered this round hold
        (cumulative, NACK 'received'; complete ones count 100 %; silent and
        erasing ones are not in it)"""
        by = {}
        for t in self.targets.values():
            if t["done"]:
                pct = 100.0
            elif t["answered"] and t["rcvd"] is not None and self.chunks:
                pct = 100.0 * t["rcvd"] / self.chunks
            else:
                continue
            by.setdefault(t["hop"], []).append(pct)
        return {h: sorted(v) for h, v in by.items()}

    @staticmethod
    def quantile(v, f):
        # nearest rank on the sorted list
        return v[min(len(v) - 1, int(round(f * (len(v) - 1))))]

    def hop_medians(self):
        return {h: self.quantile(v, 0.5) for h, v in self.hop_values().items()}

    def hop_table(self):
        """per hop: targets, answered (in hop_values), median / p25 / p75 %, complete (for a job's view)"""
        by = self.hop_values()
        q = self.quantile
        out = {}
        for t in self.targets.values():
            h = out.setdefault(t["hop"], {"targets": 0, "answered": 0, "complete": 0, "med": None, "p25": None,
                                          "p75": None})
            h["targets"] += 1
            h["complete"] += 1 if t["done"] else 0
        for hop, v in by.items():
            h = out.setdefault(hop, {"targets": 0, "answered": 0, "complete": 0})
            h.update(answered=len(v), med=round(q(v, 0.5), 1), p25=round(q(v, 0.25), 1), p75=round(q(v, 0.75), 1))
        return out

    def hop_stats(self):
        """per hop: n, median, p25, p75 (hop_values())"""
        by = self.hop_values()
        if not by:
            return "- (no answer)"
        q = self.quantile
        return " | ".join("hop%d n=%d med %.0f%% p25 %.0f%% p75 %.0f%%" % (
            hop, len(v), q(v, 0.5), q(v, 0.25), q(v, 0.75)) for hop, v in sorted(by.items()))

    def repair_one(self, mac):
        t = self.targets[mac]
        for _ in range(self.args.repair_queries):
            self.ask, self.asked = mac, None
            for _ in range(3):
                self.round += 1
                self.send_end(mac, 0)
                if self.pump(1.5, lambda: self.asked is not None):
                    break
            self.ask = None
            if self.asked is None:
                t["silent"] = True
                return
            if t["done"] or t["erasing"]:
                return
            b, noack = self.asked, 0
            for k in range(b[9]):
                a, z = be16(b, NACK_HDR + 4 * k), be16(b, NACK_HDR + 4 * k + 2)
                for i in range(a, min(z, self.chunks - 1) + 1):
                    st = self.send_chunk(mac, i)
                    noack = 0 if st == "acked" else noack + 1
                    if noack >= NOACK_LIMIT:
                        return

    # -- relay down-forward slots (CTRL FSLOT) --

    def relays(self):
        """the tree table's relays with children (any order; topo_order() sorts)"""
        parents = {p for (_, p, _) in self.tree.values() if p}
        return [m for m, (_, _, ch) in self.tree.items() if (ch or 0) > 0 or m in parents]

    def fslot_body(self, k, kp, n, slot_ms, ttl_s, flags, mcs=None):
        """mcs: byte 11, the group MCS (FSLOT coding; None: not sent - an
        11-byte body as before)"""
        self.fslot_seq = random.randint(1, 0xFFFF)
        return bytes([T_CTRL, CTRL_FSLOT]) + p16(self.fslot_seq) + bytes([k, kp, n]) + \
            p16(slot_ms) + p16(ttl_s) + bytes([flags]) + \
            (bytes([mcs]) if mcs is not None else b"")

    def fslot_send(self, mac, k, kp, n, slot_ms, ttl_s, flags=0):
        """one FSLOT to a relay (sendhex: the CTRL application frame), ACKed, retried;
        a set carries --group-mcs; its answer (result, k_self, k_parent, n, slot_ms,
        s left, flags, group MCS or None) or None"""
        body = self.fslot_body(k, kp, n, slot_ms, ttl_s, flags,
                               self.group_wire() if k or flags & FSLOT_F_LEVEL else None)
        for _ in range(FSLOT_TRIES):
            self.fslot_wait, self.fslot_ack = mac, None
            self.con.cmd("sendhex %s %s" % (mac, binascii.hexlify(body).decode()))
            if self.pump(1.5, lambda: self.fslot_ack is not None):
                break
        self.fslot_wait = None
        return self.fslot_ack

    def children(self, m):
        """a relay's children: the table's count, else the nodes naming it parent"""
        ch = self.tree[m][2]
        if ch is None:
            ch = sum(1 for (_, p, _) in self.tree.values() if p == m)
        return max(ch, 1)

    def fslot_setup(self):
        """every relay with children gets a block of grid slots (plan_slots(),
        parent before child); k_parent sent is the parent's window end. Copies
        (default): the relay re-sends one unicast copy per child (bcmc_as_uni);
        group (--relay-group, FSLOT flag GROUP): one group frame (pair)"""
        rel, out = topo_order(self.tree, self.relays())
        for m in out:
            self.log("relay slots: WARNING %s hop %d: its parent chain (%s) does not reach the root "
                     "in the table - no slot, it re-sends at once" % (
                         m, self.tree[m][0], self.tree[m][1] or "?"))
        if not rel:
            self.log("relay slots: no relay with children in the tree table - none set")
            self.pace_ms = self.args.pace if self.args.pace is not None else 20
            return
        group = self.args.relay_group
        flags = FSLOT_F_GROUP if group else 0
        ch = {m: self.children(m) for m in rel}
        par = {m: self.tree[m][1] for m in rel}
        unit = self.grp_ms() if group else self.args.copy_ms
        copies = {m: 1 for m in rel} if group else ch
        slot, p = plan_slots(rel, par, copies, self.args.slot_ms, unit, group)
        if slot is None:
            self.log("relay slots: %u relay(s) need more than 255 slots even at %u ms - none set"
                     % (len(rel), FSLOT_SLOT_MAX_MS))
            self.pace_ms = self.args.pace if self.args.pace is not None else 20
            return
        n = p["n"]
        if slot != self.args.slot_ms:
            self.log("relay slots: %u slots at %u ms exceed 255: slot raised to %u ms" % (
                plan_slots(rel, par, copies, self.args.slot_ms, unit, group, False)[1]["n"],
                self.args.slot_ms, slot))
        root_w = self.root_width(slot)
        pace = int(math.ceil((n + root_w) * slot * PACE_MARGIN))
        ttl = self.args.slot_ttl
        if ttl is None:
            ttl = min(65535, max(FSLOT_TTL_MIN_S, int(1.5 * self.pass_est_s(pace, n, slot))))
        self.log("relay slots: mode %s, %u relay(s), slot %u ms, %.1f ms per %s, n %u, TTL %u s" % (
            ("group (%s per re-send)" % ("one group frame" if self.args.group_frames == 1
                                         else "one group frame pair")) if group
            else "copies (one unicast copy per child)", len(rel), slot, unit,
            "re-send" if group else "copy", n, ttl))
        self.log("relay slots:   relay             hop children width jitter block   k k_parent_eff "
                 "parent")
        for m in rel:
            q = p[m]
            self.log("relay slots:   %s %3d %8u %5u %6u %5u %3u %12u %s" % (
                m, self.tree[m][0], ch[m], q["w"], q["j"], q["a"], q["k"], q["kpe"],
                par[m] or "?"))
        failed = set()
        for m in rel:
            q = p[m]
            # a parent without a slot re-sends at once: its children count from the root
            kpe = 0 if par[m] in failed else q["kpe"]
            self.fslot_tried.add(m)
            a = self.fslot_send(m, q["k"], kpe, n, slot, ttl, flags)
            if a and a[0] == 0 and a[1] == q["k"]:
                self.fslot[m] = (q["k"], kpe, n, slot, ttl, flags)
                if group and not a[6] & FSLOT_F_GROUP:
                    self.log("relay slots: WARNING %s took the slot but not GROUP (older image): "
                             "it re-sends a copy per child (%u)" % (m, ch[m]))
                wire = self.group_wire()
                if wire is not None and a[7] != wire:
                    # its re-send at the robust rate: longer than its width
                    c = self.chunk_len()
                    rob = group_ms(c, phy_air_ms(*group_phy(None, self.args.ch_bw,
                                                            group_mpdu(c)), mpdu=group_mpdu(c)),
                                   self.args.group_frames)
                    self.log("relay slots: WARNING %s took the slot but %s (older image?): its "
                             "re-send ~%.0f ms at its own group MCS, its width %u ms" % (
                                 m, "not the group MCS" if not a[7] else
                                 "group MCS byte %u (asked %u)" % (a[7], wire), rob, q["w"] * slot))
            else:
                failed.add(m)
                self.log("relay slots: %s: %s - FSLOT 0 sent, its children count from the root" % (
                    m, "no answer" if not a else FSLOT_RES[a[0]] if a[0] < len(FSLOT_RES)
                    else "result %u" % a[0]))
                # it may have taken the slot and only its ACK got lost
                self.con.cmd("sendhex %s %s" % (m, binascii.hexlify(
                    self.fslot_body(0, 0, 0, 0, 0, 0)).decode()))
        self.fslot_n, self.fslot_slot = n, slot
        if failed:
            self.log("relay slots: WARNING %u relay(s) without a slot re-send at once and contend "
                     "with the others: %s" % (len(failed), ",".join(sorted(failed))))
        if not self.fslot:
            self.pace_ms = self.args.pace if self.args.pace is not None else 20
            self.log("relay slots: none set, pace %u ms" % self.pace_ms)
            return
        self.log("relay slots: pace = (n + root %u) x slot_ms x %.2f = (%u + %u) x %u x %.2f = %u ms "
                 "(%u chunk(s): first pass ~%u s)" % (root_w, PACE_MARGIN, n, root_w, slot,
                                                      PACE_MARGIN, pace, self.chunks,
                                                      self.chunks * pace // 1000))
        if self.args.pace is not None and self.args.pace < pace:
            self.log("relay slots: WARNING --pace %u is below %u ms, %u ms used" % (self.args.pace,
                                                                                 pace, pace))
            self.pace_ms = pace
        else:
            self.pace_ms = self.args.pace if self.args.pace is not None else pace

    def level_setup(self):
        """--level-slots W: a level-slot session (CTRL FSLOT, flag LEVEL, W in
        slot_ms) on every target - a leaf needs it as much as a relay: off, a
        node does not take the envelope -, deepest hop first, each ACKed; the
        root's pace (depth + 1) x W x PACE_MARGIN, depth the deepest hop in the
        tree table. A target without it (no answer, an older image) gets the
        chunks by the NACK rounds' unicast repair."""
        w = self.level
        hops = [h for (h, _, _) in self.tree.values() if h > 0] + \
               [t["hop"] for t in self.targets.values() if t["hop"] > 0]
        depth = max(hops) if hops else 1
        pace = int(math.ceil((depth + 1) * w * PACE_MARGIN))
        ttl = self.args.slot_ttl
        if ttl is None:
            ttl = min(65535, max(FSLOT_TTL_MIN_S,
                                 int(1.5 * self.pass_est_s(pace, depth + 1, w))))
        flags = FSLOT_F_LEVEL | (FSLOT_F_GROUP if self.args.relay_group else 0)
        self.log("level slots: W %u ms, depth %u, %u target(s), the root's copies %u (1..%u ms "
                 "apart), TTL %u s%s" % (w, depth, len(self.targets), self.args.level_dup,
                                        LEVEL_JITTER_MS, ttl,
                                        ", every relay forward one group frame" if
                                        self.args.relay_group else ""))
        failed, hop_seen = [], {}
        for m in sorted(self.targets, key=lambda x: (-self.targets[x]["hop"], x)):
            self.fslot_tried.add(m)
            a = self.fslot_send(m, 0, 0, 0, w, ttl, flags)
            if a and a[0] == 0 and a[6] & FSLOT_F_LEVEL:
                self.fslot[m] = (0, 0, 0, w, ttl, flags)
                h = a[1] - 256 if a[1] > 127 else a[1]
                hop_seen[h] = hop_seen.get(h, 0) + 1
            else:
                failed.append(m)
                self.log("level slots: %s: %s - it gets the chunks by the repair" % (
                    m, "no answer" if not a else
                    "no LEVEL in its ACK (older image)" if a[0] == 0 else
                    FSLOT_RES[a[0]] if a[0] < len(FSLOT_RES) else "result %u" % a[0]))
        self.log("level slots: %u of %u on, by the hop they window by: %s" % (
            len(self.fslot), len(self.targets),
            " ".join("hop%d:%u" % (h, hop_seen[h]) for h in sorted(hop_seen)) or "-"))
        self.fslot_n, self.fslot_slot = depth + 1, w
        if not self.fslot:
            self.pace_ms = self.args.pace if self.args.pace is not None else 20
            self.log("level slots: none on, pace %u ms" % self.pace_ms)
            return
        if self.args.pace is not None and self.args.pace < pace:
            self.log("level slots: WARNING --pace %u is below %u ms, %u ms used" % (
                self.args.pace, pace, pace))
            self.pace_ms = pace
        else:
            self.pace_ms = self.args.pace if self.args.pace is not None else pace
        self.log("level slots: pace = (depth %u + 1) x W %u x %.2f = %u ms, used %u ms (%u chunk(s): "
                 "first pass ~%u s)" % (depth, w, PACE_MARGIN, pace, self.pace_ms, self.chunks,
                                        self.chunks * self.pace_ms // 1000))

    def chunk_len(self):
        return min(CHUNK, len(self.img)) if self.img else CHUNK

    def root_width(self, slot):
        """the root's own send of a chunk, in slots: bcast a group pair, copies one
        unicast copy per first-hop station"""
        if self.args.mode == "bcast":
            ms = self.grp_ms()
        else:
            hop1 = sum(1 for (hop, _, _) in self.tree.values() if hop == 1) or 1
            ms = hop1 * self.args.copy_ms
        return int(math.ceil(ms / float(slot)))

    def pass_est_s(self, pace_ms, n, slot):
        """what a slot has to last: one pass of every chunk and its END round
        (every pass sends the FSLOTs again), plus the erase wait before the
        first. Short on purpose: a relay the clear misses holds the
        stream's frames only that long."""
        rnd = self.window() / 1000.0 + 2.0 + n * slot / 1000.0
        return self.args.erase_wait + self.chunks * pace_ms / 1000.0 + rnd

    def fslot_refresh(self):
        """the slots again (same values): a new TTL from now"""
        miss = []
        for m in sorted(self.fslot):
            k, kp, n, slot, ttl, flags = self.fslot[m]
            a = self.fslot_send(m, k, kp, n, slot, ttl, flags)
            if not (a and a[0] == 0 and (a[6] & FSLOT_F_LEVEL if flags & FSLOT_F_LEVEL
                                         else a[1] == k)):
                miss.append(m)
        if miss:
            self.log("relay slots: refresh not ACKed by %s (the slot set before runs on to its TTL)"
                     % ",".join(miss))

    def fslot_clear(self):
        """FSLOT 0 0 0 0 to every relay an FSLOT went to (a relay that does not
        answer drops its slot by itself after the TTL)"""
        todo = sorted(set(self.fslot) | self.fslot_tried)
        if not todo:
            return
        left = []
        for m in todo:
            a = self.fslot_send(m, 0, 0, 0, 0, 0)
            if a and a[0] == 0 and not a[1]:
                self.fslot.pop(m, None)
                self.fslot_tried.discard(m)
            else:
                left.append(m)
        for m in left:
            self.fslot_tried.discard(m)
            self.fslot.setdefault(m, (0, 0, 0, 0, 0, 0))
        self.log("relay slots cleared%s" % (
            "" if not left else "; no answer, their slot ends after its TTL: " + ",".join(left)))

    # run(), split: prepare() (air time, slots, the root's group settings), broadcast() (INFO, the erase wait, the
    # passes and union rounds, then the broadcast part's settings undone), repair() (the unicast sweeps), done()

    def prepare(self):
        self.round = 0
        if self.args.group_mcs is not None:
            for ln in air_table(self.chunk_len(), [self.args.ch_bw], self.args.slot_ms,
                                self.args.group_frames):
                self.log("airtime: " + ln)
        self.log("airtime: model %s, %.2f ms a frame, %.1f ms a re-send (%u frame(s) + %u ms)" % (
            self.air_model(), self.grp_air(), self.grp_ms(), self.args.group_frames,
            GROUP_MARGIN_MS))
        if self.args.relay_slots == "auto":
            self.fslot_setup()
        elif self.level:
            self.level_setup()
        self.root_mcs(True)
        self.root_bcbuf(True)

    def broadcast(self):
        n = len(self.targets)
        self.log("session %u: image %s %u B %u chunks crc %08x to %u node(s), mode %s, pace %u ms, "
                 "erase wait %u s" % (self.session, self.id or "?", len(self.img), self.chunks,
                                      self.crc, n, self.args.mode, self.pace_ms, self.args.erase_wait))
        self.t_start = self.now()
        self.in_session = True
        for _ in range(3):
            self.send_info()
            self.pump(0.3)
        self.on_progress("erase_wait", seconds=self.args.erase_wait)
        self.pump(self.args.erase_wait)
        # --bcast-passes: the whole image again, an END round after each (the
        # hop line), until N passes or every hop's median >= --bcast-until-med;
        # then the union rounds as before (BCAST_ROUNDS of their own: base)
        passes, full, base = max(1, self.args.bcast_passes), 1, 0
        self.on_progress("passes", full=1, passes=passes)
        self.pass_bcast(list(range(self.chunks)), "first" if passes == 1 else
                        "full 1/%u" % passes)
        while True:
            self.do_round()
            self.idle_point()
            if not self.pending():
                break
            if full and full < passes:
                med = self.hop_medians()
                until = self.args.bcast_until_med
                self.log("session %u: after full pass %u/%u: complete %u of %u, hop medians %s" % (
                    self.session, full, passes, n - len(self.pending()), n,
                    " ".join("hop%d %.0f%%" % (h, med[h]) for h in sorted(med)) or "-"))
                if until and med and min(med.values()) >= until:
                    self.log("session %u: every hop's median >= %u%%: no more full passes" % (
                        self.session, until))
                    full, base = 0, self.round - 1
                else:
                    full += 1
                    self.on_progress("passes", full=full, passes=passes)
                    self.pass_bcast(list(range(self.chunks)), "full %u/%u" % (full, passes))
                    base = self.round
                    continue
            full = 0
            if self.round - base > BCAST_ROUNDS or not self.uni or len(self.pending()) < 2:
                break
            self.on_progress("passes", full=None, passes=passes, union=len(self.uni))
            self.pass_bcast(sorted(self.uni), "repair")

    def broadcast_end(self):
        """the broadcast part is over: the unicast repair and the APPLY need no
        slot, nor the group MCS, nor the root's buffering off"""
        self.root_mcs(False)
        self.root_bcbuf(False)
        self.fslot_clear()

    def repair(self):
        if self.t_start is None:
            self.t_start = self.now()
        self.in_session = True
        sweeps = self.args.repair_sweeps
        for sweep in range(sweeps):
            if not self.pending():
                break
            todo = self.pending()
            for i, mac in enumerate(todo):
                self.on_progress("repair", sweep=sweep + 1, sweeps=sweeps, pos=i, size=len(todo), mac=mac)
                self.repair_one(mac)
                self.idle_point()
            erasing = [m for m in self.pending() if self.targets[m]["erasing"]]
            if erasing and sweep + 1 < sweeps:
                self.pump(15)

    def done(self):
        self.in_session = False
        n = len(self.targets)
        p = self.pending()
        self.log("session %u DONE in %u s: complete %u of %u, incomplete %u (silent %u); chunks sent %u "
                 "(tx error %u), NACKs %u" % (self.session, self.now() - (self.t_start or self.now()), n - len(p), n,
                                              len(p), sum(1 for m in p if self.targets[m]["silent"]),
                                              self.tx_chunks, self.tx_err, self.nacks))
        for m in p:
            t = self.targets[m]
            self.log("  incomplete %s hop %d: %s %u%%%s" % (
                m, t["hop"], ST_NAMES[t["st"]] if t["st"] is not None and t["st"] < 6 else "-",
                t["pct"], " (silent)" if t["silent"] else ""))

    def run(self):
        self.prepare()
        self.broadcast()
        self.broadcast_end()
        self.repair()
        self.done()

    def abort(self):
        """the tool's Ctrl-C in send: ABORT x3 (the control is off: these must go out)"""
        self.in_session = False
        for _ in range(3):
            self.send_abort(self.session)
            self.pump(0.2)
        self.log("session %u aborted" % self.session)

    def cleanup(self):
        """the tool's `finally` of send: the root's group MCS and buffering back, the slots cleared"""
        if self.root_mcs_found is not None:
            try:
                self.root_mcs(False)
            except Exception:  # noqa: BLE001
                self.log("root: WARNING group mcs not put back (AT+WBCMCMCS=%d)" % self.root_mcs_found)
        if self.root_bcbuf_found is not None:
            try:
                self.root_bcbuf(False)
            except Exception:  # noqa: BLE001
                self.log("root: WARNING dtim bcmc buffering not put back (AT+WBCMCBUF=%d)" %
                         self.root_bcbuf_found)
        if self.fslot or self.fslot_tried:
            try:
                self.fslot_clear()
            except Exception:  # noqa: BLE001
                self.log("relay slots: clear interrupted - the relays drop their slot after its TTL")

    # -- apply (r_apply) --

    def _apply_send(self, macs, frame, accepted):
        for i, m in enumerate(macs):
            self.on_progress("apply", pos=i, size=len(macs), mac=m)
            self.apply_ack = None
            for _ in range(3):
                self.apply_wait = m
                self.apply_sent = True      # from here on an ABORT could meet a node that took the APPLY
                self.send(m, frame, True)
                if self.pump(1.5, lambda: self.apply_ack is not None):
                    break
            self.apply_wait = None
            if self.apply_ack and self.apply_ack[0] == 0:
                accepted.append(m)
                self.applied[m] = (True, self.apply_ack[1])
                self.applied_at[m] = self.now() + self.apply_ack[1] / 1000.0
                self.log("apply %s: ok, reboot in %u ms" % (m, self.apply_ack[1]))
            else:
                self.applied[m] = (False, None if not self.apply_ack else self.apply_ack[0])
                self.log("apply %s: %s" % (m, "no answer" if not self.apply_ack else
                                            "image not complete" if self.apply_ack[0] == 1 else
                                            "not in this session"))

    def apply(self, delay, spread, hop_step, every, wait):
        macs = [m for m, t in self.targets.items() if every or t["done"]]
        macs.sort(key=lambda m: -self.targets[m]["hop"])
        hops = max([self.targets[m]["hop"] for m in macs] + [1])
        fixed = delay + (hops - 1) * hop_step
        if fixed > APPLY_MAX_S:
            self.log("apply: delay %u s + hop steps %u s past %u s (the nodes' %u s session idle "
                     "close drops the reboot): not sent" % (delay, fixed - delay, APPLY_MAX_S,
                                                            SESSION_IDLE_S))
            raise FotaError("apply: delay + hop steps past %u s" % APPLY_MAX_S)
        if fixed + spread > APPLY_MAX_S:
            self.log("apply: WARNING spread %u s -> %u s (longest delay kept <= %u s, under the "
                     "nodes' %u s session idle close)" % (spread, APPLY_MAX_S - fixed,
                                                          APPLY_MAX_S, SESSION_IDLE_S))
            spread = APPLY_MAX_S - fixed
        ok, latest, accepted = 0, 0, []
        frame = bytes([F_APPLY]) + p16(self.session) + p16(delay) + p16(spread) + \
            bytes([hop_step & 0xFF])
        # every complete target gets its APPLY: a skip / abort asked meanwhile waits for the REBOOT watch below
        # (half the targets on the new image and half not is the one result an operator cannot undo)
        was, self.ctl.enabled = self.ctl.enabled, False
        try:
            self._apply_send(macs, frame, accepted)
        finally:
            self.ctl.enabled = was
        for m in accepted:
            ok += 1
            latest = max(latest, self.applied[m][1])
        self.log("apply: %u of %u node(s) accepted, the last reboots in %u s" % (ok, len(macs),
                                                                               (latest + 999) // 1000))
        if not wait:
            return accepted
        end = self.now() + latest / 1000.0 + wait
        by_info = getattr(self.args, "node_info", False) and self.id
        self.log("watching the %s for %s, at most %u s" % ("node info (and REBOOT events)" if by_info else
                                                           "REBOOT events", self.id, end - self.now()))
        self.on_progress("reboot_wait", seconds=end - self.now(), accepted=len(accepted))
        if by_info:
            self.watch_info(accepted, end)
        else:
            self.pump(end - self.now(),
                      lambda: all(self.reboots.get(m) == self.id for m in accepted))
        applied = [m for m in self.targets if self.reboots.get(m) == self.id]
        miss = [m for m in self.targets if self.reboots.get(m) != self.id]
        self.log("fota session %u result: applied %u/%u, missing: %s" % (
            self.session, len(applied), len(self.targets), ",".join(miss) if miss else "none"))
        return accepted

    def watch_info(self, macs, end):
        """the reboot watch by the SDK node info: each accepted target whose reboot is due (APPLY_ACK delay +
        NODE_INFO_BOOT_S) and that is not seen on the new image yet is asked for its node info, one at a time, again
        every NODE_INFO_EVERY_S until its identity is the session's or the watch ends; a REBOOT event counts too"""
        def booted(m):
            return self.reboots.get(m) == self.id
        asked = {}
        while self.now() < end and not all(booted(m) for m in macs):
            self.idle_point()
            due = [m for m in macs if not booted(m) and
                   self.now() >= self.applied_at.get(m, 0) + NODE_INFO_BOOT_S and
                   self.now() - asked.get(m, -1e9) >= NODE_INFO_EVERY_S]
            for m in due:
                if self.now() >= end or booted(m):
                    continue
                asked[m] = self.now()
                info = self.node_info(m, min(NODE_INFO_WAIT_S, max(0.1, end - self.now())))
                if info is not None and info.get("fw") == self.id:
                    self.reboots[m] = info["fw"]
                    if self.args.verbose:
                        self.log("%s runs %s (node info, boot %s)" % (m, self.id, info.get("boots")))
            if not due:
                self.pump(min(1.0, max(0.0, end - self.now())), lambda: all(booted(m) for m in macs))

    def node_info(self, mac, wait=NODE_INFO_WAIT_S):
        """the SDK node info of one node (AT+WSIOTREE="<mac>" -> +WSIONODE): its answer (the parsed dict) or None.
        A query the root refuses at once (ERROR: no route to the node yet - it is still re-joining -, or the root
        busy with another) is sent again after NODE_INFO_RETRY_S, NODE_INFO_TRIES in all, within `wait`; before,
        that ERROR used up the whole wait and the node counted silent."""
        mac = mac.upper()
        self.infos.pop(mac, None)
        end = self.now() + wait
        ask = getattr(self.con, "info", None)
        for i in range(NODE_INFO_TRIES):
            self.at_resp = []
            if ask is not None:
                ask(mac)
            else:
                self.con.cmd('at AT+WSIOTREE="%s"' % mac)
            self.pump(max(0.0, end - self.now()), lambda: mac in self.infos or "ERROR" in self.at_resp)
            if mac in self.infos or "ERROR" not in self.at_resp or i + 1 >= NODE_INFO_TRIES:
                break
            if end - self.now() <= NODE_INFO_RETRY_S:
                break
            self.pump(NODE_INFO_RETRY_S, lambda: mac in self.infos)
        return self.infos.get(mac)

    def idle_point(self):
        """nothing of the session in flight: the job's own work there (its idle hook), never an error of the session"""
        if self.idle is None:
            return
        try:
            if not self.idle():
                return              # not due: nothing sent
        except Exception:  # noqa: BLE001
            pass
        # what came meanwhile is handled now, and the idle work's own AT answer (its OK) must not end the session's
        # next AT command
        while True:
            ln = self.con.line(0)
            if not ln:
                break
            self.handle(*ln)
        self.at_resp = []

    # -- missing (the census) --

    def census(self, ident, spread_ms=0):
        """the tool's `missing`: a report request to every node (CTRL GET REPORT | NOACK with a spread), or with
        node_info each target's SDK node info, then who runs `ident`, who runs something else, and the targets that
        did not answer. -> (running, other, silent)"""
        self.reports = {}
        if getattr(self.args, "node_info", False):
            def take(mm, info):
                self.reports[mm] = {"fw": info.get("fw", ""), "fota": info.get("fota"), "board": 0,
                                    "boots": info.get("boots")}

            # a target the reboot watch saw on the image already runs it; every other one is asked, the ones
            # that did not answer again in later rounds (nodes still re-joining after the reboot); an answer that
            # came late (after its query's wait, while another node was asked) counts in the round it came
            for mm in self.targets:
                if ident and self.reboots.get(mm) == ident and mm in self.infos:
                    take(mm, self.infos[mm])
            rounds = max(1, int(getattr(self.args, "census_rounds", CENSUS_ROUNDS) or 1))
            t_census = self.now()
            for rnd in range(rounds):
                macs = sorted(mm for mm in self.targets if mm not in self.reports)
                if not macs:
                    break
                if rnd:
                    self.log("census: round %u/%u for %u target(s) without an answer" % (rnd + 1, rounds, len(macs)))
                    self.pump(CENSUS_ROUND_GAP_S)
                self.on_progress("census_wait", seconds=len(macs) * NODE_INFO_WAIT_S, round=rnd + 1, rounds=rounds)

                def late():
                    for x in list(self.targets):
                        if x not in self.reports and x in self.infos and self.infos_at.get(x, -1e9) >= t_census:
                            take(x, self.infos[x])
                for mm in macs:
                    self.idle_point()
                    late()
                    if mm in self.reports:
                        continue
                    info = self.node_info(mm)
                    if info is not None:
                        take(mm, info)
                late()
        else:
            spread = spread_ms or max(3000, min(60000, 50 * len(self.targets)))
            seq = random.randint(1, 0xFFFF)
            # CTRL GET REPORT|NOACK with a spread (multi_role_wsio_app.h)
            self.con.cmd("sendhex all 0502%04x03%04x" % (seq, spread))
            self.on_progress("census_wait", seconds=spread / 1000.0 + 5)
            self.pump(spread / 1000.0 + 5)
        run = sorted(mm for mm, r in self.reports.items() if r["fw"] == ident)
        other = {mm: r["fw"] for mm, r in self.reports.items() if r["fw"] != ident}
        silent = sorted(mm for mm in self.targets if mm not in self.reports)
        self.log("running %s: %u; other: %s; no report: %s" % (
            ident, len(run), ",".join("%s(%s)" % (r["board"] or mm, r["fw"] or "?") for mm, r in
                                      sorted(self.reports.items()) if r["fw"] != ident) or "none",
            ",".join(silent) or "none"))
        return run, other, silent


def linkstat_fields(b):
    """field 21 identity, 16 FOTA state | percent << 8, 20 board (protobuf walk)"""
    out = {"fw": "", "fota": None, "board": 0}
    i = 0

    def varint():
        nonlocal i
        v = s = 0
        while i < len(b):
            c = b[i]
            i += 1
            v |= (c & 0x7F) << s
            if not c & 0x80:
                return v
            s += 7
        raise ValueError

    try:
        while i < len(b):
            key = varint()
            f, wt = key >> 3, key & 7
            if wt == 0:
                v = varint()
                if f == 16:
                    out["fota"] = v
                elif f == 20:
                    out["board"] = v
            elif wt == 2:
                n = varint()
                if f == 21:
                    out["fw"] = b[i:i + n].decode(errors="replace")
                i += n
            elif wt == 5:
                i += 4
            elif wt == 1:
                i += 8
            else:
                break
    except ValueError:
        pass
    return out


def image_info(img):
    """The tool's read_image() on bytes: (image, CRC-32, identity) - the identity as the firmware reads it
    (fwlib.scan_fwid: what follows "\\x01CANOPY-FWID:", else "")."""
    if not img or len(img) > MAX_CHUNKS * CHUNK:
        raise FotaError("image size %u: 1 .. %u" % (len(img), MAX_CHUNKS * CHUNK))
    return img, zlib.crc32(img) & 0xFFFFFFFF, scan_fwid(img)


def get_targets(fota, macs=None, tree=False, timeout=15):
    """the targets: `macs` (with their hop, {MAC: hop}), else the root's tree table; tree: the table also with a
    list (relay slots need the topology). A MAC is upper case, as wsio-console prints it."""
    if macs:
        for m, hop in macs.items():
            t = fota.targets.setdefault(m.upper(), fota.new_target())
            if hop is not None:
                t["hop"] = hop
        if not tree:
            return
        fota.tree_fill = False
    fota.tree_n = None
    fota.con.cmd("tree")
    if not fota.pump(timeout, lambda: fota.tree_n is not None):
        raise FotaError("no answer to 'tree' from the root")
    fota.tree_fill = True
    if macs:
        for m, t in fota.targets.items():
            if m in fota.tree:
                t["hop"] = fota.tree[m][0]


def check_send_options(a, img_len):
    """The tool's checks of `send` (main()), and its defaults that depend on the image."""
    if not 1 <= a.bcast_passes <= 50 or not 0 <= a.bcast_until_med <= 100:
        raise FotaError("bcast_passes 1..50, bcast_until_med 0..100")
    if a.mode not in ("bcast", "copies") or a.relay_slots not in ("off", "auto"):
        raise FotaError("mode bcast|copies, relay_slots off|auto")
    if a.ch_bw not in (1, 2, 4) or a.group_frames not in (1, 2):
        raise FotaError("ch_bw 1|2|4, group_frames 1|2")
    if a.group_mcs is not None and not (0 <= a.group_mcs <= 7 or a.group_mcs == 10):
        raise FotaError("group_mcs 0..7 or 10")
    if not 1 <= a.repair_sweeps <= 10 or not 1 <= a.repair_queries <= 20:
        raise FotaError("repair_sweeps 1..10, repair_queries 1..20")
    if a.pace is not None and not 1 <= a.pace <= 5000:
        raise FotaError("pace 1..5000 ms")
    if a.erase_wait is None:
        a.erase_wait = ((img_len + 4095) // 4096) // 5 + 5
    elif not 0 <= a.erase_wait <= 600:
        raise FotaError("erase_wait 0..600 s")
    if a.relay_slots == "auto":
        if a.copy_ms is None:
            a.copy_ms = copy_ms_default(min(CHUNK, img_len))
        if not 1 <= a.slot_ms <= FSLOT_SLOT_MAX_MS or a.copy_ms < 1 or \
                (a.slot_ttl is not None and not 0 <= a.slot_ttl <= 65535):
            raise FotaError("slot_ms 1..%u, copy_ms >= 1, slot_ttl 0..65535" % FSLOT_SLOT_MAX_MS)
    if a.level_slots is not None:
        if a.relay_slots == "auto" or a.mode != "bcast" or \
                not 1 <= a.level_slots <= LEVEL_W_MAX_MS or not 1 <= a.level_dup <= 4 or \
                (a.slot_ttl is not None and not 0 <= a.slot_ttl <= 65535):
            raise FotaError("level_slots 1..%u ms, not with relay_slots auto, mode bcast; level_dup 1..4, "
                            "slot_ttl 0..65535" % LEVEL_W_MAX_MS)
    if not 0 <= a.delay <= 65535 or not 0 <= a.spread <= 65535 or not 0 <= a.hop_step <= 255 or \
            not 0 <= a.wait <= 7200:
        raise FotaError("delay 0..65535, spread 0..65535, hop_step 0..255, wait 0..7200 s")


def air_ms(chunk=CHUNK):
    """a chunk's frame at MCS10, 1 MHz (1024 B: 56.6 ms)"""
    return (chunk + GRP_HDR) * 8.0 / GRP_KBPS


def copy_ms_default(chunk=CHUNK):
    """one unicast copy of a chunk: air time plus SLOT_MARGIN_MS for the ACK and
    the backoff (1024 B: 71.6 -> 72)"""
    return int(math.ceil(air_ms(chunk) + SLOT_MARGIN_MS))


def group_ms(chunk=CHUNK, air=None, frames=2):
    """a group re-send: the driver's 3-address + 4-address pair of the frame (frames
    1: the 4-address one alone) plus GROUP_MARGIN_MS; air a frame's air time
    (None: air_ms(), 1024 B: 123.3 ms the pair)"""
    return frames * (air_ms(chunk) if air is None else air) + GROUP_MARGIN_MS


def group_mpdu(chunk=CHUNK):
    """a chunk's group MPDU as the LMAC schedules it: an A-MPDU (+ delimiter)
    over 511 B (lmac_queue_manager_11ah.c MPDU_LEN_THRESHOLD)"""
    n = chunk + MPDU_HDR
    return n + DELIMITER if n > MPDU_AGG_TH else n


def group_phy(mcs, ch_bw, mpdu):
    """(MHz, MCS) the LMAC sends a group MPDU of mpdu bytes at, the operating
    bandwidth ch_bw (lmac_queue_manager_11ah.c lmac_sched): mcs None = the
    robust default, MCS 10 (mgmt_mcs10_permit); 0..7 at ch_bw, 10 at 1 MHz.
    A group frame is never fragmented: one longer than the MCS's 511 symbols
    (MAX_UL_BYTES) climbs from MCS 10/0 to the narrowest bandwidth whose MCS 0
    holds it (at most ch_bw), then takes the lowest MCS that holds it
    (_lmac_sched_handle_fragment(), find_suitable_mcs())"""
    if mcs is None:
        mcs = 10
    bw = 1 if mcs == 10 else ch_bw
    if mpdu > MAX_UL_BYTES[bw][mcs]:
        if mcs in (0, 10) and bw != ch_bw:
            while bw < ch_bw and mpdu > MAX_UL_BYTES[bw][0]:
                bw *= 2
        mcs = next((i for i in range(11) if MAX_UL_BYTES[bw][i] >= mpdu), 0)
    return bw, mcs


def phy_kbps(bw, mcs):
    return BITS_PER_SYMBOL[bw][mcs] * 1000 // SYM_US


def phy_air_ms(bw, mcs, mpdu):
    """one PPDU: the preamble and ceil((16 + 8 x mpdu + 6) / bits per symbol)
    40 us symbols (long GI, one stream)"""
    nsym = (16 + 8 * mpdu + 6 + BITS_PER_SYMBOL[bw][mcs] - 1) // BITS_PER_SYMBOL[bw][mcs]
    return (PREAMBLE_US[bw] + nsym * SYM_US) / 1000.0


def air_table(chunk, ch_bws, slot_ms, frames):
    """per operating bandwidth and --group-mcs: what the LMAC sends a chunk's
    group frame at, its air time, a re-send and its width in slots"""
    mpdu = group_mpdu(chunk)
    out = ["a %u B chunk's group frame: MPDU %u B%s; a re-send = %u frame(s) + %u ms; "
           "slot %u ms" % (chunk, mpdu, " (A-MPDU)" if mpdu > MPDU_AGG_TH else "", frames,
                           GROUP_MARGIN_MS, slot_ms),
           "(default): the group MCS left alone - what the LMAC sends, send's air time model "
           "without --group-mcs",
           "--legacy-airtime (the model before): MCS10 1 MHz %u kbps, %.1f ms a frame, %.1f ms "
           "a re-send" % (GRP_KBPS, air_ms(chunk), group_ms(chunk, None, frames)),
           "ch  --group-mcs  sent at        kbps  frame ms  re-send ms  width"]
    for ch in ch_bws:
        for mcs in [None] + ([10] + list(range(8))):
            bw, eff = group_phy(mcs, ch, mpdu)
            air = phy_air_ms(bw, eff, mpdu)
            re_ms = group_ms(chunk, air, frames)
            out.append("%uM  %-11s  %uM MCS%-2u  %7u  %8.2f  %10.1f  %5u" % (
                ch, "(default)" if mcs is None else str(mcs), bw, eff, phy_kbps(bw, eff), air,
                re_ms, int(math.ceil(re_ms / float(slot_ms)))))
    return out


def topo_order(tree, rel):
    """the relays parent before child, by hop then MAC among those ready (the
    parent placed, or the root: a parent not in the table at hop 1); those whose
    chain does not reach the root (a parent missing deeper down, a cycle) are
    left out. (order, left out)"""
    left, placed, order = set(rel), set(), []
    while True:
        ready = [m for m in left if tree[m][1] in placed or
                 (tree[m][1] not in tree and tree[m][0] == 1)]
        if not ready:
            return order, sorted(left)
        m = min(ready, key=lambda x: (tree[x][0], x))
        order.append(m)
        placed.add(m)
        left.discard(m)


def plan_slots(order, parent, copies, slot_ms, unit_ms, group, raise_slot=True):
    """Relay slots on a slot_ms grid, origin the end of the root's frame (k 0).

    width_i = ceil(copies_i x unit_ms / slot_ms): copies, one unicast copy per
    child of copy_ms; group, one pair of group_ms. A relay times its re-send
    from when it heard its parent: k_parent_eff = k_parent + width_parent (the
    parent's window end; 0 under the root), so k_self - k_parent_eff slots
    after that. A child hears its copy anywhere in the parent's window
    (copies), or its group frame after the first or the second frame of the
    pair (group: air .. 2 x air into the window, not its end), so its start
    moves earlier by up to that width: its jitter j_i = j_parent +
    width_parent, both modes (the early start adds up hop by hop). Its block
    is [k_i - j_i, k_i + width_i), k_i = block start + j_i, and
    k_i >= k_parent_eff + 1. n = the end of the last block. Over 255 (the
    FSLOT bytes) slot_ms doubles (raise_slot False: the first try as is).
    (slot_ms or None: no fit up to FSLOT_SLOT_MAX_MS, {mac: {w, j, a, k, kpe},
    "n": n})"""
    while True:
        p, free = {}, 1
        for m in order:
            w = max(1, int(math.ceil(copies[m] * unit_ms / float(slot_ms))))
            q = p.get(parent[m])
            if q:
                kpe = q["k"] + q["w"]
                j = q["j"] + q["w"]
            else:
                kpe, j = 0, 0
            k = max(free + j, kpe + 1)
            p[m] = {"w": w, "j": j, "a": k - j, "k": k, "kpe": kpe}
            free = k + w
        p["n"] = free
        if free <= 255 or not raise_slot:
            return slot_ms, p
        if slot_ms * 2 > FSLOT_SLOT_MAX_MS:
            return None, p
        slot_ms *= 2


def setup(fota):
    fota.con.cmd("proto %d" % PROTO)
    fota.con.cmd("txres on")
    fota.con.cmd("hex on")
    fota.pump(0.5)


def teardown(fota):
    try:
        fota.con.cmd("at AT+WSIOBCMC=1")
        # the console's own setting back (bench 11-10: "hex off" after a FOTA left Canopy's console without its
        # hex lines - every RCFG ACK then "not an RCFG ACK")
        fota.con.cmd("hex on" if getattr(fota.con, "hex_base", False) else "hex off")
        fota.con.cmd("txres off")
        fota.con.cmd("proto off")
        fota.pump(0.5)
    except Exception:  # noqa: BLE001
        pass
