"""at_spi: an ATCMD WSIO root on the Raspberry Pi's HSPI, through wsio-console.

The Pi side of HSPI (spidev + EIRQ GPIO + the ATCMD host protocol) is raspi-atcmd-cli's C code; wsio-console
(NRC_MACSW sdk/apps/atcmd/host/wsio-console) is built on it and is what the Canopy FOTA session drives:
commands on its stdin, one tagged log line per event on its stdout. This adapter does the same - no SPI driver of
its own - in one of two ways:

  spawn (default)   start `wsio-console -n -x [-D <port>]` and own its stdin / stdout
  fifo + log        a console already running with its stdin on a FIFO and its log (-o) in a file

`at <AT command>` passes an AT command through ([AT] lines, then [AT] OK / ERROR); RX lines are decoded from the
frame's bytes (-x) when they are complete, from wsio-console's own text otherwise.
"""
import os
import queue
import re
import shlex
import shutil
import subprocess
import threading
import time

from .at_common import AtAdapterBase, mask_secrets
from .logport import LogPortReader
from .wsio_app import (CON_LINE_RE, CON_RX_HEX_RE, CON_RX_TEXT_RE, console_rx_text, decode_app_frame,
                       parse_at_urc, parse_console_tagged, split_at_line)
from ..protocol import WSIONBR_PREFIX, WSIONODE_PREFIX

CONSOLE_CANDIDATES = ("/usr/local/bin/wsio-console", "/home/pi/atcmd-host/wsio-console/wsio-console",
                      "/home/pi/wsio-console/wsio-console")
READY_WAIT_S = 20.0
# wsio-console's HSPI read failures (its stderr): this many within the window = the link stopped (_read_health)
READ_FAIL_RE = re.compile(r"\bwsio_host: read failed\b")
READ_GIVE_UP_RE = re.compile(r"\bwsio_host: the host interface does not recover\b")
READ_FAIL_N = 5
READ_FAIL_WINDOW_S = 10
RESPAWN_S = 5.0
PAIR_WAIT_S = 0.3           # an RX text line waits this long for its hex line (-x)


def find_console(name):
    if os.path.isabs(name):
        return name if os.access(name, os.X_OK) else None
    p = shutil.which(name)
    if p:
        return p
    for c in CONSOLE_CANDIDATES:
        if os.path.basename(c) == name and os.access(c, os.X_OK):
            return c
    return None


def spidev_present():
    try:
        return sorted("/dev/" + n for n in os.listdir("/dev") if n.startswith("spidev"))
    except OSError:
        return []


def _split(line):
    m = CON_LINE_RE.match(line)
    return (m.group(1), m.group(2)) if m else ("", line)


