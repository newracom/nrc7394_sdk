"""A second UART: the root's debug console next to its AT link (log_port). Its lines go to the log; command() sends
one line to it (the root's CLI: the Log view's debug UART console, POST /api/logport) and gathers what it printed."""
import threading
import time

from ..compat import serial

QUIET_S = 0.6           # a command's output ends when the port was quiet this long (after its first line)


class LogPortReader(threading.Thread):
    def __init__(self, canopy, port, baud, tag, owner=None):
        super().__init__(daemon=True, name="logport")
        self.c = canopy
        self.owner = owner                  # the adapter it belongs to: its lines stop with that adapter
        self.port, self.baud, self.tag = port, int(baud), tag
        self._stop = threading.Event()
        self.ser = None
        self.error = None
        self.cmd_lock = threading.Lock()    # one command at a time
        self._cv = threading.Condition()
        self._lines = None                  # a command's output while it runs: [line]

    def command(self, line, timeout=3.0):
        """`line` + CR LF to the port; its output: the lines until QUIET_S without one (after the first), or the
        timeout -> {ok, cmd, lines, end, error, elapsed}."""
        t0 = time.monotonic()
        with self.cmd_lock:
            s = self.ser
            if s is None:
                return {"ok": False, "cmd": line, "lines": [], "end": "write",
                        "error": self.error or "the log port is not open"}
            with self._cv:
                self._lines = []
            try:
                s.write((line + "\r\n").encode("utf-8"))
                s.flush()
            except Exception as e:  # noqa: BLE001
                with self._cv:
                    self._lines = None
                return {"ok": False, "cmd": line, "lines": [], "end": "write", "error": str(e)}
            end, last = "timeout", None
            with self._cv:
                deadline = time.monotonic() + timeout
                n = 0
                while True:
                    now = time.monotonic()
                    if len(self._lines) != n:
                        n, last = len(self._lines), now
                    if last is not None and now - last >= QUIET_S:
                        end = "quiet"
                        break
                    if now >= deadline:
                        break
                    self._cv.wait(0.05)
                out, self._lines = self._lines, None
        # the device's echo of the line typed is not part of its answer
        if out and out[0].strip() == line.strip():
            out = out[1:]
        return {"ok": end == "quiet" or bool(out), "cmd": line, "lines": out, "end": end, "error": None,
                "elapsed": round(time.monotonic() - t0, 3)}

    def _got(self, text):
        with self._cv:
            if self._lines is not None and len(self._lines) < 2000:
                self._lines.append(text.rstrip("\r"))
                self._cv.notify_all()

    def stop(self):
        self._stop.set()
        s = self.ser
        if s is not None:
            try:
                s.close()
            except Exception:  # noqa: BLE001
                pass

    def run(self):
        if serial is None:
            self.error = "pyserial not installed"
            return
        buf = b""
        while not self._stop.is_set():
            try:
                self.ser = serial.Serial(self.port, self.baud, timeout=0.2)
                self.error = None
                self.c.ingest("[console] %s: log port %s @ %d opened" % (self.tag, self.port, self.baud),
                              src=self.owner)
                while not self._stop.is_set():
                    chunk = self.ser.read(self.ser.in_waiting or 1)
                    if not chunk:
                        continue
                    buf += chunk
                    while b"\n" in buf:
                        ln, buf = buf.split(b"\n", 1)
                        # the root's own console: printed as is (an `@C` line there is parsed like any other)
                        text = ln.decode("utf-8", "replace")
                        self.c.ingest(text, src=self.owner, tap=False)
                        self._got(text)
                    if len(buf) > 4096:
                        buf = b""
            except Exception as e:  # noqa: BLE001
                self.error = str(e)[:120]
                self.ser = None
                if self._stop.is_set():
                    break
                self._stop.wait(2.0)
        self.ser = None
