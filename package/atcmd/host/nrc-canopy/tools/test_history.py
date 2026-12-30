"""P5: link history (canopy/history.py): change records, keyframes, left / link-down rules, restart, retention and the
size cap, the fold at a time, pages, daily counts, RSSI series, replay frames, a session recording as a source.

    python3 -m unittest discover tools
"""
import json
import os
import shutil
import sys
import tempfile
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import history, paths  # noqa: E402

ROOT_AP = "8a:57:1d:f1:e1:76"
T0 = time.mktime((2026, 11, 2, 10, 0, 0, 0, 0, -1))      # a local 10:00, far from any hour edge trouble


def mac(i):
    return "02:ca:10:00:00:%02x" % i


def ap(i):
    return "02:ca:20:00:00:%02x" % i


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.api import Api
        from canopy.model import Canopy
        self.c = Canopy(period=60.0, record=False)
        self.c.source_info["connected"] = True
        self.api = Api(self.c)
        self.h = self.api.hist

    def tearDown(self):
        self.c.set_source(None, {"type": "none", "connected": False})
        shutil.rmtree(self.tmp, ignore_errors=True)

    def rep(self, i, ts, hop=1, par=None, rssi=-60, relay=False):
        self.c.ingest_event({"t": "rep", "mac": mac(i), "hop": hop, "bssid": ap(par) if par else ROOT_AP,
                             "rssi": rssi, "snr": 20,
                             "macs": "%s|%s|%s" % (mac(i), ap(i) if relay else "00:00:00:00:00:00", mac(i))}, ts=ts)

    def tick(self, ts, connected=True):
        self.c.source_info["connected"] = connected
        snap = self.c.snapshot(now=ts)
        self.api.evc.tick(snap)            # -> Api._hist_tick -> recorder.observe
        return snap

    def recs(self, day=None):
        out = []
        for d in self.h.store.chunks():
            if day is None or d == day:
                out.extend(self.h.store.load(d))
        return out

    def changes(self, m=None):
        return [r for r in self.recs() if r["k"] == "c" and (m is None or r["mac"] == m)]


