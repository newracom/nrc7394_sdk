"""The Planner (settings calculator): how long a tree of N nodes and H hops takes to come back - five recovery
scenarios, each a timeline of steps with the settings that drive them - and the settings it asks for. Pure functions,
no I/O: api.py serves them (GET / POST /api/planner), static/js/planner.js draws them.

The scenarios (scenarios() below; every step's time is the firmware's arithmetic or an input marked an estimate):

    join      the first join of N nodes: root up, one search of every channel, the auth control wait, SAE - the
              root's own children one after the other through its queue (root_kids x sae_s) while each relay takes
              its children through its own (after it joined: the deepest chain, (hop - 1) x sae_s + the largest
              relay's children x sae_s), the longer of the two - then the reports spread
    power     power back on everywhere (fast connect, FC): root up with its FC record, route refresh, the FC
              reconnects - a relay's SoftAP comes back from its own FC record at its boot, so its children reattach
              while it reconnects itself: one rejoin_s and FC_HOP_EXTRA_S more a further hop (no SAE) - then the
              reports spread
    A scenario's tree_s: the tree back (its steps before the reports), total_s: every node reported.
    root      the root alone restarted: back before the nodes' beacon loss -> FC restore, link check, the reports on
              the new root (the nodes stay associated); later -> the nodes detached, every hop rejoins
    relay     relays alone restarted: back before their children's beacon loss -> kept; later -> the children detach,
              the relay rejoins its parent (SAE once it was off past its parent's BSS max idle: evicted), the
              children rejoin it hop by hop with the auth control wait
    lost      a node detached with no parent heard: beacon loss, tree_lost_s, the next search round, one search of
              every channel, a SAE join on the parent found, its report

MEASURED holds what the field / bench / soak measured; the UI shows it next to the scenario it calibrates. The older
rules of thumb (report latency / slots, the FOTA pace, rekey) stay as the "other" outputs.
"""
import math

from . import plantime

CHUNK_HDR = 7                  # the CHUNK frame's header: type, session, index, length (fota_at.py F_CHUNK)
MAX_CHUNKS = 2048              # MR_FOTA_MAX_CHUNKS
PACE_MARGIN = 1.15             # fota_at.PACE_MARGIN
RELAY_GRID_MS = 20             # fota_at.SLOT_GRID_MS: a relay slot
RELAY_EXTRA_SLOTS = 7          # the root's own width and the guard the relay plan adds (fota_job.plan_slots)
REKEY_MS_PER_STA = 50
KEEPALIVE_MAX_S = 90           # keep_alive_max_s's default
IDLE_KEEPALIVES = 3
IDLE_MIN_S = 120               # bss_max_idle_relay_s's default
BEACON_LOSS_MIN_MS = 96000     # beacon_loss_min_ms's default
BEACON_LOSS_BEACONS = 20
TREE_LOST_MIN_S = 300          # tree_lost_s's default
REJOIN_S_PER_HOP = 30
SPREAD_MAX_MS = 60000          # report_spread_ms's range
OCCUPANCY_WARN_PCT = 50.0
TU_MS = 1.024
DWELL_MIN_S = 0.3              # smart_connection_roam_dwell_ms(): max(300 ms, P + 200 ms) a channel
DWELL_EXTRA_S = 0.2
LISTEN_MIN_S = 4.0             # smart_connection_listen_ms(): max(4 s, 2 P + 0.5 s)
LISTEN_EXTRA_S = 0.5
TREE_LOST_ROUND_LISTENS = 4    # docs/wsio.md 1d: a tree-lost round every 4th listen
FC_HOP_EXTRA_S = 3             # power back: a further hop after the first one's FC rejoin (its relay's SoftAP is up)

