"""Who a FOTA job or a send goes to: every node, the members of label groups (canopy/labels.py) or a list of MACs.

    {"kind": "all"}                                       every node in the tree (not offline)
    {"kind": "groups", "groups": ["east", "relay"]}       the members of any of these groups
    {"kind": "macs", "macs": ["02:ca:10:00:00:01", ...]}  these nodes
    "include_offline": true                               also nodes that are stale for long (disconnected) or never
                                                          seen (whitelist / labels only)
    "include_monitor_only": true                          also nodes known to have no Canopy app (monitor-only:
                                                          canopy false); left out by default, listed in "skipped"

Reachable = online, stale or unreported (the root lists it, no report yet), as the field chain takes `online` and
`stale` from the node list. The answer is sorted deepest hop first (the FOTA tool's order).
"""
import re

from .protocol import norm_mac

MAC_RE = re.compile(r"^[0-9a-f]{2}(?::[0-9a-f]{2}){5}$")
REACHABLE = ("online", "stale", "unreported")
KINDS = ("all", "groups", "macs")


def spec_of(raw):
    """The request's `targets` as a spec: "all", a list of MACs, or the dict form."""
    if raw in (None, "", "all"):
        return {"kind": "all"}
    if isinstance(raw, list):
        return {"kind": "macs", "macs": raw}
    if isinstance(raw, dict):
        return dict(raw)
    raise ValueError("targets: \"all\", a list of MACs or {kind, groups, macs}")


def resolve(canopy, raw, snap=None):
    spec = spec_of(raw)
    kind = spec.get("kind") or ("macs" if spec.get("macs") else "groups" if spec.get("groups") else "all")
    if kind not in KINDS:
        raise ValueError("targets.kind: all | groups | macs")
    incl = bool(spec.get("include_offline"))
    incl_mo = bool(spec.get("include_monitor_only"))
    nodes = (snap or canopy.snapshot())["nodes"]
    real = {m: d for m, d in nodes.items() if not d.get("placeholder")}
    unknown, groups, skipped = [], [], []
    if kind == "all":
        want = list(real)
    elif kind == "groups":
        groups = [str(g) for g in (spec.get("groups") or []) if str(g).strip()]
        if not groups:
            raise ValueError("targets.groups: at least one group")
        members = canopy.labels.groups()
        missing = [g for g in groups if g not in members]
        if missing:
            raise ValueError("targets.groups: no group %s" % ", ".join(missing))
        want = sorted({m for g in groups for m in members[g]})
    else:
        want = []
        for m in spec.get("macs") or []:
            n = norm_mac(m)
            if not n or not MAC_RE.match(n):
                raise ValueError("targets.macs: %r is not a MAC" % (m,))
            if n not in want:
                want.append(n)
        if not want:
            raise ValueError("targets.macs: at least one MAC")
    macs, offline = [], []
    for m in want:
        d = real.get(m)
        if d is None:
            unknown.append(m)
            macs.append(m)              # not in the tree here (an AT root without reports yet): sent anyway
            continue
        if d.get("monitor_only") and not incl_mo:
            skipped.append({"mac": m, "reason": "monitor_only"})
            continue
        if d["status"] in REACHABLE or incl:
            macs.append(m)
        else:
            offline.append(m)

    def hop(m):
        d = real.get(m)
        h = d.get("hop") if d else None
        return h if isinstance(h, int) and h >= 0 else None
    macs.sort(key=lambda m: (-(hop(m) if hop(m) is not None else -1), m))
    hops = {}
    for m in macs:
        k = str(hop(m)) if hop(m) is not None else "?"
        hops[k] = hops.get(k, 0) + 1
    return {"kind": kind, "groups": groups, "include_offline": incl, "include_monitor_only": incl_mo, "macs": macs,
            "count": len(macs), "hop_of": {m: hop(m) for m in macs}, "hops": hops, "offline": sorted(offline),
            "unknown": unknown, "skipped": sorted(skipped, key=lambda s: s["mac"])}


# the target fields a plan / job state carries
SUMMARY_KEYS = ("kind", "groups", "count", "hops", "offline", "unknown", "skipped", "include_offline",
                "include_monitor_only")
