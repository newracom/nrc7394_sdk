#!/usr/bin/env python3
"""A fake ATCMD WSIO root, for trying the AT adapters without hardware.

    python3 tools/fake_atroot.py --pty            # at_uart: prints the pty to connect to (Linux)
    python3 tools/fake_atroot.py --console [-x]   # at_spi: behaves as wsio-console on stdin / stdout

The root itself is canopy/sources/atroot.py's Root (the simulator's too: what it answers and how is described
there), over its fixed four-node tree (NODES); here it runs on a pty or behind a wsio-console look-alike, and every
few seconds a node of the tree sends a LINKSTAT (sample_wsio_tree's protobuf), with a REBOOT event and a CTRL ACK now
and then. Not a simulator of the firmware's timing: only of its formats. --no-canopy plays a root built without the
Canopy module (13-field +WSIONODE, a bare ERROR to AT+CANOPY*); --no-probe <sta> a node firmware without the directed
probe (it answers a parent control with result 2, unknown parent); --no-wsiobc a root image from before the tree-wide
broadcast (a bare ERROR to AT+WSIOBC), --bc-done <2|3|none> the BC_DONE status its broadcasts end with. As the real
wsio-console, --console never shows a BC_DONE (raspi-atcmd-cli's WSIO event table has none).
"""
import argparse
import os
import re
import sys
import threading
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

from canopy.sources.atroot import *  # noqa: E402,F401,F403 - the tests reach the root's names through this module
from canopy.sources.atroot import NODES, ROOT, Root, fota_net, net_urc  # noqa: E402


def bc_options(root, wsiobc=True, bc_done=2):
    """--no-wsiobc / --bc-done: an older root, the BC_DONE status (None: none printed)."""
    root.wsiobc = wsiobc
    root.bc_done = bc_done


def run_pty(fota=False, canopy=True, no_probe=(), wsiobc=True, bc_done=2):
    import pty
    import tty
    master, slave = pty.openpty()
    tty.setraw(slave)            # no echo of what the fake root prints back to itself, before the slave is opened
    os.set_blocking(master, True)
    print(os.ttyname(slave), flush=True)
    wl = threading.Lock()

    def out(line):
        with wl:
            os.write(master, (line + "\r\n").encode())

    root = Root(out)
    root.canopy = canopy
    root.no_probe = {m.upper() for m in no_probe}
    bc_options(root, wsiobc, bc_done)
    if fota:
        root.net = fota_net()

        def emit(tag, text):
            u = net_urc(tag, text)
            if u:
                out(u)
        threading.Thread(target=root.net_pump, args=(emit,), daemon=True).start()

    def frame(sta, data):
        if root.hexmode:
            out('+WSIORXD:%d,"%s","%s"' % (len(data), sta, data.hex().upper()))
        else:
            with wl:
                os.write(master, ('+WSIORXD:%d,"%s"\r\n' % (len(data), sta)).encode() + data)

    def sta(mac, joined):
        out('+WEVENT:"%s","%s"' % ("STA_CONNECT" if joined else "STA_DISCONNECT", mac))

    threading.Thread(target=root.traffic, args=(frame, sta), daemon=True).start()
    buf = b""
    while True:
        buf += os.read(master, 2048)
        while True:
            if root.data_wait is not None:                   # a data-mode send's raw bytes
                proto, mac, n = root.data_wait
                if len(buf) < n:
                    break
                data, buf = buf[:n], buf[n:]
                root.data_wait = None
                root.to_net(proto, mac, data)
                continue
            if not (b"\n" in buf or b"\r" in buf):
                break
            idx = min(i for i in (buf.find(b"\r"), buf.find(b"\n")) if i >= 0)
            ln, buf = buf[:idx].decode(errors="replace"), buf[idx + 1:]
            if not ln.strip():
                continue
            lines, final = root.handle(ln)
            for x in lines:
                out(x)
            if final:
                out(final)
            if root.data_wait is not None and buf.startswith(b"\n"):
                buf = buf[1:]                                # the LF of the command's CR LF, not data


BC_DONE_PREFIX = '+WSIOEVENT:"BC_DONE"'


def console_urc(line):
    """The root's URC as wsio-console logs it: (tag, text); None: it logs nothing (BC_DONE: raspi-atcmd-cli's WSIO
    event table, nrc-atcmd.c, has no entry for it, so the event is dropped before wsio-console sees it)."""
    if line.startswith(BC_DONE_PREFIX):
        return None
    m = re.match(r'^\+WSIOEVENT:"ROOT_UP","([^"]+)",(\d)', line)
    if m:
        return "EVT", "root up on %s%s" % (m.group(1), " (restored by fast connect)" if m.group(2) == "1" else "")
    if line.startswith("+WSIONODE:"):
        return "AT", line                    # the node's answer after the `at` command's OK
    if line.startswith('+WEVENT:"STA_DISCONNECT"'):
        return "LEFT", "%s left the root" % line.split('"')[3]
    if line.startswith("+BOOT:"):
        return "EVT", "target booted (reason %s)" % line[6:]       # wsio-console prints the target's +BOOT so
    return "SYS", line