# what was measured, and where; the scenario it calibrates (MEASURED_FOR). lo..hi s unless the unit says otherwise
MEASURED = {
    "join_field": {"lo": 540, "hi": 660, "unit": "s", "nodes": 200, "src": "field 11-12 (~10 min)"},   # first join
    "power_field": {"lo": 25, "hi": 35, "unit": "s", "nodes": 200, "src": "field 11-12 (~30 s)"},      # tree back
    "fc_power": {"lo": 73, "hi": 76, "unit": "s", "nodes": 204, "src": "soak X 11-10"},       # power back -> all reported
    "fc_tree_back": {"lo": 31, "hi": 37, "unit": "s", "src": "field (earlier)"},             # ... the tree mostly back
    "reboot_all": {"lo": 33, "hi": 33, "unit": "s", "nodes": 204, "src": "soak R 11-10"},    # every node rebooted
    "root_reset": {"lo": 9, "hi": 9, "unit": "s", "src": "bench"},                            # link + the reports again
    "relay_rejoin": {"lo": 44, "hi": 71, "unit": "s", "src": "bench 11-09"},                  # after power back, DAC in
    "sector_2min": {"lo": 305, "hi": 305, "unit": "s", "off_s": 120, "src": "soak P 11-10"},  # 2 min off -> recovered
}
MEASURED_ORDER = ("join_field", "power_field", "fc_power", "fc_tree_back", "reboot_all", "root_reset", "relay_rejoin",
                  "sector_2min")
SCENARIOS = ("join", "power", "root", "relay", "lost")
MEASURED_FOR = {"join": ["join_field"], "power": ["power_field", "fc_tree_back", "fc_power", "reboot_all"], "root": ["root_reset"],
                "relay": ["relay_rejoin", "sector_2min"], "lost": []}

# field: name -> (low, high, default, unit)
INPUTS = {
    "nodes": (1, 2000, 200, None),
    "max_hop": (1, 8, 3, None),
    "beacon_tu": (16, 65535, 4096, "TU"),
    "report_s": (1, 65535, 60, "s"),
    "relays": (0, 2000, 30, None),
    "root_kids": (1, 2000, 160, None),          # the root's own children (hop 1): its SAE queue
    "relay_kids_max": (0, 2000, 10, None),      # the most children one relay has: its SAE queue
    # estimate: one SAE join through one SoftAP's queue, the next one after it (field 11-12: 200 nodes, 158 of them
    # the root's, joined in ~10 min - ~3 s a node; an older build's flash writes made it 20..120 s)
    "sae_s": (1, 600, 3, "s"),
    "dac": (0, 1, 1, None),                     # the SoftAPs' auth control (DAC): on / off
    "dac_window_s": (0, 300, 33, "s"),          # the auth control window: a first Authentication 0..this after a beacon
    "find_channels": (1, 64, 6, None),          # estimate: the channels one search of every channel covers
    "relay_outage_s": (0, 3600, 120, "s"),      # how long the relays are off
    "image_bytes": (1024, MAX_CHUNKS * 1024, 1193 * 1024, "B"),
    "chunk_bytes": (64, 1500, 1024 + CHUNK_HDR, "B"),
    "slot_ms": (1, 500, 50, "ms"),
    "passes": (1, 10, 2, None),
}
INPUT_ORDER = ("nodes", "max_hop", "relays", "root_kids", "relay_kids_max", "beacon_tu", "report_s", "slot_ms", "sae_s", "dac", "dac_window_s",
               "find_channels", "relay_outage_s", "image_bytes", "chunk_bytes", "passes")
INPUT_GROUP = {"root_kids": "recovery", "relay_kids_max": "recovery", "image_bytes": "fota", "chunk_bytes": "fota", "passes": "fota", "sae_s": "recovery", "dac": "recovery",
               "dac_window_s": "recovery", "find_channels": "recovery", "relay_outage_s": "scenario"}  # others: "tree"
INPUT_SETTING = {"beacon_tu": None, "report_s": "report_period_s", "slot_ms": "lslot_w_ms", "dac": "dac_adapt"}
INPUT_SCOPE = {"report_s": "node", "slot_ms": "node", "dac": "both"}
INPUT_KIND = {"dac": "bool"}
ESTIMATES = ("sae_s", "find_channels")

# what the FOTA models were checked against (shown next to the FOTA estimate)
REFERENCES = {
    "level": {"where": "bench", "chunks": 1193, "pass_s": 211.0, "depth": 2, "slot_ms": 50,
              "ms_per_chunk": round(211000.0 / 1193, 1)},
    "relay": {"where": "field", "relays": 106, "ms_per_chunk": 2599.0},
}


class PlanError(ValueError):
    def __init__(self, errors):
        ValueError.__init__(self, "; ".join("%s: %s" % kv for kv in sorted(errors.items())))
        self.errors = errors


