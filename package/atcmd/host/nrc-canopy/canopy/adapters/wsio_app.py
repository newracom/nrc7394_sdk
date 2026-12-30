"""sample_wsio_tree's application frames and the ATCMD root's URCs -> Canopy's events.

An ATCMD WSIO root (NRC_MACSW docs/atcmd_wsio.md) has no Canopy service: what reaches the host are the nodes' own
application frames (protocol NRC_WSIO_PROTO_APP; sdk/apps/sample_wsio_tree/wsio/multi_role_wsio_app.h), the root's
node table and a few events. This module turns them into the `@C` schema (docs/adapters.md has the table and what
is missing). Every frame is a 1-byte type and its body:

    0x03 LINKSTAT  smartconn.LinkStatus protobuf (link_status.proto) + fields 15..30 the sample appends
    0x05 CTRL      root -> node SET / GET / ..., node -> root ACK (op 0x81, seq, state; RCFG / CFG: their result)
    0x06 EVENT     REBOOT (boot count, reset cause [, firmware identity]), test build: FOTA_*, SCINFO, SIG, STAT;
                   NBR (the neighbors, the answer to CTRL NBR); CFG (0x08: a node's tree settings, the answer to
                   CTRL CFG 0x1b - the `cfg` event)

Beside them, the SDK tree service's node info (+WSIONODE, the CLI's `[WSIO-TREE] info` line; protocol.py): what every
node answers whatever its application, turned into the same `rep` (and, for a control, an `ack`).
"""
import csv
import re

from .. import cfgkeys
from ..protocol import (APP_CFG_ACK_LEN, APP_CFG_EV_ITEM_LEN, APP_CFG_REQ, APP_CFG_RES, APP_CFG_SUBS, APP_CTRL_CFG,
                        APP_EV_CFG)
from ..protocol import (APP_CTRL_RCFG, APP_EV_NBR, APP_RCFG_ACK_LEN, APP_RCFG_RES, NBR_MAX, WSIONBR_PREFIX,
                        decode_nbr_block, CLI_INFO_CANOPY_RE, CLI_INFO_CTRL_RE, CLI_INFO_ID_RE, CLI_INFO_RE, SDK_CAP_CANOPY,
                        SDK_CAP_FOTA, SDK_CAP_PARENT, SDK_CAPS_UNKNOWN, SDK_PIN_ONCE, SDK_PIN_PINNED,
                        SDK_PIN_REFUSED,
                        WSIONODE_PIN_FIELD, SDK_CTRL_MCS, SDK_CTRL_OPS, SDK_CTRL_RES, SDK_FOTA_REASONS,
                        SDK_FOTA_RES, SDK_FOTA_STATES, WSIONODE_CAPS_FIELD, WSIONODE_MIN_FIELDS, WSIONODE_PREFIX,
                        WSIONODE_CANOPY_MIN_FIELDS, WSIONODE_TREE_FIELDS, ZERO_MAC)

T_LINKSTAT, T_CTRL, T_EVENT = 0x03, 0x05, 0x06
CTRL_ACK = 0x81
EV_REBOOT, EV_FOTA_COMPLETE, EV_FOTA_FAILED, EV_SCINFO, EV_SIG, EV_STAT = 1, 2, 3, 4, 5, 6

# LinkStatus field -> event key (multi_role_wsio_app.h MR_LS_FIELD_*); 1..6 are link_status.proto's own
LS_NBR_FIELD = 30         # bytes: the neighbor block (protocol.decode_nbr_block), the periodic report's
LS_UINT_FIELDS = {15: "light", 16: "fota_app", 17: "boots", 18: "rst", 19: "up", 20: "board", 22: "heap",
                  23: "rseq", 24: "roam", 25: "roam_t", 26: "rc", 27: "rc_t", 28: "rmode", 29: "report_period"}


def rmode_name(v):
    """MR_RMODE_* -> "periodic" / "poll" (None: another value)."""
    return {0: "periodic", 1: "poll"}.get(v)

MAC_RE = r"([0-9A-Fa-f]{2}(?::[0-9A-Fa-f]{2}){5})"


_SPLIT_S = re.compile(r"[\r\0]+")
_SPLIT_B = re.compile(rb"[\r\0]+")


def split_at_line(s):
    """The lines in one received line (str or bytes, without its LF): a lone CR or a NUL ends a line too. The ATCMD
    root's 128 B message buffer (atcmd.h ATCMD_MSG_LEN_MAX) cuts the LF of a line of 125 characters to a NUL: that
    line ("...\\r\\0") and the next one arrive as one, and the first never parsed (+WSIONODE: its last field)."""
    return [p for p in (_SPLIT_B if isinstance(s, bytes) else _SPLIT_S).split(s) if p.strip()]


def mac_s(b):
    return ":".join("%02x" % x for x in b)


def norm(mac):
    return mac.strip().strip('"').lower() if mac else mac


# ---- protobuf ---------------------------------------------------------------------------
def _varint(b, i):
    v = shift = 0
    while i < len(b) and shift < 64:
        x = b[i]
        i += 1
        v |= (x & 0x7F) << shift
        if not x & 0x80:
            return v, i
        shift += 7
    raise ValueError("varint runs past the end")


def _zigzag(v):
    return (v >> 1) ^ -(v & 1)


