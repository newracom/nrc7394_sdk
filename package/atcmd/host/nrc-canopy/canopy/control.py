"""Node control from the WebUI: periodic node polls and sends to one node, a group or every node.

Send (POST /api/send): one action to the resolved targets (canopy/targets.py), as a background job with a result per
node (ok / no_ack / refused / send_failed / queued). Two groups of actions: "sdk" - what the SDK gives every node
whatever its application (the tree service's node info and control, the Canopy service) - and "app": features of
sample_wsio_tree's application (its CTRL frame), on only where the config says the nodes run it ([app] controls).

    action          at_uart / at_spi / cli / sim (SDK node info / ctrl; app CTRL)
    ping            AT+WSIOTREE="<mac>": the node's info is the answer
    reboot          AT+CANOPYNCTRL="<mac>",1 (REBOOT, 1..3 s after)
    clean           AT+CANOPYNCTRL="<mac>",2 (the clean procedure + reboot)
    clean_noreboot  AT+CANOPYNCTRL="<mac>",2,1
    mcs             AT+CANOPYNCTRL="<mac>",3,<mcs>: "mcs" 0..7 / 10 a fixed MCS, "rc" (255) rate control; saved in
                    the node's NVS. The answer carries the setting the node took
    light_on/off    app: CTRL SET (05 01 seq 01 / 00), [app] controls light
    raw             app: hex = the whole app frame; a CTRL (05 op seq ..) is matched to its ACK by seq
    report          app: CTRL RCFG (05 19 seq <mode> 00 <period s, BE>): "report_mode" poll / periodic / query,
                    optional "report_period_s" 30..3600, optional "nbr_n" 0..5 (neighbors reported, byte 7); saved
                    in the node's NVS, its ACK the settings in force. To every node (targets "all"): the node poll
                    follows - periodic rare ("node_poll_s", default 3600, 0 off), poll back to the period it had
                    (data_dir/report.json)
    cfg             app: CTRL CFG (05 1b seq <1 GET | 2 SET> <flags> <jitter s> <items>; docs/sample_smart_conn_l2.md
                    "CFG, op 0x1b"): a node's tree settings by their ids (canopy/data/wsio_cfg_keys.json). "cfg_op"
                    get ("keys": names / ids / "st.<status>", none: every key and status value) or set ("values":
                    {key: value}, each checked against the key's range and the keys a node does not take remotely
                    before anything goes). The node ACKs (the request taken or refused whole), then its EVENT CFG
                    carries each item's result (live: applied / in force, next: saved for the next start, range, ro,
                    ...) and the value in force - kept on the node (model.NodeRec.cfg). One frame carries at most
                    CFG_GET_CHUNK ids / CFG_SET_CHUNK SET items (AT+WSIOSEND's 40 inline bytes): more go as several
                    frames, each waited for (a node keeps one request pending: a newer one replaces it). Unicast one
                    node at a time; a SET to every node may go as broadcasts (NOACK: applied silently, no answer -
                    read back with a unicast GET); a tree-wide GET only unicast (the jittered broadcast GET is not
                    offered: 200 EVENTs in the node's 20 s slot spread would crowd the root)
    [app] controls ctrl: ping / reboot on an AT root as before the SDK node info - the app CTRL GET (05 02 seq 00) /
    REBOOT (05 10 seq 00, test build).
    mode unicast: one frame per node (the field chain's gaps: 50 ms, 100 ms from hop 2). An SDK node info / control
    waits for the node's answer (NODE_INFO_TIMEOUT_S) before the next node; "gap_s" (0..10) paces the SDK ones further
    (mcs: 1 s by default - a whole tree set one node at a time, never a group frame whose 200 answers would come back
    at once). POST /api/send {"cancel": true} stops a running SDK send between two nodes (the rest "skipped"), and
    any send before its next resend round.
    mode broadcast (targets "all" only): one reliable broadcast from an ATCMD root, AT+WSIOBC=256,"<hex>"[,<copies>]
    (docs/atcmd_wsio.md; the app CTRL under NRC_WSIO_PROTO_APP 0x0100 in the RBC envelope: every relay forwards it,
    every node takes it once) -> +WSIOBC:<id> OK, then +WSIOEVENT:"BC_DONE",<id>,<2 the last copy went | 3 a copy did
    not>. "copies" 1..4 (the root's default: 2). A group frame has no ACK and a broadcast is answered by nobody: only
    a frame whose node does not answer it goes (broadcast_not(): report poll / periodic as RCFG with MR_CTRL_F_NOACK,
    light on / off as SET with its trailing NOACK flags byte - a node before that byte ignores it and ACKs -, a cfg
    SET with NOACK, raw only a CTRL in its no-ACK form) - a ping or a reboot would bring ~200 answers back at once.
    The rows say "in the broadcast" (bcast, bcast_partial, bcast_unknown), never "ok": the effect shows in the nodes'
    reports.
    Never sent again by itself; a root whose firmware has no AT+WSIOBC (a bare ERROR) is refused from then on.
    resend (0..5; [app] send_resend, else RESEND_DEFAULT 0): after the ACK wait the unicast rows left no_ack /
    send_failed are sent again, up to that many more rounds, each with the same ACK wait for its rows; an ACK of any
    try counts (AT: each try a new seq, every one waited for; SDK: the node's answer, the
    reboot / clean's node info check against the first try). A row's "tries" says how many went. Never a broadcast,
    a raw frame, a reboot without a node info check, a clean without reboot (resend_not(): the plan says why).

Poll (GET/POST /api/poll): the root's node table every interval_s - AT: the adapter's AT+WSIOTREE? read (its
tree_poll_s, default 10 s, the root's own memory) and on its own period node_interval_s (node_poll_s, default 300 s,
spread over it; held off node_delay_s after the link up or a ROOT_UP) each listed node's SDK node info (or, [app]
linkstat_poll = 1, one LINKSTAT report request); kept in data_dir/poll.json over the config.
"""
import random
import re
import threading
import time

from . import paths

from .protocol import (APP_CFG_GET, APP_CFG_ITEMS_MAX, APP_CFG_RES_OK, APP_CFG_SET, APP_CFG_SET_ITEM_LEN, APP_CTRL_CFG)
from .protocol import (APP_CTRL_RCFG, APP_RCFG_PERIOD, APP_RCFG_QUERY, APP_RMODES, NBR_MAX,
                       NODE_INFO_TIMEOUT_S, ROOT_NO_CANOPY, ROOT_NO_CANOPY_TEXT,
                       SDK_CTRL_CLEAN_F_NOREBOOT, SDK_CTRL_MCS, SDK_CTRL_OPS, SDK_MCS_FIXED, SDK_MCS_RC)
from .targets import SUMMARY_KEYS, resolve

ACTIONS = ("ping", "reboot", "clean", "clean_noreboot", "mcs", "light_on", "light_off", "raw", "report", "cfg")
# the SDK node info / control: (op, arg) - op 0 AT+WSIOTREE="<mac>", else AT+CANOPYNCTRL="<mac>",<op>,<arg> / `wsio info`, `canopy nctrl`
# (mcs: the arg is the request's "mcs", sdk_op())
SDK_OP = {"ping": (0, 0), "reboot": (1, 0), "clean": (2, 0), "clean_noreboot": (2, SDK_CTRL_CLEAN_F_NOREBOOT),
          "mcs": (SDK_CTRL_MCS, None)}
SDK_GAP_RANGE = (0.0, 10.0)                  # "gap_s" of an SDK send: after each node's answer (or its timeout)
MCS_GAP_S = 1.0                              # ... mcs by default: the root gets its breath between two nodes
# sample_wsio_tree's application CTRL: (op, arg)
APP_OP = {"ping": (0x02, 0x00), "reboot": (0x10, 0x00), "light_on": (0x01, 0x01), "light_off": (0x01, 0x00)}
# [app] controls: which app features the nodes have (comma / space separated; empty or "none": none)
APP_FEATURES = {"light": ("light_on", "light_off"), "ctrl": ("ping", "reboot")}
APP_CONTROLS_DEFAULT = "light"
GAP_S, GAP_DEEP_S = 0.05, 0.10          # between unicast frames (f1.sh: 0.05 s, 0.10 s from hop 2)
ACK_WAIT_S = 10.0                       # after the last frame: ACKs still coming in (ack_wait_s: 1..30)
# an SDK control without an answer: the plain node info says whether the node took it (Control._verify_sdk) -
# a reboot / clean asked this long after the control went out (the node rebooted and re-joined), up to VERIFY_TRIES
VERIFY_REBOOT_S = 30.0
VERIFY_TRIES = 3
VERIFY_RETRY_S = 5.0
ACK_WAIT_PER_NODE_S = 0.05
ACK_WAIT_RANGE = (1.0, 30.0)
# "resend": rounds after the first in which the unicast rows left no_ack / send_failed are sent again, each round
# followed by the same ACK wait (ack_wait_s + ACK_WAIT_PER_NODE_S per row of the round); an ACK of any try counts.
# The request's, else [app] send_resend, else RESEND_DEFAULT (0: one try per node, the send of before)
RESEND_DEFAULT = 0
RESEND_RANGE = (0, 5)
RESEND_STATUSES = ("no_ack", "send_failed")
# the actions never sent again by themselves (the reason the plan and the UI show): a second one is not harmless
# and nothing tells whether the first was done. The SDK reboot / clean are sent again only to a node whose plain
# node info said it did not reboot (Control._verify_sdk), or whose root refused the command (nothing went out)
RESEND_NOT = {
    "raw": "a hand-made frame (any op, a reboot or a FOTA command too): sent once - the Resend failed button sends "
           "it again",
    "reboot": "a reboot is not sent again by itself: a lost answer would reboot the node twice and nothing here tells "
              "whether it ran (the Resend failed button sends it again)",
    "clean": "a clean is not sent again by itself on this root: no node info check tells whether it ran (the Resend "
             "failed button sends it again)",
    "clean_noreboot": "a clean without reboot is not sent again by itself: no node info shows whether it ran (the "
                      "Resend failed button sends it again)",
    "broadcast": "a broadcast is never sent again by itself: every node would take it again",
}
POLL_MIN_S, POLL_MAX_S = 10, 86400
AT_TREE_MIN_S = 5                       # the AT table read: the root's memory, no air time
NODE_POLL_MIN_S = 30
NODE_DELAY_MAX_S = 3600
POLL_KEYS = {"interval_s": "tree_poll_s", "node_interval_s": "node_poll_s", "node_delay_s": "node_poll_delay_s",
             "root_stat_s": "root_stat_poll_s", "sta_info_s": "sta_info_poll_s"}
