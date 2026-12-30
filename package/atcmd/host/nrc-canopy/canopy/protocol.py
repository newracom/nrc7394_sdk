"""Wire format, console-line parsing and the constants every part shares."""
import json
import re
import struct


LINE_PREFIX = "@C "
DEFAULT_BAUD = 115200           # the root console
BROADCAST = "ff:ff:ff:ff:ff:ff"
ZERO_MAC = "00:00:00:00:00:00"
PERIOD_TBL = [30, 60, 120, 300, 600, 900, 1800, 3600, 7200, 10800, 14400, 21600, 28800, 43200, 64800, 86400]
# `wsio tree` on the root, one row per node of the WSIO tree (which may list nodes before their first Canopy REPORT):
#   eddbfc8e8 print_entry  "* id 1   <sta> hop 1  parent <parent bssid> rssi  -75 children 1 seen 48s ago"
#   older                  "*   [1.1] <sta> hop 2 parent <parent sta>|root rssi -79 children 0 seen 0s ago"
WSIO_TREE_ROW_RE = re.compile(r"(?:\[(\d+(?:\.\d+)*)\]|\bid (\d+))\s+([0-9a-f]{2}(?::[0-9a-f]{2}){5})\s+hop\s+(-?\d+)\s+"
                              r"parent\s+(root|[0-9a-f]{2}(?::[0-9a-f]{2}){5})\s+rssi\s+(-?\d+)(?:\s+children\s+(\d+))?",
                              re.I)
# what the AT adapters add to a report from sample_wsio_tree's LINKSTAT / STAT and from the SDK node info (below,
# docs/adapters.md): kept in the node's report and shown under "ext" in the snapshot
REPORT_KEYS_EXT = ("light", "fota_app", "boots", "rst", "board", "fw", "rseq", "roam_t", "rc", "rc_t", "rmode",
                   "cand", "heap_free",
                   "mcs", "path", "fota", "ctrl", "src",      # SDK node info: tx MCS, AID path, FOTA dict, last ctrl
                   "mcs_cfg",     # the MCS setting the node last took (an op-3 answer): 0..7, 10, 255 = rate control
                   # the FW's own flag: the node's firmware has the Canopy module (the SDK node info's caps bit 0,
                   # NRC_CANOPY_NODE_CAP_CANOPY); wins when present (model.canopy_flag)
                   "canopy",
                   "fota_rx",     # ... its FOTA receiver runs (caps bit 1, NRC_CANOPY_NODE_CAP_FOTA)
                   "parent_ctl",  # ... it takes AT+CANOPYPARENT (caps bit 2, NRC_CANOPY_NODE_CAP_PARENT)
                   "pin",         # its parent control's state: {"pinned", "once", "bssid"} (+WSIONODE <pin>)
                   # its report settings (sample_wsio_tree CTRL RCFG's ACK, LINKSTAT fields 28 / 29): "poll" /
                   # "periodic", the period in s
                   "report_mode", "report_period")