def describe():
    """GET /api/planner: the inputs (range, default, unit), the references, the measurements and the constants."""
    timing = plantime.inputs()
    ins = [{"key": k, "min": INPUTS[k][0], "max": INPUTS[k][1], "default": INPUTS[k][2], "unit": INPUTS[k][3],
            "group": INPUT_GROUP.get(k, "tree"), "scope": INPUT_SCOPE.get(k), "setting": INPUT_SETTING.get(k),
            "kind": INPUT_KIND.get(k, "int"), "estimate": k in ESTIMATES} for k in INPUT_ORDER]
    for i in timing:
        i.setdefault("kind", "int")
    defaults = {k: INPUTS[k][2] for k in INPUT_ORDER}
    defaults.update((i["key"], i["default"]) for i in timing)
    return {"inputs": ins + timing,
            "defaults": defaults,
            "groups": ["tree", "recovery", "scenario", "root", "node", "fota"],
            "scenarios": list(SCENARIOS),
            "references": REFERENCES,
            "measured": MEASURED, "measured_order": list(MEASURED_ORDER), "measured_for": MEASURED_FOR,
            "constants": {"chunk_hdr": CHUNK_HDR, "max_chunks": MAX_CHUNKS, "pace_margin": PACE_MARGIN,
                          "relay_grid_ms": RELAY_GRID_MS, "relay_extra_slots": RELAY_EXTRA_SLOTS,
                          "rekey_ms_per_sta": REKEY_MS_PER_STA, "keepalive_max_s": KEEPALIVE_MAX_S,
                          "idle_keepalives": IDLE_KEEPALIVES, "beacon_loss_beacons": BEACON_LOSS_BEACONS,
                          "rejoin_s_per_hop": REJOIN_S_PER_HOP, "occupancy_warn_pct": OCCUPANCY_WARN_PCT}}


def clean(raw):
    """The inputs as ints in range (a missing one: its default). -> dict; PlanError {field: reason} otherwise."""
    raw = raw or {}
    out, errs = {}, {}
    for k in INPUT_ORDER:
        lo, hi, dflt, _ = INPUTS[k]
        v = raw.get(k)
        if v in (None, ""):
            out[k] = dflt
            continue
        if isinstance(v, bool):
            v = int(v)
        try:
            f = float(v)
            if not math.isfinite(f) or f != int(f):
                raise ValueError
            n = int(f)
        except (TypeError, ValueError):
            errs[k] = "a whole number"
            continue
        if not lo <= n <= hi:
            errs[k] = "%d..%d" % (lo, hi)
            continue
        out[k] = n
    out.update(plantime.clean(raw, errs))
    for k in raw:
        if k not in INPUTS and k not in plantime.TIMING:
            errs[k] = "unknown input"
    if not errs:
        out["root_kids"] = min(out["root_kids"], out["nodes"])             # no more than there are nodes
    if not errs and out["chunk_bytes"] <= CHUNK_HDR:
        errs["chunk_bytes"] = "more than the %d B header" % CHUNK_HDR
    if errs:
        raise PlanError(errs)
    return out


def _up(v, step):
    return int(math.ceil(v / float(step)) * step)


class _Steps(object):
    """A scenario's steps in three passes at once: nominal, shortest, longest. A step starts when the previous one
    ends, or at `at` (the step's own start, e.g. a beacon loss that runs from the event); `after` the end of an
    earlier step by key (a step waiting for two things: the later of `at` and those ends)."""

    def __init__(self):
        self.steps = []
        self.end = [0.0, 0.0, 0.0]
        self.ends = {}

    def add(self, key, dur, drivers, est=False, lo=None, hi=None, at=None, after=(), seq=True, cause=False,
            **params):
        d3 = (float(dur), float(dur if lo is None else lo), float(dur if hi is None else hi))
        start = []
        for i in range(3):
            s = self.end[i] if at is None else at
            for k in after:
                s = max(s, self.ends[k][i])
            start.append(s)
        end = [start[i] + d3[i] for i in range(3)]
        self.ends[key] = end
        if seq:
            self.end = [max(self.end[i], end[i]) if at is not None or after else end[i] for i in range(3)]
        st = {"key": key, "start": round(start[0], 1), "dur": round(d3[0], 1), "end": round(end[0], 1),
              "drivers": list(drivers), "est": bool(est)}
        if lo is not None or hi is not None:
            st["lo"], st["hi"] = round(d3[1], 1), round(d3[2], 1)
        if not seq:
            st["side"] = True          # runs alongside (a wait the others overlap), not on the critical path
        if cause:
            st["cause"] = True         # the event itself (the time off): no setting shortens it
        if params:
            st["params"] = params
        self.steps.append(st)
        return st

    def result(self, key, note=None, cond=None):
        main = [s for s in self.steps if not s.get("side") and not s.get("cause")]
        dom = max(main, key=lambda s: s["dur"]) if main else None
        total = self.end
        off = sum(s["dur"] for s in self.steps if s.get("cause"))
        rep = next((s for s in self.steps if s["key"] == "report"), None)
        out = {"key": key, "steps": self.steps, "total_s": round(total[0], 1), "lo_s": round(total[1], 1),
               "tree_s": rep["start"] if rep else round(total[0], 1),
               "hi_s": round(total[2], 1), "dominant": dom["key"] if dom else None,
               "dominant_pct": round(100.0 * dom["dur"] / (total[0] - off), 0) if dom and total[0] > off else None,
               "dominant_drivers": dom["drivers"] if dom else [], "measured": MEASURED_FOR.get(key, []),
               "off_s": round(off, 1), "after_back_s": round(total[0] - off, 1)}
        if note:
            out["note"] = note
        if cond:
            out["cond"] = cond
        return out