# the root stat poll (adapters/at_common.py): AT+WSIOSTAT? and AT+WSTAINFO - the root's memory, no air time
ROOT_STAT_MIN_S, STA_INFO_MIN_S = 10, 60
AT_STAT_CMD = "AT+WSIOSTAT?"
AT_STA_CMD = "AT+WSTAINFO?"
# a report send to every node: the node poll in periodic mode (the reports tell), and the poll mode's when none known
REPORT_NODE_POLL_S = 3600
REPORT_POLL_BACK_S = 300                # at_common.NODE_POLL_DEFAULT_S
AT_POLL_CMD = "AT+WSIOTREE?"
AT_NODE_POLL_CMD = 'AT+WSIOTREE="<mac>" (each listed node, one at a time: its SDK node info)'
AT_NODE_POLL_LS = 'AT+WSIOSEND="FF:FF:FF:FF:FF:FF",7,"0502<seq>03<spread ms>" (LINKSTAT report request)'
GAPS = {
    "broadcast_root": "this root has no tree-wide broadcast (an ATCMD root's AT+WSIOBC): send to each node (mode "
                      "unicast)",
    "app_off": "an application feature (sample_wsio_tree's CTRL), off here: the nodes run another application "
               "([app] controls in the config turns it on)",
}
# mode broadcast: AT+WSIOBC=<proto>,"<hex>"[,<copies>] (atcmd_wsio_tx.c _atcmd_wsio_bc_set()) - the app CTRL goes
# under NRC_WSIO_PROTO_APP (api_wsio.h 0x0100, what AT+WSIOSEND sends under: sample_wsio_tree MR_COMM_PROTO)
BC_PROTO_APP = 0x0100
WSIOSEND_ID_RE = re.compile(r"^\+WSIOSEND:(\d+)$")     # AT+WSIOSEND's OK with its TX id (docs/atcmd_wsio.md)
BC_COPIES_RANGE = (1, 4)                # NRC_WSIO_RBC_COPIES_MAX; none given: the root's default (2)
BC_HEX_MAX = 40                         # ATCMD_WSIO_HEX_MAX
BC_STATUSES = ("bcast", "bcast_partial", "bcast_unknown")
# sample_wsio_tree's CTRL (multi_role_wsio_app.h; the frame here starts with its type 0x05, so "byte n" of the header
# is frame[n + 1]): MR_CTRL_F_NOACK, and where each op carries its flags
CTRL_F_NOACK, CTRL_F_REPORT, CTRL_F_NOW = 0x02, 0x01, 0x04
CTRL_GET, CTRL_RMODE, CTRL_ROOTJOIN = 0x02, 0x13, 0x18
CTRL_DIAG = (0x14, 0x15, 0x16)          # SCINFO, SIGMIN, STAT: an EVENT each, after a jitter (frame[6])
CTRL_SIGMIN = 0x15                      # ... writes sig_min: no broadcast form (broadcast_frame_not())
# why an action has no broadcast form: a node answers it (an ACK, or an EVENT at once), so a broadcast would bring
# every node's answer back at once - or there is no tree-wide frame for it at all
BROADCAST_NOT = {
    "sdk": "the SDK node info / control is a request to one node (AT+WSIOTREE / AT+CANOPYNCTRL): no broadcast form",
    "ping": "a ping is the node's answer: a broadcast would bring every node's answer back at once",
    "reboot": "a reboot is ACKed by each node (no no-ACK form): a broadcast would bring every node's ACK back at once "
              "and reboot the whole tree together",
    "query": "a report query is answered by each node: send it unicast",
    "cfg_get": "a settings read is answered by each node: read every node unicast, one at a time (the jittered "
               "broadcast read is not offered: ~200 answers in the node's 20 s slot spread would crowd the root)",
    "raw": "a raw broadcast goes only as a CTRL in its no-ACK form (GET / RMODE / RCFG / ROOTJOIN with MR_CTRL_F_NOACK, "
           "SCINFO / STAT with NOACK and a jitter): any other frame would be ACKed or answered by every node at once, "
           "writes what goes to one node at a time (SIGMIN), or is not the app's",
}