def pb_fields(b):
    """[(field, wire, value)]: value an int (varint) or bytes (length-delimited); fixed32/64 skipped."""
    out = []
    i = 0
    while i < len(b):
        key, i = _varint(b, i)
        f, w = key >> 3, key & 7
        if w == 0:
            v, i = _varint(b, i)
            out.append((f, 0, v))
        elif w == 2:
            n, i = _varint(b, i)
            if n > len(b) - i:
                raise ValueError("field %d runs past the end" % f)
            out.append((f, 2, bytes(b[i:i + n])))
            i += n
        elif w == 1:
            i += 8
        elif w == 5:
            i += 4
        else:
            raise ValueError("wire type %d" % w)
        if i > len(b):
            raise ValueError("truncated")
    return out


def nbr_from_cand(cands):
    """A full LINKSTAT's candidates (field 6: [bssid, rssi, hop]) -> the neighbor list: the strongest NBR_MAX, no
    score (a node of any firmware sends them)."""
    rows = sorted((c for c in cands if c and c[0]), key=lambda c: -(c[1] if isinstance(c[1], int) else -999))
    return [{"bssid": c[0], "rssi": c[1], "hop": c[2] if isinstance(c[2], int) and c[2] >= 0 else None,
             "score": None} for c in rows[:NBR_MAX]]


def decode_linkstat(body, src=None):
    """LinkStatus -> dict of `@C` report keys (+ the REPORT_KEYS_EXT ones); "nbr": the neighbors (field 30, or the
    full report's candidates), relative to the node's MAC (`src`, else the protobuf's own)."""
    d = {}
    cands = []
    nbr_raw = None
    for f, w, v in pb_fields(body):
        if f == 1 and w == 2 and len(v) == 6:
            d["mac"] = mac_s(v)
        elif f == 2 and w == 2 and len(v) == 6:
            d["bssid"] = mac_s(v)
        elif f == 3 and w == 0:
            d["hop"] = v if v < 0x80000000 else v - (1 << 32)
        elif f == 4 and w == 0:
            d["rssi"] = _zigzag(v)
        elif f == 5 and w == 2:
            ver = [0, 0, 0]
            for vf, vw, vv in pb_fields(v):
                if vw == 0 and 1 <= vf <= 3:
                    ver[vf - 1] = vv
            d["ver"] = "%d.%d.%d" % tuple(ver)
        elif f == 6 and w == 2:
            c = {}
            for cf, cw, cv in pb_fields(v):
                if cf == 1 and cw == 2 and len(cv) == 6:
                    c["bssid"] = mac_s(cv)
                elif cf == 2 and cw == 0:
                    c["rssi"] = _zigzag(cv)
                elif cf == 3 and cw == 0:
                    c["hop"] = _zigzag(cv)
            if "bssid" in c:
                cands.append([c["bssid"], c.get("rssi"), c.get("hop")])
        elif f == 21 and w == 2:
            d["fw"] = v.decode("utf-8", "replace")
        elif f == LS_NBR_FIELD and w == 2:
            nbr_raw = v
        elif w == 0 and f in LS_UINT_FIELDS:
            d[LS_UINT_FIELDS[f]] = v
    if cands:
        d["cand"] = cands
    if nbr_raw is not None:
        nbr = decode_nbr_block(src or d.get("mac"), nbr_raw)
        if nbr is not None:
            d["nbr"] = nbr
    elif cands:
        d["nbr"] = nbr_from_cand(cands)
    if rmode_name(d.get("rmode")):
        d["report_mode"] = rmode_name(d["rmode"])
    return d


def _be(b, o, n):
    v = 0
    for x in b[o:o + n]:
        v = v << 8 | x
    return v


def _i8(x):
    return x - 256 if x > 127 else x


def _i32(b, o):
    v = _be(b, o, 4)
    return v - (1 << 32) if v & 0x80000000 else v


def decode_cfg_event(src, body):
    """EVENT CFG's body (after the type byte: 08 seq(2) sub n, then n x [id, result, i32 BE]) -> the `cfg` event
    {t, mac, aseq, sub "get" | "set", items [{id, key, res, v}]}; None when it does not hold together. key: the name
    Canopy gives the id (cfgkeys.cfg_name: a key's, "st.<name>" for a status id, "id<n>" unknown)."""
    if len(body) < 5 or body[0] != APP_EV_CFG:
        return None
    n = body[4]
    if len(body) < 5 + n * APP_CFG_EV_ITEM_LEN:
        return None
    items = []
    for i in range(n):
        o = 5 + i * APP_CFG_EV_ITEM_LEN
        items.append({"id": body[o], "key": cfgkeys.cfg_name(body[o]),
                      "res": APP_CFG_RES.get(body[o + 1], str(body[o + 1])), "v": _i32(body, o + 2)})
    return {"t": "cfg", "mac": norm(src), "aseq": _be(body, 1, 2),
            "sub": APP_CFG_SUBS.get(body[3], str(body[3])), "items": items}


