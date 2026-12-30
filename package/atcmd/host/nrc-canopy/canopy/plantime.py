"""The Planner's timeline (POST /api/planner "timing"): what happens, and when, when the root restarts, when a parent
is lost for good and when a node goes silent - from the tree's timing settings, root and node ones alike. Pure
functions, no I/O.

Each step is the firmware's own arithmetic, from its source; what the firmware does not fix (the root's boot, a
rejoin a hop, a rescan) is an input marked an estimate, and the events it moves say so ("est"):

    beacon loss       n = max(ceil(max(beacon_loss_min_ms, 3 s) / BI), ceil(4 x the longest beacon period / BI), 6)
                      beacons, n x BI (sdk/api/wsio/api_wsio_tree_node.c nrc_wsio_tree_bmt_beacons(); the longest period:
                      max(relay BI, BI) + the relay stretch, api_wsio_tree_node.c nrc_wsio_tree_bcn_period_max_ms())
    keep-alive        a STA sends one every min(BSS max idle x 1.024 s - 1.5 s, keep_alive_max_s)
                      (lib/hostap/src/drivers/driver_nrc.c nrc_start_keep_alive())
    idle expiry       a SoftAP drops a silent station after period + 5 s, then a period more for each further retry:
                      period x retry + 5 s (driver_nrc.c SOFTAP_BSS_MAX_IDLE_MARGIN, timeout_retry)
    root table age    max(2 x the root's idle expiry, 2.1 x heartbeat_s) (docs/atcmd_wsio.md "The root SoftAP")
    report            a node's slot in the spread, then 2.5 s more: at most spread + 2.5 s after its path
                      (api_wsio_tree_i.h REPORT_SPREAD_GRACE_MS)
    acked resend      the copies again after 10 s, 20 s, 40 s ... at most 600 s apart, +-20 % (api_wsio_acked_rule.h)
    uplink dead       60 s without an ACK and n copies (3) sent again in that time (WSIO_ACKED_DEAD_MIN_MS)
    tree lost         detached with no candidate for tree_lost_s: one search of every channel (docs/wsio.md 1d)
    boot query        the root asks the tree 5 s after it is up, then every 15 s, 10 times (api_wsio_tree_i.h)
    route refresh     a SoftAP restored by fast connect has its subtree speak at once: 2 rounds, ~3.6 s
"""
import math

BMT_MIN_BEACONS = 6               # api_wsio_tree_node.c WSIO_BMT_MIN_BEACONS
BMT_MIN_MS = 3000                 # WSIO_BMT_MIN_MS
BMT_MAX_PERIODS = 4               # WSIO_BMT_MAX_PERIODS
KEEPALIVE_OFF_MS = 1500           # driver_nrc.c nrc_start_keep_alive(): sent this much before the AP's expiry
IDLE_MARGIN_S = 5                 # driver_nrc.c SOFTAP_BSS_MAX_IDLE_MARGIN
TABLE_HB_FACTOR = 2.1             # the root table's age floor, x heartbeat_s
REPORT_GRACE_MS = 2500            # api_wsio_tree_i.h REPORT_SPREAD_GRACE_MS
ACKED_GAP_FIRST_MS = 10000        # api_wsio_acked_rule.h WSIO_ACKED_GAP_FIRST_MS
ACKED_GAP_MAX_MS = 600000         # WSIO_ACKED_GAP_MAX_MS
ACKED_JITTER = 0.2                # wsio_acked_jitter(): U(0.8, 1.2)
ACKED_DEAD_MIN_MS = 60000         # WSIO_ACKED_DEAD_MIN_MS
BOOT_QUERY_DELAY_S = 5            # api_wsio_tree_i.h BOOT_QUERY_DELAY_MS
REFRESH_S = 3.6                   # api_wsio_tree_i.h REFRESH_ROUNDS x (REFRESH_SLOTS x REFRESH_SLOT_MS), REPEAT

