"""at_uart: an ATCMD WSIO root (ATCMD_UART build with ATCMD_WSIO=y) on a serial port.

Raw AT: commands out (`AT+...` CR LF), replies (`+X:...`, `OK` / `ERROR`) and URCs in. Received frames are asked
for in hex (AT+WSIORXMODE=1) so that every line stays a line; a binary +WSIORXD (a root reset since) is skipped by
its length and hex mode set again.
"""
import re
import threading
import time

from .at_common import AtAdapterBase, mask_secrets
from .logport import LogPortReader
from .wsio_app import MAC_RE, RXD_BIN_RE, URC_PREFIXES, parse_at_urc, split_at_line
from ..compat import serial

RXP_BIN_RE = re.compile(r'^\+WSIORXP:(\d+),(\d+),"?' + MAC_RE + r'"?\s*$')

AT_BAUD = 115200
PROBE_TRIES = 3
AT_DRAIN_S = 0.3


class AtUartAdapter(AtAdapterBase):
    name = "at_uart"
    title = "ATCMD root over UART (AT+WSIO*)"
    transport = "uart"

    def __init__(self, canopy, cfg=None):
        super().__init__(canopy, cfg)
        self.ser = None
        self.wlock = threading.Lock()
        self._stop = threading.Event()
        self._reader = None
        self.logport = None
        self._skip = 0
        self._last_rxmode = -1e9         # monotonic
        self._last_cmd = None

    # -- link ----------------------------------------------------------------------------------
    def open(self, cfg):
        if serial is None:
            raise RuntimeError("pyserial not installed")
        if not cfg.get("port"):
            raise ValueError("at_uart: port required")
        self._stop.clear()
        self._reader = threading.Thread(target=self._run, daemon=True, name="at_uart")
        self._reader.start()
        if cfg.get("log_port"):
            self.logport = LogPortReader(self.c, cfg["log_port"], cfg.get("log_baud") or AT_BAUD, self.name,
                                         owner=self)
            self.logport.start()

    def close(self):
        self._stop.set()
        self.stop_poller()
        if self.logport is not None:
            self.logport.stop()
            self.logport = None
        with self.wlock:
            if self.ser is not None:
                try:
                    self.ser.close()
                except Exception:  # noqa: BLE001
                    pass

    def _run(self):
        port, baud = self.cfg["port"], int(self.cfg.get("baud") or AT_BAUD)
        while not self._stop.is_set():
            try:
                s = serial.Serial(port, baud, timeout=0.2)
                with self.wlock:
                    self.ser = s
                self.c.update_source_info(self, connected=False, detail="probing AT")
                self.c.ingest("[console] at_uart: opened %s @ %d" % (port, baud), src=self)
                threading.Thread(target=self._link_up, daemon=True, name="at_uart-init").start()
                buf = b""
                while not self._stop.is_set():
                    chunk = s.read(s.in_waiting or 1)
                    if chunk:
                        buf = self._feed(buf + chunk)
            except Exception as e:  # noqa: BLE001
                with self.wlock:
                    self.ser = None
                self.ready = False
                self.stop_poller()             # the next link up starts the one poller again
                self.c.update_source_info(self, connected=False, detail=str(e)[:120])
                if self._stop.is_set():
                    break
                self._stop.wait(2.0)
        with self.wlock:
            self.ser = None
        self.ready = False
        self.c.update_source_info(self, connected=False)

    def _feed(self, buf):
        while True:
            if self._skip:
                n = min(self._skip, len(buf))
                buf, self._skip = buf[n:], self._skip - n
                if self._skip:
                    return buf
            if b"\n" not in buf:
                return buf if len(buf) <= 4096 else b""
            ln, buf = buf.split(b"\n", 1)
            # a lone CR or a NUL ends a line too: the root's 128 B message buffer turns the LF of a line of 125
            # characters into a NUL ("...\r\0", then the next line at once), which must not swallow the next line
            for part in split_at_line(ln):
                self._line(part.decode("utf-8", "replace"))

    def _line(self, line):
        """One AT line from the root."""
        if not line.strip():
            return
        if self._last_cmd and line.strip() == self._last_cmd:
            return                         # the root's echo of our command (ATE1)
        line = mask_secrets(line)          # an echo that differs from what we sent still hides the password
        self.c.ingest(line, src=self)
        m = RXD_BIN_RE.match(line)
        if m:
            self._skip = int(m.group(1))   # the raw frame follows the header line
        m = RXP_BIN_RE.match(line)
        if m:
            self._skip = int(m.group(2))   # a protocol frame (AT+WSIOPROTO, the FOTA session's NACKs) in binary
        self.handle_events(parse_at_urc(line), line)

    def relink(self, why):
        """The serial port closed under the reader (at_common.link_stalled): it opens it again and probes AT."""
        with self.wlock:
            s = self.ser
        if s is None:
            return False
        self.ready = False
        self.c.update_source_info(self, connected=False, detail="reopening %s: %s" % (self.cfg.get("port"), why))
        try:
            s.close()
        except Exception:  # noqa: BLE001
            pass
        return True

    def _link_up(self):
        for i in range(PROBE_TRIES):
            if self._stop.is_set():
                return
            r = self.send("AT", 2.0)
            if r.ok:
                break
            time.sleep(0.5)
        else:
            self.c.update_source_info(self, connected=False, detail="no answer to AT (an ATCMD root at this baud?)")
            return
        self.send("AT+WSIORXMODE=1")
        if self._stop.is_set():
            return
        self.ready = True
        self._stalled = None
        self.c.update_source_info(self, connected=True, stalled=False, detail="")
        self.start_poller()

    def on_root_up(self):
        # a root reset (ATZ, power) comes back in binary RX mode: hex again (not from the reader thread)
        threading.Thread(target=lambda: self.send("AT+WSIORXMODE=1"), daemon=True).start()

    def on_binary_rx(self, ev):
        now = time.monotonic()
        if now - self._last_rxmode > 5.0:
            self._last_rxmode = now
            self.on_root_up()

    # -- commands ----------------------------------------------------------------------------------
    def _write_line(self, line):
        with self.wlock:
            if self.ser is None or not self.ser.is_open:
                raise RuntimeError("serial not open")
            self._last_cmd = line
            self.ser.write((line + "\r\n").encode("utf-8"))
            self.ser.flush()
        return "sent"

    def send(self, cmd, timeout=3.0):
        cmd = cmd.strip()

        def end(ln):
            s = ln.strip()
            return "ok" if s == "OK" else ("error" if s == "ERROR" or s.startswith("+CME ERROR") else None)
        # raw AT has no command tag on its replies: after a timeout, a late OK / ERROR is drained (AT_DRAIN_S) so that
        # it does not end the next command
        return self.run_command(self._write_line, cmd, timeout, end=end,
                                accept=lambda ln: not ln.startswith(URC_PREFIXES) and ln.strip() != cmd,
                                drain_s=AT_DRAIN_S)

    def send_data(self, cmd, data, timeout=3.0):
        """A data-mode command (AT+WSIOSEND="<mac>",<len> / AT+WSIOSENDP=...): its OK, then the `len` raw bytes,
        under the command lock so nothing comes in between. The frame's fate comes as SEND_DONE / SEND_ERROR."""
        cmd = cmd.strip()

        def end(ln):
            s = ln.strip()
            return "ok" if s == "OK" else ("error" if s == "ERROR" or s.startswith("+CME ERROR") else None)

        def raw():
            with self.wlock:
                if self.ser is None or not self.ser.is_open:
                    raise RuntimeError("serial not open")
                self.ser.write(bytes(data))
                self.ser.flush()
        return self.run_command(self._write_line, cmd, timeout, end=end,
                                accept=lambda ln: not ln.startswith(URC_PREFIXES) and ln.strip() != cmd,
                                drain_s=AT_DRAIN_S, after_ok=raw)