def recovery_basis(p):
    """The scenario-independent numbers: beacon loss, the longest beacon period's dwell / listen, one search of every
    channel, the auth control wait, the report spread, the parents' idle expiry."""
    bl = plantime.beacon_loss(p["beacon_tu"], p["relay_beacon_interval_tu"], p["bi_ofs_max_tu"],
                              p["beacon_loss_min_ms"])
    pmax_s = bl["period_max_ms"] / 1000.0
    dwell = max(DWELL_MIN_S, pmax_s + DWELL_EXTRA_S)
    listen = max(LISTEN_MIN_S, 2 * pmax_s + LISTEN_EXTRA_S)
    win = float(p["dac_window_s"]) if p["dac"] else 0.0
    return {"beacon_loss_s": round(bl["ms"] / 1000.0, 1), "period_max_s": round(pmax_s, 1),
            "dwell_s": round(dwell, 2), "listen_s": round(listen, 1),
            "find_s": round(p["find_channels"] * dwell, 1),
            "dac_wait_s": round(win / 2, 1), "dac_window_s": win,
            "spread_s": round(p["report_spread_ms"] / 1000.0 + plantime.REPORT_GRACE_MS / 1000.0, 1),
            "expire_root_s": plantime.idle_expiry_s(p["root_idle_s"], p["root_idle_retry"]),
            "expire_relay_s": plantime.idle_expiry_s(p["bss_max_idle_relay_s"], p["relay_idle_retry"])}


BEACON_DRIVERS = ["beacon_loss_min_ms", "beacon_tu", "relay_beacon_interval_tu", "bi_ofs_max_tu"]
SCAN_DRIVERS = ["find_channels", "beacon_tu", "bi_ofs_max_tu"]
DAC_DRIVERS = ["dac", "dac_window_s"]