# a light SET to every node: SET with its trailing flags byte MR_CTRL_F_NOACK (multi_role_ctrl.c: applied without an
# ACK). A node of before that byte ignores it and ACKs - every such node answers at once
LIGHT_BC_NOTE = "a node whose firmware predates the no-ACK light SET ignores the flag and ACKs: each such node answers"
# sample_wsio_tree's CTRL CFG (protocol.py APP_CTRL_CFG): items per frame - an inline AT+WSIOSEND / AT+WSIOBC carries
# BC_HEX_MAX bytes (the 7-byte header, then GET ids of 1 byte / SET items of 5), the node takes APP_CFG_ITEMS_MAX
CFG_HDR_LEN = 7
CFG_GET_CHUNK = min(APP_CFG_ITEMS_MAX, 40 - CFG_HDR_LEN)                   # 32
CFG_SET_CHUNK = min(APP_CFG_ITEMS_MAX, (40 - CFG_HDR_LEN) // APP_CFG_SET_ITEM_LEN)   # 6
CFG_WAIT_S = 5.0            # unicast: a frame's EVENT CFG at the latest after this (the node answers at once, jitter 0)
CFG_OPS = ("get", "set")


def parse_cfg(b, broadcast=False):
    """A cfg send's body -> {"op": "get" | "set", "items": [[id, name, value or None]], "all": bool}; SendError 400
    CFG_INVALID with "errors" {key: reason} - every key checked (its name / id, a node's scope, a SET's range and the
    keys a node does not take remotely: cfgkeys.cfg_value) before anything goes on air."""
    from . import cfgkeys
    op = str(b.get("cfg_op") or "").strip().lower()
    if op not in CFG_OPS:
        raise SendError("cfg_op: get | set")
    items, errs, seen = [], {}, set()
    if op == "get":
        keys = b.get("keys")
        if keys in (None, "", []):
            return {"op": op, "items": [], "all": True}
        if not isinstance(keys, list):
            raise SendError("keys: a list of names / ids (none: every key)")
        for k in keys:
            try:
                m = cfgkeys.cfg_key(k)
            except ValueError as e:
                errs[str(k)] = str(e)
                continue
            if m["id"] not in seen:
                seen.add(m["id"])
                items.append([m["id"], m["key"], None])
    else:
        vals = b.get("values")
        if not isinstance(vals, dict) or not vals:
            raise SendError("values: an object {key: value}")
        for k, v in vals.items():
            try:
                m = cfgkeys.cfg_key(k)
                if m["id"] in seen:
                    raise ValueError("given twice")
                items.append([m["id"], m["key"], cfgkeys.cfg_value(m, v, broadcast)])
                seen.add(m["id"])
            except ValueError as e:
                errs[str(k)] = str(e)
    if errs:
        raise SendError("; ".join("%s: %s" % kv for kv in sorted(errs.items())), "CFG_INVALID", errors=errs)
    return {"op": op, "items": items, "all": False}


def cfg_frames(cfg, seq_of, broadcast=False):
    """The CTRL CFG frames of a parsed request (parse_cfg), CFG_GET_CHUNK / CFG_SET_CHUNK items each; seq_of(i) the
    i-th frame's seq. broadcast: flags MR_CTRL_F_NOACK (a SET: applied without an answer), jitter 0."""
    sub = APP_CFG_GET if cfg["op"] == "get" else APP_CFG_SET
    flags = CTRL_F_NOACK if broadcast else 0
    its = cfg["items"]
    size = CFG_GET_CHUNK if sub == APP_CFG_GET else CFG_SET_CHUNK
    chunks = [its[i:i + size] for i in range(0, len(its), size)] or [[]]
    out = []
    for i, ch in enumerate(chunks):
        seq = seq_of(i)
        fr = bytearray([0x05, APP_CTRL_CFG, (seq >> 8) & 0xFF, seq & 0xFF, sub, flags, 0])
        for it in ch:
            fr.append(it[0])
            if sub == APP_CFG_SET:
                fr += (it[2] & 0xFFFFFFFF).to_bytes(4, "big")
        out.append((bytes(fr), ch))
    return out


def parse_report(b):
    """A report send's body -> (mode name, MR_RMODE_* or APP_RCFG_QUERY, period s or 0 kept, nbr_n or None kept);
    ValueError else."""
    mode = str(b.get("report_mode") or "").strip().lower()
    if mode not in APP_RMODES and mode != "query":
        raise ValueError("report_mode: poll | periodic | query")
    v = b.get("report_period_s")
    period = 0
    if v not in (None, "", 0, "0"):
        try:
            period = int(v)
        except (TypeError, ValueError):
            period = -1
        if not APP_RCFG_PERIOD[0] <= period <= APP_RCFG_PERIOD[1]:
            raise ValueError("report_period_s: %d..%d (or none: kept)" % APP_RCFG_PERIOD)
    nbr = b.get("nbr_n")
    if nbr not in (None, ""):
        try:
            nbr = int(nbr)
        except (TypeError, ValueError):
            nbr = -1
        if not 0 <= nbr <= NBR_MAX:
            raise ValueError("nbr_n: 0..%d (or none: kept)" % NBR_MAX)
    else:
        nbr = None
    if mode == "query" and (period or nbr is not None):
        raise ValueError("report_mode query changes nothing: no report_period_s, no nbr_n")
    return mode, APP_RMODES.get(mode, APP_RCFG_QUERY), period, nbr


def report_text(mode, period):
    return "%s %s" % (mode or "?", "%d s" % period if period else "(period kept)")


def parse_mcs(v):
    """A request's "mcs": 0..7 / 10 (a fixed MCS) or "rc" / 255 (rate control) -> the op-3 arg; ValueError else."""
    s = str(v if v is not None else "").strip().lower()
    if s in ("rc", "auto", str(SDK_MCS_RC)):
        return SDK_MCS_RC
    if s.isdigit() and int(s) in SDK_MCS_FIXED:
        return int(s)
    raise ValueError("mcs: %s or \"rc\" (rate control)" % ", ".join(str(x) for x in SDK_MCS_FIXED))


def mcs_text(v):
    """An MCS setting as the UI says it: "MCS 3", "rate control"."""
    return "rate control" if v == SDK_MCS_RC else "MCS %s" % v


def sdk_op(action, mcs=None):
    """(op, arg) of an SDK action (mcs: the parsed setting)."""
    op, arg = SDK_OP[action]
    return (op, mcs) if op == SDK_CTRL_MCS else (op, arg)


def verify_verdict(op, arg, sent_ts, boots_before, info, now=None):
    """A control's row after its answer was lost (Control._verify_sdk): the fields to update from the node's plain
    info (None: it did not answer that either). ack False: taken by the node info, not by the control's answer."""
    now = time.time() if now is None else now
    if info is None:
        return {"status": "no_ack", "detail": "no answer, and no node info after it"}
    if op == SDK_CTRL_MCS:
        took = info.get("mcs_cfg")
        if took is not None and took == arg:
            return {"status": "ok", "ack": False, "mcs": took,
                    "detail": "%s taken (its answer was lost; the node info shows it)" % mcs_text(arg)}
        return {"status": "no_ack", "mcs": took,
                "detail": "no answer; the node info shows %s" % (mcs_text(took) if took is not None else "no setting")}
    boots, up = info.get("boots"), info.get("up")
    if isinstance(boots, int) and isinstance(boots_before, int) and boots > boots_before:
        why = "boots %d -> %d" % (boots_before, boots)
    elif isinstance(up, (int, float)) and up <= now - sent_ts:
        why = "up %ds since the control" % up
    else:
        return {"status": "no_ack", "detail": "no answer; the node info shows no reboot (up %ss%s)" % (
            up, ", boots %s" % boots if boots is not None else "")}
    return {"status": "ok", "ack": False,
            "detail": "%s done: rebooted (%s; its answer was lost)" % (SDK_CTRL_OPS.get(op, op), why)}


def resend_not(action, how, dialect, mode="unicast"):
    """Why the unanswered rows of a send are not sent again by themselves (RESEND_NOT), None when they are: a node
    info (ping on an AT root) and the settings (light, report, MON_CFG, MCS) do the same thing twice; a ping is a
    ping again; the SDK reboot / clean on an AT root only to a node its node info check says did not reboot."""
    if mode == "broadcast":
        return RESEND_NOT["broadcast"]
    if action == "raw":
        return RESEND_NOT["raw"]
    if how == "sdk":
        if action == "clean_noreboot":
            return RESEND_NOT["clean_noreboot"]
        if action in ("reboot", "clean") and dialect != "at":
            return RESEND_NOT["clean"]          # a sample CLI root's `canopy nctrl`: no node info check after it
        return None
    if action == "reboot":                      # the app CTRL REBOOT, the Canopy root's RESET_ONE
        return RESEND_NOT["reboot"]
    return None


def broadcast_not(action, how):
    """Why an action has no broadcast form (BROADCAST_NOT), None when it has one - what the actions list says; the
    plan checks the request itself further (broadcast_frame_not(): a report query, a raw frame that is answered)."""
    if how is None:
        return None                             # not here at all: the route's reason says why
    if how == "sdk":
        return BROADCAST_NOT["sdk"]
    if action in ("report", "raw", "cfg") or action in APP_FEATURES["light"]:
        return None                             # light: SET + NOACK; cfg: a SET (a GET: the plan refuses it)
    return BROADCAST_NOT.get(action, BROADCAST_NOT["sdk"])


def broadcast_frame_not(fr):
    """A raw frame for a broadcast: None when the nodes of sample_wsio_tree take it without an answer of their own at
    once (multi_role_wsio_app.h: GET with MR_CTRL_F_NOACK - not REPORT | NOW, the immediate report; RMODE / RCFG /
    ROOTJOIN with MR_CTRL_F_NOACK; a diagnostic SCINFO / STAT with NOACK whose jitter is not 0 - absent: the
    node's MR_DIAG_JITTER_S), else why not. SET, REBOOT, CLEAN, FIND, FSLOT are always ACKed, NBR sends its EVENT at
    once, SIGMIN writes sig_min - one node at a time, a node does not take it from a broadcast -, anything else (not
    a CTRL, an op this list does not know) is not offered."""
    fr = bytes(fr or b"")
    if len(fr) < 5 or fr[0] != 0x05:
        return BROADCAST_NOT["raw"]
    op = fr[1]
    if op == CTRL_GET:
        f = fr[4]
        if f & CTRL_F_NOACK and not (f & CTRL_F_REPORT and f & CTRL_F_NOW):
            return None
    elif op in (CTRL_RMODE, APP_CTRL_RCFG, CTRL_ROOTJOIN):
        if len(fr) >= 6 and fr[5] & CTRL_F_NOACK:
            return None
    elif op in CTRL_DIAG and op != CTRL_SIGMIN:
        if len(fr) >= 6 and fr[5] & CTRL_F_NOACK and (len(fr) < 7 or fr[6] != 0):
            return None
    return BROADCAST_NOT["raw"]


def parse_copies(v):
    """A broadcast's "copies" (None / "": the root's default) -> None or 1..4; ValueError else."""
    if v in (None, ""):
        return None
    s = str(v).strip()
    if isinstance(v, bool) or not s.isdigit() or not BC_COPIES_RANGE[0] <= int(s) <= BC_COPIES_RANGE[1]:
        raise ValueError("copies: %d..%d (none: the root's default, 2)" % BC_COPIES_RANGE)
    return int(s)


def bc_command(frame, copies=None, proto=BC_PROTO_APP):
    """AT+WSIOBC=<proto>,"<HEX>"[,<copies>]."""
    return 'AT+WSIOBC=%d,"%s"' % (proto, bytes(frame).hex().upper()) + (",%d" % copies if copies else "")


def parse_resend(v, default=RESEND_DEFAULT):
    """A request's "resend" (None / "": default) -> 0..5; ValueError else."""
    if v in (None, ""):
        return default
    s = str(v).strip()
    if isinstance(v, bool) or not s.isdigit() or not RESEND_RANGE[0] <= int(s) <= RESEND_RANGE[1]:
        raise ValueError("resend: %d..%d" % RESEND_RANGE)
    return int(s)


def app_controls(cfg=None):
    """[app] controls -> the set of app features on (APP_FEATURES keys)."""
    v = (cfg or {}).get("controls", APP_CONTROLS_DEFAULT)
    words = set(str(v if v is not None else "").replace(",", " ").lower().split())
    return {w for w in words if w in APP_FEATURES}


def action_route(action, dialect, controls=None, no_canopy=False):
    """(group, how, reason) of an action: how "sdk" (node info / control), "app" (the app CTRL frame) or None (not here: reason says why). no_canopy: the root's build has no Canopy module (its node info's
    field count, adapters/at_common.py root_canopy): no node control - its node info (ping) stays."""
    controls = app_controls() if controls is None else controls
    if dialect == "at":
        if action in ("raw", "report", "cfg"):
            return "app", "app", None
        if action in APP_FEATURES["ctrl"] and "ctrl" in controls:
            return "app", "app", None
        if action in SDK_OP:
            if no_canopy and SDK_OP[action][0]:
                return "sdk", None, ROOT_NO_CANOPY_TEXT
            return "sdk", "sdk", None
        if action in APP_FEATURES["light"]:
            return ("app", "app", None) if "light" in controls else ("app", None, GAPS["app_off"])
        return "sdk", None, None
    return ("app" if action in APP_FEATURES["light"] else "sdk"), None, "no root"


class SendError(Exception):
    def __init__(self, msg, code="INVALID", status=400, **extra):
        super().__init__(msg)
        self.code = code
        self.status = status
        self.extra = extra


def actions_for(dialect, controls=None, no_canopy=False, caps=None, gaps=None):
    """[{name, group, unicast, broadcast, reason, broadcast_not, resend_not}] for the UI (reason: why not, when not;
    broadcast_not: why there is no broadcast of it - the root's (caps send_broadcast, its gap) or the action's;
    resend_not: why a unicast send of it is not sent again by itself, None when it is)."""
    caps = caps or {}
    root_bc = None if caps.get("send_broadcast") else ((gaps or {}).get("send_broadcast") or GAPS["broadcast_root"])
    out = []
    for a in ACTIONS:
        group, how, reason = action_route(a, dialect, controls, no_canopy)
        ok = how is not None
        bnot = root_bc or broadcast_not(a, how) if ok else None
        out.append({"name": a, "group": group, "unicast": ok, "broadcast": ok and bnot is None,
                    "reason": reason, "broadcast_not": bnot,
                    "resend_not": resend_not(a, how, dialect) if ok else None})
    return out


class Control(object):
    def __init__(self, canopy, app_cfg=None):
        """app_cfg: [app] of the config (controls, linkstat_poll)."""
        self.c = canopy
        self.app_cfg = dict(app_cfg or {})
        self.controls = app_controls(self.app_cfg)
        self.lock = threading.Lock()
        self.thread = None
        self.n = 0
        self.job = None
        self.acks = {}                  # (mac, seq) -> (ts, res, ack): app CTRL ACKs seen (AT)
        self.ack_lock = threading.Lock()
        canopy.ack_hooks.append(self._on_ack)
        self.cfg_evs = {}               # (mac, seq) -> (ts, event): EVENT CFG seen (the answer to CTRL CFG)
        canopy.cfg_hooks.append(self._on_cfg)
        canopy.send_job = self
        # the root's TX_RESULTs (adapters/wsio_app.py wsio_event, AT+WSIOTXRES=1): id -> (mac, job) of the AT+WSIOSEND
        # that got it (+WSIOSEND:<id>); a row's "tx" is its frame's next-hop result
        self.tx_ids = {}
        canopy.event_hooks.append(self._on_stream)
        self._cancel = threading.Event()        # POST /api/send {"cancel": true}: an SDK send stops between nodes

    # -- ACKs -----------------------------------------------------------------------------------------
    def _on_ack(self, data):
        if data.get("cmd") == "app_ctrl" and isinstance(data.get("aseq"), int):
            with self.ack_lock:
                self.acks[(data.get("mac"), data["aseq"])] = (time.time(), data.get("res"), data)
                if len(self.acks) > 4096:
                    for k in list(self.acks)[:1024]:
                        del self.acks[k]

    def _on_stream(self, ev):
        """model.Canopy.event_hooks (under its lock, quick): a TX_RESULT of a frame this send job sent -> its row's
        "tx" (acked / no_ack / unconfirmed / dropped)."""
        d = ev.get("data") or {}
        if ev.get("kind") != "root_wsio" or d.get("ev") != "tx_result":
            return
        with self.ack_lock:
            who = self.tx_ids.get(d.get("id"))
        j = self.job
        if who is None or j is None or who[1] != j.get("id") or who[0] != d.get("mac"):
            return
        r = self._row(who[0])
        if r is not None:
            r["tx"] = d.get("result")

    def resend_default(self):
        """[app] send_resend (empty, missing or out of range: RESEND_DEFAULT)."""
        try:
            return parse_resend(self.app_cfg.get("send_resend"))
        except ValueError:
            return RESEND_DEFAULT

    def running(self):
        return self.thread is not None and self.thread.is_alive()

    def state(self):
        with self.lock:
            j = dict(self.job) if self.job else {"id": 0, "state": "idle"}
            if self.job:
                j["rows"] = [dict(r) for r in self.job["rows"]]
                counts = {}
                for r in j["rows"]:
                    counts[r["status"]] = counts.get(r["status"], 0) + 1
                j["counts"] = counts
            j["running"] = self.running()
            return j

    # -- the plan ---------------------------------------------------------------------------------------
    def _source(self):
        from .adapters import Adapter, describe_source
        src = self.c.source
        name, dialect, caps = describe_source(src)
        return src, name, dialect, caps, isinstance(src, Adapter)

    def plan(self, b):
        src, name, dialect, caps, is_adapter = self._source()
        action = b.get("action")
        if action not in ACTIONS:
            raise SendError("action: %s" % " | ".join(ACTIONS))
        if not caps.get("send_unicast"):
            raise SendError("%s: no node control on this source" % name,
                            "NO_SOURCE" if name == "none" else "NOT_SUPPORTED_BY_DIALECT", 501)
        if b.get("retry_failed"):
            if not self.job or not self.job.get("rows"):
                raise SendError("no send to retry")
            # a broadcast's rows are not failed ones: nothing tells which node missed it (the reports do)
            failed = [r["mac"] for r in self.job["rows"]
                      if r["status"] not in ("ok", "queued", "skipped") + BC_STATUSES]
            if not failed:
                raise SendError("nothing failed in send %d" % self.job["id"])
            # the nodes asked for again, whatever their status now (one gone stale is what a retry is for)
            b = dict(b, targets={"kind": "macs", "macs": failed, "include_offline": True}, mode="unicast")
        try:
            tg = resolve(self.c, b.get("targets"))
        except ValueError as e:
            raise SendError(str(e))
        no_canopy = getattr(src, "root_canopy", None) is False
        group, how, reason = action_route(action, dialect, self.controls, no_canopy)
        mode = b.get("mode") or "unicast"
        if mode not in ("unicast", "broadcast"):
            raise SendError("mode: unicast | broadcast")
        if mode == "broadcast" and tg["kind"] != "all":
            raise SendError("mode broadcast reaches every node: a group or a list goes unicast")
        if mode == "broadcast" and not caps.get("send_broadcast"):
            gap = (src.live_gaps() if is_adapter else {}).get("send_broadcast") or GAPS["broadcast_root"]
            raise SendError(gap, "NOT_SUPPORTED_BY_DIALECT", 501, gap="AT+WSIOBC")
        if how is None:
            if reason == ROOT_NO_CANOPY_TEXT:
                raise SendError(reason, "NOT_SUPPORTED_BY_DIALECT", 501, group=group, gap=ROOT_NO_CANOPY)
            raise SendError(reason or "%s: not on this root" % action, "NOT_SUPPORTED_BY_DIALECT", 501, group=group)
        copies = None
        if mode == "broadcast":
            why = broadcast_not(action, how)
            if why:
                raise SendError(why, "NOT_BROADCAST", 400, group=group)
            if tg["skipped"] and not tg.get("include_monitor_only"):
                # a group frame reaches every node, the ones of another application too (their own protocol 0x0100)
                raise SendError("the tree has %d monitor-only node(s) (another application): a broadcast reaches "
                                "them too - include them (include_monitor_only) or send unicast" % len(tg["skipped"]),
                                "MONITOR_ONLY", skipped=tg["skipped"])
            try:
                copies = parse_copies(b.get("copies"))
            except ValueError as e:
                raise SendError(str(e))
        elif b.get("copies") not in (None, ""):
            raise SendError("copies: a broadcast's only")
        mcs = None
        if action == "mcs":
            try:
                mcs = parse_mcs(b.get("mcs"))
            except ValueError as e:
                raise SendError(str(e))
        rcfg = None
        if action == "report":
            try:
                rcfg = parse_report(b)
            except ValueError as e:
                raise SendError(str(e))
            node_poll = None
            if tg["kind"] == "all" and rcfg[0] != "query" and b.get("node_poll", True) is not False:
                node_poll = REPORT_NODE_POLL_S
                if rcfg[0] == "periodic" and b.get("node_poll_s") not in (None, ""):
                    try:
                        node_poll = int(b["node_poll_s"])
                    except (TypeError, ValueError):
                        node_poll = -1
                    if not (node_poll == 0 or NODE_POLL_MIN_S <= node_poll <= POLL_MAX_S):
                        raise SendError("node_poll_s: 0 (off) or %d..%d" % (NODE_POLL_MIN_S, POLL_MAX_S))
                if rcfg[0] == "poll":
                    node_poll = load_report().get("node_poll_s_before") or REPORT_POLL_BACK_S
        gap = None
        if how == "sdk":
            gap = MCS_GAP_S if action == "mcs" else None
            if b.get("gap_s") not in (None, ""):
                try:
                    gap = float(b["gap_s"])
                except (TypeError, ValueError):
                    gap = -1.0
                if not SDK_GAP_RANGE[0] <= gap <= SDK_GAP_RANGE[1]:
                    raise SendError("gap_s: %g..%g" % SDK_GAP_RANGE)
        raw = None
        if action == "raw":
            h = str(b.get("hex") or "").replace(" ", "").replace(":", "")
            try:
                raw = bytes.fromhex(h)
            except ValueError:
                raise SendError("hex: bytes in hex")
            if not raw or len(raw) > BC_HEX_MAX:
                raise SendError("hex: 1..%d bytes" % BC_HEX_MAX)
        cfg = parse_cfg(b, mode == "broadcast") if action == "cfg" else None
        if mode == "broadcast":
            why = BROADCAST_NOT["query"] if rcfg is not None and rcfg[0] == "query" else \
                broadcast_frame_not(raw) if raw is not None else \
                BROADCAST_NOT["cfg_get"] if cfg is not None and cfg["op"] == "get" else None
            if why:
                raise SendError(why, "NOT_BROADCAST", 400, group=group)
        # a cfg frame's answer comes at once (unicast, jitter 0): each frame waited for this long, one node at a time
        wait = CFG_WAIT_S if cfg is not None else ACK_WAIT_S
        if b.get("ack_wait_s") not in (None, ""):
            try:
                wait = float(b["ack_wait_s"])
            except (TypeError, ValueError):
                wait = -1.0
            if not ACK_WAIT_RANGE[0] <= wait <= ACK_WAIT_RANGE[1]:
                raise SendError("ack_wait_s: %g..%g" % ACK_WAIT_RANGE)
        try:
            resend = parse_resend(b.get("resend"), self.resend_default())
        except ValueError as e:
            raise SendError(str(e))
        # asked, but not for this action / mode: one try, and the plan says why
        skip = resend_not(action, how, dialect, mode) if resend else None
        rounds = 1 if skip else 1 + resend
        if not tg["macs"]:
            raise SendError("no target (offline: %d, monitor-only: %d)" % (len(tg["offline"]), len(tg["skipped"])),
                            "NO_TARGET", skipped=tg["skipped"])
        cmds = []
        if mode == "broadcast":
            # one command for the whole tree (a cfg SET of more items: one per frame); a seq is picked when it goes
            frs = [f for f, _ in cfg_frames(cfg, lambda i: 0, True)] if cfg is not None else \
                [self._app_frame(action, raw, 0, rcfg, broadcast=True)]
            for fr in frs:
                c = bc_command(fr, copies)
                if action != "raw":
                    c = c.replace(fr.hex().upper(), fr[:2].hex().upper() + "<seq>" + fr[4:].hex().upper())
                cmds.append(("at " if name == "at_spi" else "") + c)
        else:
            for m in tg["macs"]:
                if how == "sdk":
                    cmds.append(self._sdk_preview(name, action, m, mcs))
                elif cfg is not None:
                    cmds.extend(self._frame_preview(name, m, f) for f, _ in cfg_frames(cfg, lambda i: 0))
                else:
                    cmds.append(self._at_preview(name, action, m, raw, rcfg))
        out = {"action": action, "mode": mode, "adapter": name, "dialect": dialect, "group": group, "how": how,
               "targets": {k: tg[k] for k in SUMMARY_KEYS},
               "macs": tg["macs"], "hop_of": tg["hop_of"], "raw": raw.hex() if raw else None,
               "ack_wait_s": wait, "resend": resend, "resend_not": skip, "rounds": rounds, "commands": cmds}
        if mode == "broadcast":
            out["broadcast"] = {"proto": BC_PROTO_APP, "copies": copies, "command": cmds[0],
                                # wsio-console (at_spi) does not pass BC_DONE on: the root's word on its copies is lost
                                "bc_done": bool(getattr(src, "BC_DONE_SEEN", True))}
            if len(cmds) > 1:
                out["broadcast"]["commands"] = list(cmds)
            if action in APP_FEATURES["light"]:
                out["broadcast"]["note"] = LIGHT_BC_NOTE
        if cfg is not None:
            n_fr = len(cfg_frames(cfg, lambda i: 0))
            out["cfg"] = {"op": cfg["op"], "all": cfg["all"], "items": cfg["items"], "frames": n_fr,
                          "keys": [it[1] for it in cfg["items"]]}
            if cfg["op"] == "set":
                out["cfg"]["values"] = {it[1]: it[2] for it in cfg["items"]}
            if mode == "broadcast":
                # no node answers a broadcast SET: the read-back to send after it (unicast, one node at a time)
                out["cfg"]["verify"] = {"action": "cfg", "cfg_op": "get", "keys": out["cfg"]["keys"],
                                        "targets": b.get("targets"), "mode": "unicast"}
            else:
                # one node at a time, each frame's answer (or the wait) and the gap: the longest it takes
                out["eta_max_s"] = int(round((wait + GAP_DEEP_S) * n_fr * len(tg["macs"]) * rounds))
        if how == "sdk":
            # one node at a time, its answer (or NODE_INFO_TIMEOUT_S) and the gap: the longest it can take (every
            # node without an answer in every round)
            out["gap_s"] = gap
            per = NODE_INFO_TIMEOUT_S + (gap if gap is not None else GAP_DEEP_S)
            out["eta_max_s"] = int(round(per * len(tg["macs"]) * rounds))
        if mcs is not None:
            out["mcs"] = mcs
        if rcfg is not None:
            out["report"] = {"mode": rcfg[0], "period_s": rcfg[2] or None}
            if rcfg[3] is not None:
                out["report"]["nbr_n"] = rcfg[3]
            if node_poll is not None and dialect == "at" and is_adapter:
                out["node_poll_s"] = node_poll     # what the node poll becomes (to every node only)
        return out

    @staticmethod
    def _sdk_preview(name, action, mac, mcs=None):
        op, arg = sdk_op(action, mcs)
        from .adapters.at_common import node_info_cmd
        return ("at " if name == "at_spi" else "") + node_info_cmd(mac, op, arg)

    @staticmethod
    def _app_frame(action, raw, seq, rcfg=None, broadcast=False):
        if action == "raw":
            return raw
        if action == "report":
            # CTRL RCFG: mode, flags 0 (ACKed; a broadcast: MR_CTRL_F_NOACK - the node takes it, answers nothing, and
            # its next periodic report goes at a random point of the period), period (0 kept)[, the neighbors - only
            # when one is given: an older node ignores the byte]
            fr = bytes([0x05, APP_CTRL_RCFG, (seq >> 8) & 0xFF, seq & 0xFF, rcfg[1],
                        CTRL_F_NOACK if broadcast else 0, rcfg[2] >> 8, rcfg[2] & 0xFF])
            return fr + bytes([rcfg[3]]) if len(rcfg) > 3 and rcfg[3] is not None else fr
        op, arg = APP_OP[action]
        if broadcast and action in APP_FEATURES["light"]:
            # SET's trailing flags byte: MR_CTRL_F_NOACK, applied without an ACK (an older node ignores it, ACKs)
            return bytes([0x05, op, (seq >> 8) & 0xFF, seq & 0xFF, arg, CTRL_F_NOACK])
        return bytes([0x05, op, (seq >> 8) & 0xFF, seq & 0xFF, arg])

    def _at_preview(self, name, action, mac, raw, rcfg=None):
        fr = self._app_frame(action, raw, 0, rcfg)
        return self._frame_preview(name, mac, fr, action != "raw")

    @staticmethod
    def _frame_preview(name, mac, fr, seq=True):
        """The command that sends an app frame to one node (seq True: its seq shown as <seq>, picked when it goes)."""
        h = fr.hex().upper()
        if seq:
            h = h[:4] + "<seq>" + h[8:]
        if name == "at_spi":
            return "sendhex %s %s" % (mac.upper(), h.lower())
        return 'AT+WSIOSEND="%s",%d,"%s"' % (mac.upper(), len(fr), h)

    # -- run ------------------------------------------------------------------------------------------------
    def cancel(self):
        """Stop the running send between two nodes (an SDK send: one node at a time; the rest "skipped") and before its
        next resend round (the rows left as they are, "cancelled: not sent again")."""
        with self.lock:
            if not self.running():
                raise SendError("no send is running", "NOT_RUNNING", 409)
            self._cancel.set()
            return {"ok": True, "job": self.job["id"], "cancel": True}

    def request(self, b):
        if b.get("cancel"):
            return self.cancel()
        p = self.plan(b)
        if self.c.link_busy():
            raise SendError(self.c.link_busy(), "BUSY_FOTA", 409)
        if b.get("dry_run"):
            p.pop("hop_of", None)
            return dict(p, ok=True, dry_run=True)
        with self.lock:
            if self.running():
                raise SendError("a send is running", "BUSY_JOB", 409)
            self.n += 1
            rows = [{"mac": m, "hop": p["hop_of"].get(m), "status": "pending", "detail": None, "tries": 0}
                    for m in p["macs"]]
            rows += [{"mac": s["mac"], "hop": None, "status": "skipped", "detail": s["reason"], "tries": 0}
                     for s in p["targets"]["skipped"]]
            # round: the one running (1 the first send, 2.. the resends), rounds: at most
            self.job = {"id": self.n, "state": "running", "action": p["action"], "mode": p["mode"],
                        "adapter": p["adapter"], "dialect": p["dialect"], "targets": p["targets"], "raw": p["raw"],
                        "started": time.time(), "finished": None, "rows": rows, "error": None,
                        "counts": {}, "resend": p["resend"], "resend_not": p["resend_not"], "round": 0,
                        "rounds": p["rounds"]}
            for k in ("mcs", "gap_s", "eta_max_s", "report", "node_poll_s", "broadcast", "cfg"):
                if k in p:
                    self.job[k] = p[k]
            if p.get("report"):
                p["rcfg"] = parse_report(b)
            self._cancel.clear()
            self.thread = threading.Thread(target=self._run, args=(p,), daemon=True, name="send-job")
            self.thread.start()
        if "node_poll_s" in p:
            self.job["node_poll"] = self._report_node_poll(p["report"], p["node_poll_s"])
        self._event(force=True)
        return {"ok": True, "job": self.n, "count": len(rows), "action": p["action"], "mode": p["mode"]}

    def _event(self, force=False):
        j = self.job
        counts = {}
        for r in j["rows"]:
            counts[r["status"]] = counts.get(r["status"], 0) + 1
        j["counts"] = counts
        rnd = " round %d/%d" % (j["round"], j["rounds"]) if j.get("rounds", 1) > 1 and j.get("round") else ""
        data = {"t": "send", "job": j["id"], "state": j["state"], "counts": counts}
        if rnd:
            data.update(round=j["round"], rounds=j["rounds"])
        with self.c.lock:
            self.c._push_event("job", "[send] %d %s %s%s: %s" % (j["id"], j["action"], j["state"], rnd, " ".join(
                "%s=%d" % kv for kv in sorted(counts.items()))), data, time.time())

    def _row(self, mac):
        for r in self.job["rows"]:
            if r["mac"] == mac:
                return r
        return None

    def _round(self, k, macs, p):
        """Round k (1: the first send) to these rows: None when there is none to run - past the rounds asked, no row
        left to send again, or a cancel (between two rounds)."""
        if k > p.get("rounds", 1) or not macs:
            return None
        if k > 1 and self._cancel.is_set():
            for m in macs:
                r = self._row(m)
                if "(cancelled" not in (r.get("detail") or ""):
                    r["detail"] = "%s (cancelled: not sent again)" % (r.get("detail") or "no answer")
            return None
        with self.lock:
            self.job["round"] = k
        if k > 1:
            self._event()
        return list(macs)

    def _again(self, macs, ok=None):
        """The rows of a round to send in the next one: still no_ack / send_failed (and ok(row) when given)."""
        return [m for m in macs if self._row(m)["status"] in RESEND_STATUSES and (ok is None or ok(self._row(m)))]

    def _run(self, p):
        try:
            if p.get("mode") == "broadcast":
                self._run_bc(p)
            elif p.get("how") == "sdk":
                self._run_sdk(p)
            elif p.get("cfg") is not None:
                self._run_cfg(p)
            else:
                self._run_at(p)
            state = "aborted" if self._cancel.is_set() else "done"
        except Exception as e:  # noqa: BLE001
            self.job["error"] = "%s: %s" % (type(e).__name__, e)
            state = "failed"
        with self.lock:
            self.job["state"] = state
            self.job["finished"] = time.time()
        self._event(force=True)

    @staticmethod
    def _rtt(r):
        """Frame out -> its ACK in, ms (the root's CLI / AT round trip included); None when not known. An ACK in
        before its frame went out is not this frame's (or the clock stepped): not known either, never shown as 0."""
        if r.get("sent_ts") is None or r.get("ack_ts") is None:
            return None
        ms = int(round((r["ack_ts"] - r["sent_ts"]) * 1000))
        return ms if ms >= 0 else None

    def _gap(self, hop):
        time.sleep(GAP_DEEP_S if (hop or 0) >= 2 else GAP_S)

    def _run_sdk(self, p):
        """The SDK node info / control, one node at a time: the node's answer is its ACK (rtt: command out to the
        answer in)."""
        src = self.c.source
        op, arg = sdk_op(p["action"], p.get("mcs"))
        gap = p.get("gap_s")

        def query(m):
            return src.node_info_ex(m, op, arg)
        verifiable = self._verifiable(op, arg)
        reboots = verifiable and op != SDK_CTRL_MCS
        first = {}                                  # mac -> (boots before, time) of its first try: the verify's
        # a reboot / clean that may go again: its node info said it did not reboot, or the root said ERROR
        again = set()
        k, macs = 1, self._round(1, p["macs"], p)
        while macs:
            verify = []
            for i, m in enumerate(macs):
                r = self._row(m)
                if self._cancel.is_set():
                    if k == 1:
                        r.update(status="skipped", detail="cancelled")
                    else:
                        r["detail"] = "%s (cancelled: not sent again)" % (r.get("detail") or "no answer")
                    continue
                boots = self._node_boots(m)
                t0 = time.time()
                first.setdefault(m, (boots, t0))
                r.update(status="sent", sent_ts=t0, tries=r.get("tries", 0) + 1)
                again.discard(m)
                try:
                    res, info, ts = query(m)
                except Exception as e:  # noqa: BLE001
                    r.update(status="send_failed", detail="%s: %s" % (type(e).__name__, e))
                    continue
                self._sdk_result(r, op, res, info, ts, arg)
                if r["status"] == "send_failed" and res.end == "error":
                    again.add(m)                    # the root said ERROR: nothing went out
                if r["status"] == "no_ack" and verifiable:
                    r.update(status="verifying",
                             detail="no answer in %g s: the node info will tell" % NODE_INFO_TIMEOUT_S)
                    verify.append((r, m, first[m][0]))
                self._event()
                if gap is None:
                    self._gap(r["hop"])
                elif i + 1 < len(macs):
                    self._cancel.wait(gap)              # paced; a cancel ends the wait
            if verify:
                # a reboot of any try counts: boots against the first try's, uptime since the first try
                again.update(self._verify_sdk(src, op, arg, verify, {m: first[m][1] for _, m, _ in verify}))
            k += 1
            nxt = self._again(macs, (lambda row: row["mac"] in again) if reboots else None)
            if reboots and k <= p.get("rounds", 1):
                for m in self._again(macs):
                    if m not in again:
                        r = self._row(m)
                        r["detail"] = "%s; not sent again: nothing tells whether it ran" % (r.get("detail") or
                                                                                          "no answer")
            macs = self._round(k, nxt, p)

    @staticmethod
    def _verifiable(op, arg):
        """A control whose effect a plain node info shows: a reboot / clean that reboots (boots, uptime), an MCS
        setting (the info's MCS setting)."""
        if op == SDK_CTRL_MCS:
            return True
        return op in (1, 2) and not (op == 2 and arg & SDK_CTRL_CLEAN_F_NOREBOOT)

    def _node_boots(self, mac):
        with self.c.lock:
            n = self.c.nodes.get(mac)
            return (n.report.get("boots") if n else None)

    def _verify_sdk(self, src, op, arg, rows, since=None):
        """The controls without an answer (no_ack): the node took it all the same when its plain node info says so -
        rebooted since (boots up, or an uptime shorter than the time since the control went out), or runs the MCS
        asked for. The answer of a control can be lost on the way back where the control itself was not (field
        11-08: a +WSIONODE line the root cut at its 128 B message buffer never parsed, the reboot had happened).
        A reboot is asked VERIFY_REBOOT_S after the control (the node re-joins first), then up to VERIFY_TRIES
        times. since: mac -> the time its first try went out (a resend: a reboot since then is done, whichever try
        did it). -> the macs whose node info said it was not done (no reboot, another MCS): the ones a resend round
        may send again."""
        if op != SDK_CTRL_MCS:
            last = max(r["sent_ts"] for r, _, _ in rows)
            self._cancel.wait(max(0.0, last + VERIFY_REBOOT_S - time.time()))
        not_done = set()
        for r, m, before in rows:
            if self._cancel.is_set():
                r.update(status="no_ack", detail="no answer (cancelled before the node info check)")
                continue
            info = None
            # an MCS setting: one look (the node is up, only its answer was lost); a reboot: it may still re-join
            for k in range(1 if op == SDK_CTRL_MCS else VERIFY_TRIES):
                try:
                    _, info, _ = src.node_info_ex(m, 0, 0)
                except Exception:  # noqa: BLE001
                    info = None
                if info is not None or self._cancel.wait(VERIFY_RETRY_S):
                    break
            r.update(**verify_verdict(op, arg, (since or {}).get(m, r["sent_ts"]), before, info))
            if info is not None and r["status"] == "no_ack":
                not_done.add(m)
            self._event()
        return not_done

    def _sdk_result(self, r, op, res, info, ts, arg=None):
        if not res.ok:
            r.update(status="send_failed", detail=res.error or res.end)
            return
        if info is None:
            r.update(status="no_ack", detail="no node info in %g s" % NODE_INFO_TIMEOUT_S)
            return
        r["ack_ts"] = ts
        r["rtt_ms"] = self._rtt(r)
        ctrl = info.get("ctrl")
        if not op:
            r.update(status="ok", detail="hop %s up %ss%s" % (info.get("hop"), info.get("up"),
                                                              " fw %s" % info["fw"] if info.get("fw") else ""))
        elif not ctrl:
            r.update(status="refused", detail="the answer carries no control (a node without the SDK node control)")
        elif ctrl.get("op") != op:
            r.update(status="refused", detail="the answer is for another control (op %s): a node without the %s "
                     "control" % (ctrl.get("op"), SDK_CTRL_OPS.get(op, op)))
        elif op == SDK_CTRL_MCS:
            took = info.get("mcs_cfg")
            r["mcs"] = took
            if ctrl.get("res") != 0:
                r.update(status="refused", detail="the node refused %s" % mcs_text(arg))
            elif took is not None and took != arg:
                r.update(status="refused", detail="asked %s, the node runs %s" % (mcs_text(arg), mcs_text(took)))
            else:
                r.update(status="ok", detail="%s taken" % mcs_text(arg if took is None else took))
        elif ctrl.get("res") == 0:
            r.update(status="ok", detail="%s taken" % SDK_CTRL_OPS.get(op, op))
        else:
            r.update(status="refused", detail="the node refused the %s (busy, its application, or the control did "
                     "not come from the root it knows)" % SDK_CTRL_OPS.get(op, op))

    def _run_bc(self, p):
        """One reliable broadcast (AT+WSIOBC) for every row: what the root says of it is all there is - no node
        answers a group frame. The rows: bcast (BC_DONE 2: the root's last copy went), bcast_partial (BC_DONE 3: a
        copy did not go - the first one did, some nodes may miss it), bcast_unknown (no BC_DONE: the wait ran out, or
        the adapter cannot see it), send_failed (the root refused the command: nothing went). Never "ok", never sent
        again by itself. A cfg SET of more items than one frame takes: one broadcast per frame, in turn (the first
        one refused stops the rest); the rows say the worst of them."""
        src = self.c.source
        raw = bytes.fromhex(p["raw"]) if p["raw"] else None
        bc = dict(p["broadcast"])
        seq = random.randint(1, 0xFFFF)
        if p.get("cfg") is not None:
            frs = [f for f, _ in cfg_frames(p["cfg"], lambda i: (seq + i - 1) % 0xFFFF + 1, True)]
        else:
            frs = [self._app_frame(p["action"], raw, seq, p.get("rcfg"), broadcast=True)]
        t0 = time.time()
        for m in p["macs"]:
            self._row(m).update(status="sent", tries=1, sent_ts=t0)
        self._event()
        each = []
        for fr in frs:
            each.append(src.broadcast(bc["proto"], fr, bc.get("copies")))
            if not each[-1].get("ok"):
                break
        res = self._bc_worst(each)
        bc.update(id=res.get("id"), bc_done=res.get("bc_done"), command=res.get("cmd") or bc.get("command"),
                  error=res.get("error"), done_ts=res.get("done_ts"))
        if len(frs) > 1:
            bc.update(ids=[x.get("id") for x in each], commands=[x.get("cmd") for x in each],
                      sent=sum(1 for x in each if x.get("ok")), frames=len(frs))
        if p["action"] != "raw":
            bc["seq"] = seq
        if not res.get("ok"):
            bc["result"] = "failed"
            st, detail = "send_failed", "the root refused the broadcast: %s" % (res.get("error") or "ERROR")
        elif res.get("bc_done") == 2:
            bc["result"] = "sent"
            st, detail = "bcast", "in the broadcast (id %s): the root's copies went; no ACK expected - the node's " \
                                  "reports show its effect" % res.get("id")
        elif res.get("bc_done") is not None:
            bc["result"] = "partial"
            st, detail = "bcast_partial", "in the broadcast (id %s), but a copy did not go out (BC_DONE %s: no TX " \
                                          "buffer, the queue full): the node may have missed it" % (
                                              res.get("id"), res.get("bc_done"))
        else:
            bc["result"] = "unknown"
            st, detail = "bcast_unknown", "in the broadcast (id %s); %s" % (
                res.get("id"), res.get("why_unknown") or "the root's BC_DONE did not come: whether its copies went "
                                                          "is not known")
        with self.lock:
            self.job["broadcast"] = bc
        for m in p["macs"]:
            self._row(m).update(status=st, detail=detail)

    @staticmethod
    def _bc_worst(each):
        """Several broadcasts' results (one per frame) as one: refused if one was, else the lowest word on the
        copies (any unknown: unknown, any BC_DONE 3: partial), the first one's id."""
        if len(each) == 1:
            return each[0]
        bad = [x for x in each if not x.get("ok")]
        if bad:
            return dict(bad[0], id=each[0].get("id"))
        out = dict(each[0])
        dones = [x.get("bc_done") for x in each]
        why = [x.get("why_unknown") for x in each if x.get("bc_done") is None]
        out.update(bc_done=None if None in dones else max(dones), done_ts=max((x.get("done_ts") or 0) for x in each)
                   or None, why_unknown=why[0] if why else None)
        return out

    # -- CTRL CFG, unicast ---------------------------------------------------------------------------------------
    def _on_cfg(self, data):
        if isinstance(data.get("aseq"), int):
            with self.ack_lock:
                self.cfg_evs[(data.get("mac"), data["aseq"])] = (time.time(), data)
                if len(self.cfg_evs) > 1024:
                    for k in list(self.cfg_evs)[:256]:
                        del self.cfg_evs[k]

    def _new_seq(self, mac):
        with self.ack_lock:
            taken = {s for am, s in self.acks if am == mac} | {s for am, s in self.cfg_evs if am == mac}
        seq = random.randint(1, 0xFFFF)
        while seq in taken:
            seq = random.randint(1, 0xFFFF)
        return seq

    def _send_app(self, src, p, mac, fr):
        """One app frame to one node -> (ok, why not)."""
        if p["adapter"] == "at_spi":
            try:
                src._write_line("sendhex %s %s" % (mac.upper(), fr.hex()))
                return True, None
            except Exception as e:  # noqa: BLE001
                return False, str(e)
        res = src.send('AT+WSIOSEND="%s",%d,"%s"' % (mac.upper(), len(fr), fr.hex().upper()))
        for ln in res.lines or []:
            m = WSIOSEND_ID_RE.match(str(ln).strip())
            if m and res.ok:
                # its TX id: the root's TX_RESULT for it (AT+WSIOTXRES=1) lands on the row (_on_stream)
                with self.ack_lock:
                    self.tx_ids[int(m.group(1))] = (mac.lower(), self.job["id"] if self.job else None)
                    if len(self.tx_ids) > 4096:
                        for k in list(self.tx_ids)[:1024]:
                            del self.tx_ids[k]
        return res.ok, res.error or (None if res.ok else res.end)

    def _cfg_wait(self, mac, seq, t0, wait):
        """The ACK and the EVENT CFG of one frame (each only when seen at or after t0) -> (ack, event); an ACK that
        refused the request ends the wait (no EVENT follows), as does a cancel."""
        deadline = time.monotonic() + wait
        ack = ev = None
        while True:
            with self.ack_lock:
                a = self.acks.get((mac, seq))
                e = self.cfg_evs.get((mac, seq))
            if a is not None and a[0] >= t0:
                ack = a[2]
            if e is not None and e[0] >= t0:
                ev = dict(e[1], _ts=e[0])
            if ev is not None or (ack is not None and ack.get("cfg_req") not in (None, "ok")):
                return ack, ev
            if time.monotonic() >= deadline or self._cancel.wait(0.05):
                return ack, ev

    def _run_cfg(self, p):
        """CTRL CFG to one node at a time: each frame (CFG_GET_CHUNK ids / CFG_SET_CHUNK SET items) and its answer -
        the ACK, then EVENT CFG - before the next (a node keeps one request pending), then the next node after the
        field gap. Rows: ok (every item live / next / na: its "cfg" {key: {res, v}}), refused (the request refused
        whole, or an item out of range / not written remotely / no NVS ...: the detail names them), no_ack, send_failed.
        A SET is idempotent: the resend rounds send a row's frames again."""
        src = self.c.source
        k, macs = 1, self._round(1, p["macs"], p)
        while macs:
            for m in macs:
                r = self._row(m)
                if self._cancel.is_set():
                    if k == 1:
                        r.update(status="skipped", detail="cancelled")
                    else:
                        r["detail"] = "%s (cancelled: not sent again)" % (r.get("detail") or "no answer")
                    continue
                r["tries"] = r.get("tries", 0) + 1
                self._cfg_node(p, src, m, r)
                self._event()
                self._gap(r["hop"])
            k += 1
            macs = self._round(k, self._again(macs), p)

    def _cfg_node(self, p, src, m, r):
        cfg, wait = p["cfg"], p["ack_wait_s"]
        got = {}
        frames = cfg_frames(cfg, lambda i: self._new_seq(m))
        for i, (fr, ch) in enumerate(frames):
            seq = fr[2] << 8 | fr[3]
            t0 = time.time()
            r.update(status="sent", seq=seq, sent_ts=t0)
            ok, err = self._send_app(src, p, m, fr)
            if not ok:
                r.update(status="send_failed", detail=err or "not sent")
                return
            ack, ev = self._cfg_wait(m, seq, t0, wait)
            part = " (frame %d/%d)" % (i + 1, len(frames)) if len(frames) > 1 else ""
            if ev is None:
                if ack is not None and ack.get("cfg_req") not in (None, "ok"):
                    r.update(status="refused", detail="the node refused the request whole (%s)%s" % (
                        ack["cfg_req"], part))
                elif ack is not None:
                    r.update(status="no_ack", detail="ACKed, but its answer (EVENT CFG) did not come in %g s%s" % (
                        wait, part))
                else:
                    r.update(status="no_ack", detail="no answer in %g s%s (not reached now - a node that is rejoining - or a node without CTRL CFG, an older "
                                                     "firmware)" % (wait, part))
                if got:
                    r["cfg"] = got
                return
            r["ack_ts"] = ev.get("_ts") or time.time()
            r["rtt_ms"] = self._rtt(r)
            for x in ev.get("items") or []:
                got[x.get("key")] = {"res": x.get("res"), "v": x.get("v")}
            for it in ch:
                if it[1] not in got:
                    got[it[1]] = {"res": "missing", "v": None}
        r["cfg"] = got
        bad = {kk: v["res"] for kk, v in got.items() if v["res"] not in APP_CFG_RES_OK + ("na",)}
        if cfg["op"] == "set":
            live = [kk for kk, v in got.items() if v["res"] == "live"]
            nxt = [kk for kk, v in got.items() if v["res"] == "next"]
            text = "; ".join(x for x in ("applied now: %s" % ", ".join(live) if live else "",
                                         "saved, at the next start: %s" % ", ".join(nxt) if nxt else "") if x)
        else:
            text = "%d value(s) read" % sum(1 for v in got.values() if v["res"] in APP_CFG_RES_OK)
        if bad:
            r.update(status="refused", detail="; ".join(x for x in (", ".join("%s %s" % kv for kv in sorted(
                bad.items())), text) if x))
        else:
            r.update(status="ok", detail=text or "taken")

    def _run_at(self, p):
        src = self.c.source
        raw = bytes.fromhex(p["raw"]) if p["raw"] else None
        # mac -> [(seq, write time)] of every try still waited for: each try a new seq, an ACK of any of them counts
        # (a first try's ACK that comes while the resend round runs too). Kept in self.acks by (mac, seq).
        waits = {}
        k, macs = 1, self._round(1, p["macs"], p)
        while macs:
            self._at_round(p, src, raw, macs, waits)
            k += 1
            macs = self._round(k, self._again(macs), p)

    def _at_round(self, p, src, raw, macs, waits):
        """One round of an AT send: each row's frame, then the ACK wait (ack_wait_s + ACK_WAIT_PER_NODE_S x rows)."""
        for m in macs:
            r = self._row(m)
            if m in waits:
                # a resend: an earlier try's ACK that came meanwhile ends it here, nothing sent again
                one = {m: waits[m]}
                self._at_collect(p, one)
                if not one:
                    waits.pop(m, None)
                    continue
            r["tries"] = r.get("tries", 0) + 1
            # never an earlier try's seq (the ACK tells which try it was), nor one whose ACK from this node is still
            # kept from an older send (self.acks keeps them across jobs)
            with self.ack_lock:
                taken = {s for am, s in self.acks if am == m}
            taken.update(x[0] for x in waits.get(m, ()))
            seq = random.randint(1, 0xFFFF)
            while seq in taken:
                seq = random.randint(1, 0xFFFF)
            fr = self._app_frame(p["action"], raw, seq, p.get("rcfg"))
            if p["action"] == "raw" and not (len(fr) >= 4 and fr[0] == 0x05):
                seq = None                          # not a CTRL: nothing answers it by seq
            elif p["action"] == "raw":
                seq = fr[2] << 8 | fr[3]
            t0 = time.time()
            if p["adapter"] == "at_spi":
                # wsio-console's sendhex answers nothing on success: written, its fate is the ACK
                try:
                    src._write_line("sendhex %s %s" % (m.upper(), fr.hex()))
                    ok, err = True, None
                except Exception as e:  # noqa: BLE001
                    ok, err = False, str(e)
                res = None
            else:
                res = src.send('AT+WSIOSEND="%s",%d,"%s"' % (m.upper(), len(fr), fr.hex().upper()))
                ok, err = res.ok, res.error
            if not ok:
                r.update(status="send_failed", detail=err or (res.end if res else None))
            elif seq is None:
                r.update(status="ok", detail="sent (no ACK expected)")
            else:
                r.update(status="sent", seq=seq, sent_ts=t0)
                waits.setdefault(m, []).append((seq, t0, r["tries"]))
            self._gap(r["hop"])
        self._event()
        deadline = time.monotonic() + p["ack_wait_s"] + ACK_WAIT_PER_NODE_S * len(macs)
        while any(self._row(m)["status"] == "sent" for m in waits) and time.monotonic() < deadline:
            self._at_collect(p, waits)
            time.sleep(0.3)
        for m in waits:
            if self._row(m)["status"] != "sent":
                continue
            self._row(m).update(status="no_ack")
            if p["action"] == "report":
                self._row(m)["detail"] = "no answer (a node without the report control, an older firmware, does " \
                                         "not answer it)"

    def _at_collect(self, p, waits):
        """The rows waited for (sent, or left no_ack / send_failed by a later try) whose node ACKed any of their tries'
        seqs -> ok (ack_try: the try it answered, when not the last). Only an ACK seen at or after that try's write
        (t0, taken before the write; both time.time()) is that try's: one kept from before is an older send's that
        used the same (mac, seq) (SWQV-2061 bench: a job credited an ACK 2486 s older than the try)."""
        with self.ack_lock:
            got = {m: [(n, t0, a) for s, t0, n in ts for a in (self.acks.get((m, s)),)
                       if a is not None and a[0] >= t0] for m, ts in waits.items()}
        for m, tries in got.items():
            hit = [x for x in tries if x[2] is not None]
            if not hit:
                continue
            n, t0, a = hit[0]
            r = self._row(m)
            r.update(status="ok", detail="state %s" % a[1], ack_ts=a[0], sent_ts=t0)
            if r.get("tries", 1) > 1:
                r["ack_try"] = n                    # the RTT is that try's
            if p["action"] == "report":
                self._report_result(r, a[2], (p.get("rcfg") or ("",))[0] == "query")
            r["rtt_ms"] = self._rtt(r)
            waits.pop(m, None)

    @staticmethod
    def _report_result(r, ack, query=False):
        """A report send's row from the node's RCFG ACK: what it runs now. query: the send asked only (no change),
        so the answer is what the node runs, nothing "taken"."""
        res = ack.get("rcfg")
        r.update(report_mode=ack.get("report_mode"), report_period=ack.get("report_period"), report_res=res,
                 report_query=bool(query))
        if "nbr_n" in ack:
            r["nbr_n"] = ack["nbr_n"]          # the neighbors it reports now (a node before them: absent)
        now = report_text(ack.get("report_mode"), ack.get("report_period"))
        if query and res is not None and res != "refused":
            r.update(status="ok", detail="now: %s" % now)
        elif res is None:
            r.update(status="refused", detail="the answer carries no report settings (not an RCFG ACK)")
        elif res == "refused":
            r.update(status="refused", detail="the node refused it (out of its range); it runs %s" % now)
        elif res == "not_saved":
            r.update(status="ok", detail="%s in force, not saved (NVS)" % now)
        else:
            r.update(status="ok", detail="%s taken" % now)

    def _report_node_poll(self, report, node_poll_s):
        """A report send to every node: the node poll follows the mode - periodic: rare (the reports tell; the poll
        period it had kept), poll: back to the period it had. Saved like POST /api/poll's (poll.json) and the tree's
        settings in data_dir/report.json. -> {node_poll_s, was}."""
        src, name, dialect, caps, is_adapter = self._source()
        if dialect != "at" or not is_adapter:
            return None
        was = src.poll_periods()[1]
        st = load_report()
        if report["mode"] == "periodic" and st.get("mode") != "periodic":
            st["node_poll_s_before"] = int(was)
        st.update(mode=report["mode"], period_s=report.get("period_s") or st.get("period_s"), ts=time.time(),
                  node_poll_s=node_poll_s)
        if report["mode"] == "poll":
            st.pop("node_poll_s_before", None)
        save_report(st)
        src.cfg["node_poll_s"] = node_poll_s
        save_poll({"node_poll_s": node_poll_s})
        if src.ready:
            src.start_poller(relink=False)
        return {"node_poll_s": node_poll_s, "was": was}

    def report_state(self):
        """GET /api/report: the tree's report settings sent last (to every node) and the node poll now."""
        src, name, dialect, caps, is_adapter = self._source()
        out = {"adapter": name, "dialect": dialect, "tree": load_report() or None,
               "available": action_route("report", dialect, self.controls)[1] is not None,
               "period_range": list(APP_RCFG_PERIOD), "node_poll_s_periodic": REPORT_NODE_POLL_S}
        if dialect == "at" and is_adapter:
            out["node_poll_s"] = src.poll_periods()[1]
        return out

    # -- poll --------------------------------------------------------------------------------------------------
    def poll_state(self):
        src, name, dialect, caps, is_adapter = self._source()
        out = {"adapter": name, "dialect": dialect, "available": bool(caps.get("poll"))}
        if dialect == "at" and is_adapter:
            tree, nodes, delay = src.poll_periods()
            ls = src.linkstat_poll() if hasattr(src, "linkstat_poll") else False
            hold = getattr(src, "_node_hold_until", 0) or 0
            stat, sta = src.stat_periods() if hasattr(src, "stat_periods") else (0, 0)
            out.update(interval_s=tree, node_interval_s=nodes, node_delay_s=delay, root_stat_s=stat, sta_info_s=sta,
                       stat_command=AT_STAT_CMD, sta_command=AT_STA_CMD,
                       last_root_stat=getattr(src, "last_root_stat", None),
                       last_sta_info=getattr(src, "last_sta_info", None),
                       node_hold_until=hold if hold > time.time() else None, command=AT_POLL_CMD,
                       node_command=AT_NODE_POLL_LS if ls else AT_NODE_POLL_CMD,
                       last=getattr(src, "last_poll", None), by="adapter", node_poll="linkstat" if ls else "sdk_info",
                       last_nodes=getattr(src, "last_node_poll", None),
                       node_progress=getattr(src, "node_poll_progress", None), saved=load_poll())
        else:
            out.update(interval_s=0, command=None, last=None, by="console")
        return out

    def poll_set(self, b):
        src, name, dialect, caps, is_adapter = self._source()
        if not caps.get("poll"):
            raise SendError("%s: no node table to poll" % name,
                            "NO_SOURCE" if name == "none" else "NOT_SUPPORTED_BY_DIALECT", 501)
        at = dialect == "at" and is_adapter
        ranges = {"interval_s": (AT_TREE_MIN_S if at else POLL_MIN_S, POLL_MAX_S, True),
                  "node_interval_s": (NODE_POLL_MIN_S, POLL_MAX_S, True), "node_delay_s": (0, NODE_DELAY_MAX_S, False),
                  "root_stat_s": (ROOT_STAT_MIN_S, POLL_MAX_S, True), "sta_info_s": (STA_INFO_MIN_S, POLL_MAX_S, True)}
        vals = {}
        for k, (lo, hi, zero_off) in ranges.items():
            v = b.get(k)
            if v in (None, ""):
                continue
            if k != "interval_s" and not at:
                raise SendError("%s: an AT root's only" % k)
            why = "%s: %s%d..%d" % (k, "0 (off) or " if zero_off else "", lo, hi)
            try:
                v = int(v)
            except (TypeError, ValueError):
                raise SendError(why)
            if not (lo <= v <= hi or (zero_off and v == 0)):
                raise SendError(why)
            vals[k] = v
        iv = vals.get("interval_s")
        cmds = []
        if dialect == "at":
            cmds.append(AT_POLL_CMD)
            cmds.append(AT_NODE_POLL_LS if self.poll_state().get("node_poll") == "linkstat" else AT_NODE_POLL_CMD)
        if b.get("dry_run"):
            return dict(self.poll_state(), ok=True, dry_run=True, commands=cmds,
                        interval_s=iv if iv is not None else self.poll_state()["interval_s"])
        if self.c.link_busy():
            raise SendError(self.c.link_busy(), "BUSY_FOTA", 409)
        if vals and at:
            for k, v in vals.items():
                src.cfg[POLL_KEYS[k]] = v
            save_poll({POLL_KEYS[k]: v for k, v in vals.items()})
            if src.ready:
                # the new periods from now: the table read at once, no new hold-off, no new link-up work
                src.start_poller(relink=False)
        if b.get("now"):
            threading.Thread(target=self.poll_once, daemon=True, name="poll-now").start()
        return dict(self.poll_state(), ok=True)

    def poll_once(self):
        src, name, dialect, caps, is_adapter = self._source()
        if self.c.link_busy():
            return None
        if dialect == "at" and is_adapter:
            r, rows = src.poll_tree()
            nodes = src.poll_nodes() if r.ok and hasattr(src, "poll_nodes") else None
            return {"ts": time.time(), "ok": r.ok, "rows": rows, "nodes": nodes}
        return None


def load_poll():
    """data_dir/poll.json: the AT poll periods set from the UI ({tree_poll_s, node_poll_s, node_poll_delay_s}), {}
    when none; over the config's [interface] at the next connect."""
    v, _ = paths.load_json_guarded(paths.POLL_FILE, dict)
    return {k: v[k] for k in POLL_KEYS.values() if isinstance(v, dict) and isinstance(v.get(k), (int, float))}


def load_report():
    """data_dir/report.json: the report settings last sent to every node ({mode, period_s, ts, node_poll_s,
    node_poll_s_before: the node poll period of the poll mode, kept while periodic}), {} when none."""
    v, _ = paths.load_json_guarded(paths.REPORT_FILE, dict)
    return v if isinstance(v, dict) else {}


def save_report(st):
    try:
        paths.write_json(paths.REPORT_FILE, st)
    except OSError as e:
        paths.warn("%s not saved: %s" % (paths.REPORT_FILE, e))


def save_poll(vals):
    cur = load_poll()
    cur.update(vals)
    try:
        paths.write_json(paths.POLL_FILE, cur)
    except OSError as e:
        paths.warn("%s not saved: %s" % (paths.POLL_FILE, e))