class RecorderTest(Base):
    def test_changes_keyframes_left(self):
        self.rep(1, T0, relay=True, rssi=-50)
        self.rep(2, T0, hop=2, par=1, rssi=-70)
        self.tick(T0 + 1)
        rs = self.recs()
        self.assertEqual(rs[0]["k"], "key")
        self.assertEqual(rs[0]["why"], "start")
        new = self.changes(mac(2))
        self.assertEqual(len(new), 1)
        self.assertEqual((new[0]["st"], new[0]["par"], new[0]["hop"], new[0]["rssi"], new[0]["prev"]),
                         ("online", mac(1), 2, -70, {}))
        # a small RSSI move is not written, a large one is
        self.rep(2, T0 + 10, hop=2, par=1, rssi=-71)
        self.tick(T0 + 11)
        self.assertEqual(len(self.changes(mac(2))), 1)
        self.rep(2, T0 + 20, hop=2, par=1, rssi=-75)
        self.tick(T0 + 21)
        last = self.changes(mac(2))[-1]
        self.assertEqual((last["rssi"], last["prev"]), (-75, {"rssi": -70}))
        # a parent change (to the root now): par, hop, and the RSSI with it
        self.rep(2, T0 + 30, hop=1, rssi=-74)
        self.tick(T0 + 31)
        last = self.changes(mac(2))[-1]
        self.assertEqual(last["par"][:3], "ph:")
        self.assertEqual(last["prev"]["par"], mac(1))
        self.assertEqual((last["hop"], last["prev"]["hop"], last["rssi"]), (1, 2, -74))
        # left: held until the node reports again
        self.c.ingest_event({"t": "left", "mac": mac(2)}, ts=T0 + 40)
        self.tick(T0 + 41)
        self.assertEqual(self.changes(mac(2))[-1]["st"], "left")
        self.tick(T0 + 46)
        self.assertEqual(self.changes(mac(2))[-1]["st"], "left")
        self.rep(2, T0 + 50, hop=1, rssi=-74)
        self.tick(T0 + 51)
        self.assertEqual((self.changes(mac(2))[-1]["st"], self.changes(mac(2))[-1]["prev"]["st"]), ("online", "left"))
        # stale / gone by age
        self.rep(1, T0 + 200, relay=True, rssi=-50)
        self.tick(T0 + 51 + 200)
        self.assertEqual(self.changes(mac(2))[-1]["st"], "stale")
        self.tick(T0 + 51 + 400)
        self.assertEqual(self.changes(mac(2))[-1]["st"], "gone")
        # an hour later: an hourly keyframe with the report statistics
        self.tick(T0 + 3700)
        kf = [r for r in self.recs() if r["k"] == "key"]
        self.assertEqual(kf[-1]["why"], "hour")
        self.assertEqual(kf[-1]["nodes"][mac(2)][0], "gone")
        self.assertEqual(kf[-1]["nodes"][mac(2)][4:8], [-75, -73.5, -71, 4])

    def test_link_down_is_not_gone(self):
        self.rep(1, T0, rssi=-50)
        self.tick(T0 + 1)
        self.tick(T0 + 1000, connected=False)
        self.assertEqual([r["st"] for r in self.changes(mac(1))], ["online"])
        self.tick(T0 + 1005, connected=True)
        self.assertEqual([r["st"] for r in self.changes(mac(1))], ["online", "gone"])

    def test_events_and_replay_source_skipped(self):
        self.rep(1, T0, rssi=-50)
        self.c.ingest_event({"t": "ev", "mac": mac(1), "ev": "reboot", "reason": 3, "pup": 9, "hop": 1,
                             "bssid": ROOT_AP, "rssi": -50}, ts=T0 + 2)
        self.tick(T0 + 3)
        ev = [r for r in self.recs() if r["k"] == "e"]
        self.assertEqual((ev[0]["kind"], ev[0]["mac"], ev[0]["p"]["reason"]), ("reboot", mac(1), 3))
        n = len(self.recs())
        self.c.source_info["type"] = "replay"
        self.rep(1, T0 + 10, rssi=-80)
        self.api.evc.tick(self.c.snapshot(now=T0 + 11))
        self.assertEqual(len(self.recs()), n)

    def test_restart_continues(self):
        self.rep(1, T0, rssi=-50)
        self.tick(T0 + 1)
        r2 = history.HistoryRecorder(paths.HISTORY_DIR)
        snap = self.c.snapshot(now=T0 + 6)
        out = r2.observe(snap, connected=True)
        self.assertEqual([r["k"] for r in out], ["key"])          # nothing new: no "appeared" records again
        self.assertEqual(out[0]["why"], "start")

    def test_retention_and_cap(self):
        d = paths.HISTORY_DIR
        os.makedirs(d)
        for back in (20, 15, 13, 2):
            day = history.day_of(T0 - back * 86400)
            with open(os.path.join(d, day + ".jsonl"), "w") as f:
                f.write(json.dumps({"k": "key", "ts": T0 - back * 86400, "why": "start", "nodes": {}}) + "\n")
        with open(os.path.join(d, "notes.txt"), "w") as f:
            f.write("x")
        rec = history.HistoryRecorder(d, days=14)
        removed = rec.retain(T0)
        self.assertEqual(sorted(removed), sorted(history.day_of(T0 - b * 86400) for b in (20, 15)))
        self.assertTrue(os.path.exists(os.path.join(d, "notes.txt")))
        # the cap: the oldest days go first; today alone over it suspends the recording
        rec.max_bytes = 1
        today = history.day_of(T0)
        with open(os.path.join(d, today + ".jsonl"), "w") as f:
            f.write("{}\n" * 10)
        rec.retain(T0)
        self.assertEqual(rec.store.chunks(), [today])
        self.assertTrue(rec.suspended)
        out = rec.observe({"now": T0 + 5, "nodes": {mac(1): {"status": "online", "parent": "ph:x", "hop": 1,
                                                             "rssi": -50}}}, connected=True)
        self.assertTrue(out)
        self.assertEqual(rec.dropped, len(out))
        self.assertEqual(rec.status()["suspended"], True)