def scenarios(p, b=None):
    """The five recovery scenarios for the clean inputs p -> [{key, steps, total_s, lo_s, hi_s, dominant, ...}]."""
    b = b or recovery_basis(p)
    n, hop = p["nodes"], p["max_hop"]
    bmt, spread, dac = b["beacon_loss_s"], b["spread_s"], b["dac_wait_s"]
    win = b["dac_window_s"]
    out = []

    # (a) the first join: SAE one node at a time through the root's queue
    s = _Steps()
    s.add("root_boot", p["root_boot_s"], ["root_boot_s"], est=True)
    s.add("find", b["find_s"], SCAN_DRIVERS, est=True, ch=p["find_channels"], dwell=b["dwell_s"])
    if p["dac"]:
        s.add("dac_wait", dac, DAC_DRIVERS, lo=0, hi=win)
    rk, kids = p["root_kids"], p["relay_kids_max"]
    root_q = rk * p["sae_s"]
    chain = ((hop - 1) + kids) * p["sae_s"] if hop > 1 and kids else 0.0
    s.add("sae", max(root_q, chain), ["root_kids", "relay_kids_max", "sae_s"], est=True, n=rk, per=p["sae_s"],
          kids=kids, root_s=round(root_q, 1), relay_s=round(chain, 1), rate=round(60.0 / p["sae_s"], 2))
    s.add("report", spread, ["report_spread_ms"])
    out.append(s.result("join"))

    # (b) power back everywhere: fast connect (no scan, no SAE), one hop after the other
    s = _Steps()
    s.add("root_boot", p["root_boot_s"], ["root_boot_s"], est=True)
    s.add("route_refresh", plantime.REFRESH_S, [])
    s.add("fc_hops", p["rejoin_s"] + (hop - 1) * FC_HOP_EXTRA_S, ["max_hop", "rejoin_s"], est=True, h=hop,
          per=p["rejoin_s"], extra=FC_HOP_EXTRA_S)
    s.add("report", spread, ["report_spread_ms"])
    out.append(s.result("power", note="fc_fail"))

    # (c) the root alone restarted
    s = _Steps()
    up = p["outage_s"] + p["root_boot_s"]
    if p["outage_s"]:
        s.add("root_off", p["outage_s"], ["outage_s"], cause=True)
    s.add("root_boot", p["root_boot_s"], ["root_boot_s"], est=True)
    if up < bmt:
        s.add("link_check", plantime.REFRESH_S, [])
        s.add("report", spread, ["report_spread_ms"])
        out.append(s.result("root", cond="kept"))
    else:
        s.add("beacon_loss", bmt, BEACON_DRIVERS, at=0, seq=False)
        if p["dac"]:
            s.add("dac_wait", dac, DAC_DRIVERS, lo=0, hi=win, after=("beacon_loss",))
        s.add("rejoin_hops", hop * p["rejoin_s"], ["max_hop", "rejoin_s"], est=True, h=hop, per=p["rejoin_s"],
              after=() if p["dac"] else ("beacon_loss",))
        s.add("report", spread, ["report_spread_ms"])
        out.append(s.result("root", cond="detached"))

    # (d) relays alone restarted (relays at hop 1, their subtree below them)
    s = _Steps()
    rup = p["relay_outage_s"] + p["root_boot_s"]
    if p["relay_outage_s"]:
        s.add("relay_off", p["relay_outage_s"], ["relay_outage_s"], cause=True)
    s.add("relay_boot", p["root_boot_s"], ["root_boot_s"], est=True)
    if rup < bmt:
        s.add("route_refresh", plantime.REFRESH_S, [])
        s.add("report", spread, ["report_spread_ms"])
        out.append(s.result("relay", cond="kept"))
    else:
        s.add("beacon_loss", bmt, BEACON_DRIVERS, at=0, seq=False)
        exp = b["expire_root_s"]
        if exp is not None and p["relay_outage_s"] > exp:
            s.add("relay_sae", p["sae_s"], ["root_idle_s", "root_idle_retry", "sae_s"], est=True, exp=exp)
        else:
            s.add("relay_rejoin", p["rejoin_s"], ["rejoin_s"], est=True, exp=exp)
        if p["dac"]:
            s.add("dac_wait", dac, DAC_DRIVERS, lo=0, hi=win)
        below = max(1, hop - 1)
        s.add("child_hops", below * (p["rejoin_s"] + dac), ["max_hop", "rejoin_s"] + (DAC_DRIVERS if p["dac"] else []),
              est=True, lo=below * p["rejoin_s"], hi=below * (p["rejoin_s"] + win), after=("beacon_loss",),
              h=below, per=p["rejoin_s"])
        s.add("report", spread, ["report_spread_ms"])
        out.append(s.result("relay", cond="detached"))

    # (e) tree lost: detached, no parent heard
    s = _Steps()
    s.add("beacon_loss", bmt, BEACON_DRIVERS)
    if p["tree_lost_s"]:
        s.add("tree_lost_wait", p["tree_lost_s"], ["tree_lost_s"])
        rnd = TREE_LOST_ROUND_LISTENS * b["listen_s"]
        s.add("round_wait", rnd / 2, ["beacon_tu", "bi_ofs_max_tu"], lo=0, hi=rnd, listen=b["listen_s"])
        s.add("find", b["find_s"], SCAN_DRIVERS, est=True, ch=p["find_channels"], dwell=b["dwell_s"])
        if p["dac"]:
            s.add("dac_wait", dac, DAC_DRIVERS, lo=0, hi=win)
        s.add("sae_one", p["sae_s"], ["sae_s"], est=True)
        s.add("report", spread, ["report_spread_ms"])
        out.append(s.result("lost"))
    else:
        out.append(s.result("lost", cond="off"))
    return out