# ---- SDK tree service node info (sdk/api/api_wsio_tree.h nrc_wsio_tree_info_ex / sdk/api/api_canopy.h nrc_canopy_node_ctrl) -----------
# Every node runs it, whatever its application (a node of another application too): no app frame, no LINKSTAT needed.
# ATCMD root: AT+WSIOTREE="<mac>" / AT+CANOPYNCTRL="<mac>",<op>[,<arg>] -> OK at once (ERROR: root not up / bad arg /
#   :2 not sent - no route to the node and no relay to flood it to, or the flood budget spent, no TX buffer, no
#   memory; not "busy"); the node's
#   answer comes later (< 1 s typically, NODE_INFO_TIMEOUT_S given up) as one URC:
#   +WSIONODE:"<mac>",<hop>,"<parent bssid>",<rssi>,<children>,<uptime_s>,<free_heap>,<tx_mcs>,"<path>",<ext>,
#             <boots>,<rst>,"<fw>"[,<fota_st>,<fota_pct>,<fota_sess>,<fota_res>,<fota_reason>,<ctrl_op>,<ctrl_res>,
#             <caps>,<pin>,"<pin bssid>"]
#   the tree's 13 fields (atcmd_wsio_tree.c), then the Canopy module's 10 on a root built with it (atcmd_canopy.c; 23 in
#   all); a root without the module ends the line at "<fw>". An older root sends 20 (through ctrl_res) or 21 (through
#   caps) fields, and a line its 128 B buffer cut short ends anywhere (parse_wsionode()).
#   path "3.1.7" or "-"; ext 0 = an older node (no identity block: boots .. fota_reason 0 / ""); rst = the PMC boot
#   reason bits (LINKSTAT f18); tx_mcs 255 = none; ctrl_res 255 = no ctrl in the request. caps: the node's
#   capabilities, bit 0 the Canopy module (node control + FOTA receiver built in; 0 = a firmware built without it:
#   ctrl refused, no FOTA), bit 1 its FOTA receiver runs, bit 2 it takes the parent control (AT+CANOPYPARENT);
#   255 = unknown (a node older than the bits). pin (a root and a node with it):
#   bit 0 pinned to <pin bssid>, bit 1 a once pending, bit 2 the asked parent dropped: refused by the node's path rules
#   at the roam (a loop, hop_max, another root) or not answering the node's directed probe (a once dropped, a pin
#   lifted); 255 unknown. wsio-console logs it as "[AT  ] +WSIONODE:..."
#   (or untagged).
# ATCMD root: AT+CANOPYPARENT="<mac>","<parent bssid>",<mode> (mode 0 once, 1 pin, 2 unpin) -> OK, then the node's
#   +WSIONODE with ctrl op 4 and ctrl res 0 taken (a parent not heard: probed first, dropped with no answer, pin
#   bit 2) / 1 refused / 2 unknown parent (only a node built without the directed probe).
# Sample CLI root: `wsio info <mac>` / `canopy nctrl <mac> reboot|clean [noreboot]` -> one line
#   "[WSIO-TREE] info <mac>: hop H path P parent <bssid> rssi R mcs M children C up Us heap B[ (root)]
#    [ | boots N rst 0xNN fw <id> fota <state> <pct>% sess S res <none|complete|failed <reason>>]
#    [ | ctrl <reboot|clean> <ok|refused> <res number>] [ | canopy <0|1>]"   (an older node: nothing after heap;
#    canopy: the caps bit 0, from a root and a node that have it)
WSIONODE_PREFIX = "+WSIONODE:"
WSIONODE_MIN_FIELDS = 10        # through <ext>: what any node answers
NODE_INFO_TIMEOUT_S = 3.0       # one node's answer is given up after this
CLI_INFO_TAG = "] info "        # "[WSIO-TREE] info " (a cheap pre-check before the regex)
CLI_INFO_RE = re.compile(r"\[WSIO(?:-TREE)?\] info ([0-9a-f]{2}(?::[0-9a-f]{2}){5}): hop (-?\d+) path (\S+) "
                         r"parent (\S+) rssi (-?\d+) mcs (\S+) children (\d+) up (\d+)s? heap (\d+)(?: \(root\))?(.*)$",
                         re.I)
# the FOTA part is the Canopy module's: a requester (root) that does not run the module prints the line up to the
# firmware id (groups 4..8 None)
CLI_INFO_ID_RE = re.compile(r"\|\s*boots (\d+) rst (0x[0-9a-f]+|\d+) fw (\S*)(?: fota (\w+) (\d+)% sess (\d+) "
                            r"res (\w+)(?: ([^|\s]+))?)?", re.I)
