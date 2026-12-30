"""A firmware-faithful ATCMD WSIO root (NRC_MACSW docs/atcmd_wsio.md), in process: `Root(out).handle(cmd) ->
(lines, final)` answers the AT commands Canopy sends the way the firmware does, and prints its URCs with `out(line)`.

It is the simulator's root (canopy/sources/atsim.py: the same AT adapter code as a real root, over a simulated tree)
and the tests' (tools/fake_atroot.py runs it on a pty or as wsio-console, over a fixed four-node tree, NODES).

It answers AT, AT+VER?, AT+WSIO?, AT+WSIORXMODE, AT+WSIOTREE? (the node table), the SDK node info / control
AT+WSIOTREE="<mac>" / AT+CANOPYNCTRL="<mac>",op[,arg] (op 3: the MCS) -> OK + +WSIONODE, the parent control
AT+CANOPYPARENT="<mac>","<bssid>",<mode>, AT+WSIOPING, AT+WSIOCFG, AT+WFASTCONN, AT+WSOFTAP, AT+WDEAUTH, ATZ, the root
AP's AT+WSOFTAP? / WCOUNTRY / WMAXSTA / WAUTHCTRL / WRATECTRL / WMCS / WTXPOWER / WBSSMAXIDLE, the root's own firmware
update AT+WSIOFWUP, the bcmc knobs (AT+WSIOBCMC / WBCMCMCS / WBCMCBUF: modem-global, a reset puts the driver's back),
the tree-wide broadcast AT+WSIOBC (+WSIOBC:<id> OK, then BC_DONE), and with a FOTA net (`net`,
canopy/sources/sim_wsio.py) AT+WSIOSEND / AT+WSIOSENDP. Only the formats are the firmware's, not its timing.

A root built with the Canopy module (the default) answers +WSIONODE with 23 fields (atcmd_wsio_tree.c's 13, then
atcmd_canopy.c _atcmd_wsio_node_ext()'s 10: FOTA, control, <caps>, <pin>, "<pin bssid>"); `canopy = False` plays one
built without it: 13 fields, and a bare ERROR to every AT+CANOPY* command (its AT parser does not know them). A
command the root has that fails answers as the firmware does: "+<CMD>:<code>" then ERROR (AT+CANOPYPARENT,
AT+CANOPYNCTRL, AT+WSIOTREE: 1 an argument refused, 2 the request could not be sent - for the table query and the
ping: another tree request still out -, 3 the root not running).
"""
import json
import os
import random
import re
import struct
import threading
import time
import zlib

ROOT = "88:57:1D:F1:E1:76"
NODES = [  # sta, hop, parent bssid, own SoftAP (relay) or None
    ("88:57:1D:F1:E0:F1", 1, ROOT, "8A:57:1D:F1:E0:F1"),
    ("88:57:1D:F1:E1:3B", 1, ROOT, None),
    ("BC:10:2F:DE:4B:98", 2, "8A:57:1D:F1:E0:F1", None),
    ("BC:10:2F:DE:4B:99", 2, "8A:57:1D:F1:E0:F1", None),
]
KEYS_JSON = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "data", "wsio_cfg_keys.json")


# ---- protobuf (just enough for LinkStatus) ----
def varint(v):
    out = bytearray()
    v &= (1 << 64) - 1
    while True:
        b = v & 0x7F
        v >>= 7
        out.append(b | (0x80 if v else 0))
        if not v:
            return bytes(out)


def zz(v):
    return (v << 1) ^ (v >> 63)


def fld(f, w, payload):
    return varint(f << 3 | w) + (varint(payload) if w == 0 else varint(len(payload)) + payload)


def macb(m):
    return bytes(int(x, 16) for x in m.split(":"))


def linkstat(sta, hop, parent, rssi, up, sent, light, fw=b"a1b2c3d-fake", cand=None):
    """sample_wsio_tree's LINKSTAT frame (0x03 + the LinkStatus protobuf, fields 15..24); cand: the candidates
    [(bssid, rssi, hop)] (default: the root, 6 dB weaker)."""
    ver = fld(1, 0, 1) + fld(2, 0, 1) + fld(3, 0, 0)
    b = fld(1, 2, macb(sta)) + fld(2, 2, macb(parent)) + fld(3, 0, hop) + fld(4, 0, zz(rssi)) + fld(5, 2, ver)
    for c_bssid, c_rssi, c_hop in (cand if cand is not None else [(ROOT, rssi - 6, 0)]):
        b += fld(6, 2, fld(1, 2, macb(c_bssid)) + fld(2, 0, zz(c_rssi)) + fld(3, 0, zz(c_hop)))
    b += fld(15, 0, light) + fld(17, 0, 3) + fld(18, 0, 1) + fld(19, 0, up) + fld(21, 2, fw)
    b += fld(22, 0, 41) + fld(23, 0, sent) + fld(24, 0, 0)
    return bytes([0x03]) + b


def fota_net(nodes=None, speed=1.0, fw="a1b2c3d-fake", quirks=False, **kw):
    """The nodes (NODES by default: [(sta, hop, parent bssid, own SoftAP or None)]) behind the FOTA session
    (canopy/sources/sim_wsio.py, real time at speed 1): FSLOT, INFO / CHUNK / END -> NACK, APPLY -> APPLY_ACK + REBOOT,
    CTRL GET REPORT -> LINKSTAT with the identity."""
    from .sim_wsio import FakeWsioNet
    nodes = NODES if nodes is None else nodes
    ap_to_sta = {n[3]: n[0] for n in nodes if n[3]}
    topo = [(n[0], n[1], ap_to_sta.get(n[2]), sum(1 for x in nodes if x[2] == n[3]) if n[3] else 0) for n in nodes]
    return FakeWsioNet(topo, speed=speed, fw=fw, quirks=quirks, **kw)


