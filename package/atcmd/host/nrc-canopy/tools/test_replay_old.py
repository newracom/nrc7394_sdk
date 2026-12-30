"""A session recorded from the old Canopy root (its `@C` reports / events / ACKs / scans / FOTA / NACK lines, its
`canopy stats` and nonce lines, a root FOTA load and session) still replays: the reports, events and ACKs reach the
model, the scan, FOTA, NACK, stats and nonce text only the log - no FOTA state, no scan, no nonce. And a data_dir with
the old canopy_state.json (the old root's CTRL counters) and a config with the old `[canopy] psk` still start: the
file is neither read nor written nor removed, the key ignored, GET /api/state answers without the old keys.

tools/data/old_root_session.jsonl: a trimmed copy of a session the old simulator (canopy/sources/sim.py, before it
was removed) recorded.

    python3 -m unittest discover tools
"""
import json
import os
import shutil
import sys
import tempfile
import time
import unittest

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, TOP)

from canopy import paths  # noqa: E402

SESSION = os.path.join(TOP, "tools", "data", "old_root_session.jsonl")
NODES = ["02:ca:10:00:00:%02x" % i for i in (1, 2, 3, 9)]


def raw_lines(path=SESSION):
    out = []
    with open(path, "r", encoding="utf-8") as f:
        for ln in f:
            out.append(json.loads(ln)["raw"])
    return out


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def canopy(self):
        from canopy.model import Canopy
        self.c = Canopy(period=5.0, record=False)
        return self.c


class ReplayOldSessionTest(Base):
    def tearDown(self):
        self.c.set_source(None, {"type": "none", "connected": False})
        super().tearDown()

    def check(self, c):
        s = c.snapshot()
        for k in ("fota", "nonce", "nonce_seen", "nonce_sync", "commands", "period_codes", "psk_set"):
            self.assertNotIn(k, s)
        for m in NODES:
            self.assertIn(m, s["nodes"])
        n1 = s["nodes"]["02:ca:10:00:00:01"]
        self.assertEqual((n1["hop"], n1["status"]), (1, "online"))
        with c.lock:
            self.assertEqual(c.nodes["02:ca:10:00:00:02"].report.get("hop"), 1)
            self.assertIsNotNone(c.nodes["02:ca:10:00:00:07"].last_ack)          # the ACK lines: taken
            self.assertFalse([e for e in c.nodes["02:ca:10:00:00:02"].events if e.get("t") == "scan"])
        self.assertNotIn("last_scan", c.node_detail("02:ca:10:00:00:02"))
        logged = [e.get("raw") for e in c.events if e.get("kind") == "log"]
        self.assertTrue([x for x in logged if '"t":"scan"' in (x or "")])          # the scan line: logged only
        for ln in ("FOTA LOAD OK 6000", "nonce next=105 floor=104",
                   "[CANOPY] ctrl cmd 32 -> ff:ff:ff:ff:ff:ff nonce 105: sent"):
            self.assertIn(ln, logged)

    def test_ingest(self):
        from canopy.sources.replay import ReplaySource
        c = self.canopy()
        src = ReplaySource(c, SESSION)          # not started: its lines fed as its run() would
        c.set_source(src, {"type": "replay", "connected": False})
        for ln in raw_lines():
            c.ingest(ln, src=src)
        self.check(c)

    def test_replay_source(self):
        from canopy.sources.replay import ReplaySource
        c = self.canopy()
        path = os.path.join(self.tmp, "s.jsonl")          # without the timestamps: no waits between lines
        with open(path, "w", encoding="utf-8") as f:
            for ln in raw_lines():
                f.write(json.dumps({"raw": ln}) + "\n")
        src = ReplaySource(c, path, rate=0)
        c.set_source(src, {"type": "replay", "connected": False})
        # (not src.join(): ReplaySource's own _stop Event shadows threading.Thread's)
        deadline = time.time() + 30
        while time.time() < deadline and c.source_info.get("detail") != "replay finished":
            time.sleep(0.05)
        self.assertEqual(c.source_info.get("detail"), "replay finished")
        self.check(c)


class OldStateFileTest(Base):
    OLD_STATE = {"nonce": 1234, "seen": 1300, "seq": 9}

    def test_server_starts_and_leaves_it(self):
        sys.path.insert(0, os.path.join(TOP, "tools"))
        from test_auth import Server
        state = os.path.join(self.tmp, "canopy_state.json")
        for content in (json.dumps(self.OLD_STATE), "{not json"):      # one of before, a damaged one
            with open(state, "w") as f:
                f.write(content)
            s = Server(self.tmp, "none")
            try:
                code, j, _ = s.req("GET", "/api/state")
            finally:
                s.close()
            self.assertEqual(code, 200)
            self.assertIn("nodes", j)
            for k in ("nonce", "nonce_seen", "nonce_sync", "commands", "period_codes", "psk_set"):
                self.assertNotIn(k, j)
            with open(state) as f:
                self.assertEqual(f.read(), content)          # never written, never moved aside
            self.assertEqual(sorted(n for n in os.listdir(self.tmp) if n.startswith("canopy_state")),
                             ["canopy_state.json"])

    def test_old_config_psk_ignored(self):
        from canopy.config import Config
        from canopy.main import build_parser, resolve
        conf = os.path.join(self.tmp, "old.conf")
        with open(conf, "w") as f:
            f.write("[canopy]\npsk = 12345678\nperiod = 60\n")
        args = resolve(build_parser().parse_args(["--config", conf, "--no-record"]), Config(conf))
        self.assertFalse(hasattr(args, "psk"))
        self.assertEqual(args.period, 60.0)
        import contextlib
        import io
        with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):   # the option of before: gone
            build_parser().parse_args(["--psk", "x"])


if __name__ == "__main__":
    unittest.main()