CLI_INFO_CTRL_RE = re.compile(r"\|\s*ctrl (\w+) (\w+)(?: (\d+))?", re.I)
# the controls (NRC_CANOPY_NCTRL_*): op 1 REBOOT (arg = delay s, 0: 1..3 s), op 2 CLEAN (arg bit 0: no reboot),
# op 3 MCS (ATCMD root only: arg 0..7 / 10 = a fixed MCS - the node's STA uplink rate control off, its relay SoftAP's
# downlink on the same MCS -, 255 = rate control on; saved in the node's NVS, applied at once). The answer of an op 3
# carries the setting the node took in <tx_mcs> (0..7, 10, 255 = rate control), not its last TX MCS
SDK_CTRL_OPS = {1: "reboot", 2: "clean", 3: "mcs", 4: "parent"}
# sample_wsio_tree's CTRL RCFG (multi_role_wsio_app.h MR_CTRL_OP_RCFG): a node's report mode and period, saved; its
# ACK the result and what is in force. An older node counts the op unknown: no ACK.
APP_CTRL_RCFG = 0x19
APP_RCFG_ACK_LEN = 9
APP_RMODES = {"periodic": 0, "poll": 1}          # MR_RMODE_*
APP_RCFG_QUERY = 0xFF
APP_RCFG_PERIOD = (30, 3600)                     # MR_RCFG_PERIOD_MIN_S .. _MAX_S
APP_RCFG_RES = {0: "ok", 1: "refused", 2: "not_saved"}
# ---- a node's neighbors: the strongest parents it heard in Smart Connection's last listen ----------------------
# One block layout (sdk/api/api_wsio_tree.h nrc_wsio_tree_nbr_block()), three carriers: the SDK node info (ATCMD root:
# +WSIONBR:"<mac>","<hex block>" just before that node's +WSIONODE - a root and a node with it), the periodic
# LINKSTAT's field 30 (no scores), sample_wsio_tree's EVENT NBR (0x07: seq BE16, then the block with scores) - the
# answer to its CTRL NBR (0x1a, the panel's refresh). Block: byte 0 n (bits 0-3) | 0x80 scores; per entry hf
# (bit 7 the BSSID is 3 bytes: its first 3 are the node's STA MAC's, bit 6 ... with byte 0 ^ 0x02; bits 0-5 the
# advertised hop, 63 none), RSSI i8, the BSSID (3 / 6), the path score i16 BE with the flag (-32768 none).
WSIONBR_PREFIX = "+WSIONBR:"
NBR_F_SCORE, NBR_N_MASK = 0x80, 0x0F
NBR_HF_SHORT, NBR_HF_LA, NBR_HOP_NONE = 0x80, 0x40, 0x3F
NBR_SCORE_NONE = -32768
NBR_MAX = 5                       # nbr_n's top (tree setting, CTRL RCFG byte 7)
APP_CTRL_NBR = 0x1A
APP_EV_NBR = 0x07
# ---- a node's tree settings, remotely: sample_wsio_tree's CTRL CFG (multi_role_wsio_app.h MR_CTRL_OP_CFG; NRC_MACSW
# docs/sample_smart_conn_l2.md "CFG, op 0x1b"). Request [05][1b][seq BE16][sub 1 GET | 2 SET][flags, 0x02 NOACK]
# [jitter s][items: GET an id each, SET id + i32 BE]; ACK [05][81][seq][state][1b][req][n]; then EVENT CFG
# [06][08][seq][sub][n][n x (id, result, i32 BE value in force)], in the request's order. The key ids are the tree
# settings' (canopy/data/wsio_cfg_keys.json "id", tools/gen_cfg_keys.py), the status ids 0x80.. its "status_ids".
APP_CTRL_CFG = 0x1B
APP_EV_CFG = 0x08
APP_CFG_GET, APP_CFG_SET = 1, 2
APP_CFG_SUBS = {APP_CFG_GET: "get", APP_CFG_SET: "set"}
APP_CFG_ACK_LEN = 7                      # the ACK's body after the type byte: 81 seq(2) state 1b req n
APP_CFG_ITEMS_MAX = 32                   # MR_CFG_ITEMS_MAX: more and the whole request is refused (TOOMANY)
APP_CFG_SET_ITEM_LEN = 5
APP_CFG_EV_ITEM_LEN = 6
APP_CFG_REQ = {0: "ok", 1: "toomany", 2: "bad"}                       # MR_CFG_REQ_*
# MR_CFG_RES_*: per item. live / next: taken (SET) or in force (GET; next: a start key, what the next start takes)
APP_CFG_RES = {0: "live", 1: "next", 2: "range", 3: "key", 4: "nvs", 5: "ro", 6: "nomem", 7: "na"}
APP_CFG_RES_OK = ("live", "next")
APP_CFG_ST_BASE = 0x80
SDK_CTRL_CLEAN_F_NOREBOOT = 0x01
SDK_CTRL_MCS = 3
SDK_MCS_RC = 255                 # op 3's arg / answer: rate control (no fixed MCS)
SDK_MCS_NONE = 255               # <tx_mcs> of a plain info answer: no TX yet
SDK_MCS_FIXED = (0, 1, 2, 3, 4, 5, 6, 7, 10)
SDK_CTRL_RES = {0: "ok", 1: "refused", 2: "unknown", 255: "none"}
SDK_CTRL_PARENT = 4
SDK_PARENT_MODES = {"once": 0, "pin": 1, "unpin": 2}   # AT+CANOPYPARENT's <mode>
SDK_CTRL_RES_UNKNOWN = 2         # op 4: unknown parent (only a node built without the directed probe)
SDK_FOTA_STATES = ("idle", "receiving", "complete", "applied", "failed", "same")
SDK_FOTA_RES = ("none", "complete", "failed")
SDK_FOTA_REASONS = ("none", "crc", "erase", "write", "timeout", "abort", "memory", "install")
# the keys a node info report sets (the rest of a report stays as the last LINKSTAT / @C line left it)
SDK_INFO_KEYS = ("hop", "bssid", "rssi", "kids", "up", "heap_free", "mcs", "path", "boots", "rst", "fw", "fota",
                 "ctrl", "src", "mcs_cfg", "canopy", "fota_rx", "parent_ctl", "pin")
