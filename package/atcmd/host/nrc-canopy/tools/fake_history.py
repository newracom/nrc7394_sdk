#!/usr/bin/env python3
"""Write N days of a synthetic tree's link history through the real recorder (canopy/history.py): for the History
tab's 7 / 14-day charts, the Replay view's days, and the disk-use estimate.

    python3 tools/fake_history.py --data-dir /tmp/canopy-demo --days 7 --nodes 200 [--period 300] [--profile busy]

Each node reports every --period s (RSSI a random walk), the event center's 5 s tick is replayed on the history's
own clock. profile quiet: few roams, sigma 1.5 dB; busy: the simulator's rates (roam 3 %, reboot 1 %, alert 2 % of
the reports, +-3 dB). Prints the bytes per day.
"""
import argparse
import os
import random
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import history, paths  # noqa: E402

PROFILES = {"quiet": {"roam": 0.003, "drop": 0.001, "jit": 1.5}, "busy": {"roam": 0.03, "drop": 0.01, "jit": 3.0}}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--data-dir", required=True)
    ap.add_argument("--days", type=float, default=1.0)
    ap.add_argument("--nodes", type=int, default=200)
    ap.add_argument("--period", type=float, default=300.0)
    ap.add_argument("--profile", choices=sorted(PROFILES), default="quiet")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--end", type=float, default=None, help="last tick (Unix s; default now)")
    a = ap.parse_args()
    paths.configure(a.data_dir)
    rng = random.Random(a.seed)
    pr = PROFILES[a.profile]
    rec = history.HistoryRecorder(paths.HISTORY_DIR, days=max(14, int(a.days) + 1))
    end = a.end or time.time()
    t = end - a.days * 86400
    macs = ["02:fe:%02x:%02x:%02x:%02x" % (0x10, 0, i >> 8, i & 0xFF) for i in range(1, a.nodes + 1)]
    relays = macs[: max(1, a.nodes // 4)]
    st = {}
    for i, m in enumerate(macs):
        par = "ph:02:fe:20:00:00:00" if i < 6 or m not in relays and rng.random() < 0.05 else rng.choice(relays[: max(1, i // 2)] or relays)
        if par == m:
            par = "ph:02:fe:20:00:00:00"
        st[m] = {"parent": par, "rssi": rng.randint(-85, -50), "last": t - rng.uniform(0, a.period), "down_until": 0}

    def hop(m, guard=0):
        p = st[m]["parent"]
        return 1 if p.startswith("ph:") or guard > 8 else 1 + hop(p, guard + 1)

    tick = 5.0
    n_ticks = int(a.days * 86400 / tick)
    for k in range(n_ticks):
        t += tick
        for m in macs:
            s = st[m]
            if t < s["down_until"]:
                continue
            if t - s["last"] >= a.period:
                s["last"] = t
                s["rssi"] = max(-95, min(-40, s["rssi"] + int(round(rng.gauss(0, pr["jit"])))))
                if rng.random() < pr["roam"]:
                    cands = [r for r in relays if r != m and not st[r]["parent"] == m]
                    s["parent"] = rng.choice(cands) if cands and rng.random() < 0.8 else "ph:02:fe:20:00:00:00"
                if rng.random() < pr["drop"]:
                    s["down_until"] = t + rng.uniform(a.period * 7, a.period * 20)
        nodes = {}
        for m in macs:
            s = st[m]
            age = t - s["last"]
            status = "disconnected" if age > 6 * a.period else "stale" if age > 3 * a.period else "online"
            nodes[m] = {"status": status, "parent": s["parent"], "hop": hop(m), "rssi": s["rssi"], "last_seen": s["last"]}
        rec.observe({"now": t, "nodes": nodes}, connected=True)
        if k % 17280 == 0 and k:
            sys.stderr.write("day %d\n" % (k // 17280))
    for day, p in rec.store.files():
        print("%s %8.1f KiB" % (day, os.path.getsize(p) / 1024.0))
    print("total %.1f KiB, %d records" % (sum(os.path.getsize(p) for _, p in rec.store.files()) / 1024.0, rec.written))


if __name__ == "__main__":
    main()