# the test build's field diagnostics (multi_role_wsio_app.h "field diagnostics", multi_role_ctrl.c diag_stat() /
# diag_scinfo()): CTRL STAT (0x16) / SCINFO (0x14) to one node, answered by EVENT STAT (37 bytes, then the relay
# down-forward slot's 12) / SCINFO (23 + 11 per candidate). A node of another build counts the op unknown: no answer.
CTRL_SCINFO, CTRL_STAT = 0x14, 0x16
DIAG_OPS = {"scinfo": CTRL_SCINFO, "stat": CTRL_STAT}
STAT_LEN, STAT_FSLOT_LEN = 37, 12
SCINFO_LEN, SCINFO_CAND_LEN = 23, 11
SCI_SCORE_NONE = -32768
SCI_FLAGS = ((0x01, "connected"), (0x02, "decision"), (0x04, "latest"), (0x08, "move"), (0x10, "held"))
STAT_LOSS_NONE = 0xFFFFFFFF


def _i16(b, o):
    v = _be(b, o, 2)
    return v - 0x10000 if v & 0x8000 else v


def decode_stat(body):
    """EVENT STAT's body (after the type byte) -> the node's `nstat` "stat": uptime, free / minimum-ever free heap
    (bytes), boots, reset cause, hop / uplink RSSI (None not connected), the roams / reconnects / uplink losses this
    boot, how many of the losses were silent (no deauth / disassoc heard), the last loss's 802.11 reason (0 none heard)
    and when (uptime s, None none this boot); counts saturate at 0xFFFF. 49 bytes: the relay down-forward slot too."""
    rssi = _i8(body[22])
    last = _be(body, 33, 4)
    d = {"kind": "stat", "aseq": _be(body, 1, 2), "connected": bool(body[3] & 1), "up": _be(body, 4, 4),
         "heap_free_b": _be(body, 8, 4), "heap_min_b": _be(body, 12, 4), "boots": _be(body, 16, 4), "rst": body[20],
         "hop": _i8(body[21]), "rssi": None if rssi == -128 else rssi, "roam": _be(body, 23, 2),
         "rc": _be(body, 25, 2), "loss": _be(body, 27, 2), "silent": _be(body, 29, 2), "last_reason": _be(body, 31, 2),
         "last_loss_s": None if last == STAT_LOSS_NONE else last}
    if len(body) >= STAT_LEN + STAT_FSLOT_LEN:
        o = STAT_LEN
        d["fslot"] = {"active": bool(body[o] & 1), "group": bool(body[o] & 2), "late_max_ms": _be(body, o + 1, 2),
                      "late_avg_ms": _be(body, o + 3, 2), "dwell_max_ms": _be(body, o + 5, 2),
                      "deferred": _be(body, o + 7, 2), "overflow": _be(body, o + 9, 2), "max_q": body[o + 11]}
    return d


def decode_scinfo(body):
    """EVENT SCINFO's body (after the type byte) -> the node's `nstat` "scinfo": the parent selection's view - flags,
    hop, the parent link's RSSI, the parent, its path_q (127 the root, None not heard), the path_q this node
    advertises, the path score through the parent (None not known), sig_min / sig_margin / hyst / hop_cost, the
    neighbors of the last listen, the last score decision's age (s, None older or none), and the best other
    candidates by score (bssid, rssi as scored, path_q, hop, score)."""
    fl = body[3]
    ppq, rssi = _i8(body[12]), _i8(body[5])
    score = _i16(body, 14)
    parent = mac_s(body[6:12])
    d = {"kind": "scinfo", "aseq": _be(body, 1, 2), "flags": [n for b, n in SCI_FLAGS if fl & b],
         "hop": _i8(body[4]), "rssi": None if rssi == -128 else rssi,
         "parent": None if parent == ZERO_MAC.lower() else parent, "parent_pq": None if ppq == -128 else ppq,
         "own_pq": _i8(body[13]), "score": None if score == SCI_SCORE_NONE else score, "sig_min": _i8(body[16]),
         "sig_margin": body[17], "hyst": _i8(body[18]), "hop_cost": _i8(body[19]), "neighbors": body[20],
         "decision_age_s": None if body[21] == 255 else body[21], "cand": []}
    for j in range(body[22]):
        o = SCINFO_LEN + j * SCINFO_CAND_LEN
        if len(body) < o + SCINFO_CAND_LEN:
            break
        d["cand"].append({"bssid": mac_s(body[o:o + 6]), "rssi": _i8(body[o + 6]), "pq": _i8(body[o + 7]),
                          "hop": _i8(body[o + 8]), "score": _i16(body, o + 9)})
    return d


def diag_frame(kind, seq):
    """CTRL STAT / SCINFO to one node (multi_role_wsio_app.h: byte 3 arg 0, byte 4 flags 0 - ACKed at once -, byte 5
    jitter 0: its EVENT at once)."""
    return bytes([T_CTRL, DIAG_OPS[kind], (seq >> 8) & 0xFF, seq & 0xFF, 0, 0, 0])


