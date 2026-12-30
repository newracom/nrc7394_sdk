"""The interface adapter contract.

An adapter is the link to the root: it opens the device, turns what the root prints into Canopy's events and sends
commands. The internal event schema is the `@C {json}` schema of the root console (README "Data source"): an
adapter that does not get `@C` lines from its root (the AT ones) builds the same dicts and hands them to
`events(ev, raw, src=adapter)` (Canopy.ingest_event by default), which records and parses them as if the root had
printed them; what an adapter hands in after it was replaced as the current source is dropped.
Beyond those, three internal kinds: {"t": "tree"} (a row of the root's node table), {"t": "root"} (root up / fail)
and {"t": "macs"} (a node's SoftAP MAC learnt on the side).

An adapter is also a Canopy source: start()/stop() are what Canopy.set_source() calls, so it plugs in where
ReplaySource does.
"""
import threading
import time

# capability names (GET /api/interfaces, GET /api/connection)
CAP_KEYS = (
    "cfg",          # tree settings read / write (GET/POST /api/settings)
    "root_control",  # POST /api/root/start|stop|restart
    "raw_console",   # POST /api/console: a raw line (CLI command or AT command)
    "tree_query",    # the root's node table (`wsio tree` / AT+WSIOTREE?)
    "app_frames",    # sample_wsio_tree application frames (LINKSTAT / CTRL / EVENT) decoded from AT URCs
    "fota_chain",    # the FOTA chain job (POST /api/fota/job): the Canopy FOTA session through the root's AT link
    "send_unicast",  # POST /api/send to nodes one by one (CTRL to each, ACKs collected)
    "send_broadcast",  # POST /api/send to every node in one frame
    "poll",          # GET/POST /api/poll: the root's node table read periodically
    "set_parent",    # POST /api/node/<mac>/parent mode once: moves a node under another relay (AT+CANOPYPARENT)
    "set_parent_pin",  # ... mode pin / unpin: the node keeps that parent / no longer
    "root_fwup",     # GET/POST /api/rootfw: the root's own firmware over its link (AT+WSIOFWUP, canopy/rootfw.py)
)


class NotSupported(Exception):
    """The firmware behind this adapter has no command for it: HTTP 501 with the reason."""


ROOT_ERROR = "the root answered ERROR"    # a reply that ended in ERROR, nothing more said


class Result(object):
    """What send() returns: the lines the command produced (its echo and URCs left out where they are told apart)."""

    def __init__(self, ok, lines=None, error=None, cmd=None, end=None, elapsed=None):
        self.ok = bool(ok)
        self.lines = list(lines or [])
        self.error = error
        self.cmd = cmd
        self.end = end              # what ended the reply: "ok", "error", "quiet", "timeout", "queued", ...
        self.elapsed = elapsed

    def to_dict(self):
        return {"ok": self.ok, "cmd": self.cmd, "lines": self.lines, "error": self.error, "end": self.end,
                "elapsed": None if self.elapsed is None else round(self.elapsed, 3)}


class LineWaiter(object):
    """Collects the lines Canopy ingests while one command runs (Canopy.add_tap) until `end(line)` says the reply
    is complete, `quiet_s` passed without a line after at least one, or the timeout."""

    def __init__(self, end=None, accept=None, quiet_s=None):
        self.cv = threading.Condition()
        self.lines = []
        self.result = None
        self.end = end
        self.accept = accept
        self.quiet_s = quiet_s
        self.last = None

    def __call__(self, line):
        with self.cv:
            if self.result is not None:
                return
            if self.end is not None:
                r = self.end(line)
                if r:
                    self.result = r
                    self.cv.notify_all()
                    return
            if self.accept is None or self.accept(line):
                self.lines.append(line)
                self.last = time.monotonic()
                self.cv.notify_all()

    def wait(self, timeout):
        deadline = time.monotonic() + timeout
        with self.cv:
            while self.result is None:
                now = time.monotonic()
                if self.quiet_s and self.last is not None and now - self.last >= self.quiet_s:
                    return "quiet"
                if now >= deadline:
                    return "timeout"
                self.cv.wait(min(0.05, deadline - now))
            return self.result


