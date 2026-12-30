"""P4: the event center (canopy/evcenter.py: kinds, severities, gone / back, filters, read marks, CSV) and the alert
rules (canopy/alerts.py: CRUD and checks, state and event rules, cooldown, webhook retries, e-mail).

    python3 -m unittest discover tools
"""
import os
import shutil
import sys
import tempfile
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import paths  # noqa: E402

ROOT_AP = "8a:57:1d:f1:e1:76"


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
        self.api = Api(self.c)
        self.evc = self.api.evc

    def tearDown(self):
        self.c.set_source(None, {"type": "none", "connected": False})
        shutil.rmtree(self.tmp, ignore_errors=True)

    def rep(self, i, rssi=-60, relay=False, **extra):
        d = {"t": "rep", "mac": mac(i), "hop": 1, "bssid": ROOT_AP, "rssi": rssi, "snr": 20,
             "macs": "%s|%s|%s" % (mac(i), ap(i) if relay else "00:00:00:00:00:00", mac(i))}
        d.update(extra)
        self.c.ingest_event(d)

    def ev(self, i, ev, **kw):
        d = {"t": "ev", "mac": mac(i), "ev": ev, "hop": 1, "bssid": ROOT_AP, "rssi": -61}
        d.update(kw)
        self.c.ingest_event(d)


class EventCenterTest(Base):
    def test_mapping(self):
        self.rep(1, relay=True)
        self.ev(1, "join", reason=2)
        self.ev(1, "join", reason=1)
        self.ev(1, "reboot", reason=3, pup=100)
        self.ev(1, "alert", code=1, val=30)
        self.ev(1, "fota", fst=4, sess=7)        # the old Canopy root's node FOTA event: not a record any more
        self.rep(1, bssid=ap(9))                                            # parent change between reports
        self.c.ingest_event({"t": "left", "mac": mac(1)})
        self.c.ingest_event({"t": "root", "state": "fail"})
        self.c.ingest_event({"t": "root", "state": "up", "mac": ROOT_AP})
        self.c.ingest("[CANOPY] started as root, on, period 60s, epoch 1")      # the old root's banner: logged only
        evs = [e for e in self.evc.events if e["kind"] != "rule"]
        kinds = [(e["kind"], e["severity"]) for e in evs]
        self.assertEqual(kinds, [("join", "warning"), ("join", "info"), ("reboot", "warning"), ("alert", "warning"),
                                 ("roam", "info"), ("left", "warning"), ("root_down", "critical"),
                                 ("root_up", "info")])
        self.assertTrue(evs[4]["params"]["derived"])
        self.assertEqual((evs[0]["parent"], evs[0]["rssi"]), (ROOT_AP, -61))
        self.assertEqual(evs[5]["parent"], ap(9))

    def test_gone_back_and_query(self):
        self.rep(1)
        self.rep(2)
        self.evc.tick()
        with self.c.lock:
            self.c.nodes[mac(1)].last_seen -= 7 * 60.0                       # 6 periods without a report
        self.evc.tick()
        self.rep(1)
        self.evc.tick()
        kinds = [e["kind"] for e in self.evc.events]
        self.assertEqual(kinds, ["gone", "back"])
        q = self.evc.query(severity="warning")
        self.assertEqual([e["kind"] for e in q["events"]], ["gone"])
        self.assertEqual(self.evc.query(mac=mac(2))["events"], [])
        self.assertEqual(len(self.evc.query(q="back online")["events"]), 1)
        self.assertEqual(self.evc.query(kind="back,gone")["unread"], 2)
        last = self.evc.n
        self.assertEqual(self.evc.mark_read(ids=[last]), 1)
        self.assertEqual([e["kind"] for e in self.evc.query(unread=True)["events"]], ["gone"])
        self.assertEqual(self.evc.query(since=last - 1)["events"][0]["id"], last)
        self.assertEqual(self.evc.mark_read(all_=True), 0)
        csv = self.evc.csv()
        self.assertTrue(csv.startswith("id,time,kind,severity,mac,label,parent,rssi,text,read"))
        self.assertEqual(len(csv.strip().splitlines()), 3)
        code, out = self.api.events_read({})
        self.assertEqual((code, out["code"]), (400, "INVALID"))

    def test_link_and_job_events(self):
        from canopy.sources.atsim import AtSimSource
        sim = AtSimSource(self.c, {"sim_nodes": 2, "seed": 1})
        self.c.source = sim                    # not started: only its link state is reported below
        self.c.update_source_info(sim, connected=True, detail="")
        self.c.update_source_info(sim, connected=False, detail="port gone")
        with self.c.lock:
            self.c._push_event("job", "[fota-job] end", {"t": "job", "job": 4, "kind": "end", "result": "failed"},
                               time.time())
        kinds = [(e["kind"], e["severity"]) for e in self.evc.events]
        self.assertEqual(kinds, [("link_up", "info"), ("link_down", "error"), ("fota", "error"), ("rule", "error")])