def decode_app_frame(src, data):
    """One frame from node `src` -> (event dict or None, short text)."""
    src = norm(src)
    if not data:
        return None, "empty frame"
    typ, body = data[0], bytes(data[1:])
    if typ == T_LINKSTAT:
        try:
            d = decode_linkstat(body, src)
        except ValueError as e:
            return None, "LINKSTAT undecodable: %s" % e
        ev = {"t": "rep", "mac": src}
        ev.update({k: v for k, v in d.items() if k != "mac"})
        if d.get("mac") and d["mac"] != src:
            ev["ls_mac"] = d["mac"]           # the protobuf's own MAC differs from the sender's: keep both
        return ev, "LINKSTAT hop %s rssi %s parent %s" % (d.get("hop"), d.get("rssi"), d.get("bssid"))
    if typ == T_CTRL and len(body) >= 4 and body[0] == CTRL_ACK:
        seq = _be(body, 1, 2)
        ev = {"t": "ack", "mac": src, "cmd": "app_ctrl", "aseq": seq, "res": body[3]}
        if len(body) >= APP_RCFG_ACK_LEN and body[4] == APP_CTRL_RCFG:
            # RCFG: the result and the report settings in force (the node's report keys too, model.ingest_event)
            ev["rcfg"] = APP_RCFG_RES.get(body[5], str(body[5]))
            if rmode_name(body[6]):
                ev["report_mode"] = rmode_name(body[6])
            ev["report_period"] = _be(body, 7, 2)
            if len(body) >= APP_RCFG_ACK_LEN + 1:
                ev["nbr_n"] = body[9]             # the neighbors the node reports (a node before it: absent)
            return ev, "CTRL ACK seq %d report %s %s %d s" % (seq, ev["rcfg"], ev.get("report_mode"),
                                                              ev["report_period"])
        if len(body) >= APP_CFG_ACK_LEN and body[4] == APP_CTRL_CFG:
            # CFG: the request taken (its EVENT CFG follows) or refused whole, and how many items it had
            ev["cfg_req"] = APP_CFG_REQ.get(body[5], str(body[5]))
            ev["cfg_n"] = body[6]
            return ev, "CTRL ACK seq %d cfg %s %d item(s)" % (seq, ev["cfg_req"], ev["cfg_n"])
        return ev, "CTRL ACK seq %d state %d" % (seq, body[3])
    if typ == T_EVENT and len(body) >= 1:
        kind = body[0]
        if kind == EV_REBOOT and len(body) >= 6:
            ev = {"t": "ev", "ev": "reboot", "mac": src, "boots": _be(body, 1, 4), "reason": body[5]}
            if len(body) >= 7 and body[6] and len(body) >= 7 + body[6]:
                ev["fw"] = body[7:7 + body[6]].decode("utf-8", "replace")
            return ev, "EVENT REBOOT boot %d reason %d" % (ev["boots"], ev["reason"])
        if kind in (EV_FOTA_COMPLETE, EV_FOTA_FAILED) and len(body) >= 6:
            ev = {"t": "ev", "ev": "app_fota", "mac": src, "result": "complete" if kind == EV_FOTA_COMPLETE else "failed",
                  "sess": _be(body, 1, 2), "pct": body[3], "fail": body[4], "fota_app": body[5]}
            return ev, "EVENT FOTA %s sess %d" % (ev["result"], ev["sess"])
        if kind == APP_EV_NBR and len(body) >= 4:
            # the answer to CTRL NBR: the neighbors now, with the path scores
            nbr = decode_nbr_block(src, body[3:])
            if nbr is None:
                return None, "EVENT NBR undecodable (%d B)" % len(body)
            ev = {"t": "nbr", "mac": src, "via": "app", "aseq": _be(body, 1, 2), "nbr": nbr}
            return ev, "EVENT NBR seq %d: %d neighbor(s)" % (ev["aseq"], len(nbr))
        if kind == APP_EV_CFG and len(body) >= 5:
            # the answer to CTRL CFG: per item its result and the value in force (i32 BE), the request's order
            ev = decode_cfg_event(src, body)
            if ev is None:
                return None, "EVENT CFG undecodable (%d B)" % len(body)
            return ev, "EVENT CFG seq %d %s %s" % (ev["aseq"], ev["sub"], " ".join(
                "%s=%s:%s" % (x["key"], x["res"], x["v"]) for x in ev["items"]))
        if kind == EV_STAT and len(body) >= 37:
            # test build: the answer to CTRL STAT - a report of its own (no parent BSSID in it), and the whole answer
            # as the node's `nstat` "stat" (decode_stat: the uplink losses, the last one's reason, the minimum heap)
            ev = {"t": "rep", "mac": src, "via": "stat", "up": _be(body, 4, 4), "heap_free": _be(body, 8, 4) // 1024,
                  "heap": _be(body, 12, 4) // 1024, "boots": _be(body, 16, 4), "rst": body[20], "hop": _i8(body[21]),
                  "roam": _be(body, 23, 2), "rc": _be(body, 25, 2), "nstat": decode_stat(body)}
            if _i8(body[22]) != -128:
                ev["rssi"] = _i8(body[22])
            return ev, "EVENT STAT up %d hop %d" % (ev["up"], ev["hop"])
        if kind == EV_SCINFO and len(body) >= SCINFO_LEN:
            # test build: the answer to CTRL SCINFO - the parent selection's view (decode_scinfo)
            d = decode_scinfo(body)
            ev = {"t": "nstat", "mac": src, "aseq": d["aseq"], "nstat": d}
            return ev, "EVENT SCINFO hop %d score %s, %d candidate(s)" % (d["hop"], d["score"], len(d["cand"]))
        return None, "EVENT kind %d (%d B)" % (kind, len(body))
    return None, "type 0x%02x, %d B" % (typ, len(data))


