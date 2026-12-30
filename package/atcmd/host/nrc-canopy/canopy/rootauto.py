"""Root AP auto-start: the root SoftAP kept in the state the operator last meant (GET /api/root/settings "auto_start").

The desired state is kept in data_dir/root_conf.json ("desired"), across Canopy restarts and root reboots:

    started   a Start / Restart (SoftAP) that succeeded (POST /api/root/start | restart, or this auto-start), or the
              root's SoftAP seen up (a ROOT_UP and AT+WSIO? ap up: a fast connect restore, a start by anyone)
    stopped   an operator's POST /api/root/stop only
    (none)    nothing known: no start recorded, the SoftAP never seen up here - nothing is started

A root that comes up without its SoftAP - a +BOOT (power, WDT, ATZ) or the link up (Canopy started, wsio-console
back) with AT+WSIO? showing no SoftAP - and a desired "started": after [root] auto_start_after_s (a root with a
fast connect record restores its SoftAP a few s after the boot: that ROOT_UP cancels it) and once more AT+WSIO? shows
no SoftAP, Canopy runs the start POST /api/root/start runs (the saved Root AP settings, else the config's [root]).
Never: [root] auto_start = 0 or the WebUI's switch off, no usable settings (an event, critical), a FOTA chain job
holding the link (put off), a start by the operator under way (put off). A failed start is tried again after
auto_start_retry_s, doubled each time; after auto_start_tries in a row an event (critical), then every
auto_start_cooldown_s. Each outcome is an event of kind root_auto; the password is never in one.
"""
import threading
import time

DEFAULT_AFTER_S = 20.0
DEFAULT_TRIES = 3
DEFAULT_RETRY_S = 60.0
DEFAULT_COOLDOWN_S = 1800.0
STARTED, STOPPED = "started", "stopped"
WHY_TEXT = {"boot": "a root reset", "no_softap": "the link came up",
            "lost": "the table read failed with no SoftAP: a reset not seen"}


def _flag(v, default):
    if v in (None, ""):
        return default
    if isinstance(v, bool):
        return v
    s = str(v).strip().lower()
    if s in ("1", "on", "true", "yes"):
        return True
    if s in ("0", "off", "false", "no"):
        return False
    return default


def _num(v, default, lo=0.0):
    try:
        f = float(default if v in (None, "") else v)
    except (TypeError, ValueError):
        f = float(default)
    return max(f, lo)


