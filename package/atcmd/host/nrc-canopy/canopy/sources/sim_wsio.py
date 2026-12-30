"""A simulated ATCMD root + sample_wsio_tree nodes behind wsio-console, for the FOTA chain without hardware.

It speaks the link interface of canopy/fota_link.py (cmd(line) in wsio-console's dialect, line(timeout) -> (tag,
text) as wsio-console logs it) and answers what the Canopy FOTA session sends with the nodes' frames
(multi_role_fota.c / multi_role_wsio_app.h): `tree`, `at AT+...`, CTRL FSLOT (relay / level slots) and its ACK, FOTA
INFO / CHUNK / END / APPLY / ABORT with NACK / APPLY_ACK, the REBOOT event with the new identity, CTRL GET REPORT
with a LINKSTAT carrying field 21, the SDK node info / control (`at AT+WSIOTREE="<mac>"` / `at AT+CANOPYNCTRL="<mac>",op[,arg]` -> OK, then
+WSIONODE with the node's identity; info(mac) the same). Losses grow with the hop; a few nodes misbehave on purpose (one silent, one slow
to erase, one older image without FSLOT, one that refuses APPLY), so a run has failures to show.

Times are the tool's divided by `speed` (the session runs on the same compressed clock, Fota(speed=...)).
Only the formats are the firmware's; air time, contention and the relays' forwarding are not modelled.
"""
import heapq
import random
import threading
import time

F_INFO, F_CHUNK, F_END, F_NACK, F_APPLY, F_APPLY_ACK, F_ABORT = 0x20, 0x21, 0x22, 0x23, 0x26, 0xA6, 0x27
T_CTRL, CTRL_ACK, CTRL_GET, CTRL_FSLOT = 0x05, 0x81, 0x02, 0x17
FSLOT_F_LEVEL = 0x02
ST_RECEIVING, ST_COMPLETE, ST_SAME = 1, 2, 5
NACK_ERASING = 0xFFFF


def _be16(b, o):
    return b[o] << 8 | b[o + 1]


def _p16(v):
    return bytes([(v >> 8) & 0xFF, v & 0xFF])