# the timing inputs: name -> (low, high, default, unit, group, scope, settings key or None). A settings key's default
# is its table's (canopy/data/wsio_cfg_keys.json); a node's key is the node's build / NVS value - the root cannot set
# it, the Planner only computes with it. "scenario" inputs are the case's, the estimates marked
TIMING = {
    "root_idle_s": (0, 65535, 300, "s", "root", "root", None),            # AT+WBSSMAXIDLE (the profile's 300 s x 3)
    "root_idle_retry": (1, 100, 3, None, "root", "root", None),
    "heartbeat_s": (0, 65535, 600, "s", "root", "both", "heartbeat_s"),
    "bi_ofs_max_tu": (0, 65535, 65535, "TU", "root", "both", "bi_ofs_max_tu"),
    "report_spread_ms": (0, 60000, 20000, "ms", "node", "node", "report_spread_ms"),
    "keep_alive_max_s": (0, 65535, 90, "s", "node", "node", "keep_alive_max_s"),
    "beacon_loss_min_ms": (0, 600000, 96000, "ms", "node", "node", "beacon_loss_min_ms"),
    "relay_beacon_interval_tu": (0, 65535, 4096, "TU", "node", "node", "relay_beacon_interval_tu"),
    "bss_max_idle_relay_s": (0, 65535, 120, "s", "node", "node", "bss_max_idle_relay_s"),
    "relay_idle_retry": (1, 100, 3, None, "node", "node", None),          # the relay SoftAP's retry
    "tree_lost_s": (0, 65535, 300, "s", "node", "node", "tree_lost_s"),
    "dead_copies": (0, 10, 3, None, "node", "node", None),                # nrc_wsio_acked_set_dead_cb() n
    "outage_s": (0, 3600, 0, "s", "scenario", None, None),                # how long the root is off (a reset: 0)
    "root_boot_s": (1, 120, 5, "s", "scenario", None, None),              # estimate: power on -> SoftAP up
    "rejoin_s": (1, 300, 18, "s", "scenario", None, None),                # estimate: a hop re-associates
}
TIMING_ORDER = ("root_idle_s", "root_idle_retry", "heartbeat_s", "bi_ofs_max_tu", "report_spread_ms",
                "keep_alive_max_s", "beacon_loss_min_ms", "relay_beacon_interval_tu", "bss_max_idle_relay_s",
                "relay_idle_retry", "tree_lost_s", "dead_copies", "outage_s", "root_boot_s", "rejoin_s")
ESTIMATES = ("root_boot_s", "rejoin_s")
LANES = ("restart", "loss", "silent")


def key_defaults():
    """The settings keys' defaults from their table (the firmware's), where a timing input is one."""
    from . import cfgkeys
    out = {}
    for k, v in TIMING.items():
        m = cfgkeys.meta(v[6]) if v[6] else None
        d = m.get("default") if m else None
        if isinstance(d, int) and not isinstance(d, bool) and v[0] <= d <= v[1]:
            out[k] = d
    return out


def inputs():
    """[{key, min, max, default, unit, group, scope, setting, estimate}] in order."""
    d = key_defaults()
    return [{"key": k, "min": TIMING[k][0], "max": TIMING[k][1], "default": d.get(k, TIMING[k][2]),
             "unit": TIMING[k][3], "group": TIMING[k][4], "scope": TIMING[k][5], "setting": TIMING[k][6],
             "estimate": k in ESTIMATES} for k in TIMING_ORDER]


def clean(raw, errs):
    """The timing inputs as ints in range (missing: the default); a bad one into errs {key: reason}."""
    raw = raw or {}
    out = {}
    for i in inputs():
        k, v = i["key"], raw.get(i["key"])
        if v in (None, ""):
            out[k] = i["default"]
            continue
        try:
            f = float(v)
            if not math.isfinite(f) or f != int(f):
                raise ValueError
            n = int(f)
        except (TypeError, ValueError):
            errs[k] = "a whole number"
            continue
        if not i["min"] <= n <= i["max"]:
            errs[k] = "%d..%d" % (i["min"], i["max"])
            continue
        out[k] = n
    return out


