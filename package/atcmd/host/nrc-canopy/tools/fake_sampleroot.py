#!/usr/bin/env python3
"""A fake sample_wsio_tree root console, for trying the cli adapter without hardware.

    python3 tools/fake_sampleroot.py --pty [--fota]   # prints the pty to connect Canopy's cli adapter to (Linux)

It prints and takes what the sample root's console does (the formats only, not the firmware's timing): the console's
own `wsio tree`, `wsio info <mac>`, `wsio ping`, `wsio cfg` with their `[WSIO-TREE] ...` lines
(api_wsio_tree_root.c / _nid.c / _diag.c), Canopy's `canopy nctrl <mac> reboot|clean|mcs` (api_canopy_nid.c), the host interface `wsioh on|off|stat|proto|
txres|bcmc|bcmcmcs|bcbuf` and its "@S" / "@W" lines (sdk/apps/sample_wsio_tree/wsio/multi_role_wsio_host.c, host
interface version 2: "@W <text> *<crc32>", the "@S" CRC over its header and payload), the echo and prompt before
`wsioh on`, "Command too long" / "Unknown command: ..." and the role start lines of a boot, the idle time-out
(idle_s), and on request a line mixed with another print (mixed()) or a reset without its boot lines (silent_reset()). The nodes are
tools/fake_atroot.py's (their node info, ping, report traffic and settings), --fota puts canopy/sources/sim_wsio.py's
FOTA receivers behind them.
"""
import argparse
import base64
import csv
import os
import re
import sys
import threading
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.dirname(HERE))

import fake_atroot as fa  # noqa: E402

SDK_FOTA_STATES = ("idle", "receiving", "complete", "applied", "failed", "same")
SDK_FOTA_REASONS = ("none", "crc", "erase", "write", "timeout", "abort", "memory", "install")
CTRL_OPS = {1: "reboot", 2: "clean", 3: "mcs", 4: "parent"}
LINE_MAX = 2176
PROMPT = "nrc7394_standalone_xip>"
HOST_VER = 2


def w_line(text):
    """multi_role_wsio_host.c host_w_text(): "@W <text> *<crc32>"."""
    return "@W %s *%08x" % (text, zlib.crc32(text.encode()) & 0xFFFFFFFF)


def wsionode_to_info(line):
    """fake_atroot's +WSIONODE answer as the console prints it (api_wsio_tree_nid.c)."""
    f = next(csv.reader([line[len("+WSIONODE:"):]]))
    mac, hop, parent, rssi, kids, up, heap, mcs, path = f[:9]
    s = "[WSIO-TREE] info %s: hop %s path %s parent %s rssi %s mcs %s children %s up %ss heap %s" % (
        mac.lower(), hop, path, parent.lower(), rssi, mcs, kids, up, heap)
    if len(f) == 13 and f[9] == "1":
        # a root without the Canopy module (api_wsio_tree_nid.c alone): the line ends at the firmware id
        return s + " | boots %s rst 0x%02x fw %s" % (f[10], int(f[11]), f[12])
    if len(f) > 9 and f[9] == "1":
        boots, rst, fw, st, pct, sess, res, reason = f[10:18]
        res_s = {0: "none", 1: "complete", 2: "failed "}.get(int(res), "none")
        s += " | boots %s rst 0x%02x fw %s fota %s %s%% sess %s res %s%s" % (
            boots, int(rst), fw, SDK_FOTA_STATES[int(st)], pct, sess, res_s,
            SDK_FOTA_REASONS[int(reason)] if int(res) == 2 else "")
        op = int(f[18]) if len(f) > 18 else 0
        if op:
            cres = int(f[19])
            s += " | ctrl %s %s %d" % (CTRL_OPS.get(op, "?"), "ok" if cres == 0 else
                                       "unknown" if cres == 2 else "refused", cres)
        if len(f) > 20:
            s += " | canopy %d" % (int(f[20]) & 1)
    return s