def _p32(v):
    return bytes([(v >> 24) & 0xFF, (v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF])


def _varint(v):
    out = bytearray()
    while True:
        b = v & 0x7F
        v >>= 7
        if v:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def _pb(field, wire, val):
    key = _varint(field << 3 | wire)
    if wire == 0:
        return key + _varint(val)
    return key + _varint(len(val)) + val


def _mac_b(mac):
    return bytes(int(x, 16) for x in mac.split(":"))


class SimNode(object):
    def __init__(self, mac, hop, parent, children, fw):
        self.mac, self.hop, self.parent, self.children, self.fw = mac, hop, parent, children, fw
        self.boots = 1
        self.sess = None            # the FOTA session it took (INFO), else None
        self.have = set()
        self.total = 0
        self.ident = ""
        self.erase_until = 0.0
        self.state = 0
        self.loss = 0.0
        self.quirk = None           # "silent" | "slow_erase" | "old_image" | "no_apply"
        self.pending_reboot = None
        self.t_boot = time.time()   # uptime = (now - t_boot) x speed
        self.rst = 0x01


class FakeWsioNet(object):
    """`topology`: [(MAC upper, hop, parent STA MAC upper or None for the root, children)]."""

    def __init__(self, topology, speed=10.0, seed=None, fw="old-image", on_reboot=None, quirks=True,
                 reboot_event=True):
        self.speed = float(speed)
        self.rng = random.Random(seed)
        self.cv = threading.Condition()
        self.heap = []
        self.seq = 0
        self.fid = 0
        self.closed = False
        self.on_reboot = on_reboot
        self.reboot_event = reboot_event    # False: a node rebooted into an image sends no REBOOT (a node of another application)
        self.nodes = {}
        self.bcmc = 1
        self.bcbuf = 1
        self.mcs = -1
        self.sent = []              # (cmd word, dst, first payload byte) of every command: tests look at it
        for mac, hop, parent, ch in topology:
            n = SimNode(mac.upper(), hop, parent.upper() if parent else None, ch, fw)
            n.loss = min(0.5, 0.02 + 0.03 * max(0, hop - 1) + self.rng.random() * 0.02)
            self.nodes[n.mac] = n
        macs = sorted(self.nodes)
        if quirks and len(macs) >= 8:
            deep = sorted(macs, key=lambda m: -self.nodes[m].hop)
            self.nodes[deep[0]].quirk = "silent"
            self.nodes[deep[1]].loss = 0.35
            self.nodes[macs[2]].quirk = "slow_erase"
            relays = [m for m in macs if self.nodes[m].children]
            if relays:
                self.nodes[relays[-1]].quirk = "old_image"
            leaves = [m for m in macs if not self.nodes[m].children and self.nodes[m].quirk is None]
            if leaves:
                self.nodes[leaves[len(leaves) // 2]].quirk = "no_apply"

    # -- the link interface --------------------------------------------------------------
    def put(self, delay_s, tag, text):
        with self.cv:
            self.seq += 1
            heapq.heappush(self.heap, (time.time() + delay_s / self.speed, self.seq, tag, text))
            self.cv.notify_all()

    def line(self, timeout):
        end = time.time() + max(timeout, 0)
        with self.cv:
            while True:
                now = time.time()
                if self.heap and self.heap[0][0] <= now:
                    _, _, tag, text = heapq.heappop(self.heap)
                    return tag, text
                if now >= end:
                    return None
                nxt = self.heap[0][0] if self.heap else end
                self.cv.wait(max(0.0, min(end, nxt) - now))

    def close(self):
        self.closed = True

    def info(self, mac):
        self.cmd('at AT+WSIOTREE="%s"' % mac.upper())

    def cmd(self, line):
        w = line.split(None, 3)
        if not w:
            return
        if w[0] == "sendp" and len(w) == 4:
            data = bytes.fromhex(w[3])
            self.sent.append(("sendp", w[2], data[0] if data else None))
            self._frame(int(w[1], 0), w[2].upper(), data)
        elif w[0] == "sendhex" and len(w) >= 3:
            data = bytes.fromhex("".join(w[2:]))
            self.sent.append(("sendhex", w[1], data[:2].hex()))
            self._app(w[1].upper(), data)
        elif w[0] == "at":
            self.sent.append(("at", line[3:].strip(), None))
            self._at(line[3:].strip())
        elif w[0] == "tree":
            for m in sorted(self.nodes):
                n = self.nodes[m]
                self.put(0.05, "TREE", "%s hop %d parent %s rssi %d children %d age 1000 ms" % (
                    m, n.hop, n.parent or "88:57:1D:00:00:00", -50 - 5 * n.hop, n.children))
            self.put(0.06, "TREE", "%d node(s)" % len(self.nodes))
        elif w[0] in ("proto", "txres", "hex"):
            self.put(0.01, "STAT", "%s %s" % (w[0], w[1] if len(w) > 1 else ""))

    # -- the root ------------------------------------------------------------------------
    def _at(self, cmd):
        out, ok = [], True
        u = cmd.upper()
        if u.startswith(('AT+WSIOTREE="', 'AT+CANOPYNCTRL="')):
            return self._node_info(cmd)
        for name, attr in (("WSIOBCMC", "bcmc"), ("WBCMCBUF", "bcbuf"), ("WBCMCMCS", "mcs")):
            if u.startswith("AT+%s?" % name):
                out.append("+%s:%d%s" % (name, getattr(self, attr), ",0" if name == "WBCMCMCS" else ""))
                break
            if u.startswith("AT+%s=" % name):
                try:
                    setattr(self, attr, int(u.split("=", 1)[1]))
                except ValueError:
                    ok = False
                break
        for ln in out:
            self.put(0.02, "AT", ln)
        self.put(0.03, "AT", "OK" if ok else "ERROR")

    def _node_info(self, cmd):
        """AT+WSIOTREE="<mac>" / AT+CANOPYNCTRL="<mac>",op[,arg]: OK, then the node's +WSIONODE (a silent node: none); op 1 reboots it
        (arg s, 0: 1..3 s) after the answer, op 2 (clean) answers only."""
        a = [x.strip().strip('"') for x in cmd.split("=", 1)[1].split(",")]
        try:
            op = int(a[1]) if len(a) > 1 else 0
            arg = int(a[2]) if len(a) > 2 else 0
        except ValueError:
            self.put(0.01, "AT", "ERROR")
            return
        self.put(0.01, "AT", "OK")
        n = self.nodes.get(a[0].upper())
        if n is None or not self._alive(n) or n.pending_reboot == "now":
            return
        d = 0.1 + 0.05 * n.hop
        up = int((time.time() - n.t_boot) * self.speed) + 60
        parent = n.parent or "88:57:1D:00:00:00"
        st = {0: 0, ST_RECEIVING: 1, ST_COMPLETE: 2, ST_SAME: 5}.get(n.state, 0)
        pct = len(n.have) * 100 // n.total if n.total else 0
        # op 3: the MCS setting (kept as in the node's NVS), answered in <tx_mcs>; a fixed one is then its TX MCS
        if op == 3:
            n.mcs_cfg = arg
        cfg = getattr(n, "mcs_cfg", 255)
        mcs = arg if op == 3 else (cfg if cfg != 255 else 7)
        self.put(d, "AT", '+WSIONODE:"%s",%d,"%s",%d,%d,%d,%d,%d,"%s",1,%d,%d,"%s",%d,%d,%d,0,0,%d,%d' % (
            n.mac, n.hop, parent, -50 - 5 * n.hop, n.children, up, 40000, mcs, "-", n.boots, n.rst, n.fw, st, pct,
            n.sess or 0, op, 0 if op else 255))
        if op == 1:
            self._ctrl_reboot(n, (arg or 2) + d)

    def _ctrl_reboot(self, n, seconds):
        n.pending_reboot = "now"

        def fire():
            n.pending_reboot, n.sess, n.state, n.have = None, None, 0, set()
            n.boots += 1
            n.t_boot = time.time()
            n.rst = 0x10
        t = threading.Timer(seconds / self.speed, fire)
        t.daemon = True
        t.start()

    def _tx(self, dst, n_bytes, acked=True):
        """SEND_DONE (with its id) and the TX result, in either order (wsio-console prints ~40 % reversed)."""
        self.fid += 1
        st = "unconfirmed" if dst == "ALL" else ("acked" if acked else "no ACK")
        d = "FF:FF:FF:FF:FF:FF" if dst == "ALL" else dst
        if self.rng.random() < 0.4:
            self.put(0.005, "EVT", "tx result %s id %d: %s" % (d, self.fid, st))
            self.put(0.01, "EVT", "send done %s %d B (id %d)" % (d, n_bytes, self.fid))
        else:
            self.put(0.005, "EVT", "send done %s %d B (id %d)" % (d, n_bytes, self.fid))
            self.put(0.01, "EVT", "tx result %s id %d: %s" % (d, self.fid, st))

    def _rx(self, mac, data, delay):
        self.put(delay, "RX", "%s       %s" % (mac, " ".join("%02x" % x for x in data)))

    def _rxp(self, mac, data, delay):
        self.put(delay, "RXP", "%s proto 2 %d B %s" % (mac, len(data), data.hex()))

    def _alive(self, n):
        return n.quirk != "silent"

    # -- application frames (CTRL) ------------------------------------------------------------
    def _app(self, dst, b):
        if len(b) >= 12 and b[0] == T_CTRL and b[1] == CTRL_FSLOT:
            n = self.nodes.get(dst)
            if n is None or not self._alive(n) or n.quirk == "old_image" or self.rng.random() < 0.05:
                return                  # no ACK: an older image ignores FSLOT; a lost frame now and then
            seq, k, kp, nn = _be16(b, 2), b[4], b[5], b[6]
            slot, ttl, flags = _be16(b, 7), _be16(b, 9), b[11]
            mcs = b[12] if len(b) > 12 else 0
            k_ack = n.hop if flags & FSLOT_F_LEVEL else k
            ack = bytes([T_CTRL, CTRL_ACK]) + _p16(seq) + bytes([0, CTRL_FSLOT, 0, k_ack if k or flags else 0,
                                                                kp, nn]) + _p16(slot) + _p16(ttl) + bytes([flags, mcs])
            self._rx(dst, ack, 0.05 + 0.02 * n.hop)
            return
        if len(b) >= 5 and b[0] == T_CTRL and b[1] in (0x01, 0x10, 0x11, 0x12, 0x13) or \
                (len(b) >= 5 and b[0] == T_CTRL and b[1] == CTRL_GET and not b[4] & 0x03):
            # SET (light) / REBOOT / CLEAN / FIND / RMODE, GET without REPORT: an ACK with the state (unicast)
            n = self.nodes.get(dst)
            if n is not None and self._alive(n) and self.rng.random() > 0.05:
                if b[1] == 0x01:
                    n.light = b[4]
                ack = bytes([T_CTRL, CTRL_ACK]) + b[2:4] + bytes([getattr(n, "light", 0)])
                self._rx(dst, ack, 0.1 + 0.03 * n.hop)
            return
        if len(b) >= 5 and b[0] == T_CTRL and b[1] == CTRL_GET and b[4] & 0x01:
            spread = (_be16(b, 5) if len(b) >= 7 else 3000) / 1000.0
            targets = self.nodes.values() if dst in ("ALL", "FF:FF:FF:FF:FF:FF") else \
                [self.nodes[dst]] if dst in self.nodes else []
            for n in targets:
                if not self._alive(n) or self.rng.random() < 0.03:
                    continue
                ls = bytes([0x03]) + _pb(1, 2, _mac_b(n.mac)) + _pb(3, 0, n.hop) + _pb(20, 0, 7) + \
                    _pb(21, 2, n.fw.encode())
                self._rx(n.mac, ls, self.rng.uniform(0.1, max(0.2, spread)))

    # -- FOTA frames ----------------------------------------------------------------------------
    def _frame(self, proto, dst, b):
        env = 0
        if proto == 4 and len(b) > 8:           # the reliable broadcast envelope (level slots): its inner frame
            b, env, proto = b[8:], 8, 2
        if proto != 2 or not b:
            return
        targets = list(self.nodes.values()) if dst == "ALL" else ([self.nodes[dst]] if dst in self.nodes else [])
        if b[0] in (F_CHUNK, F_APPLY) or dst != "ALL":
            ack = bool(targets) and self._alive(targets[0]) and (dst == "ALL" or self.rng.random() > 0.03)
            self._tx(dst, len(b) + env, ack)
        now = time.time()
        if b[0] == F_INFO and len(b) >= 17:
            sess, total, force, idl = _be16(b, 1), _be16(b, 9), b[15], b[16]
            ident = b[17:17 + idl].decode("ascii", "replace")
            for n in targets:
                if not self._alive(n) or n.sess == sess:
                    continue
                n.sess, n.total, n.ident, n.have = sess, total, ident, set()
                if n.fw == ident and not force:
                    n.state = ST_SAME
                    continue
                n.state = ST_RECEIVING
                erase = (total * 1024 // 4096) * 0.1 + 1.0
                n.erase_until = now + (erase * 6 if n.quirk == "slow_erase" else erase) / self.speed
        elif b[0] == F_CHUNK and len(b) >= 7:
            sess, idx = _be16(b, 1), _be16(b, 3)
            for n in targets:
                if n.sess != sess or n.state != ST_RECEIVING or now < n.erase_until:
                    continue
                loss = n.loss * (0.3 if dst != "ALL" else 1.0)
                if self.rng.random() >= loss:
                    n.have.add(idx)
                    if len(n.have) >= n.total:
                        n.state = ST_COMPLETE
        elif b[0] == F_END and len(b) >= 6:
            sess, win = _be16(b, 1), _be16(b, 4) / 1000.0
            for n in targets:
                if n.sess != sess or not self._alive(n):
                    continue
                if dst == "ALL" and self.rng.random() < 0.04:
                    continue                    # a NACK lost
                self._rxp(n.mac, self._nack(n, now), (self.rng.uniform(0.05, max(0.1, win)) if dst == "ALL"
                                                      else 0.08 + 0.03 * n.hop))
        elif b[0] == F_APPLY and len(b) >= 8:
            sess, delay, spread = _be16(b, 1), _be16(b, 3), _be16(b, 5)
            n = targets[0] if targets else None
            if n is None or not self._alive(n) or n.quirk == "no_apply":
                return
            if n.sess != sess:
                res, ms = 2, 0
            elif n.state not in (ST_COMPLETE,):
                res, ms = 1, 0
            else:
                res, ms = 0, int((delay + self.rng.random() * spread) * 1000)
            self._rxp(n.mac, bytes([F_APPLY_ACK]) + _p16(sess) + bytes([res]) + _p32(ms), 0.08 + 0.03 * n.hop)
            if res == 0 and n.pending_reboot is None:
                n.pending_reboot = n.ident
                self._reboot_later(n, ms / 1000.0 + 2.0)
        elif b[0] == F_ABORT and len(b) >= 3:
            sess = _be16(b, 1)
            for n in targets:
                if n.sess == sess or sess == 0:
                    n.sess, n.state, n.have = None, 0, set()

    def _nack(self, n, now):
        if now < n.erase_until:
            rcvd, missing, ranges = NACK_ERASING, n.total, [(0, n.total - 1)]
        else:
            miss = [i for i in range(n.total) if i not in n.have] if n.state != ST_SAME else []
            rcvd, missing = n.total - len(miss), len(miss)
            ranges = []
            for i in miss:
                if ranges and ranges[-1][1] == i - 1:
                    ranges[-1] = (ranges[-1][0], i)
                else:
                    ranges.append((i, i))
        more = len(ranges) > 8
        ranges = ranges[:8]
        st = n.state if now >= n.erase_until else ST_RECEIVING
        b = bytes([F_NACK]) + _p16(n.sess) + bytes([st]) + _p16(rcvd) + _p16(missing) + \
            bytes([0x01 if more else 0, len(ranges)])
        for a, z in ranges:
            b += _p16(a) + _p16(z)
        return b

    def _reboot_later(self, n, seconds):
        def fire():
            n.fw, n.pending_reboot, n.sess, n.state, n.have = n.ident, None, None, 0, set()
            n.boots += 1
            n.t_boot = time.time()
            idb = n.fw.encode()[:23]
            ev = bytes([0x06, 0x01]) + _p32(n.boots) + bytes([0, len(idb)]) + idb
            if self.reboot_event:
                self._rx(n.mac, ev, 0.0)
            if self.on_reboot:
                try:
                    self.on_reboot(n.mac, n.fw)
                except Exception:  # noqa: BLE001
                    pass
        t = threading.Timer(seconds / self.speed, fire)
        t.daemon = True
        t.start()