WSIONODE_CAPS_FIELD = 20        # <caps>, after <ctrl_res>
WSIONODE_PIN_FIELD = 21         # <pin>, "<pin bssid>" after <caps>
# A root's build, from what its +WSIONODE answers already show (no command of its own asks it): the tree prints its 13
# fields, the Canopy module of a root built with it (INCLUDE_CANOPY) its 10 after them to every answer, whatever the
# node runs - 23 in all (an older Canopy root 18 .. 22). 13 fields (the last one a whole quoted string): a root
# without the module. A cli root's console line says the same through its URC (adapters/cli.py info_to_wsionode: an
# older node's line, 10 fields, tells nothing).
WSIONODE_TREE_FIELDS = 13
WSIONODE_CANOPY_MIN_FIELDS = 18
ROOT_NO_CANOPY = "root_no_canopy"    # the reason key (GET /api/connection gaps, a send's / a move's refusal)
ROOT_NO_CANOPY_TEXT = ("the root runs without the Canopy module (its node info ends at the tree's 13 fields): no node "
                       "control (reboot / clean / MCS) and no parent control through it")
# a bare ERROR (no "+CANOPY...:<code>" before it) to an AT+CANOPY* command: the root's AT parser does not know it
CANOPY_CMD_UNKNOWN = "the root does not know this command: built without Canopy, or older firmware"
SDK_CAP_CANOPY, SDK_CAP_FOTA, SDK_CAPS_UNKNOWN = 0x01, 0x02, 255
SDK_CAP_PARENT = 0x04
SDK_PIN_PINNED, SDK_PIN_ONCE, SDK_PIN_REFUSED = 0x01, 0x02, 0x04
# the WSIO tree's hop max (api_wsio_tree.h NRC_WSIO_TREE_HOP_MAX: the samples and the ATCMD root set Smart Connection's
# hop_max to it): the deepest node of a tree; a move that would put a node of the moved subtree past it is warned of
# (its path rule R4 cuts that node off). The node info does not carry it: [app] hop_max in the config over this
WSIO_TREE_HOP_MAX = 4
CLI_INFO_CANOPY_RE = re.compile(r"\|\s*canopy ([01])\b")
NODE_HIST_S = 3600               # per-node RSSI / SNR history kept in memory (Diagnose)
NODE_HIST_MAX = 720
REPORT_KEYS = ("hop", "bssid", "rssi", "snr", "ch", "path", "kids", "roam", "up", "heap", "ver", "macs", "ip")
# fa1 PATH TLV: "path":"3.1.7" = AIDs from the root's child down to the node's own AID at its parent;
# parent = the node whose path is this one minus the last element; length 1 hangs off the root (empty path)
EVENT_KEYS = ("ev", "reason", "pbssid", "prssi", "pup", "code", "val")
STALE_MULT = 3
DISC_MULT = 6
EVENTS_PER_NODE = 200
GLOBAL_EVENTS = 5000


# ----------------------------------------------------------------------------
# helpers
# ----------------------------------------------------------------------------
def norm_mac(m):
    if not m:
        return None
    m = str(m).strip().lower().replace("-", ":")
    if ":" not in m and len(m) == 12:
        m = ":".join(m[i:i + 2] for i in range(0, 12, 2))
    return m