class RootAuto(object):
    def __init__(self, api, cfg=None):
        """cfg: the config's [root] (auto_start, auto_start_after_s, auto_start_tries, auto_start_retry_s,
        auto_start_cooldown_s)."""
        self.api, self.c = api, api.c
        cfg = cfg or {}
        self.cfg_on = _flag(cfg.get("auto_start"), True)
        self.after_s = _num(cfg.get("auto_start_after_s"), DEFAULT_AFTER_S)
        self.max_tries = int(_num(cfg.get("auto_start_tries"), DEFAULT_TRIES, 1))
        self.retry_s = _num(cfg.get("auto_start_retry_s"), DEFAULT_RETRY_S)
        self.cooldown_s = _num(cfg.get("auto_start_cooldown_s"), DEFAULT_COOLDOWN_S)
        self.lock = threading.Lock()
        self.wake = threading.Event()
        self.due = None             # when the pending check runs, time.monotonic() (None: none pending)
        self.why = None             # what armed it: boot | no_softap | lost
        self.boot_reason = None     # +BOOT:<this>
        self.armed_ts = None        # when the root came up, time.monotonic() (the event's "after the root came up")
        self.ad = None
        self.tries = 0              # failed auto-starts in a row
        self.last = None            # the last outcome: {ts, why, result, text, error, tries}
        self._thread = None
        self.c.root_state_hooks.append(self.on_root_state)
        self.c.root_ready_hooks.append(self.on_root_ready)
        self.c.event_hooks.append(self.on_stream)

    # -- what is configured / wanted --------------------------------------------------------------------------
    def _rc(self):
        rc = self.api.root_conf
        return rc if isinstance(rc, dict) else {}

    @property
    def override(self):
        v = self._rc().get("auto_start")
        return v if isinstance(v, bool) else None

    @property
    def enabled(self):
        o = self.override
        return self.cfg_on if o is None else o

    def desired(self):
        """{state, by, ts[, conf]} or None. A root_conf.json from before the desired state (a start recorded, no
        "desired"): started."""
        rc = self._rc()
        d = rc.get("desired")
        if isinstance(d, dict) and d.get("state") in (STARTED, STOPPED):
            return d
        if rc.get("ts") and rc.get("ssid"):
            return {"state": STARTED, "by": "last_start", "ts": rc.get("ts"), "inferred": True}
        return None

    def set_desired(self, state, by, conf=None):
        """Kept in root_conf.json; a "seen up" that changes nothing is not written again."""
        cur = self.desired()
        if by == "seen_up" and cur and cur.get("state") == state and not cur.get("inferred"):
            return None
        d = {"state": state, "by": by, "ts": time.time()}
        if conf:
            d["conf"] = {k: conf.get(k) for k in ("freq", "ssid", "security", "country")}
        elif cur and cur.get("conf") and state == STARTED:
            d["conf"] = cur["conf"]
        rc = dict(self._rc())
        rc["desired"] = d
        err = self.api._write_root_conf(rc)
        if err:
            self.c.ingest("[console] root_conf not saved: %s" % err)
        if state == STARTED:
            with self.lock:
                self.tries = 0
        return err

    def set_enabled(self, on):
        """The WebUI's switch (root_conf.json "auto_start"); None: back to the config's."""
        rc = dict(self._rc())
        if on is None:
            rc.pop("auto_start", None)
        else:
            rc["auto_start"] = bool(on)
        return self.api._write_root_conf(rc)

    def status(self):
        with self.lock:
            due, why, tries, last = self.due, self.why, self.tries, self.last
        return {"enabled": self.enabled, "config": self.cfg_on, "override": self.override,
                "desired": self.desired(), "after_s": self.after_s, "tries_max": self.max_tries,
                "retry_s": self.retry_s, "cooldown_s": self.cooldown_s,
                "pending_at": None if due is None else time.time() + max(0.0, due - time.monotonic()),
                "pending_why": why, "failures": tries, "last": last}

    # -- what the root does ----------------------------------------------------------------------------------
    def on_root_state(self, ad, what, info):
        """adapters/at_common.py root_state(): the root may be up without its SoftAP. A check after the grace
        delay; one in a back-off keeps its time (a reset loop never makes the tries faster). The clock is
        time.monotonic(): the Pi's wall clock steps at boot (fake-hwclock, then NTP). A root Canopy cannot start (a
        sample root's console: no root control) is left alone."""
        if not (getattr(ad, "capabilities", lambda: {})() or {}).get("root_control"):
            return
        now = time.monotonic()
        with self.lock:
            due = now + self.after_s
            if self.due is None or self.due < due:
                self.due = due
            self.why, self.armed_ts, self.ad = what, now, ad
            self.boot_reason = (info or {}).get("reason") if what == "boot" else None
        self._kick()

    def on_root_ready(self, ad, why, restored):
        """The SoftAP up and answering: nothing to start; it is what the operator wants from now on."""
        with self.lock:
            self.due = None
            self.tries = 0
        try:
            self.set_desired(STARTED, "seen_up")
        except Exception:  # noqa: BLE001
            pass

    def on_stream(self, ev):
        """Canopy's event stream (under its lock: quick): a ROOT_UP ends the wait at once."""
        if ev.get("kind") == "root" and (ev.get("data") or {}).get("state") == "up":
            with self.lock:
                self.due = None

    def started(self):
        """A start that succeeded (the operator's or this one's)."""
        with self.lock:
            self.due = None
            self.tries = 0

    # -- the check ---------------------------------------------------------------------------------------------
    def _kick(self):
        if self._thread is None or not self._thread.is_alive():
            self._thread = threading.Thread(target=self._run, daemon=True, name="root-auto-start")
            self._thread.start()
        self.wake.set()

    def _run(self):
        while True:
            with self.lock:
                due = self.due
            wait = 3600.0 if due is None else max(0.0, due - time.monotonic())
            self.wake.wait(wait)
            self.wake.clear()
            with self.lock:
                if self.due is None or time.monotonic() < self.due:
                    continue
                ad, why, since = self.ad, self.why, self.armed_ts
                self.due = None
            try:
                self.check(ad, why, since)
            except Exception as e:  # noqa: BLE001 - the thread outlives one bad check
                self.c.ingest("[console] root auto-start: %s: %s" % (type(e).__name__, e))

    def _later(self, delay, ad):
        """The check again after `delay` (what armed it kept: the event still says why the root was down)."""
        with self.lock:
            due = time.monotonic() + delay
            if self.due is None or self.due > due:
                self.due, self.ad = due, ad
        self.wake.set()

    def _note(self, result, severity, text, why, error=None, event=True, **params):
        self.last = {"ts": time.time(), "why": why, "result": result, "text": text, "error": error,
                     "tries": self.tries}
        self.c.ingest("[console] " + text)
        if event:
            p = {"result": result, "why": why, "error": error}
            p.update(params)
            self.api.evc.add("root_auto", severity, text, None, p)

    def check(self, ad, why, since=None):
        """The grace delay is over: the root's SoftAP still down? -> start it when wanted."""
        c, api = self.c, self.api
        if ad is None or c.source is not ad or not getattr(ad, "ready", False):
            return None                       # the link is gone: its next link up arms again
        busy = api._root_busy(operator=False)
        if busy:
            self._later(max(self.after_s, 1.0), ad)
            self._note("deferred", "info", "root SoftAP auto-start put off: %s" % busy, why, busy, event=False)
            return "deferred"
        st = ad.query_status()
        if st is None:
            self._later(max(self.after_s, 1.0), ad)
            self._note("deferred", "info", "root SoftAP auto-start put off: no answer to AT+WSIO?", why,
                       "no answer", event=False)
            return "deferred"
        if st.get("ap_up"):
            self.started()
            return "up"
        what = WHY_TEXT.get(why, why)
        if why == "boot" and self.boot_reason:
            what += " +BOOT:%s" % self.boot_reason
        came = "after the root came up (%s)" % what
        desired = self.desired()
        if not self.enabled:
            self._note("off", "warning", "root has no SoftAP %s; auto-start is off ([root] auto_start / the Root AP "
                       "switch): Start it from Root AP" % came, why)
            return "off"
        if desired is None:
            self._note("unknown", "warning", "root has no SoftAP %s; not auto-started: no start recorded here and the "
                       "SoftAP never seen up (Start it once from Root AP)" % came, why)
            return "unknown"
        if desired.get("state") == STOPPED:
            self._note("stopped", "info", "root has no SoftAP %s; left stopped (stopped by the operator %s)" % (
                came, time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(desired.get("ts") or 0))), why)
            return "stopped"
        conf, reason = api.root_start_plan()
        if conf is None:
            self._note("no_settings", "critical", "root has no SoftAP and no saved settings to start it with: %s "
                       "(Settings -> Root AP, or [root] in the config)" % reason, why, reason)
            return "no_settings"
        with self.lock:
            self.tries += 1
            n = self.tries
        code, out = api.root("start", {}, origin="auto", wait=False)
        if code == 409 and out.get("code") == "BUSY":
            with self.lock:
                self.tries -= 1
            self._later(max(self.after_s, 1.0), ad)
            return "deferred"
        if not out.get("ok"):
            st = ad.query_status()            # a start that answered late, or one an operator made meanwhile
            if st and st.get("ap_up"):
                out = dict(out, ok=True)
        conf_txt = "%s on %s (%s)" % (conf.get("ssid"), conf.get("freq"), conf.get("security"))
        if out.get("ok"):
            self.started()
            after = (" %d s" % round(time.monotonic() - since)) if since else ""
            self._note("started", "info", "root SoftAP auto-started: %s (no SoftAP%s %s)" % (conf_txt, after, came),
                       why, None, conf=conf, settings_failed=out.get("settings_failed") or [])
            api.audit_auto("start", conf_txt, 200)
            return "started"
        err = out.get("error") or out.get("reason") or "; ".join(
            "%s: %s" % (r.get("cmd"), r.get("error") or r.get("end")) for r in out.get("results") or []
            if not r.get("ok")) or "refused"
        if n >= self.max_tries:
            delay = self.cooldown_s
            sev, text = "critical", "root SoftAP auto-start failed %d times in a row: %s; trying again every %d min" % (
                n, err, round(delay / 60.0))
        else:
            delay = self.retry_s * (2 ** (n - 1))
            sev, text = "warning", "root SoftAP auto-start failed (try %d of %d): %s; next try in %d s" % (
                n, self.max_tries, err, round(delay))
        self._note("failed", sev, text, why, err, conf=conf, tries=n, tries_max=self.max_tries, next_s=round(delay))
        api.audit_auto("start", conf_txt, code)
        self._later(delay, ad)
        return "failed"