class QueryTest(Base):
    def build(self):
        self.rep(1, T0, relay=True, rssi=-50)
        self.rep(2, T0, hop=2, par=1, rssi=-70)
        self.rep(3, T0, rssi=-60)
        self.tick(T0 + 1)
        for k in range(1, 6):
            t = T0 + k * 60
            self.rep(1, t, relay=True, rssi=-50)
            self.rep(3, t, rssi=-60 - 4 * (k % 2))
            if k % 2:
                self.rep(2, t, hop=1, rssi=-72)          # roams to the root
            else:
                self.rep(2, t, hop=2, par=1, rssi=-70)   # and back
            self.tick(t + 1)

    def test_fold_and_snapshot(self):
        self.build()
        st, info = history.fold(self.h.store, T0 + 1)
        self.assertEqual(st[mac(2)][:3], ["online", mac(1), 2])
        st, _ = history.fold(self.h.store, T0 + 61)
        self.assertEqual(st[mac(2)][2], 1)
        st, _ = history.fold(self.h.store, T0 - 5)
        self.assertEqual(st, {})
        code, v = self.api.snapshot_get({"at": [str(T0 + 121)]})
        self.assertEqual(code, 200)
        self.assertEqual(v["nodes"][mac(2)]["parent"], mac(1))
        self.assertEqual(v["nodes"][mac(2)]["parent_label"], v["nodes"][mac(1)]["label"])
        self.assertEqual(v["counts"]["online"], 3)
        tops = v["tree"]["children"]
        self.assertTrue(tops[0]["mac"].startswith("ph:") and v["nodes"][tops[0]["mac"]]["is_root"])
        code, v = self.api.snapshot_get({"at": [str(T0 - 100)]})
        self.assertTrue(v["coverage"]["partial"])
        self.assertEqual(self.api.snapshot_get({"at": ["x"]})[1]["code"], "INVALID")
        code, v = self.api.snapshot_get({"at": ["now"]})
        self.assertEqual(v["source"], "live")

    def test_pages_kinds_daily_series(self):
        self.build()
        code, p = self.api.history_get({"mac": [mac(2)], "from": [str(T0 - 10)], "to": [str(T0 + 999)],
                                        "kind": ["parent"], "limit": ["2"]})
        self.assertEqual(code, 200)
        self.assertEqual(len(p["records"]), 2)
        self.assertTrue(all("parent" in r["kinds"] for r in p["records"]))
        self.assertGreater(p["records"][0]["ts"], p["records"][1]["ts"])
        seen = [r["ts"] for r in p["records"]]
        while p["next_cursor"]:
            code, p = self.api.history_get({"mac": [mac(2)], "from": [str(T0 - 10)], "to": [str(T0 + 999)],
                                            "kind": ["parent"], "limit": ["2"], "cursor": [p["next_cursor"]]})
            seen += [r["ts"] for r in p["records"]]
        self.assertEqual(len(seen), 6)                 # appeared + 5 moves
        self.assertEqual(seen, sorted(seen, reverse=True))
        self.assertEqual(self.api.history_get({"kind": ["nope"]})[1]["code"], "INVALID")
        self.assertEqual(self.api.history_get({"cursor": ["bad"]})[1]["code"], "INVALID")
        code, d = self.api.history_daily({})
        self.assertEqual(d["days"][0]["parent"], 5)
        self.assertEqual(d["days"][0]["nodes"], 3)
        code, s = self.api.history_series({"mac": [mac(3)], "from": [str(T0 - 10)], "to": [str(T0 + 7200)],
                                           "bucket_s": ["3600"]})
        self.assertEqual(code, 200)
        # no keyframe after the start yet: the reports come from the in-memory history (P4) - all 6
        self.assertEqual(sum(r[4] for r in s["rssi"]), 6)
        self.assertEqual((s["rssi"][0][1], s["rssi"][0][3]), (-64, -60))
        self.tick(T0 + 3700)                            # the hourly keyframe takes them over
        code, s = self.api.history_series({"mac": [mac(3)], "from": [str(T0 - 10)], "to": [str(T0 + 7200)]})
        self.assertEqual(sum(r[4] for r in s["rssi"]), 6)
        code, s = self.api.history_series({"mac": [mac(2)], "from": [str(T0 - 10)], "to": [str(T0 + 999)]})
        self.assertEqual(len([m for m in s["marks"] if m["kind"] == "parent"]), 6)

    def test_series_window_caps(self):
        """A year apart at most, at most 10 000 buckets (the least bucket grows with the span): a huge window or a
        tiny bucket is 400 INVALID instead of millions of rows."""
        def q(f, t, b=None):
            args = {"mac": [mac(1)], "from": [str(f)], "to": [str(t)]}
            if b is not None:
                args["bucket_s"] = [str(b)]
            return self.api.history_series(args)
        code, s = q(T0 - 366 * 86400, T0)
        self.assertEqual(code, 200)
        self.assertLessEqual((s["to"] - s["from"]) / s["bucket_s"], history.SERIES_BUCKETS_MAX)
        self.assertEqual(q(T0 - 367 * 86400, T0)[1]["code"], "INVALID")
        self.assertEqual(q(0, 1e12)[1]["code"], "INVALID")
        self.assertEqual(q(T0 - 30 * 86400, T0, 60)[1]["code"], "INVALID")       # 43 200 buckets
        self.assertEqual(q(T0 - 30 * 86400, T0, 300)[0], 200)                   # 8 640
        self.assertEqual(q(T0 - 3600, T0, 10)[1]["code"], "INVALID")             # under 60 s
        self.assertEqual(q(T0 - 3600, T0, 1e300)[1]["code"], "INVALID")
        self.assertEqual(q(T0, T0 - 1)[1]["code"], "INVALID")
        code, s = q(T0 - 200 * 86400, T0)                                       # the default bucket stays 6 h
        self.assertEqual(s["bucket_s"], 6 * 3600)
        with self.assertRaises(history.HistoryError):
            history.series(self.h.store, mac(1), 0, 1e10, 60)

    def test_frames(self):
        self.build()
        code, r = self.api.replay_get({"from": [str(T0 + 30)], "to": [str(T0 + 330)], "frames": ["5"]})
        self.assertEqual(code, 200)
        self.assertEqual(len(r["frames"]), 5)
        self.assertEqual(r["base"][mac(2)][2], 2)
        # fold the frames on top of the base: the same as the fold at the end
        st = {m: list(v) for m, v in r["base"].items()}
        for f in r["frames"]:
            st.update(f["set"])
        end, _ = history.fold(self.h.store, T0 + 330)
        self.assertEqual(st, end)
        self.assertEqual(sum(s[6] for s in r["series"]), 5)
        self.assertEqual(len([e for e in r["events"] if e["kind"] == "parent"]), 5)
        self.assertIn(mac(2), r["labels"])
        self.assertEqual(self.api.replay_get({"source": ["bogus"]})[0], 400)