class SampleRoot(object):
    """The console; out(line) is where it prints, handle(line) takes one line the host sent."""

    def __init__(self, out, net=None):
        self.out = out
        self.root = fa.Root(self._root_out)
        self.root.net = net
        self.root.ping_gap = 0.05
        self.root.info_delay = (0.02, 0.06)
        self.host = False
        self.proto = 0
        self.txres = False
        self.knobs = {"bcmc": 1, "bcbuf": 1, "bcmcmcs": -1}
        self.tx_id = 0
        self.n = 0
        self.up = True                   # the root role started
        self.sent = []                   # (proto, mac, data) of every "@S" taken
        self.lines_in = []
        self.bad = []                    # "@S" lines refused (decode / crc)
        self.lose_every = 0              # tests: every n-th "@S" line arrives damaged ("@W err <seq> decode")
        self.n_send = 0
        self.idle_s = 0                  # the root's host idle time-out (0: none - the real one is 120 s)
        self.last_line = time.time()
        self.lock = threading.Lock()

    def prompt(self):
        self.n += 1
        return "[%d] %d %s" % (self.n, int(time.time() * 1e6) & 0x7FFFFFFF, PROMPT)

    # fake_atroot.Root prints AT URCs: the console prints its own lines for them
    def _root_out(self, line):
        if line.startswith("+WSIONODE:"):
            self.out(wsionode_to_info(line))
            return
        m = re.match(r'^\+WSIOEVENT:"PING_DONE","([^"]+)",(\d+),(\d+),(\d+),(\d+)', line)
        if m:
            sent, recv = int(m.group(2)), int(m.group(3))
            self.out("[WSIO-TREE] echo %s: %d sent, %d received, %d%% loss, rtt avg %s ms max %s ms" % (
                m.group(1).lower(), sent, recv, 100 * (sent - recv) // max(sent, 1), m.group(4), m.group(5)))

    # -- what the nodes send -------------------------------------------------------------------------------
    def frame(self, sta, data, proto=0x100):
        """A frame the root took in: "@W rx" when a host is attached (the application's always; another protocol
        when it is wsioh proto's)."""
        if not self.host or (proto != 0x100 and proto != self.proto):
            return
        self.w("rx %d %s %d %s" % (proto, sta.lower(), len(data), data.hex()))

    def w(self, text):
        self.out(w_line(text))

    def mixed(self, sta_a, data_a, sta_b, data_b, k=None):
        """What two tasks printing at once give through the shared print buffer: frame A's "@W rx" header and the
        first k characters of its line, then frame B's line from there (its hex tail, its CRC) - all hex, the length
        field A's (review M1)."""
        a = w_line("rx 256 %s %d %s" % (sta_a.lower(), len(data_a), data_a.hex()))
        b = w_line("rx 256 %s %d %s" % (sta_b.lower(), len(data_b), data_b.hex()))
        k = k if k is not None else len(a) // 2
        self.out(a[:k] + b[k:])

    def silent_reset(self):
        """A reset whose boot lines the host did not get: the host interface off, the console's CLI again."""
        self.host, self.proto, self.txres = False, 0, False

    def idle_check(self):
        if self.idle_s and self.host and time.time() - self.last_line >= self.idle_s:
            self.host, self.proto, self.txres = False, 0, False
            self.out("[MR] host: no line from the host for %d s: off (the console echoes again; a host sends "
                     "\"wsioh on\")" % self.idle_s)
            self.w("off")

    def net_pump(self):
        while True:
            x = self.root.net.line(0.5)
            if x is None:
                continue
            u = fa.net_urc(*x)
            if not u:
                continue
            m = re.match(r'^\+WSIORXP:(\d+),(\d+),"([^"]+)","([0-9A-F]*)"', u)
            if m:
                self.frame(m.group(3), bytes.fromhex(m.group(4)), int(m.group(1)))
                continue
            m = re.match(r'^\+WSIORXD:(\d+),"([^"]+)","([0-9A-F]*)"', u)
            if m:
                self.frame(m.group(2), bytes.fromhex(m.group(3)))

    def reboot(self, gap=0.3):
        """A reset: the role start lines; the host interface is off again."""
        self.host, self.proto, self.txres = False, 0, False
        self.up = False
        self.out("[MR] WSIO L2: starting as softap (build default station)")
        time.sleep(gap)
        self.up = True
        self.out("[MR] softap up")

    # -- the console -------------------------------------------------------------------------------------
    def handle(self, line):
        with self.lock:
            self.lines_in.append(line)
            self.last_line = time.time()
            if not self.host:
                # the console's CLI: its echo after the prompt the last command left; a line of 200 characters or
                # more is "Command too long" (util_cmd.c) before anything looks at it - an "@S" line too
                self.out(self.prompt() + line)
                if len(line) >= 200:
                    return self.out("Command too long")
                if line.startswith("@S "):
                    return self.out("Unknown command: @S")
            elif line.startswith("@S "):
                return self.send(line)
            elif line.startswith("@") or len(line) >= 200:
                # an "@S" line whose prefix lost a character (multi_role_wsio_host.c host_line): refused, not run
                # as a console command
                return self.w("err - format")
            w = line.split()
            if w[0] == "wsioh":
                return self.wsioh(w[1:])
            if w[0] == "wsio" and len(w) >= 2:
                return self.wsio(w[1:])
            if w[0] == "canopy" and len(w) >= 2 and self.root.canopy:
                return self.canopy(w[1:])            # a root built without the module has no `canopy` command
            self.out("Unknown command: %s" % w[0])

    def ok(self):
        self.out("OK")

    def wsioh(self, a):
        sub = a[0] if a else "stat"
        val = a[1] if len(a) > 1 else None
        if sub == "stat":
            self.w("stat 1,%d,%d,0,0,%d host %d proto %d txres %d rx 0 drop 0 long 0 tx %d err 0 lndrop 0 "
                     "lnlong 0 stack 600" % (1 if self.up else 0, 1 if self.up else 0,
                                   sum(1 for n in fa.NODES if n[1] == 1) if self.up else 0, self.host, self.proto,
                                   self.txres, len(self.sent)))
            return self.ok()
        if sub == "off":
            self.host, self.proto, self.txres = False, 0, False
            self.w("off")
            return self.ok()
        if not self.up:
            self.w("err role")
            return self.out("ERROR: wsioh")
        if sub == "on":
            self.host = True
            self.w("on %d %d" % (HOST_VER, LINE_MAX))
            return self.ok()
        if sub == "proto":
            if val is not None:
                p = int(val, 0)
                if not (p == 0 or p == 2 or 0x100 < p <= 0xFFFF):
                    self.w("err proto")
                    return self.out("ERROR: wsioh")
                self.proto = p
            self.w("proto %d" % self.proto)
            return self.ok()
        if sub in ("txres", "bcmc", "bcbuf"):
            if val is not None:
                if val not in ("0", "1"):
                    self.w("err value")
                    return self.out("ERROR: wsioh")
                if sub == "txres":
                    self.txres = val == "1"
                else:
                    self.knobs[sub] = int(val)
                    if sub == "bcmc" and self.root.net is not None:
                        self.root.net.bcmc = int(val)
            self.w("%s %d" % (sub, self.txres if sub == "txres" else self.knobs[sub]))
            return self.ok()
        if sub == "bcmcmcs":
            if val is not None:
                self.knobs["bcmcmcs"] = int(val)
            self.w("bcmcmcs %d,0" % self.knobs["bcmcmcs"])
            return self.ok()
        self.w("err usage")
        self.out("Usage: wsioh on|off|stat|proto [<p>|0]|txres [0|1]|bcmc [0|1]|bcmcmcs [<mcs>]|bcbuf [0|1]")

    def wsio(self, a):
        r = self.root
        if a[0] == "tree":
            ap_to_sta = {n[3]: n[0] for n in fa.NODES if n[3]}
            self.out("[WSIO-TREE] root %s, %d node(s), service on, poll 0s, age 1320s, aggregated answers" % (
                fa.ROOT.lower(), len(fa.NODES)))
            for i, (sta, hop, parent, ap) in enumerate(fa.NODES):
                par = "root" if hop == 1 else ap_to_sta.get(parent, parent).lower()
                self.out("%c %*s[%s] %s hop %d parent %s rssi %d children %u seen %us ago" % (
                    " ", 2 * hop, "", "%d" % (i + 1) if hop == 1 else "1.%d" % (i + 1), sta.lower(), hop, par,
                    -40 - 5 * hop, 2 if ap else 0, 3 + i))
            return self.ok()
        if a[0] == "info" and len(a) >= 2:
            r.tree_out += 1
            threading.Thread(target=r.node_answer, args=(a[1].upper(), 0, 0), daemon=True).start()
            return self.ok()
        if a[0] == "ping" and len(a) >= 2:
            r.tree_out += 1
            threading.Thread(target=r.ping_answer, args=(a[1].upper(), int(a[2]) if len(a) > 2 else 5),
                             daemon=True).start()
            return self.ok()
        if a[0] == "cfg":
            if len(a) >= 3:
                lines, final = r.handle('AT+WSIOCFG="%s",%s' % (a[1], a[2]))
                if final == "OK":
                    self.out("[WSIO-TREE] cfg %s %s" % (a[1], r.fmt(a[1], r.cfg[a[1]]).strip('"')))
                else:
                    self.out("[WSIO-TREE] cfg %s %s: bad value" % (a[1], a[2]))
                return self.ok()
            for k, v in r.cfg.items():
                live = r.cfg_meta.get(k, {}).get("live")
                self.out("[WSIO-TREE] cfg %-24s %s%s" % (k, r.fmt(k, v).strip('"'), "" if live else " (next start)"))
            return self.ok()
        self.out("usage: wsio tree [query]|...")
        self.ok()

    def canopy(self, a):
        r = self.root
        if a[0] == "nctrl" and len(a) >= 3:
            op, arg = None, 0
            if a[2] == "reboot":
                op, arg = 1, int(a[3]) if len(a) > 3 else 0
            elif a[2] == "clean":
                op, arg = 2, 1 if len(a) > 3 and a[3] == "noreboot" else 0
            elif a[2] == "mcs" and len(a) > 3:
                op, arg = 3, 255 if a[3] == "rc" else int(a[3])
            if op is None:
                self.out("[CANOPY] nctrl <mac> reboot [<s>]|clean [noreboot]|mcs <0..7|10|rc>")
                return self.out("ERROR: canopy")
            r.tree_out += 1
            threading.Thread(target=r.node_answer, args=(a[1].upper(), op, arg), daemon=True).start()
            return self.ok()
        self.out("usage: canopy nctrl <mac> reboot [<s>]|clean [noreboot]|mcs <0..7|10|rc>|fota")
        return self.ok()

    def send(self, line):
        """"@S <seq> <proto> <mac|all> <crc32> <base64>": as multi_role_wsio_host.c host_send()."""
        w = line.split()
        if len(w) != 6 or len(w[4]) != 8:
            return self.w("err - format")
        seq, proto, mac, crc, b64 = w[1:]
        self.n_send += 1
        if self.lose_every and self.n_send % self.lose_every == 0:
            self.bad.append(line)
            return self.w("err - decode")           # characters lost on the UART, as on the bench
        try:
            data = base64.b64decode(b64, validate=True)
        except Exception:  # noqa: BLE001
            self.bad.append(line)
            return self.w("err - decode")
        # the CRC covers "<seq> <proto> <mac|all> " as sent and the payload
        if not data or zlib.crc32(data, zlib.crc32(("%s %s %s " % (seq, proto, mac)).encode())) & 0xFFFFFFFF \
                != int(crc, 16):
            self.bad.append(line)
            return self.w("err - crc")
        proto = int(proto, 0)
        dst = "FF:FF:FF:FF:FF:FF" if mac == "all" else mac.upper()
        self.sent.append((proto, dst, data))
        if self.root.net is not None:
            self.root.to_net(None if proto == 0x100 else proto, dst, data)
        fid = 0
        if self.txres:
            self.tx_id = self.tx_id % 65535 + 1
            fid = self.tx_id
        self.w("ok %s %d" % (seq, fid))
        if fid:
            self.w("txres %s %d %d" % (dst.lower(), fid, 2 if mac == "all" else 0))


def fota_net(speed=1.0):
    """fake_atroot's nodes with the FOTA receivers of canopy/sources/sim_wsio.py; a relay's parent named by its STA
    MAC (what the console's table prints)."""
    from canopy.sources.sim_wsio import FakeWsioNet
    ap_to_sta = {n[3]: n[0] for n in fa.NODES if n[3]}
    topo = [(n[0], n[1], ap_to_sta.get(n[2]), sum(1 for x in fa.NODES if x[2] == n[3]) if n[3] else 0)
            for n in fa.NODES]
    return FakeWsioNet(topo, speed=speed, fw="a1b2c3d-fake", quirks=False)


def start_pty(net=None, traffic=True, canopy=True):
    """The console on a new pty: -> (the slave's path, SampleRoot, stop()); its reader and the node traffic run on
    daemon threads. canopy False: a root built without the Canopy module (no `canopy` command, its `wsio info` lines
    end at the firmware id)."""
    import pty
    import tty
    master, slave = pty.openpty()
    tty.setraw(slave)
    os.set_blocking(master, True)
    wl = threading.Lock()
    stop = threading.Event()

    def out(line):
        with wl:
            try:
                os.write(master, (line + "\r\n").encode())
            except OSError:
                pass

    sr = SampleRoot(out, net)
    sr.root.canopy = canopy
    if net is not None:
        threading.Thread(target=sr.net_pump, daemon=True).start()
    if traffic:
        threading.Thread(target=sr.root.traffic, args=(lambda sta, data: sr.frame(sta, data),
                                                        lambda mac, joined: None), daemon=True).start()

    def idle():
        while not stop.is_set():
            time.sleep(0.5)
            sr.idle_check()
    threading.Thread(target=idle, daemon=True).start()

    def reader():
        buf = b""
        while not stop.is_set():
            try:
                chunk = os.read(master, 4096)
            except OSError:
                return
            buf += chunk
            while b"\r" in buf or b"\n" in buf:
                idx = min(i for i in (buf.find(b"\r"), buf.find(b"\n")) if i >= 0)
                ln, buf = buf[:idx].decode(errors="replace"), buf[idx + 1:]
                if ln.strip():
                    sr.handle(ln.strip())
    threading.Thread(target=reader, daemon=True).start()
    return os.ttyname(slave), sr, stop.set


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--pty", action="store_true", required=True)
    ap.add_argument("--fota", action="store_true")
    ap.add_argument("--no-canopy", action="store_true", help="a root built without the Canopy module")
    a = ap.parse_args()
    path, sr, _ = start_pty(fota_net() if a.fota else None, canopy=not a.no_canopy)
    print(path, flush=True)
    while True:
        time.sleep(3600)


if __name__ == "__main__":
    main()