class AlertsTest(Base):
    def setUp(self):
        super().setUp()
        self.al = self.api.alerts
        self.sent = []
        self.al.sender = lambda kind, target, payload: (self.sent.append((kind, target, payload)) or 200)
        self.al.backoff_scale = 0.0

    def fired(self, rid):
        return [e for e in self.evc.events if e["kind"] == "rule" and e["params"]["rule_id"] == rid]

    def test_defaults_crud_and_validation(self):
        code, d = self.api.alerts_get()
        self.assertEqual([r["id"] for r in d["rules"]], ["root-down", "node-gone", "fota-failed"])
        self.assertFalse(os.path.exists(paths.ALERTS_FILE))                 # nothing written until a change
        code, out = self.api.alert_post(None, {"type": "rssi_below", "params": {"dbm": -70}})
        self.assertEqual((code, out["rule"]["id"], out["rule"]["severity"]), (200, "rssi-below-1", "warning"))
        for bad in ({"type": "nope"}, {"type": "node_gone", "params": {"minutes": 0}},
                    {"type": "root_down", "actions": {"webhook": "ftp://x"}},
                    {"type": "root_down", "actions": {"email": ["not-an-address"]}},
                    {"type": "root_down", "severity": "loud"}):
            self.assertEqual(self.api.alert_post(None, bad)[1]["code"], "INVALID", bad)
        self.assertEqual(self.api.alert_post("rssi-below-1", {"enabled": False})[1]["rule"]["enabled"], False)
        self.assertEqual(self.api.alert_post("nope", {"enabled": False})[0], 404)
        self.assertEqual(self.api.alert_delete("rssi-below-1")[0], 200)
        self.assertEqual(self.api.alert_delete("rssi-below-1")[0], 404)
        self.api.alerts_smtp({"host": "smtp.example.com", "from": "c@example.com", "password": "pw"})
        self.assertEqual(self.api.alerts_get()[1]["smtp"]["password"], "****")
        self.api.alerts_smtp({"host": "smtp.example.com", "from": "c@example.com", "password": "****"})
        from canopy.alerts import Alerts
        again = Alerts(self.c, self.evc)
        self.assertEqual(again.smtp["password"], "pw")                       # "****" kept the stored one
        self.assertEqual([r["id"] for r in again.rules], ["root-down", "node-gone", "fota-failed"])

    def test_state_rules(self):
        self.api.alert_post(None, {"id": "low", "type": "online_below", "params": {"count": 3}, "cooldown_s": 0})
        self.api.alert_post(None, {"id": "weak", "type": "rssi_below", "params": {"dbm": -80}, "cooldown_s": 0})
        self.api.alert_post(None, {"id": "boots", "type": "reboot_burst", "params": {"count": 2, "minutes": 5}})
        self.c.source_info.update(type="sim", connected=True)
        self.rep(1, rssi=-85)
        self.rep(2, rssi=-60)
        snap = self.c.snapshot()
        self.al.tick(snap)
        self.al.tick(snap)                                                   # once per subject while it holds
        self.assertEqual(len(self.fired("low")), 1)
        self.assertEqual([e["mac"] for e in self.fired("weak")], [mac(1)])
        self.rep(1, rssi=-78)                                                # within the 3 dB hysteresis: still on
        self.al.tick(self.c.snapshot())
        self.rep(1, rssi=-70)
        self.al.tick(self.c.snapshot())
        self.rep(1, rssi=-90)
        self.al.tick(self.c.snapshot())
        self.assertEqual(len(self.fired("weak")), 2)
        self.ev(2, "reboot", reason=1)
        self.ev(2, "reboot", reason=1)
        self.evc.tick()
        self.assertEqual(len(self.fired("boots")), 1)
        self.assertEqual(self.fired("weak")[0]["notify"], ["toast"])

    def test_node_gone_root_down_and_cooldown(self):
        self.rep(1)
        with self.c.lock:
            self.c.nodes[mac(1)].last_seen -= 11 * 60.0
        self.evc.tick()
        self.assertEqual([e["mac"] for e in self.fired("node-gone")], [mac(1)])
        self.c.source_info.update(type="serial", connected=False, detail="could not open port")
        snap = self.c.snapshot()
        self.al.tick(snap)
        self.assertEqual(self.fired("root-down"), [])                        # the 10 s grace
        self.al.state["root-down"]["down_since"] -= 11
        self.al.tick(snap)
        self.assertEqual(len(self.fired("root-down")), 1)
        self.c.source_info.update(connected=True)
        self.al.tick(self.c.snapshot())
        self.c.source_info.update(connected=False)
        self.al.tick(self.c.snapshot())
        self.al.state["root-down"]["down_since"] -= 11
        self.al.tick(self.c.snapshot())
        self.assertEqual(len(self.fired("root-down")), 1)                    # cooldown 300 s

    def test_fota_failed_webhook_retries_and_email(self):
        self.api.alert_post("fota-failed", {"actions": {"toast": True, "webhook": "http://127.0.0.1:9/hook",
                                                        "email": ["ops@example.com"]}})
        answers = [500, None, 204]

        def sender(kind, target, payload):
            self.sent.append((kind, target, payload))
            if kind == "webhook":
                a = answers.pop(0)
                if a is None:
                    raise OSError("connection refused")
                return a
            return None
        self.al.sender = sender
        self.rep(1)
        with self.c.lock:           # a FOTA chain job's end, failed (canopy/fota_job.py)
            self.c._push_event("job", "[fota-job] end", {"t": "job", "job": 3, "kind": "end", "result": "failed"},
                               time.time())
        self.wait_for(lambda: len([s for s in self.sent if s[0] == "webhook"]) >= 3)
        hooks = [s for s in self.sent if s[0] == "webhook"]
        self.assertEqual(len(hooks), 3)
        self.assertEqual(hooks[0][2]["event"]["kind"], "rule")
        log = [(x["action"], x["attempt"], x["ok"]) for x in self.al.log]
        self.assertEqual(log, [("webhook", 1, False), ("webhook", 2, False), ("webhook", 3, True)])
        self.assertFalse([s for s in self.sent if s[0] == "email"])          # no SMTP set: no e-mail
        self.api.alerts_smtp({"host": "smtp.example.com", "from": "c@example.com"})
        answers[:] = [500, 500, 500, 500]
        self.api.alerts_test({"id": "fota-failed"})
        self.wait_for(lambda: [x for x in self.al.log if x["action"] == "email"])
        self.assertEqual(len([s for s in self.sent if s[0] == "email"]), 1)
        self.assertEqual([x["attempt"] for x in self.al.log if x["action"] == "webhook"][-4:], [1, 2, 3, 4])
        self.assertTrue(self.fired("fota-failed")[-1]["params"]["test"])
        self.assertEqual(self.api.alerts_test({"id": "nope"})[0], 404)

    def test_storm_one_event_and_rate(self):
        """12 nodes gone in one tick: one event naming them, one delivery; a rule over its rate a minute holds the
        rest back and the next one says how many."""
        self.api.alert_post("node-gone", {"actions": {"toast": True, "webhook": "http://127.0.0.1:9/hook"}})
        for i in range(1, 13):
            self.rep(i)
        with self.c.lock:
            for i in range(1, 13):
                self.c.nodes[mac(i)].last_seen -= 11 * 60.0
        self.evc.tick()
        ev = self.fired("node-gone")
        self.assertEqual(len(ev), 1)
        self.assertEqual((ev[0]["params"]["count"], ev[0]["mac"]), (12, None))
        self.assertEqual(len(ev[0]["params"]["subjects"]), 12)
        self.al.drain()
        self.assertEqual(len([s for s in self.sent if s[0] == "webhook"]), 1)
        # the rate: 2 a minute
        r = dict(self.al.rules[0], id="burst", cooldown_s=0, rate_per_min=2, actions={"toast": True, "webhook": "",
                                                                                     "email": []})
        t0 = 1000.0
        got = [self.al._fire_many(r, {"s%d" % k: {"text": "x"}}, t0 + k) for k in range(5)]
        self.assertEqual([g is not None for g in got], [True, True, False, False, False])
        nxt = self.al._fire_many(r, {"s9": {"text": "x"}}, t0 + 61.5)
        self.assertEqual(nxt["params"]["suppressed"], 3)
        self.assertIn("+3 suppressed", nxt["text"])
        self.assertIn("suppressed", [x["action"] for x in self.al.log])

    def test_one_worker_and_test_rate(self):
        import threading
        gate = threading.Event()

        def slow(kind, target, payload):
            gate.wait(5)
            self.sent.append(kind)
            return 200
        self.al.sender = slow
        self.api.alert_post("fota-failed", {"actions": {"toast": True, "webhook": "http://127.0.0.1:9/hook"}})
        for k in range(3):
            self.assertEqual(self.api.alerts_test({"id": "fota-failed"})[0], 200)
        code, j = self.api.alerts_test({"id": "fota-failed"})
        self.assertEqual((code, j["code"]), (429, "RATE_LIMITED"))
        time.sleep(0.2)
        self.assertEqual((self.al.q.qsize(), self.sent), (2, []))       # one worker: one in hand, two waiting
        gate.set()
        self.al.drain()
        self.assertEqual(self.sent.count("webhook"), 3)

    def test_webhook_masked_below_admin(self):
        self.api.alert_post("root-down", {"actions": {"toast": True, "webhook": "https://u:p@hooks.example.com/T0/key?x=1"}})
        full = self.api.alerts_get({"role": "admin"})[1]
        view = self.api.alerts_get({"role": "viewer"})[1]
        hook = lambda d: [r for r in d["rules"] if r["id"] == "root-down"][0]["actions"]["webhook"]   # noqa: E731
        self.assertEqual(hook(full), "https://u:p@hooks.example.com/T0/key?x=1")
        self.assertEqual(hook(view), "https://hooks.example.com/****")
        self.assertEqual(hook(self.api.alerts_get()[1]), "https://u:p@hooks.example.com/T0/key?x=1")   # mode none
        if os.name == "posix":
            self.assertEqual(os.stat(paths.ALERTS_FILE).st_mode & 0o777, 0o600)

    def wait_for(self, cond, timeout=5.0):
        deadline = time.time() + timeout
        while time.time() < deadline and not cond():
            time.sleep(0.05)
        time.sleep(0.1)


if __name__ == "__main__":
    unittest.main()