def mac_bytes(m):
    m = norm_mac(m) or BROADCAST
    parts = m.split(":")
    if len(parts) != 6:
        raise ValueError("bad mac %r" % m)
    return bytes(int(p, 16) for p in parts)


def mac_str(b):
    return ":".join("%02x" % x for x in b)


def rssi_band(r):
    if r is None:
        return "unknown"
    if r >= -60:
        return "good"
    if r >= -70:
        return "ok"
    if r >= -80:
        return "weak"
    return "bad"


def parse_macs(s):
    """'sta|ap|br' -> dict"""
    out = {"sta": None, "ap": None, "br": None}
    if not s:
        return out
    parts = [norm_mac(p) for p in str(s).split("|")]
    for k, v in zip(("sta", "ap", "br"), parts):
        out[k] = None if v == ZERO_MAC else v      # AP MAC is all-zero on a leaf
    return out


def decode_nbr_block(own, b):
    """A neighbor block (WSIONBR_PREFIX above) from the node whose STA MAC is `own` -> [{"bssid", "rssi", "hop",
    "score"}] (strongest first, hop / score None when not given), None when it is not one (cut short, a bad count)."""
    b = bytes(b or b"")
    try:
        mine = mac_bytes(own)
    except ValueError:
        return None
    if not b:
        return None
    n, score = b[0] & NBR_N_MASK, bool(b[0] & NBR_F_SCORE)
    out, i = [], 1
    for _ in range(n):
        if i + 2 > len(b):
            return None
        hf, rssi = b[i], b[i + 1] - 256 if b[i + 1] > 127 else b[i + 1]
        i += 2
        if hf & NBR_HF_SHORT:
            if i + 3 > len(b):
                return None
            bssid = bytes([mine[0] ^ (0x02 if hf & NBR_HF_LA else 0)]) + mine[1:3] + b[i:i + 3]
            i += 3
        else:
            if i + 6 > len(b):
                return None
            bssid = b[i:i + 6]
            i += 6
        sc = None
        if score:
            if i + 2 > len(b):
                return None
            v = struct.unpack(">h", b[i:i + 2])[0]
            sc = None if v == NBR_SCORE_NONE else v
            i += 2
        hop = hf & NBR_HOP_NONE
        out.append({"bssid": mac_str(bssid), "rssi": rssi, "hop": None if hop == NBR_HOP_NONE else hop, "score": sc})
    return out


# The root's CLI echoes a prompt with colour codes, and the next plain line is glued to it:
#   "[4] 187386279 nrc7394_standalone_xip>\x1b[0m[WSIO-TREE] info ..."   ([cmd index] <tick> <prompt>>)
# and "." marks (no newline) can sit in front of that.
ANSI_RE = re.compile(r"\x1b\[[0-?]*[ -/]*[@-~]|\x1b[@-Z\\-_]")
CLI_PROMPT_RE = re.compile(r"^(\.*)\[\d+\] \d+ [^\s>]*> ?")


def normalize_console_line(line):
    """One received line -> its text: ANSI escapes and any leading CLI prompt (with the "." marks glued in front of
    it) removed, so every matcher sees the line as the firmware printed it."""
    text = ANSI_RE.sub("", line.rstrip("\r\n"))
    while True:
        m = CLI_PROMPT_RE.match(text)
        if not m:
            return text
        text = text[m.end():]


def parse_console_line(line):
    """Return (kind, data).  kind 'log' for non-@C lines, and for the old Canopy root's own kinds (its FOTA session
    "fota", FOTA_NACK "nack", its SCAN_REQ answer "scan"): nothing reads them any more."""
    idx = line.find(LINE_PREFIX + "{")
    if idx < 0:
        return "log", None
    try:
        data = json.loads(line[idx + len(LINE_PREFIX):])
    except ValueError:
        return "log", None
    if not isinstance(data, dict):
        return "log", None
    t = data.get("t") or "rep"
    if "mac" not in data or t not in ("rep", "ev", "ack", "nbr", "cfg", "nstat"):
        return "log", None
    for k in ("mac", "bssid", "pbssid", "target"):
        if k in data:
            data[k] = norm_mac(data[k])
    if data.get("bssid") == ZERO_MAC:
        data["bssid"] = None
    return t, data