class SessionTest(Base):
    def test_session_as_source(self):
        os.makedirs(paths.SESSION_DIR)
        p = os.path.join(paths.SESSION_DIR, "20261102-100000.jsonl")
        self.c.set_period(15)           # a recording is built with the live report period
        lines = [{"ts": T0, "raw": "[console] link up"}]
        for k in range(40):
            t = T0 + 1 + k * 15
            for i, par in ((1, None), (2, 1 if k < 20 else None)):
                d = {"t": "rep", "seq": k, "mac": mac(i), "hop": 2 if par else 1, "bssid": ap(par) if par else ROOT_AP,
                     "rssi": -60, "macs": "%s|%s|%s" % (mac(i), ap(i) if i == 1 else "00:00:00:00:00:00", mac(i))}
                lines.append({"ts": t + i * 0.1, "raw": "@C " + json.dumps(d), "t": "rep"})
        lines.append({"ts": T0 + 800, "raw": "[CANOPY] rx report"})
        with open(p, "w") as f:
            for r in lines:
                f.write(json.dumps(r) + "\n")
        code, r = self.api.replay_get({"source": ["session:" + os.path.basename(p)]})
        for _ in range(100):
            if code != 202:
                break
            time.sleep(0.05)
            code, r = self.api.replay_get({"source": ["session:" + os.path.basename(p)],
                                           "from": [str(T0)], "to": [str(T0 + 800)], "frames": ["20"]})
        self.assertEqual(code, 200, r)
        self.assertEqual(len([e for e in r["events"] if e["kind"] == "parent"]), 1)
        code, v = self.api.snapshot_get({"source": ["session:" + os.path.basename(p)], "at": [str(T0 + 100)]})
        self.assertEqual(v["nodes"][mac(2)]["parent"], mac(1))
        code, v = self.api.snapshot_get({"source": ["session:" + os.path.basename(p)], "at": [str(T0 + 790)]})
        self.assertEqual(v["nodes"][mac(2)]["status"], "gone")   # 15 s period: no report for 190 s
        self.assertEqual(self.api.replay_get({"source": ["session:nope.jsonl"]})[0], 404)
        code, s = self.api.replay_sources()
        self.assertEqual(s["sessions"][0]["state"], "ready")
        self.assertEqual(s["sessions"][0]["from"], T0)

    def test_one_build_cache_cap_live_key(self):
        """One recording read at a time (another: 409 BUSY), the cache never over its cap, and the recording being
        written keyed by the minute (not rebuilt on every request while it grows)."""
        import threading
        from unittest import mock
        os.makedirs(paths.SESSION_DIR)
        names = []
        for k in range(4):
            n = "2026110%d-100000.jsonl" % (k + 1)
            with open(os.path.join(paths.SESSION_DIR, n), "w") as f:
                f.write(json.dumps({"ts": T0, "raw": "[CANOPY] x"}) + "\n")
                f.write(json.dumps({"ts": T0 + 60, "raw": "[CANOPY] y"}) + "\n")
            names.append(n)
        gate = threading.Event()
        real = history.build_session

        def slow(*a, **kw):
            gate.wait(5)
            return real(*a, **kw)
        sr = self.api.sessions
        with mock.patch.object(history, "build_session", side_effect=slow):
            code, r = self.api.replay_get({"source": ["session:" + names[0]]})
            self.assertEqual(code, 202)
            code, r = self.api.replay_get({"source": ["session:" + names[1]]})
            self.assertEqual((code, r["code"]), (409, "BUSY"))
            gate.set()
            for n in names[1:]:
                for _ in range(100):
                    try:
                        e = sr.get(n)
                    except history.HistoryError:
                        time.sleep(0.02)
                        continue
                    if e["state"] != "building":
                        break
                    time.sleep(0.02)
                self.assertLessEqual(len(sr.cache), history.SESSION_CACHE)
        # the one recorded now: the same key all minute, though it grows
        self.c.session_path = os.path.join(paths.SESSION_DIR, names[3])
        k1 = sr._key(names[3], self.c.session_path)
        with open(self.c.session_path, "a") as f:
            f.write(json.dumps({"ts": T0 + 90, "raw": "[CANOPY] z"}) + "\n")
        self.assertEqual(k1, sr._key(names[3], self.c.session_path))
        self.assertEqual(k1[0], "live")
        self.assertNotEqual(sr._key(names[0], os.path.join(paths.SESSION_DIR, names[0]))[0], "live")


if __name__ == "__main__":
    unittest.main()