def bi_ms(tu):
    return int(math.ceil(tu * 1024 / 1000.0))


def beacon_loss(bi_tu, relay_bi_tu, ofs_max_tu, min_ms):
    """nrc_wsio_tree_bmt_beacons(): the beacons a node misses before its parent is lost, and how long that is."""
    b = bi_ms(bi_tu)
    longest = max(relay_bi_tu or bi_tu, bi_tu)
    ofs = longest - 1 if ofs_max_tu >= 65535 else min(ofs_max_tu, longest)      # 65535: BI - 1
    pmax = bi_ms(longest + ofs)
    n = max(int(math.ceil(max(min_ms, BMT_MIN_MS) / float(b))), int(math.ceil(BMT_MAX_PERIODS * pmax / float(b))),
            BMT_MIN_BEACONS)
    n = min(n, 255)
    return {"beacons": n, "ms": n * b, "bi_ms": b, "period_max_ms": pmax}


def keepalive_s(idle_s, keep_alive_max_s):
    """A STA's keep-alive interval under a parent with that BSS max idle (None: no BSS max idle, no keep-alive)."""
    if not idle_s:
        return None
    ms = idle_s * 1024
    ms -= KEEPALIVE_OFF_MS if ms > KEEPALIVE_OFF_MS else 300
    if keep_alive_max_s and ms > keep_alive_max_s * 1000:
        ms = keep_alive_max_s * 1000
    return round(ms / 1000.0, 1)


def idle_expiry_s(idle_s, retry):
    """When a SoftAP drops a station it hears nothing from (None: BSS max idle 0, never)."""
    if not idle_s:
        return None
    return idle_s * max(1, retry) + IDLE_MARGIN_S


def _next_gap(gap):
    """wsio_acked_gap_next(): 10 s first, then doubled, at most 600 s."""
    if gap < ACKED_GAP_FIRST_MS:
        return ACKED_GAP_FIRST_MS
    return ACKED_GAP_MAX_MS if gap >= ACKED_GAP_MAX_MS // 2 else gap * 2


def acked_resends(until_s):
    """The nominal times (s from the first unacked send) the copies go again, up to until_s: 10, 30, 70, ..."""
    out, t, gap = [], 0.0, 0
    while len(out) < 40:
        gap = _next_gap(gap)
        t += gap / 1000.0
        if t > until_s:
            break
        out.append(round(t, 1))
    return out


def acked_dead_s(n):
    """wsio_acked_dead(): 60 s without an ACK and n copies sent again -> (nominal, earliest, latest) s, None for n 0
    (never)."""
    if not n:
        return None
    t = lo = hi = 0.0
    gap = 0
    for _ in range(n):
        gap = _next_gap(gap)
        t += gap / 1000.0
        lo += gap * (1 - ACKED_JITTER) / 1000.0
        hi += gap * (1 + ACKED_JITTER) / 1000.0
    m = ACKED_DEAD_MIN_MS / 1000.0
    return round(max(m, t), 1), round(max(m, lo), 1), round(max(m, hi), 1)


def table_age_s(root_idle_s, root_retry, heartbeat_s):
    """When the root's tree table drops a node that went silent."""
    exp = root_idle_s * max(1, root_retry)          # "twice that": 2 x 300 s x 3 = 1800 s
    return round(max(2 * exp, TABLE_HB_FACTOR * heartbeat_s), 1)


def _ev(key, t, lane, est=False, cond=None, **kw):
    e = {"key": key, "t": round(float(t), 1), "lane": lane, "est": bool(est)}
    if cond:
        e["cond"] = cond
    e.update(kw)
    return e