def plan(raw):
    """POST /api/planner: the recovery scenarios, the other outputs, the recommended settings (cfgkeys keys) and the
    warnings for these inputs."""
    p = clean(raw)
    n, hop, relays, w = p["nodes"], p["max_hop"], p["relays"], p["slot_ms"]
    payload = p["chunk_bytes"] - CHUNK_HDR
    chunks = int(math.ceil(p["image_bytes"] / float(payload)))
    beacon_ms = p["beacon_tu"] * TU_MS
    warnings = []

    latency_ms = hop * w
    slot_total_ms = n * w
    occupancy = 100.0 * slot_total_ms / (p["report_s"] * 1000.0)
    spread_ms = min(SPREAD_MAX_MS, _up(slot_total_ms, 1000))
    if occupancy > OCCUPANCY_WARN_PCT:
        warnings.append({"code": "PLAN_OCCUPANCY", "pct": round(occupancy, 1),
                         "period_s": int(math.ceil(slot_total_ms * 100.0 / OCCUPANCY_WARN_PCT / 1000.0))})
    if slot_total_ms > SPREAD_MAX_MS:
        warnings.append({"code": "PLAN_SPREAD_CAP", "need_ms": slot_total_ms, "max_ms": SPREAD_MAX_MS})

    keepalive_s = min(KEEPALIVE_MAX_S, p["report_s"])
    idle_s = min(65535, max(IDLE_MIN_S, _up(IDLE_KEEPALIVES * keepalive_s, 10)))
    loss_ms = max(BEACON_LOSS_MIN_MS, _up(BEACON_LOSS_BEACONS * beacon_ms, 1000))
    tree_lost_s = min(65535, max(TREE_LOST_MIN_S, _up(2 * loss_ms / 1000.0 + hop * REJOIN_S_PER_HOP, 10)))

    level_ms = (hop + 1) * w * PACE_MARGIN
    relay_ms = (relays + RELAY_EXTRA_SLOTS) * RELAY_GRID_MS * PACE_MARGIN
    best = "level" if level_ms < relay_ms else "relay"
    fota = {}
    for k, per in (("level", level_ms), ("relay", relay_ms)):
        fota[k] = {"ms_per_chunk": round(per, 1), "pass_s": round(chunks * per / 1000.0, 1),
                   "total_s": round(p["passes"] * chunks * per / 1000.0, 1)}
    if chunks > MAX_CHUNKS:
        warnings.append({"code": "PLAN_TOO_MANY_CHUNKS", "chunks": chunks, "max": MAX_CHUNKS})
    if relays > n:
        warnings.append({"code": "PLAN_RELAYS", "relays": relays, "nodes": n})
    if relays == 0 and hop > 1:
        warnings.append({"code": "PLAN_NO_RELAYS", "hop": hop})

    rekey_s = n * REKEY_MS_PER_STA / 1000.0
    recommend = {
        "report_period_s": p["report_s"],
        "period": p["report_s"],
        "report_spread_ms": spread_ms,
        "bss_max_idle_root_s": idle_s,
        "bss_max_idle_relay_s": idle_s,
        "relay_beacon_interval_tu": p["beacon_tu"],
        "beacon_loss_min_ms": loss_ms,
        "tree_lost_s": tree_lost_s,
        "lslot_w_ms": w,
    }
    out = {
        "report_latency_ms": latency_ms,
        "report_slots": {"slot_total_ms": slot_total_ms, "occupancy_pct": round(occupancy, 2),
                         "spread_ms": spread_ms},
        "keepalive_s": keepalive_s,
        "bss_max_idle_s": idle_s,
        "beacon_ms": round(beacon_ms, 1),
        "beacon_loss_ms": loss_ms,
        "tree_lost_s": tree_lost_s,
        "chunks": chunks,
        "chunk_payload": payload,
        "fota": fota,
        "fota_best": best,
        "rekey_s": round(rekey_s, 2),
    }
    basis = recovery_basis(p)
    return {"ok": True, "inputs": p, "outputs": out, "recommend": recommend, "warnings": warnings,
            "references": REFERENCES, "timing": plantime.timeline(p),
            "basis": basis, "scenarios": scenarios(p, basis), "measured": MEASURED}