TX_CODE = {"acked": 0, "no ACK": 1, "unconfirmed": 2, "dropped": 3}
MCS_ARGS = (0, 1, 2, 3, 4, 5, 6, 7, 10, 255)    # AT+CANOPYNCTRL="<mac>",3,<mcs>: a fixed MCS, 255 rate control
# a node's <caps> (NRC_CANOPY_NODE_CAP_*): the Canopy module, its FOTA receiver, the parent control
NODE_CAPS = 7
ZERO_MAC = "00:00:00:00:00:00"
# a known command that fails answers "+<CMD>:<code>" then ERROR (atcmd_core.c atcmd_transmit_return(): the command's
# name without "AT", atcmd.h ATCMD_ERROR_*); a command the root does not have: a bare ERROR
AT_INVAL, AT_BUSY, AT_FAIL = 1, 2, 3
MAC_ARG_RE = re.compile(r'^"?([0-9A-F]{2}(?::[0-9A-F]{2}){5})"?$')
INT_ARG_RE = re.compile(r'^(0|[1-9]\d*)$')     # atcmd_param_to_int16(): plain decimal


def at_fail(name, code):
    return ["+%s:%d" % (name, code)], "ERROR"


def parent_args(rest):
    """AT+CANOPYPARENT="<mac>","<bssid>",<mode>'s arguments as atcmd_canopy.c _atcmd_canopy_parent_set() checks them
    -> (mac, bssid, mode), None: INVAL. The MACs quoted or not; mode 0 once / 1 pin / 2 unpin (its BSSID any text: read
    as the zero MAC when it is not one); a multicast or zero BSSID only for unpin."""
    a = rest.split(",")
    if len(a) != 3 or not INT_ARG_RE.match(a[2].strip()) or int(a[2]) > 2:
        return None
    mode = int(a[2])
    m, b = MAC_ARG_RE.match(a[0].strip()), MAC_ARG_RE.match(a[1].strip())
    if not m:
        return None
    if not b:
        return (m.group(1), ZERO_MAC, mode) if mode == 2 else None
    bssid = b.group(1)
    if mode != 2 and (int(bssid[:2], 16) & 1 or bssid == ZERO_MAC):
        return None
    return m.group(1), bssid, mode


def nctrl_args(rest):
    """AT+CANOPYNCTRL="<mac>",<op>[,<arg>] as _atcmd_canopy_nctrl_set() checks it -> (mac, op, arg), None: INVAL. Op
    1..3, an arg 0..255 to any op (op 2: bit 0 noreboot, the others the node's), op 3 with an MCS."""
    a = rest.split(",")
    if len(a) not in (2, 3) or not all(INT_ARG_RE.match(x.strip()) for x in a[1:]):
        return None
    op, arg = int(a[1]), int(a[2]) if len(a) == 3 else 0
    if arg > 255 or not 1 <= op <= 3 or (op == 3 and (len(a) < 3 or arg not in MCS_ARGS)):
        return None
    m = MAC_ARG_RE.match(a[0].strip())
    return (m.group(1), op, arg) if m else None