def timeline(p):
    """Three cases for these inputs (p: the plan's clean inputs with the timing ones): the root off for outage_s and
    back (lane "restart"), a parent lost for good ("loss"), a node gone silent ("silent"); and the derived values.
    -> {"events": [{key, t, lane, est[, cond, hop, times, lo, hi]}], "derived": {...}}"""
    hop = p["max_hop"]
    bl = beacon_loss(p["beacon_tu"], p["relay_beacon_interval_tu"], p["bi_ofs_max_tu"], p["beacon_loss_min_ms"])
    bmt = bl["ms"] / 1000.0
    exp_root = idle_expiry_s(p["root_idle_s"], p["root_idle_retry"])
    exp_relay = idle_expiry_s(p["bss_max_idle_relay_s"], p["relay_idle_retry"])
    age = table_age_s(p["root_idle_s"], p["root_idle_retry"], p["heartbeat_s"])
    dead = acked_dead_s(p["dead_copies"])
    report_after = p["report_spread_ms"] / 1000.0 + REPORT_GRACE_MS / 1000.0
    up = p["outage_s"] + p["root_boot_s"]
    # back before the nodes call their parent lost: the fast connect restore keeps them associated
    kept = up < bmt
    restart = [_ev("root_off", 0, "restart"), _ev("root_up", up, "restart", est=True),
               _ev("boot_query", up + BOOT_QUERY_DELAY_S, "restart", est=True)]
    worst = None
    if kept:
        restart.append(_ev("route_refresh", up + REFRESH_S, "restart", est=True))
    else:
        restart.append(_ev("beacon_loss", bmt, "restart"))
        for h in range(1, hop + 1):
            restart.append(_ev("rejoin", up + h * p["rejoin_s"], "restart", est=True, hop=h))
        worst = up + hop * p["rejoin_s"] + report_after
        restart.append(_ev("worst_report", worst, "restart", est=True))
        if p["tree_lost_s"] and bmt + p["tree_lost_s"] < up + p["rejoin_s"]:
            restart.append(_ev("tree_lost", bmt + p["tree_lost_s"], "restart", cond="no_parent"))
    # a node's frames unacked from the root's going off: the copies again, and the dead verdict while it is still
    # associated (detached: the uplink holds them, nothing is resent)
    resend_until = up if kept else min(up, bmt)
    resends = acked_resends(resend_until)
    if resends:
        restart.append(_ev("resends", resends[0], "restart", times=resends))
    if dead and dead[0] < resend_until:
        restart.append(_ev("dead", dead[0], "restart", cond="associated", lo=dead[1], hi=dead[2]))
    loss = [_ev("parent_lost", 0, "loss"), _ev("beacon_loss", bmt, "loss"),
            _ev("rescan", bmt + p["rejoin_s"], "loss", est=True, cond="candidate")]
    if p["tree_lost_s"]:
        loss.append(_ev("tree_lost", bmt + p["tree_lost_s"], "loss", cond="no_parent"))
    silent = [_ev("node_silent", 0, "silent")]
    if exp_relay is not None:
        silent.append(_ev("expire_relay", exp_relay, "silent"))
    if exp_root is not None:
        silent.append(_ev("expire_root", exp_root, "silent"))
    silent.append(_ev("table_age", age, "silent"))
    events = sorted(restart + loss + silent, key=lambda e: (LANES.index(e["lane"]), e["t"]))
    return {"events": events,
            "derived": {"beacon_loss": bl, "beacon_loss_s": round(bmt, 1),
                        "keepalive_root_s": keepalive_s(p["root_idle_s"], p["keep_alive_max_s"]),
                        "keepalive_relay_s": keepalive_s(p["bss_max_idle_relay_s"], p["keep_alive_max_s"]),
                        "expire_root_s": exp_root, "expire_relay_s": exp_relay, "table_age_s": age, "dead_s": dead,
                        "report_after_s": round(report_after, 1), "root_up_s": round(up, 1), "nodes_kept": kept,
                        "worst_report_s": round(worst, 1) if worst is not None else None,
                        "end_s": round(max(e["t"] for e in events), 1)}}
