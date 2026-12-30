"""Diagnose (one node) and Health (the tree): GET /api/node/<mac>/diag, GET /api/health.

Node: the path to the root (each hop's link RSSI and when it was last heard), the link quality over the last minutes
(the RSSI / SNR of every REPORT / EVENT, model.NodeRec.hist, NODE_HIST_S kept in memory), and "why did it drop":
the event center's left / gone / alert / reboot / join (beacon loss, deauth) events with the parent and RSSI at that
time. The ping is the UI's: POST /api/send {action: ping, targets: [mac]} N times (rows carry rtt_ms).
Health: the nodes that dropped most, the weakest links and the nodes that rebooted most, over a window.
"""
import time

from .evcenter import DISCONNECT_KINDS
from .protocol import NODE_HIST_S, norm_mac

WHY_KINDS = ("left", "gone", "back", "alert", "reboot", "join", "roam")
TOP_N = 10
HEALTH_WINDOW_S = 24 * 3600


def _stats(vals):
    vals = [v for v in vals if isinstance(v, (int, float))]
    if not vals:
        return None
    s = sorted(vals)
    return {"min": s[0], "max": s[-1], "avg": round(sum(s) / len(s), 1), "last": vals[-1], "n": len(s),
            "median": s[len(s) // 2]}


def node_diag(canopy, evc, mac, minutes=60):
    mac = norm_mac(mac)
    snap = canopy.snapshot()
    nodes = snap["nodes"]
    d = nodes.get(mac)
    if d is None or d.get("placeholder"):
        return None
    now = snap["now"]
    try:
        minutes = max(1, min(int(minutes or 60), NODE_HIST_S // 60))
    except (TypeError, ValueError):
        minutes = 60
    # the path up to the root: the node itself, then every parent
    path, cur, guard = [], mac, 0
    while cur and cur in nodes and guard < 64:
        n = nodes[cur]
        path.append({"mac": n["mac"], "label": n["label"], "hop": n.get("hop"), "status": n["status"],
                     "rssi": n.get("rssi"), "snr": n.get("snr"), "band": n.get("band"), "age": n.get("age"),
                     "last_seen": n.get("last_seen"), "placeholder": n["placeholder"], "is_root": bool(n.get("is_root")),
                     "monitor_only": bool(n.get("monitor_only")),
                     "last_ack": (n.get("last_ack") or {}).get("ts")})
        cur = n.get("parent")
        guard += 1
    # link quality
    with canopy.lock:
        rec = canopy.nodes.get(mac)
        hist = [list(h) for h in rec.hist] if rec is not None else []
    since = now - minutes * 60
    hist = [h for h in hist if h[0] >= since]
    link = {"minutes": minutes, "samples": [[round(h[0], 1), h[1], h[2]] for h in hist],
            "rssi": _stats([h[1] for h in hist]), "snr": _stats([h[2] for h in hist]),
            "parents": sorted({h[3] for h in hist if h[3]})}
    # why it dropped: the event center's records for this node, newest first, with the parent / RSSI at the time
    why = []
    if evc is not None:
        for e in reversed(evc.since(now - 24 * 3600, WHY_KINDS, mac)):
            if e["kind"] == "join" and e["params"].get("reason") not in (2, 3):
                continue
            if e["kind"] == "roam" and not e["params"].get("derived"):
                continue
            why.append({"id": e["id"], "ts": e["ts"], "kind": e["kind"], "severity": e["severity"], "text": e["text"],
                        "params": e["params"], "parent": e["parent"],
                        "parent_label": _ap_label(nodes, e["parent"]), "rssi": e["rssi"]})
            if len(why) >= 30:
                break
    node = {k: d.get(k) for k in ("mac", "label", "status", "hop", "parent", "parent_label", "bssid", "rssi", "snr",
                                  "age", "last_seen", "canopy", "canopy_from", "monitor_only", "roams_1h", "up")}
    return {"mac": mac, "node": node, "path": path, "link": link, "why": why, "now": now}


def _ap_label(nodes, bssid):
    if not bssid:
        return None
    for d in nodes.values():
        if (d.get("macs") or {}).get("ap") == bssid:
            return d["label"]
    return None


def health(canopy, evc, window_s=HEALTH_WINDOW_S):
    snap = canopy.snapshot()
    nodes = snap["nodes"]
    now = snap["now"]
    try:
        window_s = max(60, min(int(window_s), 7 * 24 * 3600))
    except (TypeError, ValueError):
        window_s = HEALTH_WINDOW_S
    drops, reboots, last = {}, {}, {}
    for e in (evc.since(now - window_s, DISCONNECT_KINDS + ("reboot",)) if evc is not None else []):
        if not e["mac"]:
            continue
        bucket = reboots if e["kind"] == "reboot" else drops
        bucket[e["mac"]] = bucket.get(e["mac"], 0) + 1
        last[(e["mac"], e["kind"] == "reboot")] = e["ts"]

    def top(counts, is_reboot):
        rows = [{"mac": m, "label": (nodes.get(m) or {}).get("label") or m, "count": n,
                 "status": (nodes.get(m) or {}).get("status"), "last_ts": last.get((m, is_reboot))}
                for m, n in counts.items()]
        rows.sort(key=lambda r: (-r["count"], -(r["last_ts"] or 0)))
        return rows[:TOP_N]

    live = [d for d in nodes.values() if not d.get("placeholder") and d["status"] == "online"
            and isinstance(d.get("rssi"), int)]
    live.sort(key=lambda d: d["rssi"])
    weak = [{"mac": d["mac"], "label": d["label"], "rssi": d["rssi"], "snr": d.get("snr"), "band": d.get("band"),
             "parent_label": d.get("parent_label")} for d in live[:TOP_N]]
    return {"window_s": window_s, "now": now, "disconnects": top(drops, False), "weak_links": weak,
            "reboots": top(reboots, True), "counts": snap["summary"]["counts"],
            "since": evc.events[0]["ts"] if evc is not None and evc.events else None, "ts": time.time()}