# ---- ATCMD URCs (raw AT over a UART) -------------------------------------------------------
RXD_HEX_RE = re.compile(r'^\+WSIORXD:(\d+),"?' + MAC_RE + r'"?,"([0-9A-Fa-f]*)"\s*$')
RXD_BIN_RE = re.compile(r'^\+WSIORXD:(\d+),"?' + MAC_RE + r'"?\s*$')
TREE_ROW_RE = re.compile(r'^\+WSIOTREE:"?' + MAC_RE + r'"?,(-?\d+),"?' + MAC_RE + r'"?,(\d+),(-?\d+),(\d+)')
TREE_TRUNC_RE = re.compile(r'^\+WSIOTREE:"TRUNCATED",(\d+),(\d+)')
WSIOEVENT_RE = re.compile(r'^\+WSIOEVENT:"(\w+)"(?:,(.*))?$')
WEVENT_STA_RE = re.compile(r'^\+WEVENT:"(STA_CONNECT|STA_DISCONNECT)","?' + MAC_RE)
CFG_AT_RE = re.compile(r'^\+WSIOCFG:"([A-Za-z0-9_]+)",("?)([^",]*)\2(?:,(\d))?\s*$')
# +BOOT:<reason bits>: the ATCMD target's first line after a reset (POR, WDT, ATZ, ...)
BOOT_RE = re.compile(r"\+BOOT:\s*(\S*)")
URC_PREFIXES = ("+WSIORXD:", "+WSIORXP:", "+WSIOEVENT:", "+WEVENT:", "+WSIOPING:", WSIONODE_PREFIX, "+BOOT:",
                WSIONBR_PREFIX)
WSIONBR_RE = re.compile(r'\+WSIONBR:"?' + MAC_RE + r'"?,"?([0-9A-Fa-f]*)"?\s*$')


def parse_wsionbr(line):
    """`+WSIONBR:"<mac>","<hex>"` (anywhere in the line) -> the node's `nbr` event, None when not one."""
    i = (line or "").find(WSIONBR_PREFIX)
    if i < 0:
        return None
    m = WSIONBR_RE.match(line[i:].strip())
    if not m or len(m.group(2)) % 2:
        return None
    mac = norm(m.group(1))
    nbr = decode_nbr_block(mac, bytes.fromhex(m.group(2)))
    if nbr is None:
        return None
    return {"t": "nbr", "mac": mac, "src": "sdk", "via": "sdk", "nbr": nbr}


def at_args(s):
    return [a.strip().strip('"') for a in s.split(",")] if s else []


# ---- SDK node info ----------------------------------------------------------------------------
def _mac_or_none(s):
    m = norm(s)
    return None if not m or m == ZERO_MAC or not re.match(r"^" + MAC_RE + r"$", m) else m


def _int(s):
    """A decimal or 0x-hex number (the boot reason bits)."""
    s = s.strip()
    return int(s, 16) if s[:2].lower() == "0x" else int(s)


def _name_index(names, word):
    """A state / result / reason as the CLI prints it (a name or a number) -> its number (None: unknown)."""
    w = (word or "").lower()
    if w.isdigit():
        return int(w)
    for i, n in enumerate(names):
        if n == w:
            return i
    return None


def node_info_events(rep):
    """A node info report -> [rep] plus, when it answers a control, the control's ACK."""
    out = [rep]
    ctrl = rep.get("ctrl")
    if ctrl and ctrl.get("op"):
        ack = {"t": "ack", "mac": rep["mac"], "cmd": "sdk_ctrl", "op": ctrl["op"], "res": ctrl.get("res"),
               "via": "sdk"}
        if "mcs_cfg" in rep:
            ack["mcs"] = rep["mcs_cfg"]             # the MCS setting the node took (255: rate control)
        out.append(ack)
    return out