def net_urc(tag, text):
    """A FakeWsioNet line (wsio-console's) as the ATCMD root's URC (docs/atcmd_wsio.md), None when it has none."""
    if tag == "RXP":
        m = re.match(r"^(\S+) proto (\d+) (\d+) B ([0-9a-f]*)", text)
        if m:
            return '+WSIORXP:%s,%s,"%s","%s"' % (m.group(2), m.group(3), m.group(1), m.group(4).upper())
    if tag == "RX":
        m = re.match(r"^(\S+) {7}(.*)$", text)
        if m:
            h = m.group(2).replace(" ", "").upper()
            return '+WSIORXD:%d,"%s","%s"' % (len(h) // 2, m.group(1), h)
    if tag == "EVT":
        m = re.match(r"^send done (\S+) (\d+) B \(id (\d+)\)$", text)
        if m:
            return '+WSIOEVENT:"SEND_DONE","%s",%s,%s' % m.groups()
        m = re.match(r"^tx result (\S+) id (\d+): (.+)$", text)
        if m:
            return '+WSIOEVENT:"TX_RESULT","%s",%s,%d' % (m.group(1), m.group(2), TX_CODE.get(m.group(3), 2))
    return None


class Root(object):
    """The ATCMD root's state and replies; `out(line)` is where it prints. nodes: the tree behind it, [(sta, hop,
    parent bssid, own SoftAP or None)] (NODES by default; a subclass may keep it up to date, canopy/sources/atsim.py);
    rng: the random source (the random module by default)."""

    def __init__(self, out, nodes=None, root_mac=ROOT, rng=None):
        self.out = out
        self.topo = NODES if nodes is None else nodes
        self.root_mac = root_mac
        self.rng = rng if rng is not None else random
        self.net = None              # --fota: the nodes' FOTA side
        self.data_wait = None        # (kind, proto, mac, len): a data-mode send waiting for its bytes
        # WSIOBCMC 0: what every root start and fast connect restore sets (atcmd_wsio.c _atcmd_wsio_root_setup(),
        # ATCMD_WSIO_BCMC_AS_UNI 0) - the driver's 1 only between a boot and the root's start; WBCMCMCS -1 until a
        # host sets it (modem-global: a start keeps it, a reset puts -1 back)
        self.wsio_vals = {"WSIOBCMC": 0, "WBCMCMCS": -1, "WBCMCBUF": 1, "WSIOPROTO": 0, "WSIOTXRES": 0}
        self.hexmode = False
        self.ap_up = True
        # fast connect on: a root that a host has turned on (the firmware's default is off,
        # NVS fast_connect absent; Canopy's Start turns it on as its setting says).
        # fast_reply (tests): "ok"; "notsupp" (AT+WFASTCONN=<0|1> answers ERROR: a build
        # without fast connect); "error" (an older root: no such command); "none" (no answer)
        self.fast = 1
        self.fast_reply = "ok"
        # fast connect: a start saves the SoftAP (fc_record); a boot with one restores it (ROOT_UP restored), one
        # without comes up with no SoftAP (AT+WSIO? role none, ap up 0) - `fc clear` / AT+WFASTCONN=2 drops it
        self.fc_record = True
        self.restored = False
        self.softap_fail = 0         # the next n AT+WSOFTAP=<...> answer ERROR (tests)
        self.start_urc = True        # a start's ROOT_UP before its OK (False: a console that shows none, tests)
        self.boot_delay = (1.0, 1.0)     # reboot(): +BOOT after the first, the restore's ROOT_UP after the second
        self.cfg = {}
        self.cfg_meta = {}
        try:
            with open(KEYS_JSON, "r", encoding="utf-8") as f:
                for k in json.load(f)["keys"]:
                    # the root lists and sets its own keys only (scope root / both); a node's: +WSIOCFG:3 ERROR
                    if k.get("source") == "wsio_cfg":
                        self.cfg_meta[k["key"]] = k
                        self.cfg[k["key"]] = k["default"]
        except (OSError, ValueError, KeyError):
            self.cfg = {"heartbeat_s": 600, "oui": "00:00:00"}
        self.node_keys = {k for k, m in self.cfg_meta.items() if m.get("scope") == "node"}
        for k in self.node_keys:
            self.cfg.pop(k, None)
        # the root AP (atcmd_wifi.c): what AT+WSOFTAP started, and the run-time settings a start resets
        self.wifi = {"bw": 4, "freq": 918.0, "ssid": "wsio_tree", "security": "wpa3-sae", "country": "US",
                     "maxsta": 210, "maxsta_sys": 210, "txp": ("auto", 30), "idle": (300, 3)}
        self.wifi_start_defaults()
        self.wifi_log = []           # every Wi-Fi set command taken, in order (tests)
        self.t0 = time.time()
        self.sent = {}
        self.lock = threading.Lock()
        # the SDK node info's identity per node: boots, when it booted, the PMC boot reason
        self.ident = {n[0]: {"boots": 3, "t_boot": self.t0 - 600, "rst": 0x01} for n in self.topo}
        self.info_delay = (0.1, 0.3)     # a node's answer after the OK
        # one tree request at a time, on purpose stricter than the firmware: AT+WSIOTREE? / ="<mac>" /
        # AT+CANOPYNCTRL / AT+CANOPYPARENT / AT+WSIOPING while one is out answer +<CMD>:2 ERROR (the command's own
        # name, atcmd_core.c atcmd_transmit_return()), so a host that overlaps them shows up; busy_seen counts them
        # (tests). The firmware's :2 is busy only for the all-node query AT+WSIOTREE (an earlier request posted to
        # the tree task not taken yet) and AT+WSIOPING (an echo still running); its table read AT+WSIOTREE? is never
        # busy, and for a node request :2 means not sent (no route and no relay to flood it to, the flood budget
        # spent, no TX buffer, no memory), with no check for an earlier request still out
        self.tree_out = 0
        self._out_lock = threading.Lock()    # tree_out: taken on the command path, released by the answer threads
        self.busy_seen = 0
        # nodes (STA MACs) that answer a parent control with result 2 "unknown parent": a node firmware without the
        # directed probe (tests; a node with it - every other one - takes a parent it has not heard and probes it)
        self.no_probe = set()
        self.ping_gap = 1.0              # AT+WSIOPING: one echo a second
        # AT+WSIOFWUP (atcmd_wsio_fwup.c): the root's own new image, its chunks `sendp 65534 all <hex>` (--console)
        self.fw_max = 0x1E0000
        self.fw_flash = bytearray()
        self.fw = None                   # the session: state, size, written, crc, found, check, err
        self.fw_run_crc = 0x0BADC0DE     # the running image's (its FW info)
        self.fw_boots = 0
        self.fw_paced = True             # <paced> 1 (a root from 11-12 on); False: an older root (no field)
        # built with the Canopy module: +WSIONODE 23 fields, AT+CANOPYNCTRL / AT+CANOPYPARENT; False (--no-canopy,
        # tests): the tree's 13 fields, a bare ERROR to AT+CANOPY*
        self.canopy = True
        # AT+WSIOBC (atcmd_wsio_tx.c _atcmd_wsio_bc_set()): its id from the counter AT+WSIOSEND's share
        # (_atcmd_wsio_next_id()); tests: wsiobc False an older root (a bare ERROR), bc_done the BC_DONE status the
        # root prints (2 the last copy went, 3 one did not, None none), bc_done_first: before its OK (one copy:
        # the callback runs in nrc_wsio_send_rbc() itself); bc_log every broadcast taken (proto, payload, copies)
        self.tx_id = 0
        self.wsiobc = True
        self.bc_done = 2
        self.bc_done_first = False
        self.bc_log = []
        # AT+WSIOCFG="save" / "load" / "reset": the root keys saved; a node's keys saved on this module (counted by
        # reset); AT+WSIO="CSA" taken (count, channel) and the channel -> (MHz, bw) the switch lands on (tests)
        self.cfg_saved = {}
        self.node_saved = 0
        self.csa_log = []
        self.csa_freq = {}
        self.stat_t0 = time.time()
        for st in self.ident.values():
            st.update(caps=NODE_CAPS, pin=0, pin_bssid=ZERO_MAC)

    # -- AT+WSIOFWUP ---------------------------------------------------------------------------------------------------
    def fwup_status(self):
        f = self.fw
        tail = ",1" if self.fw_paced else ""
        if f is None:
            return '+WSIOFWUP:0,0,0,"00000000","00000000",0,0,%d,"%08X"%s' % (self.fw_max, self.fw_run_crc, tail)
        return '+WSIOFWUP:%d,%d,%d,"%08X","%08X",%d,%d,%d,"%08X"%s' % (
            f["state"], f["size"], f["written"], f["crc"], f["found"], f["check"], f["err"], self.fw_max,
            self.fw_run_crc, tail)

    def fwup_at(self, c):
        if c.upper() == "AT+WSIOFWUP?":
            return [self.fwup_status()], "OK"
        args = [a.strip().strip('"').upper() for a in c.split("=", 1)[1].split(",")] if "=" in c else []
        f = self.fw
        op = args[0] if args else ""
        if op == "BEGIN" and len(args) == 3:
            size, crc = int(args[1]), int(args[2], 16)
            if size < 65536 or size > self.fw_max or (f and f["state"] == 4):
                return [], "ERROR"
            self.fw = {"state": 1, "size": size, "written": 0, "crc": crc, "found": 0, "check": 0, "err": 0}
            self.fw_flash = bytearray(b"\xff" * size)
            return [], "OK"
        if op == "VERIFY" and f and f["state"] != 4 and f["written"] == f["size"]:
            img = bytes(self.fw_flash[:f["size"]])
            f["found"] = zlib.crc32(img) & 0xFFFFFFFF
            f["check"] = 1 | (2 if b"HSPI_OPEN:" in img else 0) | (4 if b"AT+WSIOFWUP=" in img else 0)
            f["state"], f["err"] = (2, 0) if f["found"] == f["crc"] else (3, 5)
            return [self.fwup_status()], "OK" if f["state"] == 2 else "ERROR"
        if op == "APPLY" and f and f["state"] == 2 and ((f["check"] & 6) == 6 or args[1:] == ["1"]):
            f["state"] = 4

            def install():               # the reboot 0.5 s after the OK, the boot loader's copy
                time.sleep(0.5)
                self.fw_run_crc, self.fw, self.fw_boots = f["crc"], None, self.fw_boots + 1
                self.reboot()
            threading.Thread(target=install, daemon=True).start()
            return [], "OK"
        if op == "ABORT" and not (f and f["state"] == 4):
            self.fw = None
            return [], "OK"
        if f:
            f["err"] = 1
        return [], "ERROR"

    def fwup_chunk(self, payload):
        """a chunk (protocol 0xFFFE) -> True (send done) / False (SEND_ERROR)"""
        f = self.fw
        if f is None or f["state"] != 1 or len(payload) <= 4:
            return False
        off, data = struct.unpack(">I", payload[:4])[0], payload[4:]
        if off > f["size"] or len(data) > f["size"] - off:
            f["err"] = 3
            return False
        if off != f["written"]:
            if off + len(data) <= f["written"] and bytes(self.fw_flash[off:off + len(data)]) == data:
                return True
            f["err"] = 2
            return False
        self.fw_flash[off:off + len(data)] = data
        f["written"] += len(data)
        return True

    def wifi_start_defaults(self):
        """What a SoftAP start (and a fast connect restore) sets (docs/atcmd_wsio.md, atcmd_wsio.c
        _atcmd_wsio_root_rate() / _atcmd_wsio_root_setup()): the build's auth control on, the many-station profile's
        rate control off at the fixed unicast MCS 0 (ATCMD_WSIO_MCS, atcmd_wsio_i.h), one group frame to the
        children (AT+WSIOBCMC 0). The group MCS (AT+WBCMCMCS) is not touched."""
        self.wifi.update(auth=(1, 100, 8, 12, 1), rc=False, mcs=0, rekey=86400,
                         # the presp_always key's (on by default): ALWAYS, rate 20/s, SSID filter
                         presp=[1 if (getattr(self, "cfg", {}) or {}).get("presp_always", True) else 0, 1, 0, 2, 0,
                                20, 1])
        if hasattr(self, "wsio_vals"):
            self.wsio_vals["WSIOBCMC"] = 0

    def wifi_cmd(self, c, u):
        """The root AP's queries and sets -> (lines, final), or None when `c` is not one of them."""
        w = self.wifi
        if u == "AT+WSOFTAP?":
            return (['+WSOFTAP:%d,%.1f,"%s","%s",""' % (w["bw"], w["freq"], w["ssid"], w["security"])]
                    if self.ap_up else []), "OK"
        if u == "AT+WCOUNTRY?":
            return ['+WCOUNTRY:"%s"' % w["country"]], "OK"
        if u == "AT+WMAXSTA?":
            return ["+WMAXSTA:%d" % w["maxsta"]], "OK"
        if u == "AT+WAUTHCTRL?":
            a = w["auth"] if w["auth"][0] else (0, 0, 0, 0, 0)
            return ["+WAUTHCTRL:%d,%d,%d,%d,%d" % a], "OK"
        if u == "AT+WRATECTRL?":
            return ["+WRATECTRL:%d" % w["rc"]], "OK"
        if u == "AT+WMCS?":
            return ["+WMCS:%d,0,%d,0" % (w["mcs"], w["mcs"])], "OK"
        if u == "AT+WTXPOWER?":
            return ['+WTXPOWER:%d,0,"%s",%d' % (w["txp"][1], w["txp"][0], w["txp"][1])], "OK"
        if u == "AT+WBSSMAXIDLE?":
            return ["+WBSSMAXIDLE:%d,%d" % w["idle"]], "OK"
        # the running SoftAP's probe response policy / GTK rekey period (atcmd_wifi.c): not saved, a start resets them
        if u == "AT+WPRESP?":
            return ["+WPRESP:%d,%d,%d,%d,%d,%d,%d" % tuple(w["presp"])], "OK"
        m = re.match(r"^AT\+WPRESP=(\d+)(?:,(\d+),(\d+))?$", u)
        if m:
            mode = int(m.group(1))
            if mode > 2 or (m.group(2) is not None and (int(m.group(2)) > 255 or int(m.group(3)) > 65535)):
                return at_fail("WPRESP", AT_INVAL)
            w["presp"][0] = mode
            if m.group(2) is not None:
                w["presp"][1], w["presp"][2] = int(m.group(2)), int(m.group(3))
            self.wifi_log.append(c)
            return [], "OK"
        if u == "AT+WGRPREKEY?":
            return (["+WGRPREKEY:%d" % w["rekey"]], "OK") if self.ap_up else at_fail("WGRPREKEY", 2)
        m = re.match(r"^AT\+WGRPREKEY=(\d+)$", u)
        if m:
            v = int(m.group(1))
            if (v and v < 60) or v > 0xFFFFFFFF:
                return at_fail("WGRPREKEY", AT_INVAL)
            if not self.ap_up:
                return at_fail("WGRPREKEY", 2)
            w["rekey"] = v or 86400
            self.wifi_log.append(c)
            return [], "OK"
        # the root's stations as AT+WSTAINFO prints them (INCLUDE_STA_SIG_INFO: rssi, snr, tx / rx MCS)
        if u in ("AT+WSTAINFO?", "AT+WSTAINFO"):
            if not self.ap_up:
                return at_fail("WSTAINFO", 2)
            out = []
            for i, n in enumerate(x for x in self.topo if x[1] == 1):
                out.append('+WSTAINFO:%d,"%s",%d,%d,%d,%d' % (i + 1, n[0].lower(), self.rng.randint(-80, -40),
                                                              self.rng.randint(5, 35), w["mcs"], self.rng.randint(0, 7)))
            return out, "OK"
        m = re.match(r'^AT\+WCOUNTRY="([A-Z0-9]{2})"$', u)
        if m:
            w["country"] = m.group(1)
            self.wifi_log.append(c)
            return [], "OK"
        m = re.match(r"^AT\+WMAXSTA=(\d+)$", u)
        if m:
            n = int(m.group(1))
            if not 1 <= n <= w["maxsta_sys"]:
                return [], "ERROR"
            w["maxsta"] = n
            self.wifi_log.append(c)
            return [], "OK"
        m = re.match(r"^AT\+WAUTHCTRL=(\d+)(?:,(\d+),(\d+)(?:,(\d+))?)?$", u)
        if m:
            if m.group(2) is None:
                if m.group(1) != "0":
                    return [], "ERROR"
                w["auth"] = (0, 0, 0, 0, 0)
            else:
                slot, lo, hi, sc = int(m.group(1)), int(m.group(2)), int(m.group(3)), int(m.group(4) or 1)
                if not (0 < slot <= 127 and 0 < lo <= 127 and lo <= hi <= 255 and sc in (1, 10)):
                    return [], "ERROR"
                w["auth"] = (1, slot, lo, hi, sc)
            self.wifi_log.append(c)
            return [], "OK"
        m = re.match(r"^AT\+WRATECTRL=([01])$", u)
        if m:
            w["rc"] = m.group(1) == "1"
            self.wifi_log.append(c)
            return [], "OK"
        m = re.match(r"^AT\+WMCS=(\d+)$", u)
        if m:
            n = int(m.group(1))
            if w["rc"] or n not in (0, 1, 2, 3, 4, 5, 6, 7, 10):
                return [], "ERROR"
            w["mcs"] = n
            self.wifi_log.append(c)
            return [], "OK"
        m = re.match(r'^AT\+WTXPOWER=(\d+)(?:,"(AUTO|FIXED|LIMIT)")?$', u)
        if m:
            p, typ = int(m.group(1)), (m.group(2) or "").lower()
            if typ == "auto" or (not typ and p == 0):
                w["txp"] = ("auto", 30)
            elif 1 <= p <= 30:
                w["txp"] = (typ or "fixed", p)
            else:
                return [], "ERROR"
            self.wifi_log.append(c)
            return [], "OK"
        m = re.match(r"^AT\+WBSSMAXIDLE=(\d+)(?:,(\d+))?$", u)
        if m:
            p, r = int(m.group(1)), m.group(2)
            if p > 65535 or (r is not None and not 1 <= int(r) <= 100):
                return [], "ERROR"
            w["idle"] = (p, int(r) if r is not None else (1 if not p else w["idle"][1]))
            self.wifi_log.append(c)
            return [], "OK"
        return None

    def fmt(self, k, v):
        if isinstance(v, bool):
            return "1" if v else "0"
        return '"%s"' % v if isinstance(v, str) else str(v)

    def handle(self, cmd):
        """-> (lines, final) ; final None: no OK (ATZ)"""
        c = cmd.strip()
        u = c.upper()
        if u == "AT":
            return [], "OK"
        if u.startswith("AT+WSIOFWUP"):
            return self.fwup_at(c)
        if u == "AT+VER?":
            return ['+VER:"1.3.7-rc1.c72","1.0.0" (fake, boot %d)' % self.fw_boots], "OK"
        if u == "AT+WSIORXMODE=1" or u == "AT+WSIORXMODE=0":
            self.hexmode = u.endswith("1")
            return [], "OK"
        if u == "AT+WSIO?":
            return ["+WSIO:1,%d,%d,0,%d,%d" % (1 if self.ap_up else 0, self.ap_up, self.restored and self.ap_up,
                                               sum(1 for n in self.topo if n[1] == 1) if self.ap_up else 0)], "OK"
        if u == "AT+WSIOTREE?":
            if not self.ap_up:
                return at_fail("WSIOTREE", AT_FAIL)
            if self.tree_out:
                self.busy_seen += 1
                return ["+WSIOTREE:2"], "ERROR"
            return ['+WSIOTREE:"%s",%d,"%s",%d,%d,%d' % (n[0], n[1], n[2], self.rng.randint(100, 9000),
                                                         self.rng.randint(-70, -30), 2 if n[3] else 0) for n in self.topo], "OK"
        if u.startswith("AT+CANOPY") and not self.canopy:
            return [], "ERROR"           # a root without the module: an unknown command (no +<CMD>:<code> line)
        # the tree requests (atcmd_canopy.c, atcmd_wsio_tree.c): the arguments checked first (+<CMD>:1), then the
        # root running (+<CMD>:3), then the one tree request at a time (+<CMD>:2, this fake root's rule, above)
        if u.startswith("AT+CANOPYPARENT="):
            a = parent_args(u[len("AT+CANOPYPARENT="):])
            if a is None:
                return at_fail("CANOPYPARENT", AT_INVAL)
            if not self.ap_up:
                return at_fail("CANOPYPARENT", AT_FAIL)
            if self.tree_out:
                self.busy_seen += 1
                return at_fail("CANOPYPARENT", AT_BUSY)
            self._tree_take()
            threading.Thread(target=self.parent_answer, args=a, daemon=True).start()
            return [], "OK"
        if u.startswith("AT+CANOPYNCTRL=") or (u.startswith("AT+WSIOTREE=") and u != "AT+WSIOTREE=?"):
            name = "CANOPYNCTRL" if u.startswith("AT+CANOPYNCTRL=") else "WSIOTREE"
            rest = u.split("=", 1)[1]
            if name == "WSIOTREE":
                m = MAC_ARG_RE.match(rest.strip()) if "," not in rest else None
                a = (m.group(1), 0, 0) if m else None
            else:
                a = nctrl_args(rest)
            if a is None:
                return at_fail(name, AT_INVAL)
            if not self.ap_up:
                return at_fail(name, AT_FAIL)
            if self.tree_out:
                self.busy_seen += 1
                return at_fail(name, AT_BUSY)
            self._tree_take()
            threading.Thread(target=self.node_answer, args=a, daemon=True).start()
            return [], "OK"
        m = re.match(r'^AT\+WSIOPING="?([0-9A-F:]{17})"?(?:,(\d+))?(?:,(\d+))?$', u)
        if m:
            count = int(m.group(2) or 5)
            if not self.ap_up or not 1 <= count <= 1000:
                return [], "ERROR"
            if self.tree_out:
                self.busy_seen += 1
                return ["+WSIOPING:2"], "ERROR"
            self._tree_take()
            threading.Thread(target=self.ping_answer, args=(m.group(1), count), daemon=True).start()
            return [], "OK"
        if u == "AT+WSIOSTAT?":
            st = self.wsio_stat()
            return ['+WSIOSTAT:"AT",%d,%d,%d,%d,0' % st["at"], '+WSIOSTAT:"TXRES",%d,%d,%d,%d' % st["txres"],
                    '+WSIOSTAT:"L2",%d,%d,%d,%d,%d,%d,%d,%d,%d' % st["l2"], '+WSIOSTAT:"SYS",%d,%d,%d' % st["sys"]], "OK"
        if u == "AT+WSIOSTAT=0":
            self.stat_t0 = time.time()
            return [], "OK"
        # AT+WSIOCFG="save" | "load" | "reset" (atcmd_wsio_cfg.c _atcmd_wsio_cfg_op()): +WSIOCFG:"<op>",<keys>
        m = re.match(r'^AT\+WSIOCFG="(save|load|reset)"$', c)
        if m:
            op = m.group(1)
            if op == "save":
                self.cfg_saved = dict(self.cfg)
                n = len(self.cfg)
            elif op == "load":
                n = len(self.cfg_saved)
                self.cfg.update(self.cfg_saved)
            else:
                n = len(self.cfg_saved) + self.node_saved
                self.cfg_saved, self.node_saved = {}, 0
                for k in self.cfg:
                    self.cfg[k] = self.cfg_meta.get(k, {}).get("default", self.cfg[k])
            self.wifi_log.append(c)
            return ['+WSIOCFG:"%s",%d' % (op, n)], "OK"
        # AT+WSIO="CSA",<count>,<non-S1G channel> (atcmd_wsio.c _atcmd_wsio_csa()): the move after count beacons
        m = re.match(r'^AT\+WSIO="?CSA"?(?:,(\d+),(\d+))?$', u)
        if m:
            if m.group(1) is None:
                return [], "OK"
            count, ch = int(m.group(1)), int(m.group(2))
            if not (1 <= count <= 255 and 1 <= ch <= 255):
                return [], "ERROR"
            if not self.ap_up:
                return at_fail("WSIO", 2)
            self.csa_log.append((count, ch))
            self.wifi_log.append(c)
            freq = self.csa_freq.get(ch)
            if freq is None:
                from ..rootap import country_channels
                hit = [x for x in country_channels(self.wifi["country"]) or [] if x.get("csa") == ch]
                freq = (hit[0]["mhz"], hit[0]["bw"]) if hit else None
            if freq is not None:
                self.wifi.update(freq=freq[0], bw=freq[1])
            return [], "OK"
        if u == "AT+WSIOCFG?":
            return ['+WSIOCFG:"%s",%s,%d' % (k, self.fmt(k, v), 1 if self.cfg_meta.get(k, {}).get("live") else 0)
                    for k, v in self.cfg.items()], "OK"
        m = re.match(r'^AT\+WSIOCFG="(\w+)"(?:,"?([^"]*)"?)?$', c)
        if m:
            k, v = m.group(1), m.group(2)
            if k in self.node_keys:
                return ["+WSIOCFG:3"], "ERROR"
            if k not in self.cfg:
                return ["+WSIOCFG:1"], "ERROR"
            if v is None:
                return ['+WSIOCFG:"%s",%s' % (k, self.fmt(k, self.cfg[k]))], "OK"
            meta = self.cfg_meta.get(k, {})
            try:
                if meta.get("type") == "oui":
                    if not re.match(r"^[0-9a-fA-F]{2}:?[0-9a-fA-F]{2}:?[0-9a-fA-F]{2}$", v):
                        raise ValueError
                    nv = v.lower()
                elif meta.get("type") == "bool":
                    nv = {"on": True, "off": False, "1": True, "0": False}[v]
                else:
                    nv = int(v, 0)
                    lo, hi = (meta.get("range") or [None, None])
                    if (lo is not None and nv < lo) or (hi is not None and nv > hi):
                        raise ValueError
                    if meta.get("enum") and nv not in [e[0] for e in meta["enum"]]:
                        return ["+WSIOCFG:1"], "ERROR"          # bcn_mcs_root 8 / 9: ERROR +WSIOCFG:1
            except (ValueError, KeyError):
                return [], "ERROR"
            self.cfg[k] = nv
            return [], "OK"
        if u.startswith("AT+WFASTCONN") and self.fast_reply == "none":
            return [], None
        if u.startswith("AT+WFASTCONN") and self.fast_reply == "error":
            return [], "ERROR"
        if u == "AT+WFASTCONN?":
            on, rest = 1 if self.fast == 1 else 0, 1 if self.restored else 0
            return ["+WFASTCONN:%d,%d" % (on, rest)], "OK"
        m = re.match(r"^AT\+WFASTCONN=([012])$", u)
        if m and self.fast_reply == "notsupp":
            return ["fast connect: not in this build (fast connect library and "
                    "CONFIG_NVS_FLASH)"], "ERROR"
        if m:
            self.fast = int(m.group(1)) if m.group(1) != "2" else self.fast
            if m.group(1) != "1":
                self.fc_record = False            # 0: off and erased, 2: erased
            return [], "OK"
        wf = self.wifi_cmd(c, u)
        if wf is not None:
            return wf
        if u == "AT+WSIO=1" or u == "AT+WSIO=0":
            return [], "OK"
        if u == "AT+WSOFTAP=0":
            self.ap_up = False
            return [], "OK"
        if u.startswith("AT+WSOFTAP="):
            m = re.match(r'^AT\+WSOFTAP=([\d.]+)(?:@([124]))?,"([^"]*)"(?:,"([^"]*)"(?:,"([^"]*)")?)?$', c, re.I)
            if not m:
                return [], "ERROR"
            if self.softap_fail:
                self.softap_fail -= 1
                return [], "ERROR"
            sec = (m.group(4) or "open").lower()
            sec = {"wpa2": "wpa2-psk", "psk": "wpa2-psk", "sae": "wpa3-sae"}.get(sec, sec)
            if sec not in ("open", "wpa2-psk", "wpa3-sae") or (sec != "open" and not 8 <= len(m.group(5) or "") <= 64):
                return [], "ERROR"
            self.wifi.update(freq=float(m.group(1)), bw=int(m.group(2) or self.wifi["bw"]), ssid=m.group(3),
                             security=sec)
            self.wifi_start_defaults()
            self.wifi_log.append(c)
            self.ap_up, self.restored = True, False
            if self.fast == 1:
                self.fc_record = True
            return (['+WSIOEVENT:"ROOT_UP","%s",0,1' % self.root_mac] if self.start_urc else []), "OK"
        m = re.match(r"^AT\+WDEAUTH=\"?([0-9A-F:]{17})\"?$", u)
        if m:
            return ['+WEVENT:"STA_DISCONNECT","%s"' % m.group(1)], "OK"
        m = re.match(r"^AT\+(WSIOBCMC|WBCMCMCS|WBCMCBUF|WSIOPROTO|WSIOTXRES)(\?|=(-?\w+))$", u)
        if m:
            if m.group(2) == "?":
                extra = ",0" if m.group(1) == "WBCMCMCS" else ""
                return ["+%s:%d%s" % (m.group(1), self.wsio_vals[m.group(1)], extra)], "OK"
            try:
                v = int(m.group(3), 0)
            except ValueError:
                return at_fail(m.group(1), AT_INVAL)
            # atcmd_wifi.c _atcmd_wifi_bcmc_mcs_set(): -1, 0..7, 10; the on / off ones 0 or 1
            if (m.group(1) == "WBCMCMCS" and v not in (-1, 0, 1, 2, 3, 4, 5, 6, 7, 10)) or \
                    (m.group(1) in ("WSIOBCMC", "WBCMCBUF") and v not in (0, 1)):
                return at_fail(m.group(1), AT_INVAL)
            self.wsio_vals[m.group(1)] = v
            self.wifi_log.append(c)
            return [], "OK"
        if u.startswith("AT+WSIOBC=") and self.wsiobc:
            return self.bc_at(c)
        m = re.match(r'^AT\+WSIOSEND(P?)=(?:(\w+),)?"([0-9A-Fa-f:]{17})",(\d+)(?:,"([0-9A-Fa-f]*)")?$', c)
        if m and self.net is not None:
            proto = int(m.group(2), 0) if m.group(1) else None
            mac, n = m.group(3).upper(), int(m.group(4))
            if m.group(5) is not None:                       # inline (<= 40 bytes)
                if len(m.group(5)) != 2 * n or n > 40:
                    return [], "ERROR"
                self.to_net(proto, mac, bytes.fromhex(m.group(5)))
                return [], "OK"
            if not 1 <= n <= 1495:
                return [], "ERROR"
            self.data_wait = (proto, mac, n)                 # data mode: OK, then the bytes
            return [], "OK"
        if u == "ATZ":
            threading.Thread(target=self.reboot, daemon=True).start()
            return [], None
        return [], "ERROR"

    def wsio_stat(self):
        """AT+WSIOSTAT?'s counters, made up from the time since the boot / the last clear (the heap: a 200-station
        root's ~40 KB free, ~25 KB at the least)."""
        t = int(time.time() - self.stat_t0)
        n = sum(1 for x in self.topo if x[1] == 1) if self.ap_up else 0
        return {"at": (t // 2, 0, t, 0), "txres": (t // 2, 0, 0, 0),
                "l2": (t, 0, t * 3, 0, t * 2, t, 0, 0, 0), "sys": (n, 40960 - (t % 512), 25600)}

    def bc_at(self, c):
        """AT+WSIOBC=<proto>,"<hex>"[,<copies>] as _atcmd_wsio_bc_set() checks it: proto decimal or 0x.. (not 0, 1, 3,
        4), 1..40 bytes of hex, copies 1..4 (+WSIOBC:1 ERROR), the root running (+WSIOBC:3 ERROR) -> +WSIOBC:<id> OK,
        then +WSIOEVENT:"BC_DONE",<id>,<status> (bc_done) once the copies are out (bc_deliver() hands the payload to
        the tree first)."""
        m = re.match(r'^AT\+WSIOBC=(\w+),"([0-9A-Fa-f]*)"(?:,(\d+))?$', c, re.I)
        try:
            proto = int(m.group(1), 0) if m else -1
        except ValueError:
            proto = -1
        if not m or not 2 <= proto <= 0xFFFF or proto in (3, 4) or len(m.group(2)) % 2 or \
                not 1 <= len(m.group(2)) // 2 <= 40 or (m.group(3) is not None and not 1 <= int(m.group(3)) <= 4):
            return at_fail("WSIOBC", AT_INVAL)
        if not self.ap_up:
            return at_fail("WSIOBC", AT_FAIL)
        data, copies = bytes.fromhex(m.group(2)), int(m.group(3)) if m.group(3) else 2
        with self.lock:
            self.tx_id = (self.tx_id % 0xFFFF) + 1
            bid = self.tx_id
            self.bc_log.append((proto, data, copies))
        self.bc_deliver(proto, data)
        done = None if self.bc_done is None else '+WSIOEVENT:"BC_DONE",%d,%d' % (bid, self.bc_done)
        if done and self.bc_done_first:
            return [done, "+WSIOBC:%d" % bid], "OK"

        def later():
            time.sleep(0.01 * copies)               # the copies 1..30 ms apart
            self.out(done)
        if done:
            threading.Thread(target=later, daemon=True).start()
        return ["+WSIOBC:%d" % bid], "OK"

    def bc_deliver(self, proto, data):
        """A broadcast's payload to the nodes behind this root: the FOTA net's (--fota) as a group frame; a subclass
        with a tree (canopy/sources/atsim.py) hands the app CTRL to its nodes."""
        if self.net is not None:
            self.to_net(None if proto == 0x0100 else proto, "FF:FF:FF:FF:FF:FF", data)

    def reboot(self, reason="0x1"):
        """A reset (ATZ, a power return): +BOOT, then the SoftAP back from the fast connect record (ROOT_UP
        restored) - or, with no record, no SoftAP at all (the root waits for a host's AT+WSOFTAP)."""
        self.ap_up, self.restored = False, False
        time.sleep(self.boot_delay[0])
        self.hexmode = False
        # the modem-global settings as a boot has them: one unicast copy per station (the driver's), the robust
        # group MCS
        self.wsio_vals.update(WSIOBCMC=1, WBCMCMCS=-1, WBCMCBUF=1)
        self.out("+BOOT:%s" % reason)
        if not (self.fast == 1 and self.fc_record):
            return
        time.sleep(self.boot_delay[1])
        self.wifi_start_defaults()           # the restore: _atcmd_wsio_root_setup() as a start
        self.ap_up, self.restored = True, True
        self.out('+WSIOEVENT:"ROOT_UP","%s",1,1' % self.root_mac)

    def _tree_take(self):
        with self._out_lock:
            self.tree_out += 1

    def _tree_done(self):
        with self._out_lock:
            self.tree_out -= 1

    def node_path(self, node):
        """+WSIONODE <path> of a node (its topology entry): the AID path ("1", "1.<n>" here)."""
        return "1" if node[1] == 1 else "1.%d" % (self.topo.index(node) + 1)

    def node_fw(self, sta):
        return self.net.nodes[sta].fw if self.net is not None and sta in self.net.nodes else "a1b2c3d-fake"

    def ping_answer(self, sta, count):
        """AT+WSIOPING: an echo reply a ping_gap (a known node only), then PING_DONE."""
        try:
            rtts = []
            known = any(x[0] == sta for x in self.topo)
            for i in range(count):
                time.sleep(self.ping_gap)
                if known:
                    rtt = self.rng.randint(8, 40)
                    rtts.append(rtt)
                    self.out('+WSIOPING:"%s",%d,%d' % (sta, i, rtt))
            avg = int(sum(rtts) / len(rtts)) if rtts else 0
            self._tree_done()                # the request is over before its last line goes out
            self.out('+WSIOEVENT:"PING_DONE","%s",%d,%d,%d,%d' % (sta, count, len(rtts), avg, max(rtts or [0])))
        except Exception:  # noqa: BLE001
            self._tree_done()

    def node_answer(self, sta, op, arg):
        """The request is over once the node answered (or did not): released before the answer goes out."""
        n = [x for x in self.topo if x[0] == sta]
        time.sleep(self.rng.uniform(*self.info_delay))
        self._tree_done()
        if n:
            self._node_answer(sta, op, arg)

    def parent_answer(self, sta, bssid, mode):
        """AT+CANOPYPARENT's node answer: its +WSIONODE with ctrl op 4 (taken), its pin state after it (a pin: pinned
        to that BSSID; unpin: none; once: a once pending, a pin kept); a node in no_probe: result 2 (unknown parent),
        its state unchanged."""
        time.sleep(self.rng.uniform(*self.info_delay))
        self._tree_done()
        if sta not in self.ident:
            return
        st = self.ident[sta]
        if sta in self.no_probe and mode != 2:
            self._node_answer(sta, 4, 0, res=2)
            return
        if mode == 1:
            st["pin"], st["pin_bssid"] = 1, bssid
        elif mode == 2:
            st["pin"], st["pin_bssid"] = 0, ZERO_MAC
        else:
            st["pin"] = (st["pin"] & 1) | 2
        self._node_answer(sta, 4, 0)

    def _node_answer(self, sta, op, arg, res=None):
        """The node's +WSIONODE (an unknown MAC: none, as a node that does not answer); a reboot (op 1, or a clean
        without the noreboot bit) bumps its boot count after the delay (arg s, 0: 1 s here); an MCS setting (op 3)
        is kept (as the node's NVS) and answered in <tx_mcs>, a fixed one is then its TX MCS. The tree's 13 fields,
        then - a root built with the Canopy module - its 10 (FOTA idle, the control's op / result, 255 none, the
        node's <caps>, <pin> and "<pin bssid>"); res: the control's result (None: 0, taken)."""
        n = [x for x in self.topo if x[0] == sta]
        sta, hop, parent, ap = n[0]
        st = self.ident[sta]
        if op == 3:
            st["mcs_cfg"] = arg
        cfg = st.get("mcs_cfg", 255)
        mcs = arg if op == 3 else (cfg if cfg != 255 else 7)
        line = '+WSIONODE:"%s",%d,"%s",%d,%d,%d,%d,%d,"%s",1,%d,%d,"%s"' % (
            sta, hop, parent, self.rng.randint(-75, -35), 2 if ap else 0, int(time.time() - st["t_boot"]), 41984, mcs,
            self.node_path(n[0]), st["boots"], st["rst"], self.node_fw(sta))
        if self.canopy:
            line += ',0,0,0,0,0,%d,%d,%d,%d,"%s"' % (op, (res or 0) if op else 255, st.get("caps", NODE_CAPS),
                                                      st.get("pin", 0), st.get("pin_bssid", ZERO_MAC))
        self.out(line)
        if op == 1 or (op == 2 and not arg & 1):
            def boot():
                time.sleep(arg or 1.0)
                st["boots"] += 1
                st["t_boot"] = time.time()
                st["rst"] = 0x10
            threading.Thread(target=boot, daemon=True).start()

    def to_net(self, proto, mac, data):
        dst = "all" if mac == "FF:FF:FF:FF:FF:FF" else mac
        if proto is None:
            self.net.cmd("sendhex %s %s" % (dst, data.hex()))
        else:
            self.net.cmd("sendp %d %s %s" % (proto, dst, data.hex()))

    def net_pump(self, emit):
        """The nodes' answers to the session, as they come (emit(tag, text) in wsio-console's form)."""
        while True:
            x = self.net.line(0.5)
            if x is None:
                continue
            if x[0] == "RXP" and not self.wsio_vals["WSIOPROTO"]:
                continue                                     # AT+WSIOPROTO not set: protocol 2 frames not taken in
            if x[0] == "EVT" and x[1].startswith("tx result") and not self.wsio_vals["WSIOTXRES"]:
                continue
            emit(*x)

    def traffic(self, frame_cb, sta_cb):
        """Node frames every ~1.5 s; a station event and a REBOOT now and then."""
        time.sleep(1.5)
        for n in self.topo:
            if n[1] == 1:
                sta_cb(n[0], True)
        i = 0
        while True:
            time.sleep(1.5)
            if not self.ap_up:
                continue
            n = self.topo[i % len(self.topo)]
            i += 1
            self.sent[n[0]] = self.sent.get(n[0], 0) + 1
            if i == 3:
                frame_cb(n[0], bytes([0x06, 0x01, 0, 0, 0, 4, 0x10]))            # REBOOT boot 4 reason 0x10
            elif i % 7 == 0:
                frame_cb(n[0], bytes([0x05, 0x81, 0, i & 0xFF, i & 1]))          # CTRL ACK
            else:
                fw = self.net.nodes[n[0]].fw.encode() if self.net is not None else b"a1b2c3d-fake"
                frame_cb(n[0], linkstat(n[0], n[1], n[2], self.rng.randint(-75, -35), int(time.time() - self.t0) + 600,
                                        self.sent[n[0]], i & 1, fw))