class Adapter(object):
    name = "base"
    title = ""
    transport = ""           # uart | spi
    dialect = None           # "at": how settings and raw lines are spoken (cfg_dialect: the settings' own)
    CAPS = {}

    def __init__(self, canopy, cfg=None):
        self.c = canopy
        self.cfg = dict(cfg or {})
        self.events = canopy.ingest_event       # the normalised-event sink
        self.send_lock = threading.Lock()
        self.opened = False

    # -- the contract -------------------------------------------------------------
    def capabilities(self):
        caps = {k: False for k in CAP_KEYS}
        caps.update(self.CAPS)
        return caps

    def live_gaps(self):
        """GET /api/connection gaps: what this adapter cannot do, and why (GAPS, and what the root showed since)."""
        return dict(getattr(self, "GAPS", None) or {})

    def open(self, cfg):
        raise NotImplementedError

    def close(self):
        raise NotImplementedError

    def send(self, cmd, timeout=3.0):
        """One command line (no line ending): Result with the reply lines."""
        raise NotImplementedError

    def root_control(self, action, opts):
        """start / stop / restart -> dict; NotSupported when the firmware has no command for it."""
        raise NotSupported("%s: no root control" % self.name)

    def source_info(self):
        # "type" as the console's UI of before knows it (serial / sim / replay); "adapter" says which one
        info = {"type": "serial" if self.transport == "uart" else self.transport, "adapter": self.name,
                "connected": False, "detail": "opening"}
        for k in ("port", "baud", "log_port"):
            if self.cfg.get(k):
                info[k] = self.cfg[k]
        return info

    # -- Canopy source compatibility -----------------------------------------------------
    def start(self):
        self.opened = True
        self.open(self.cfg)

    def stop(self):
        if self.opened:
            self.opened = False
            self.close()

    # -- helpers -------------------------------------------------------------------------
    def emit(self, ev, raw=None):
        try:
            self.events(ev, raw, src=self)
        except Exception as e:  # noqa: BLE001  (a bad event must not kill the reader)
            self.c.ingest("[%s] event dropped: %s: %s" % (self.name, type(e).__name__, e), src=self,
                          tap=False)

    def run_command(self, write_line, cmd, timeout, end, accept=None, quiet_s=None, drain_s=0.0, after_ok=None):
        return run_line_command(self.c, self.send_lock, write_line, cmd, timeout, end, accept, quiet_s,
                                origin=self, drain_s=drain_s, after_ok=after_ok)


def run_line_command(canopy, lock, write_line, cmd, timeout, end, accept=None, quiet_s=None, origin=None,
                     drain_s=0.0, after_ok=None):
    """Write one command and gather its reply through a Canopy line tap on `origin`'s stream (the source the reply
    comes from: its log port and the events made from its lines are not part of it), one command at a time under
    `lock`. After a timeout the lock is kept `drain_s` longer: a late OK / ERROR of this command ends there instead
    of ending the next command's reply. `after_ok`: called once the reply ended with OK, still under the lock (an
    AT data mode's bytes follow the OK; no other command may come in between). While a FOTA chain job owns the link
    (canopy.link_owner, its thread), a command from any other thread is refused unsent (end "busy")."""
    t0 = time.time()
    owner = getattr(canopy, "link_owner", None)
    if owner is not None and owner is not threading.current_thread():
        return Result(False, error="the root's link is busy: a FOTA chain job runs", cmd=cmd, end="busy", elapsed=0.0)
    with lock:
        owner = getattr(canopy, "link_owner", None)     # again under the lock: a job may have taken it meanwhile
        if owner is not None and owner is not threading.current_thread():
            return Result(False, error="the root's link is busy: a FOTA chain job runs", cmd=cmd, end="busy",
                          elapsed=time.time() - t0)
        w = LineWaiter(end=end, accept=accept, quiet_s=quiet_s)
        canopy.add_tap(w, origin)
        try:
            try:
                r = write_line(cmd)
            except Exception as e:  # noqa: BLE001
                return Result(False, error=str(e), cmd=cmd, end="write", elapsed=time.time() - t0)
            if r == "queued":
                return Result(False, error="queued: the UART is busy (FOTA image load)", cmd=cmd, end="queued",
                              elapsed=time.time() - t0)
            how = w.wait(timeout)
            if how == "ok" and after_ok is not None:
                try:
                    after_ok()
                except Exception as e:  # noqa: BLE001
                    return Result(False, w.lines, str(e), cmd, "write", time.time() - t0)
        finally:
            canopy.remove_tap(w)
        if how == "timeout" and drain_s > 0:
            time.sleep(drain_s)
    ok = how in ("ok", "quiet")
    err = None
    if how == "error":
        err = ROOT_ERROR
    elif how == "timeout":
        err = "no complete reply in %.1f s" % timeout
    return Result(ok, w.lines, err, cmd, how, time.time() - t0)