def run_console(hexlog, fota=False, canopy=True, no_probe=(), wsiobc=True, bc_done=2):
    wl = threading.Lock()

    def log(tag, text):
        t = time.time()
        with wl:
            sys.stdout.write("%s.%03d [%-4s] %s\n" % (time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(t)),
                                                       int(t * 1000) % 1000, tag, text))
            sys.stdout.flush()

    def urc(line):
        x = console_urc(line)
        if x is not None:
            log(*x)

    root = Root(urc)
    root.hexmode = True
    root.canopy = canopy
    root.no_probe = {m.upper() for m in no_probe}
    bc_options(root, wsiobc, bc_done)

    def frame(sta, data):
        if data[0] == 0x03:
            text = "LINKSTAT hop %d rssi -40 parent %s light off ver 1.1.0 candidates 1" % (
                [n[1] for n in NODES if n[0] == sta][0], [n[2] for n in NODES if n[0] == sta][0])
        elif data[0] == 0x05:
            text = "CTRL ACK seq %d: light %s" % (data[3], "on" if data[4] else "off")
        else:
            text = "EVENT REBOOT boot 4 reason 16"
        log("RX", "%s %d B  %s" % (sta, len(data), text))
        if hexlog:
            log("RX", "%s       %s" % (sta, " ".join("%02x" % b for b in data)))

    def sta(mac, joined):
        log("JOIN" if joined else "LEFT", "%s %s the root" % (mac, "associated to" if joined else "left"))

    log("SYS", "wsio-console (fake) SPI /dev/spidev0.0")
    log("SYS", "target %s" % ROOT)
    log("SYS", "ready: type 'help'")
    threading.Thread(target=root.traffic, args=(frame, sta), daemon=True).start()
    if fota:
        root.net = fota_net()
        threading.Thread(target=root.net_pump, args=(log,), daemon=True).start()
    for raw in sys.stdin:
        line = raw.strip()
        if not line:
            continue
        w = line.split()
        if w[0] == "sendp" and len(w) == 4 and w[1] in ("65534", "0xFFFE", "0xfffe"):
            # the root's own new image (AT+WSIOFWUP): taken by the root, never sent
            n = len(w[3]) // 2
            log("TX", "%s %d B  proto 65534" % (w[2], n))
            if root.fwup_chunk(bytes.fromhex(w[3])):
                log("EVT", "send done FF:FF:FF:FF:FF:FF %d B" % n)
            else:
                log("EVT", "send FAILED FF:FF:FF:FF:FF:FF: bad parameter")
            continue
        if root.net is not None and w[0] in ("sendp", "sendhex", "send") and len(w) >= 3:
            if w[0] == "sendp":
                log("TX", "%s %d B  proto %s" % (w[2], len(w[3]) // 2 if len(w) > 3 else 0, w[1]))
            else:
                log("CMD", line)
            root.net.cmd(line)
            continue
        if w[0] in ("proto", "txres") and len(w) == 2:
            log("CMD", line)
            root.wsio_vals["WSIOPROTO" if w[0] == "proto" else "WSIOTXRES"] = \
                (0 if w[1] == "off" else int(w[1], 0)) if w[0] == "proto" else int(w[1] == "on")
            log("STAT", "%s %s" % (w[0], w[1]))
            continue
        if w[0] == "hex" and len(w) == 2:
            continue
        log("CMD", line)
        if line == "quit":
            log("SYS", "bye")
            return
        if line.startswith("at "):
            lines, final = root.handle(line[3:].strip())
            for x in lines:
                if not x.startswith(BC_DONE_PREFIX):        # dropped by the host library (console_urc)
                    log("AT", x)
            log("AT", "OK" if final in ("OK", None) else "ERROR")
        elif line == "tree":
            for n in NODES:
                log("TREE", "%s hop %d parent %s rssi -50 children %d age 1200 ms" % (n[0], n[1], n[2],
                                                                                     2 if n[3] else 0))
            log("TREE", "%d node(s)" % len(NODES))
        else:
            log("ERR", "unknown command (help)")


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--pty", action="store_true", help="at_uart: a pseudo-terminal speaking raw AT")
    g.add_argument("--console", action="store_true", help="at_spi: wsio-console's stdin / stdout")
    ap.add_argument("-x", action="store_true", help="--console: log every frame's bytes too (wsio-console -x)")
    ap.add_argument("-n", action="store_true", help="accepted and ignored (wsio-console's option)")
    ap.add_argument("-D", help="accepted and ignored (wsio-console's option)")
    ap.add_argument("--fota", action="store_true", help="the nodes answer the FOTA session (canopy/sources/sim_wsio.py, "
                    "real time): AT+WSIOSENDP / AT+WSIOSEND inline and data mode, sendp / sendhex on --console")
    ap.add_argument("--no-canopy", action="store_true", help="a root built without the Canopy module: +WSIONODE "
                    "ends at the tree's 13 fields, AT+CANOPY* answers a bare ERROR")
    ap.add_argument("--no-probe", metavar="STA", action="append", default=[],
                    help="a node (its STA MAC) without the directed probe: a parent control answers result 2, unknown "
                         "parent (repeatable)")
    ap.add_argument("--no-wsiobc", action="store_true", help="a root image without the tree-wide broadcast: "
                    "AT+WSIOBC answers a bare ERROR")
    ap.add_argument("--bc-done", choices=("2", "3", "none"), default="2",
                    help="the BC_DONE status of every AT+WSIOBC: 2 the last copy went (default), 3 a copy did not, "
                         "none no BC_DONE at all")
    a = ap.parse_args()
    bcd = None if a.bc_done == "none" else int(a.bc_done)
    if a.pty:
        run_pty(a.fota, not a.no_canopy, a.no_probe, not a.no_wsiobc, bcd)
    else:
        run_console(a.x, a.fota, not a.no_canopy, a.no_probe, not a.no_wsiobc, bcd)