def _info_rep(mac, hop, parent, rssi, kids, up, heap, mcs, path):
    rep = {"t": "rep", "mac": mac, "via": "sdk", "src": "sdk", "hop": hop, "bssid": _mac_or_none(parent),
           "rssi": rssi, "kids": kids, "up": up, "heap_free": heap // 1024}     # heap_free in KB, as STAT's
    if mcs is not None and mcs != 255:
        rep["mcs"] = mcs
    if path and path != "-":
        rep["path"] = path
    return rep


# the line's last field is a whole quoted string ("" an escaped quote inside)
_WSIONODE_LAST_QUOTED = re.compile(r',\s*"(?:[^"]|"")*"$')


def parse_wsionode(line):
    """`+WSIONODE:...` (anywhere in the line: wsio-console's "[AT  ] " in front) -> the node's `rep` dict (with
    "ext" 0/1; the identity keys only when ext is 1, "ctrl" only for a control's answer), None when not one."""
    i = (line or "").find(WSIONODE_PREFIX)
    if i < 0:
        return None
    body = line[i + len(WSIONODE_PREFIX):].strip()
    try:
        f = next(csv.reader([body]))
    except (csv.Error, StopIteration):
        return None
    f = [x.strip() for x in f]
    if len(f) < WSIONODE_MIN_FIELDS:
        return None
    mac = _mac_or_none(f[0])
    try:
        num = [int(f[k]) for k in (1, 3, 4, 5, 6, 7, 9)]
    except ValueError:
        return None
    if mac is None:
        return None
    rep = _info_rep(mac, num[0], f[2], num[1], num[2], num[3], num[4], num[5], f[8])
    rep["ext"] = 1 if num[6] else 0
    try:
        # the identity through the firmware id (the tree's 13 fields); the Canopy module's FOTA fields after it. A
        # root without the module - an ATCMD root's own line, or the cli's line translated from a sample root's
        # console - ends at the id (13 fields, no "fota"): read only when that last field is a whole quoted string -
        # a line cut inside "<fw> (an older root's 128 B buffer) or run into the next one would leave a piece of the id
        if rep["ext"] and (len(f) >= 18 or (len(f) == 13 and _WSIONODE_LAST_QUOTED.search(body))):
            rep["boots"], rep["rst"], rep["fw"] = int(f[10]), _int(f[11]), f[12]
        if rep["ext"] and len(f) >= 18:
            rep["fota"] = {"st": int(f[13]), "pct": int(f[14]), "sess": int(f[15]), "res": int(f[16]),
                           "reason": int(f[17])}
        if len(f) >= 20 and int(f[18]):
            rep["ctrl"] = {"op": int(f[18]), "res": int(f[19])}
    except ValueError:
        return None
    if rep["ext"]:
        # the last field: a line the root cut short (its 128 B message buffer) or one run into the next ends here -
        # unknown caps, not a lost answer
        try:
            caps = int(f[WSIONODE_CAPS_FIELD]) if len(f) > WSIONODE_CAPS_FIELD else SDK_CAPS_UNKNOWN
        except ValueError:
            caps = SDK_CAPS_UNKNOWN
        _caps(rep, caps)
        _pin(rep, f)
    _mcs_answer(rep, num[5])
    return rep


def wsionode_root_canopy(line):
    """What a +WSIONODE line tells of the root that printed it (protocol.WSIONODE_TREE_FIELDS): True its build has the
    Canopy module (18 fields or more), False it has not (the tree's 13, the last one a whole quoted string), None the
    line tells nothing (not one, an older node's 10 in a cli URC, a line cut short)."""
    i = (line or "").find(WSIONODE_PREFIX)
    if i < 0:
        return None
    body = line[i + len(WSIONODE_PREFIX):].strip()
    try:
        n = len(next(csv.reader([body])))
    except (csv.Error, StopIteration):
        return None
    if n >= WSIONODE_CANOPY_MIN_FIELDS:
        return True
    if n == WSIONODE_TREE_FIELDS and _WSIONODE_LAST_QUOTED.search(body):
        return False
    return None


def _caps(rep, caps):
    """The node's capabilities (+WSIONODE <caps>) -> `canopy` (the firmware has the Canopy module: its controls and
    FOTA) and `fota_rx` (its FOTA receiver runs); both None for 255 or no <caps> (a node or a root older than them:
    unknown). Set even then: an identity answer is the firmware running NOW, so a flag an earlier image of the node
    left in its report (a FOTA / reflash to an older one) must not stay."""
    if caps == SDK_CAPS_UNKNOWN or not 0 <= caps <= 0xFF:
        rep["canopy"] = rep["fota_rx"] = rep["parent_ctl"] = None
        return
    rep["canopy"] = bool(caps & SDK_CAP_CANOPY)
    rep["fota_rx"] = bool(caps & SDK_CAP_FOTA)
    rep["parent_ctl"] = bool(caps & SDK_CAP_PARENT)


def _pin(rep, f):
    """The parent control's state (+WSIONODE <pin>,"<pin bssid>", after <caps>) -> `pin`: {"pinned", "once", "refused"
    (the asked parent refused by the node's path rules at the roam), "bssid" (the pinned parent, None unpinned)};
    None for 255 or no such fields (an older node, or an older root's 20 / 21 fields), set then too as _caps does
    (the firmware running now)."""
    rep["pin"] = None
    if len(f) <= WSIONODE_PIN_FIELD + 1:
        return
    try:
        v = int(f[WSIONODE_PIN_FIELD])
    except ValueError:
        return
    if not 0 <= v < 0xFF:
        return
    pinned = bool(v & SDK_PIN_PINNED)
    rep["pin"] = {"pinned": pinned, "once": bool(v & SDK_PIN_ONCE), "refused": bool(v & SDK_PIN_REFUSED),
                  "bssid": _mac_or_none(f[WSIONODE_PIN_FIELD + 1]) if pinned else None}


def _mcs_answer(rep, tx_mcs):
    """An MCS control's answer (op 3): its <tx_mcs> is the setting the node took (0..7, 10, 255 = rate control), not
    a TX MCS -> `mcs_cfg`, and no `mcs`."""
    ctrl = rep.get("ctrl")
    if ctrl and ctrl.get("op") == SDK_CTRL_MCS and tx_mcs is not None:
        rep.pop("mcs", None)
        rep["mcs_cfg"] = tx_mcs


def parse_cli_info(line):
    """The sample CLI root's `[WSIO-TREE] info <mac>: ...` line (`wsio info` / `canopy nctrl`) -> the same `rep` dict as
    parse_wsionode(), None when not one."""
    m = CLI_INFO_RE.search(line or "")
    if not m:
        return None
    mcs = m.group(6)
    rep = _info_rep(norm(m.group(1)), int(m.group(2)), m.group(4), int(m.group(5)), int(m.group(7)), int(m.group(8)),
                    int(m.group(9)), int(mcs) if mcs.isdigit() else None, m.group(3))
    rest = m.group(10) or ""
    rep["ext"] = 0
    x = CLI_INFO_ID_RE.search(rest)
    if x:
        rep["ext"] = 1
        rep["boots"], rep["rst"], rep["fw"] = int(x.group(1)), _int(x.group(2)), x.group(3)
        if x.group(4) is not None:          # a root without the Canopy module prints no FOTA part
            reason = _name_index(SDK_FOTA_REASONS, x.group(8)) if x.group(8) not in (None, "-") else 0
            rep["fota"] = {"st": _name_index(SDK_FOTA_STATES, x.group(4)), "pct": int(x.group(5)),
                           "sess": int(x.group(6)), "res": _name_index(SDK_FOTA_RES, x.group(7)), "reason": reason}
    x = CLI_INFO_CTRL_RE.search(rest)
    if x:
        op = _name_index([SDK_CTRL_OPS.get(i, "") for i in range(max(SDK_CTRL_OPS) + 1)], x.group(1))
        if x.group(3) is not None:
            res = int(x.group(3))               # "ctrl reboot ok 0": the number wins over the word
        else:
            res = _name_index([SDK_CTRL_RES.get(i, "") for i in range(256)], x.group(2))
        if op:
            rep["ctrl"] = {"op": op, "res": res}
    x = CLI_INFO_CANOPY_RE.search(rest)
    if x:
        rep["canopy"] = x.group(1) == "1"     # the CLI line has bit 0 only
    elif rep["ext"]:
        rep["canopy"] = None                  # the identity without the flag: an older node / root, unknown
    _mcs_answer(rep, int(mcs) if mcs.isdigit() else None)
    return rep


# the root's own WSIO events that are neither a node's nor the root's state (docs/atcmd_wsio.md "+WSIOEVENT"):
#   "TX_RESULT","<mac>",<id>,<status>   AT+WSIOTXRES=1: an AT+WSIOSEND frame's next-hop result (status TX_STATUSES)
#   "RX_DROP",<total>                   the root's RX queue dropped frames (a running total; AT+WSIOSTAT? counts them)
#   "TREE_FAIL"                         an AT+WSIOTREE query could not be sent
# -> the `wsio` event {t "wsio", ev "tx_result" | "rx_drop" | "tree_fail", ...} (model.Canopy: the event stream and
# the event center; a send job matches a TX_RESULT to its row by id)
TX_STATUSES = ("acked", "no_ack", "unconfirmed", "dropped")
CON_TX_STATUSES = ("acked", "no ACK", "unconfirmed", "dropped")      # wsio-console main.c tx_status[]
CON_TXRES_RE = re.compile(r"^tx result " + MAC_RE + r" id (\d+): (.+)$")
CON_RXDROP_RE = re.compile(r"^the target dropped received frames: (\d+) so far")
CON_TREEFAIL = "tree query could not be sent"


def wsio_event(name, args):
    """One +WSIOEVENT's name and arguments -> the `wsio` event, None for another one."""
    if name == "TX_RESULT" and len(args) >= 3 and args[1].isdigit() and args[2].isdigit():
        st = int(args[2])
        return {"t": "wsio", "ev": "tx_result", "mac": norm(args[0]), "id": int(args[1]), "status": st,
                "result": TX_STATUSES[st] if st < len(TX_STATUSES) else str(st)}
    if name == "RX_DROP" and args and args[0].isdigit():
        return {"t": "wsio", "ev": "rx_drop", "total": int(args[0])}
    if name == "TREE_FAIL":
        return {"t": "wsio", "ev": "tree_fail"}
    return None


def parse_at_urc(line):
    """One AT line -> list of events ([] for a line that carries none). Binary RX lines are reported as
    {"t": "_binary"} so the adapter can switch the root to hex mode; +BOOT as {"t": "_boot"} (the adapter's)."""
    if line.startswith(WSIONODE_PREFIX):
        rep = parse_wsionode(line)
        return node_info_events(rep) if rep else []
    if line.startswith(WSIONBR_PREFIX):
        ev = parse_wsionbr(line)
        return [ev] if ev else []
    m = BOOT_RE.match(line)
    if m:
        return [{"t": "_boot", "reason": m.group(1)}]
    m = RXD_HEX_RE.match(line)
    if m:
        try:
            data = bytes.fromhex(m.group(3))
        except ValueError:
            return []
        ev, _ = decode_app_frame(m.group(2), data)
        return [ev] if ev else []
    if RXD_BIN_RE.match(line):
        return [{"t": "_binary", "len": int(RXD_BIN_RE.match(line).group(1))}]
    m = TREE_ROW_RE.match(line)
    if m:
        return [{"t": "tree", "src": "at-tree", "mac": norm(m.group(1)), "hop": int(m.group(2)),
                 "bssid": norm(m.group(3)), "age_ms": int(m.group(4)), "rssi": int(m.group(5)),
                 "kids": int(m.group(6))}]
    m = WSIOEVENT_RE.match(line)
    if m:
        name, args = m.group(1), at_args(m.group(2))
        if name == "ROOT_UP":
            return [{"t": "root", "state": "up", "mac": norm(args[0]) if args else None,
                     "restored": bool(int(args[1])) if len(args) > 1 and args[1].isdigit() else None}]
        if name == "ROOT_FAIL":
            return [{"t": "root", "state": "fail"}]
        if name == "BC_DONE" and len(args) >= 2 and args[0].isdigit() and args[1].isdigit():
            # AT+WSIOBC's end: <id>,<status> - 2 the root's last copy went, 3 a copy did not (the adapter's: the
            # broadcast that waits for its id, at_common.broadcast())
            return [{"t": "bc_done", "id": int(args[0]), "status": int(args[1])}]
        ev = wsio_event(name, args)
        return [ev] if ev else []
    m = WEVENT_STA_RE.match(line)
    if m:
        return [{"t": "sta", "mac": norm(m.group(2)), "joined": m.group(1) == "STA_CONNECT"}]
    return []


# ---- wsio-console's log (the Pi's HSPI host, sdk/apps/atcmd/host/wsio-console) ----------------
CON_LINE_RE = re.compile(r"^(?:\d{4}-\d\d-\d\d )?\d\d:\d\d:\d\d\.\d{3} \[(\w+)\s*\] ?(.*)$")
CON_RX_TEXT_RE = re.compile(r"^" + MAC_RE + r" (\d+) B  (.*)$")
CON_RX_HEX_RE = re.compile(r"^" + MAC_RE + r" {7}([0-9a-f]{2}(?: [0-9a-f]{2})*)( \.\.\.)?$")
CON_LINKSTAT_RE = re.compile(r"^LINKSTAT hop (-?\d+) rssi (-?\d+)(?: parent " + MAC_RE + r")?(?: light (on|off))?"
                             r"(?: ver (\d+\.\d+\.\d+))?(?: candidates (\d+))?")
CON_ACK_RE = re.compile(r"^CTRL ACK seq (\d+): light (on|off)")
CON_REBOOT_RE = re.compile(r"^EVENT REBOOT boot (\d+) reason (\d+)")
CON_TREE_RE = re.compile(r"^" + MAC_RE + r" hop (-?\d+) parent " + MAC_RE + r"(?: rssi (-?\d+) children (\d+))?")
CON_JOIN_RE = re.compile(r"^" + MAC_RE + r" (?:associated to|left) the root")
CON_ROOT_UP_RE = re.compile(r"^root up on " + MAC_RE + r"( \(restored by fast connect\))?")
# wsio-console's form of the target's +BOOT (bench 11-06, wsio-console md5 f3608548): "[EVT ] target booted (reason 0x1)"
CON_BOOTED_RE = re.compile(r"^target booted \(reason (\S+?)\)")


def console_rx_text(mac, text):
    """wsio-console's decoded text of a frame (no -x): the fields it prints, nothing more."""
    mac = norm(mac)
    m = CON_LINKSTAT_RE.match(text)
    if m:
        ev = {"t": "rep", "mac": mac, "hop": int(m.group(1)), "rssi": int(m.group(2))}
        if m.group(3):
            ev["bssid"] = norm(m.group(3))
        if m.group(4):
            ev["light"] = 1 if m.group(4) == "on" else 0
        if m.group(5):
            ev["ver"] = m.group(5)
        return ev
    m = CON_ACK_RE.match(text)
    if m:
        return {"t": "ack", "mac": mac, "cmd": "app_ctrl", "aseq": int(m.group(1)), "res": 1 if m.group(2) == "on" else 0}
    m = CON_REBOOT_RE.match(text)
    if m:
        return {"t": "ev", "ev": "reboot", "mac": mac, "boots": int(m.group(1)), "reason": int(m.group(2))}
    return None


def parse_console_tagged(tag, text):
    """A wsio-console line other than RX -> list of events."""
    m = BOOT_RE.search(text)
    if m:
        return [{"t": "_boot", "reason": m.group(1)}]       # the target's +BOOT, whatever tag the console gave it
    m = CON_BOOTED_RE.match(text)
    if m:
        return [{"t": "_boot", "reason": m.group(1)}]       # ... as wsio-console prints it ([EVT ])
    if tag == "TREE":
        m = CON_TREE_RE.match(text)
        if m:
            ev = {"t": "tree", "src": "at-tree", "mac": norm(m.group(1)), "hop": int(m.group(2)),
                  "bssid": norm(m.group(3))}
            if m.group(4) is not None:
                ev["rssi"], ev["kids"] = int(m.group(4)), int(m.group(5))
            return [ev]
    elif tag in ("JOIN", "LEFT"):
        m = CON_JOIN_RE.match(text)
        if m:
            return [{"t": "sta", "mac": norm(m.group(1)), "joined": tag == "JOIN"}]
    elif tag == "EVT":
        m = CON_ROOT_UP_RE.match(text)
        if m:
            return [{"t": "root", "state": "up", "mac": norm(m.group(1)), "restored": bool(m.group(2))}]
        if text.startswith("root start FAILED"):
            return [{"t": "root", "state": "fail"}]
        # the root's TX_RESULT / RX_DROP / TREE_FAIL as wsio-console prints them (its main.c on_event)
        m = CON_TXRES_RE.match(text)
        if m:
            st = CON_TX_STATUSES.index(m.group(3)) if m.group(3) in CON_TX_STATUSES else None
            ev = wsio_event("TX_RESULT", [m.group(1), m.group(2), str(st)]) if st is not None else None
            return [ev] if ev else []
        m = CON_RXDROP_RE.match(text)
        if m:
            return [wsio_event("RX_DROP", [m.group(1)])]
        if text.startswith(CON_TREEFAIL):
            return [wsio_event("TREE_FAIL", [])]
    return []