class AtSpiAdapter(AtAdapterBase):
    name = "at_spi"
    title = "ATCMD root over the Pi's HSPI (wsio-console)"
    transport = "spi"
    # AT+WSIOBC goes through `at` (its +WSIOBC:<id> an [AT] line), but its +WSIOEVENT:"BC_DONE" may not come out:
    # raspi-atcmd-cli's WSIO event table (nrc-atcmd.c) knows BC_DONE now (ATCMD_WSIOEVENT_BC_DONE), yet wsio-console's
    # event callback (src/wsio_host.c) passes on only the events it has a case for - until it prints BC_DONE (as an
    # [AT] +WSIOEVENT line or an EVT line), a broadcast's rows say its copies' fate is not known. The first BC_DONE
    # this adapter sees turns the wait on (_note_bc_done): a console that passes it on needs no change here.
    BC_DONE_SEEN = False

    def _note_bc_done(self, ev):
        self.BC_DONE_SEEN = True
        super()._note_bc_done(ev)

    def __init__(self, canopy, cfg=None):
        super().__init__(canopy, cfg)
        self.proc = None
        self.out = None              # where commands go: the console's stdin or the FIFO
        self.logf = None
        self.q = queue.Queue()
        self._stop = threading.Event()
        self._pending = None         # (mac, text, ts): an RX text line waiting for its hex line
        self._read_fails = []        # wsio-console's HSPI read failures (monotonic), _read_health
        self.hex_mode = False
        self.console_hex = False
        self.mode = None
        self.wlock = threading.Lock()
        self.logport = None

    # -- link ----------------------------------------------------------------------------------
    def spawn_argv(self):
        cfg = self.cfg
        exe = find_console(cfg.get("console") or "wsio-console")
        if exe is None:
            raise RuntimeError("wsio-console not found (%s; [interface] console = <path>)" %
                               (cfg.get("console") or "wsio-console"))
        args = shlex.split(cfg.get("console_args") or "-n -x")
        port = cfg.get("port")
        if port and "-D" not in args:
            args += ["-D", port]
        return [exe] + args

    def open(self, cfg):
        self._stop.clear()
        if cfg.get("fifo") or cfg.get("log"):
            if not (cfg.get("fifo") and cfg.get("log")):
                raise ValueError("at_spi: fifo and log together")
            self.mode = "fifo"
        else:
            self.mode = "spawn"
            self.spawn_argv()                # fail now (HTTP 400) when the console is not there
        self.hex_mode = "-x" in shlex.split(cfg.get("console_args") or "-n -x") and self.mode == "spawn"
        # the console's own hex setting, what a FOTA session gives back (fota_at.teardown())
        self.console_hex = self.hex_mode
        threading.Thread(target=self._run, daemon=True, name="at_spi").start()
        threading.Thread(target=self._process, daemon=True, name="at_spi-rx").start()
        if cfg.get("log_port"):
            # the root's debug UART on a USB serial of the Pi: its lines to the log, its CLI in the Log view
            self.logport = LogPortReader(self.c, cfg["log_port"], cfg.get("log_baud") or 115200, self.name,
                                         owner=self)
            self.logport.start()

    def close(self):
        self._stop.set()
        self.stop_poller()
        if self.logport is not None:
            self.logport.stop()
            self.logport = None
        with self.wlock:
            out, self.out = self.out, None
            proc = self.proc
        if proc is not None and out is not None:
            try:
                out.write("quit\n")
                out.flush()
            except Exception:  # noqa: BLE001
                pass
        if proc is not None:
            try:
                proc.wait(3)
            except Exception:  # noqa: BLE001
                proc.kill()
        elif out is not None:
            try:
                out.close()
            except Exception:  # noqa: BLE001
                pass
        if self.logf is not None:
            try:
                self.logf.close()
            except Exception:  # noqa: BLE001
                pass

    def _run(self):
        while not self._stop.is_set():
            try:
                if self.mode == "spawn":
                    self._run_spawn()
                else:
                    self._run_fifo()
            except Exception as e:  # noqa: BLE001
                self.c.update_source_info(self, connected=False, detail=str(e)[:160])
                self.c.ingest("[console] at_spi: %s" % e, src=self)
            self.ready = False
            self.stop_poller()
            if self._stop.wait(RESPAWN_S):
                break
        self.c.update_source_info(self, connected=False)

    def _run_spawn(self):
        argv = self.spawn_argv()
        self.c.ingest("[console] at_spi: starting %s" % " ".join(argv), src=self)
        self.c.update_source_info(self, connected=False, detail="starting wsio-console")
        # errors="replace": a node's text frame (or a hex dump cut mid-way) is not always UTF-8, and a decode error
        # here ended the reader with the console still running - the respawn then started a second wsio-console on
        # the same SPI (bench 11-05: 0xf0 after a +WSIONODE, two consoles, the root link dead)
        proc = subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                universal_newlines=True, encoding="utf-8", errors="replace", bufsize=1)
        with self.wlock:
            self.proc, self.out = proc, proc.stdin
        t0 = time.monotonic()
        try:
            for line in proc.stdout:
                self.q.put(line.rstrip("\r\n"))
                if not self.ready and time.monotonic() - t0 > READY_WAIT_S:
                    self._link_up("no ready line from wsio-console")
            rc = proc.wait()
        finally:
            # whatever ended the read, never leave this console behind: the SPI has one owner
            if proc.poll() is None:
                proc.kill()
                try:
                    proc.wait(3)
                except Exception:  # noqa: BLE001
                    pass
            with self.wlock:
                self.proc, self.out = None, None
        self.c.update_source_info(self, connected=False, detail="wsio-console exited (rc %s)" % rc)
        self.c.ingest("[console] at_spi: wsio-console exited (rc %s)" % rc, src=self)

    def _run_fifo(self):
        logp, fifo = os.path.expanduser(self.cfg["log"]), os.path.expanduser(self.cfg["fifo"])
        self.logf = open(logp, "r", errors="replace")
        self.logf.seek(0, os.SEEK_END)
        # the FIFO's writer: one write() per line (<= 4 KB: atomic); O_NONBLOCK fails at once with no reader
        fd = os.open(fifo, os.O_WRONLY | os.O_NONBLOCK)
        with self.wlock:
            self.out = os.fdopen(fd, "w")
        self.c.ingest("[console] at_spi: console FIFO %s, log %s" % (fifo, logp), src=self)
        threading.Thread(target=self._link_up, daemon=True).start()      # it is running already: no ready line
        part = ""
        while not self._stop.is_set():
            s = self.logf.readline()
            if not s:
                time.sleep(0.05)
                continue
            part += s
            if part.endswith("\n"):
                self.q.put(part.rstrip("\r\n"))
                part = ""

    def relink(self, why):
        """A new wsio-console (at_common.link_stalled): this one ended, the reader's respawn starts the next - its
        HSPI host side set up again, as a restart of nrc-canopy did. A console of the fifo mode is not ours."""
        if self.mode != "spawn":
            self.c.ingest("[console] at_spi: the console is not Canopy's (fifo mode): restart it by hand", src=self,
                          tap=False)
            return False
        with self.wlock:
            proc = self.proc
        if proc is None or proc.poll() is not None:
            return False
        self.ready = False
        self.c.update_source_info(self, connected=False, detail="restarting wsio-console: %s" % why)
        proc.kill()
        return True

    def _link_up(self, note=None):
        if self.ready:
            return
        self.ready = True
        self._stalled = None
        self.c.update_source_info(self, connected=True, stalled=False, detail=note or "")
        self.start_poller()

    # -- received lines ------------------------------------------------------------------------------
    def _process(self):
        while not self._stop.is_set():
            try:
                line = self.q.get(timeout=PAIR_WAIT_S)
            except queue.Empty:
                self._flush_pending()
                continue
            try:
                self._line(line)
            except Exception as e:  # noqa: BLE001
                self.c.ingest("[console] at_spi: line dropped: %s: %s" % (type(e).__name__, e), src=self)

    def _flush_pending(self):
        p, self._pending = self._pending, None
        if p is not None:
            ev = console_rx_text(p[0], p[1])
            if ev is not None:
                self.handle_events([ev], p[2])

    def _line(self, line):
        # a NUL or a lone CR inside one console line: two of the root's lines in one (its 128 B message buffer cut
        # the LF of a 125-character line, wsio_app.split_at_line); each one on its own, under the first one's tag
        parts = split_at_line(line)
        if len(parts) > 1:
            m = CON_LINE_RE.match(parts[0])
            head = parts[0][:m.start(2)] if m else ""
            self._one_line(parts[0])
            for p in parts[1:]:
                self._one_line(head + p.lstrip())
            return
        self._one_line(line)

    def _read_health(self, tag, text):
        """wsio-console's own word on its HSPI reads (its stderr, untagged): READ_FAIL_N `wsio_host: read failed`
        within READ_FAIL_WINDOW_S and no line of the root between them - the link has stopped (bench 11-09: after a
        root-only reset one a second for minutes, `connected` still true, no [AT] line): restarted at once, not after
        the AT timeouts. A line of the root (AT, RX, an event) clears the count."""
        if READ_FAIL_RE.search(text):
            now = time.monotonic()
            self._read_fails = [t for t in self._read_fails if now - t <= READ_FAIL_WINDOW_S] + [now]
            if len(self._read_fails) >= READ_FAIL_N:
                self._read_fails = []
                self.link_stalled("wsio-console: %d HSPI reads failed in %d s (the root reset?)" %
                                  (READ_FAIL_N, READ_FAIL_WINDOW_S))
            return
        if READ_GIVE_UP_RE.search(text):
            self.link_stalled("wsio-console gave the HSPI up after its own reopen tries")
            return
        if tag in ("AT", "RX", "EVT", "TREE", "JOIN", "LEFT"):
            self._read_fails = []
            if tag == "AT":
                self.link_healthy()

    def _one_line(self, line):
        if not line.strip():
            return
        line = mask_secrets(line)          # wsio-console echoes `at AT+WSOFTAP=...` as a [CMD ] line
        self.c.ingest(line, src=self)
        tag, text = _split(line)
        self._read_health(tag, text)
        if tag == "RX":
            m = CON_RX_HEX_RE.match(text)
            if m:
                pend, self._pending = self._pending, None
                self.hex_mode = True
                if m.group(3):                       # " ..." truncated: the text form is all there is
                    if pend is not None:
                        self._pending = pend
                        self._flush_pending()
                    return
                if pend is not None and pend[0].lower() != m.group(1).lower():
                    self._pending = pend
                    self._flush_pending()
                ev, _ = decode_app_frame(m.group(1), bytes(int(x, 16) for x in m.group(2).split()))
                if ev is not None:
                    self.handle_events([ev], line)
                return
            m = CON_RX_TEXT_RE.match(text)
            if m:
                self._flush_pending()
                if self.hex_mode:
                    self._pending = (m.group(1), m.group(3), line)
                else:
                    ev = console_rx_text(m.group(1), m.group(3))
                    if ev is not None:
                        self.handle_events([ev], line)
            return
        self._flush_pending()
        if tag == "AT":
            self.handle_events(parse_at_urc(text), line)       # +WSIOTREE rows of our own queries, +WSIONODE
        elif WSIONODE_PREFIX in text:
            # a node's answer the console printed outside an `at` command's reply (its line callback was gone):
            # untagged or under another tag
            self.handle_events(parse_at_urc(text[text.find(WSIONODE_PREFIX):]), line)
        elif WSIONBR_PREFIX in text:
            self.handle_events(parse_at_urc(text[text.find(WSIONBR_PREFIX):]), line)    # ... and its neighbors
        elif tag == "SYS" and text.startswith("ready"):
            threading.Thread(target=self._link_up, daemon=True).start()
        elif tag == "ERR" and "link to the target is gone" in text:
            self.ready = False
            self.c.update_source_info(self, connected=False, detail=text)
        elif "reopening the host interface failed" in text:
            # the console's HSPI reopen after the root's boot failed: nothing from the root reaches it any more
            self.link_stalled("wsio-console could not reopen the HSPI after the root's boot")
        else:
            self.handle_events(parse_console_tagged(tag, text), line)

    # -- commands ------------------------------------------------------------------------------------
    def _write_line(self, line):
        with self.wlock:
            if self.out is None:
                raise RuntimeError("wsio-console not running")
            if len(line) >= 4000:
                raise ValueError("command line too long for wsio-console")
            self.out.write(line + "\n")
            self.out.flush()
        return "sent"

    def send(self, cmd, timeout=3.0):
        cmd = cmd.strip()
        if cmd[:2].upper() == "AT":
            def end(ln):
                tag, text = _split(ln)
                if tag == "AT" and text.strip() in ("OK", "ERROR"):
                    return "ok" if text.strip() == "OK" else "error"
                return None
            r = self.run_command(self._write_line, "at " + cmd, timeout, end=end,
                                 accept=lambda ln: _split(ln)[0] == "AT")
        else:
            # one of wsio-console's own commands (tree, list, report all, ...): its lines until it is quiet
            r = self.run_command(self._write_line, cmd, timeout, end=None,
                                 accept=lambda ln: _split(ln)[0] not in ("CMD", ""), quiet_s=0.6)
        r.cmd = cmd
        r.lines = [_split(ln)[1] for ln in r.lines]
        return r

    def app_send(self, mac, frame):
        """wsio-console's sendhex: it answers nothing on success (the frame's fate is its ACK, if any)."""
        try:
            self._write_line("sendhex %s %s" % ("all" if mac == "all" else mac.upper(), bytes(frame).hex()))
            return True
        except Exception:  # noqa: BLE001
            return False
