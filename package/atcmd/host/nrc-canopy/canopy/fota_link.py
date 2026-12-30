"""The FOTA session's link to the root (canopy/fota_at.py `con`): cmd(line) in wsio-console's dialect, line(timeout)
-> (tag, text) as wsio-console logs it.

    ConsoleLink   at_spi: wsio-console itself - commands go to its stdin / FIFO, its log lines come back through a
                  Canopy line tap on the adapter (every line the adapter ingests from its own stream)
    AtUartLink    at_uart: the same dialect translated to raw AT (AT+WSIOSENDP / AT+WSIOSEND inline or data mode,
                  AT+WSIOPROTO, AT+WSIOTXRES, AT+WSIOTREE?) and the root's URCs back to wsio-console's lines;
                  cli (a sample root's console) too: that adapter runs each AT command's console twin (`@S` lines,
                  `wsioh ...`, `wsio tree|info`) and hands the console's lines in as the URCs (adapters/cli.py)

Both also have info(mac): the SDK node info request (AT+WSIOTREE="<mac>"); the node's +WSIONODE comes back later as
an [AT] line. The simulator's net (canopy/sources/sim_wsio.py) has the same three calls.
"""
import queue
import re
import threading

from .fota_at import FotaError, split_line

MAC_RE = r"([0-9A-Fa-f]{2}(?::[0-9A-Fa-f]{2}){5})"
INLINE_MAX = 40             # AT+WSIOSEND / AT+WSIOSENDP inline hex: up to 40 bytes (docs/atcmd_wsio.md)
TX_STATUS = ("acked", "no ACK", "unconfirmed", "dropped")
RXP_HEX_RE = re.compile(r'^\+WSIORXP:(\d+),(\d+),"?' + MAC_RE + r'"?,"([0-9A-Fa-f]*)"\s*$')
RXD_HEX_RE = re.compile(r'^\+WSIORXD:(\d+),"?' + MAC_RE + r'"?,"([0-9A-Fa-f]*)"\s*$')
EVT_RE = re.compile(r'^\+WSIOEVENT:"(SEND_DONE|TX_RESULT|SEND_ERROR|SEND_EXIT|SEND_DROP)",(.*)$')
TREE_ROW_RE = re.compile(r'^\+WSIOTREE:"?' + MAC_RE + r'"?,(-?\d+),"?' + MAC_RE + r'"?,(\d+),(-?\d+),(\d+)')
SENDID_RE = re.compile(r"^\+WSIOSENDP?:\s*(\d+)")


class LinkGone(FotaError):
    """The adapter the session talks through is no longer Canopy's source (a connect / disconnect)."""


class _TapLink(object):
    """A queue fed by a Canopy line tap on `adapter`; subclasses turn a line into (tag, text) or None."""

    def __init__(self, canopy, adapter):
        self.c = canopy
        self.ad = adapter
        self.q = queue.Queue()
        self.closed = False
        canopy.add_tap(self._tap, adapter)

    def _tap(self, line):
        x = self.translate(line)
        if x is not None:
            self.q.put(x)

    def translate(self, line):
        raise NotImplementedError

    def line(self, timeout):
        if self.c.source is not self.ad:
            raise LinkGone("the root's adapter was replaced (connect / disconnect): the session stops")
        try:
            return self.q.get(timeout=max(timeout, 0))
        except queue.Empty:
            return None

    def put(self, tag, text):
        self.q.put((tag, text))

    def info(self, mac):
        """the SDK node info request; the answer (+WSIONODE) is an [AT] line of line() later"""
        self.cmd('at AT+WSIOTREE="%s"' % mac.upper())

    def close(self):
        if not self.closed:
            self.closed = True
            self.c.remove_tap(self._tap)


class ConsoleLink(_TapLink):
    """at_spi: wsio-console's own commands and log lines (what the Canopy FOTA session drives)."""

    def translate(self, line):
        return split_line(line)

    @property
    def hex_base(self):
        """the console's hex dump as Canopy started it (-x): what the session's end gives back - Canopy decodes a
        frame from its hex line (an RCFG ACK, a LINKSTAT), the text line alone carries much less"""
        return bool(getattr(self.ad, "console_hex", False))

    def cmd(self, line):
        if len(line) >= 4000:
            raise ValueError("command line too long for wsio-console")
        self.ad._write_line(line)


class AtUartLink(_TapLink):
    """at_uart: wsio-console's dialect over raw AT. TODO(HW): data-mode framing (OK, then the bytes; the root's
    echo of them, SEND_IDLE on a short write) and the inline +WSIOSENDP:<id> answer are taken from
    docs/atcmd_wsio.md, not seen on a root yet."""

    def __init__(self, canopy, adapter):
        super().__init__(canopy, adapter)
        self.wlock = threading.Lock()

    @staticmethod
    def translate(line):
        s = line.strip()
        if s.startswith("+WSIONODE:"):
            return ("AT", s)            # a node info answer, after its command's OK
        m = RXP_HEX_RE.match(s)
        if m:
            return ("RXP", "%s proto %s %s B %s" % (m.group(3).upper(), m.group(1), m.group(2), m.group(4).lower()))
        m = RXD_HEX_RE.match(s)
        if m:
            h = m.group(3).lower()
            return ("RX", "%s       %s" % (m.group(2).upper(), " ".join(h[i:i + 2] for i in range(0, len(h), 2))))
        m = EVT_RE.match(s)
        if m:
            args = [a.strip().strip('"') for a in m.group(2).split(",")]
            mac = args[0].upper() if args else "?"
            if m.group(1) == "SEND_DONE" and len(args) >= 2:
                return ("EVT", "send done %s %s B (id %s)" % (mac, args[1], args[2] if len(args) > 2 else 0))
            if m.group(1) == "TX_RESULT" and len(args) >= 3:
                st = int(args[2]) if args[2].lstrip("-").isdigit() else -1
                return ("EVT", "tx result %s id %s: %s" % (mac, args[1], TX_STATUS[st] if 0 <= st < 4 else "?"))
            if m.group(1) == "SEND_ERROR":
                return ("EVT", "send FAILED %s: %s" % (mac, args[2] if len(args) > 2 else "error"))
            return ("EVT", "send FAILED %s: %s" % (mac, "data mode exit" if m.group(1) == "SEND_EXIT"
                                                   else "data dropped"))
        return None

    def _send_frame(self, at_cmd, mac, data):
        """one frame: inline hex up to 40 bytes (its id from +WSIOSEND[P]:<id>, a SEND_DONE made for the session
        the way wsio-console's would read), else data mode (the root's own SEND_DONE)."""
        dst = "FF:FF:FF:FF:FF:FF" if mac == "all" else mac.upper()
        if len(data) <= INLINE_MAX:
            r = self.ad.send('%s"%s",%d,"%s"' % (at_cmd, dst, len(data), data.hex().upper()))
            if not r.ok:
                self.put("ERR", "the target refused the frame to %s (%s: %s)" % (dst, at_cmd.rstrip("="),
                                                                                r.error or r.end))
                return
            for ln in r.lines:
                m = SENDID_RE.match(ln.strip())
                if m:
                    self.put("EVT", "send done %s %d B (id %s)" % (dst, len(data), m.group(1)))
            return
        r = self.ad.send_data('%s"%s",%d' % (at_cmd, dst, len(data)), data)
        if not r.ok:
            self.put("ERR", "the target refused the frame to %s (%s data mode: %s)" % (
                dst, at_cmd.rstrip("="), r.error or r.end))

    def _at(self, cmd, timeout=3.0):
        r = self.ad.send(cmd, timeout)
        for ln in r.lines:
            self.put("AT", ln)
        self.put("AT", "OK" if r.ok else "ERROR")
        return r

    def cmd(self, line):
        w = line.split(None, 3)
        if not w:
            return
        with self.wlock:
            if w[0] == "sendp" and len(w) == 4:
                self._send_frame("AT+WSIOSENDP=%d," % int(w[1], 0), w[2], bytes.fromhex(w[3]))
            elif w[0] in ("sendhex", "send") and len(w) >= 3:
                self._send_frame("AT+WSIOSEND=", w[1], bytes.fromhex("".join(w[2:])))
            elif w[0] == "at" and len(w) >= 2:
                self._at(line[2:].strip())
            elif w[0] == "tree":
                r, _ = self.ad.poll_tree()
                n = 0
                for ln in r.lines:
                    m = TREE_ROW_RE.match(ln.strip())
                    if m:
                        n += 1
                        self.put("TREE", "%s hop %s parent %s rssi %s children %s age %s ms" % (
                            m.group(1).upper(), m.group(2), m.group(3).upper(), m.group(5), m.group(6), m.group(4)))
                if r.ok:
                    self.put("TREE", "%d node(s)" % n)
                else:
                    self.put("ERR", "AT+WSIOTREE? failed (is the root up?)")
            elif w[0] == "proto" and len(w) == 2:
                r = self.ad.send("AT+WSIOPROTO=%d" % (0 if w[1] == "off" else int(w[1], 0)))
                if not r.ok:
                    self.put("ERR", "AT+WSIOPROTO=%s failed" % w[1])
            elif w[0] == "txres" and len(w) == 2:
                r = self.ad.send("AT+WSIOTXRES=%d" % (1 if w[1] == "on" else 0))
                if not r.ok:
                    self.put("ERR", "AT+WSIOTXRES failed")
            elif w[0] in ("hex", "quit", "wait"):
                pass                    # RX is in hex already (AT+WSIORXMODE=1); nothing to quit
            else:
                self.put("ERR", "unknown command (%s)" % w[0])


def make_link(canopy, src):
    """The session's link for the current source, or None when it has none (the simulator: at_uart's, its root
    in process)."""
    name = getattr(src, "name", None)
    if name == "at_spi":
        return ConsoleLink(canopy, src)
    if name in ("at_uart", "cli", "sim"):
        return AtUartLink(canopy, src)
    return None
