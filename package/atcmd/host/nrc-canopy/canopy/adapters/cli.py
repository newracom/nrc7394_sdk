"""cli: a sample_wsio_tree root on its console UART (the sample image in the root role, NVS system_role softap).

The root's console has the generic WSIO primitives an ATCMD root gives Canopy, as console twins
(sdk/apps/sample_wsio_tree/wsio/multi_role_wsio_host.c, the `wsioh` command, and the console's own `wsio tree |
info | ping | cfg`, `canopy nctrl`). Canopy builds every frame itself - the application's CTRL, the Node FOTA's INFO / CHUNK /
END / APPLY, the reliable broadcast envelope - exactly as it does for an ATCMD root.

This adapter is at_uart with a translator in place of the AT parser: send() takes the AT commands Canopy's layers
send (the poller, the node info and control, a ping, the application frames, the FOTA chain through
fota_link.AtUartLink) and runs their console twins; the console's lines come back as the URCs an ATCMD root prints.
Everything above it is the AT adapters' code, unchanged. Settings are the console's `wsio cfg` (cfg_dialect "cli");
a line that is not an AT command (POST /api/console) runs as typed.

    AT                          wsioh stat
    AT+WSIORXMODE=1             wsioh on        (the host interface: no echo, "@W" lines, "@S" sends)
    AT+WSIO?                    wsioh stat      -> +WSIO:...
    AT+WSIOTREE?                wsio tree       -> +WSIOTREE:<mac>,<hop>,<parent>,<age ms>,<rssi>,<children>
    AT+WSIOTREE="<mac>"         wsio info <mac>                                -> +WSIONODE (from the info line)
    AT+CANOPYNCTRL="<mac>",op,a canopy nctrl <mac> reboot|clean|mcs            -> +WSIONODE (from the info line)
    AT+WSIOPING="<mac>",<n>     wsio ping <mac> <n>                            -> +WSIOEVENT:"PING_DONE"
    AT+WSIOSEND / AT+WSIOSENDP  "@S <seq> <proto> <mac|all> <crc32> <base64>"  -> +WSIOSEND[P]:<id> / SEND_DONE
    AT+WSIOPROTO / TXRES / BCMC wsioh proto / txres / bcmc
    AT+WBCMCMCS / AT+WBCMCBUF   wsioh bcmcmcs / bcbuf
    "@W rx", "@W txres"         -> +WSIORXD / +WSIORXP, +WSIOEVENT:"TX_RESULT"

Not on a sample root (CAPS, GAPS): root start / stop / restart, Root FOTA, the Root AP settings, the fast connect
setting, the parent control, the tree-wide broadcast (AT+WSIOBC).
"""
import base64
import re
import threading
import time
import zlib

from .at_common import AtAdapterBase
from .at_uart import AtUartAdapter
from .base import NotSupported, Result
from .wsio_app import MAC_RE, _name_index, norm, parse_at_urc
from ..protocol import (CLI_INFO_CTRL_RE, CLI_INFO_ID_RE, CLI_INFO_RE, CLI_INFO_CANOPY_RE, CLI_PROMPT_RE,
                        SDK_CTRL_CLEAN_F_NOREBOOT, SDK_CTRL_MCS, SDK_CTRL_OPS, SDK_CTRL_RES, SDK_FOTA_REASONS,
                        SDK_FOTA_RES, SDK_FOTA_STATES, SDK_MCS_FIXED, SDK_MCS_RC)

BCAST = "FF:FF:FF:FF:FF:FF"
PROTO_APP = 0x0100            # NRC_WSIO_PROTO_APP: +WSIORXD (the others +WSIORXP)
HOST_LINE_MAX = 2176          # multi_role_wsio_host.c HOST_LINE_MAX ("@W on <ver> <max>" says the root's)
CON_REPLY_S = 3.0
SEND_REPLY_S = 3.0            # an "@S" line's "@W ok|err <seq>": its decode and nrc_wsio_send(), not the air
PROBE_TRIES = 3
# a line the root could not read (characters lost on the console UART, which has no flow control: bench 11-23
# 4 of 300 chunk lines, "@W err <seq> decode") is sent again this many times; nothing of it went on air
LINE_RETRIES = 2
W_LINE_ERR_RE = re.compile(r"^@W err \S+ (decode|crc|format|long)\b")
# every "@W" line ends in " *<crc32>" (zlib CRC-32 of the text between "@W " and it; host interface version 2): the
# console's print buffer is shared, a line printed while another task prints can carry the other line's tail
W_CRC_RE = re.compile(r"^@W (.*) \*([0-9a-f]{8})$")
HOST_VER = 2
# a line from the host at least this often while attached (the root drops a silent host after 120 s,
# multi_role_wsio_host.c HOST_IDLE_MS): `wsioh stat` when nothing else went
KEEPALIVE_S = 30.0

# the console's end of a command (util_cmd.c cmd_process(), util_cmd_run_command())
END_OK = ("OK",)
END_ERR = ("ERROR:", "Unknown command:", "Usage:", "Unknown:", "Command too long", "cli busy")
W_RX_RE = re.compile(r"^@W rx (\d+) " + MAC_RE + r" (\d+) ([0-9A-Fa-f]*)\s*$")
W_TXRES_RE = re.compile(r"^@W txres " + MAC_RE + r" (\d+) (\d+)\s*$")
W_SEND_RE = re.compile(r"^@W (ok|err) (\d+|-) ?(.*)$")
W_STAT_RE = re.compile(r"^@W stat (\d+),(\d+),(\d+),(\d+),(\d+),(\d+)(?: host (\d))?")
W_KNOB_RE = re.compile(r"^@W (proto|txres|bcmc|bcbuf|bcmcmcs) (\S+)\s*$")
W_ON_RE = re.compile(r"^@W on (\d+) (\d+)")
W_ERR_RE = re.compile(r"^@W err (\S+)\s*$")
TREE_HDR_RE = re.compile(r"\[WSIO-TREE\] root " + MAC_RE + r", (\d+) node\(s\)")
# api_wsio_tree_root.c print_tree_line(): "<*| > <indent>[<path>] <mac> hop <h> parent root|<mac>|? (not reported)
# rssi <r> children <c> seen <s>s ago[ (dup)]" -> mac, hop, parent, rssi, children, seen, dup
TREE_ROW_CON_RE = re.compile(r"\[[0-9.]*\]\s+" + MAC_RE + r"\s+hop\s+(-?\d+)\s+parent\s+(root|" + MAC_RE[1:-1] +
                             r"|\? \(not reported\))\s+rssi\s+(-?\d+)\s+children\s+(\d+)\s+seen\s+(\d+)s ago"
                             r"( \(dup\))?")
TREE_OFF_RE = re.compile(r"\[WSIO-TREE\] (tree service off|not the root|query tx failed)")
ECHO_RE = re.compile(r"\[WSIO-TREE\] echo " + MAC_RE + r": (\d+) sent, (\d+) received, \d+% loss, rtt avg (\d+) ms "
                     r"max (\d+) ms")
# a tree request the console refused (api_wsio_tree_diag.c); "no route to <mac>, broadcast query" is not one
REFUSED_RE = re.compile(r"\[WSIO-TREE\] (busy|echo busy|info tx failed|not the root|a query is still)|"
                        r"\[CANOPY\] nctrl ")
BOOT_RE = re.compile(r"\[MR\] WSIO L2: starting as (\w+)")
ROLE_UP_RE = re.compile(r"\[MR\] (softap|station|relay) (up|FAILED)\s*$")
AT_SEND_RE = re.compile(r'^AT\+WSIOSEND(P)?=(?:(\w+),)?"?' + MAC_RE + r'"?,(\d+)(?:,"([0-9A-Fa-f]*)")?\s*$', re.I)
AT_NODE_RE = re.compile(r'^AT\+WSIOTREE="?' + MAC_RE + r'"?\s*$', re.I)
AT_NCTRL_RE = re.compile(r'^AT\+CANOPYNCTRL="?' + MAC_RE + r'"?,(\d+)(?:,(\d+))?\s*$', re.I)
AT_PING_RE = re.compile(r'^AT\+WSIOPING="?' + MAC_RE + r'"?(?:,(\d+))?\s*$', re.I)
AT_KNOB = {"AT+WSIOPROTO": "proto", "AT+WSIOTXRES": "txres", "AT+WSIOBCMC": "bcmc", "AT+WBCMCMCS": "bcmcmcs",
           "AT+WBCMCBUF": "bcbuf"}
AT_KNOB_URC = {"proto": "+WSIOPROTO:", "txres": "+WSIOTXRES:", "bcmc": "+WSIOBCMC:", "bcmcmcs": "+WBCMCMCS:",
               "bcbuf": "+WBCMCBUF:"}

# what a sample root's console has no twin for (GET /api/interfaces "gaps", POST /api/root/*, Settings, Root FOTA)
GAPS = {
    "root_control": "a sample root's console has no command that starts, stops or restarts its SoftAP: the root "
                    "role starts at boot from the node's NVS (system_role softap); a restart is its reset line or "
                    "a power cycle",
    "root_fwup": "Root FOTA is the ATCMD root's (AT+WSIOFWUP): re-flash a sample root by cable, or disconnect "
                 "Canopy first (its console port) and use the console's `canopy fota load` + `canopy fota apply self`",
    "root_ap": "a sample root's SoftAP is its build's (wifi_user_config.h) and its NVS: the console has no Wi-Fi / "
               "SoftAP commands to read or set here",
    "fast_connect": "fast connect is the sample's build setting (wifi_user_config.h NRC_WIFI_FAST_CONNECT, NVS "
                    "fast_connect): no console command for Canopy to read or set",
    "set_parent": "the parent control is the ATCMD root's (AT+CANOPYPARENT): the sample root's console has no twin",
    "send_broadcast": "the tree-wide broadcast of Control > Send is the ATCMD root's (AT+WSIOBC): the sample root's "
                      "host interface has no twin - send to each node (mode unicast)",
}
ROOT_GAPS = {"start": GAPS["root_control"], "stop": GAPS["root_control"], "restart": GAPS["root_control"]}


def _con(line):
    """A console line without the prompt the root printed in front of it (an asynchronous line after a command)."""
    return CLI_PROMPT_RE.sub("", line or "", count=1).strip()


def _console_unknown(lines, line):
    """The console's own answer to a command it has no handler for (system_console.c): "Unknown command: <cmd>", or
    "<sub> is not a sub-command of <cmd>" - for the first word of `line` (a `canopy ...` the root's build does not
    register: built without Canopy, or a firmware without that sub-command)."""
    word = (line or "").split()[0] if (line or "").split() else ""
    if not word:
        return False
    for ln in lines or []:
        s = _con(ln)
        if s == "Unknown command: %s" % word or s.endswith(" is not a sub-command of %s" % word):
            return True
    return False


def _is_end(line):
    s = _con(line)
    if s in END_OK:
        return "ok"
    if s.startswith(END_ERR) or " is not a sub-command of " in s:
        return "error"
    return None


def _q(s):
    """A +WSIONODE string field: quoted, as the ATCMD root prints it."""
    return '"%s"' % s.replace('"', '""')


def info_to_wsionode(line):
    """The console's `[WSIO-TREE] info <mac>: ...` line (api_wsio_tree_nid.c) -> the +WSIONODE line an ATCMD root
    prints for the same answer (docs/atcmd_wsio.md), None when not one. What the console line does not carry stays
    out: <caps> has the Canopy bit only (its FOTA and parent bits 0), no <pin>; a line without the identity part (an
    older node) ends at <ext> 0; a root without the Canopy module (its line ends at the firmware id) gives 13 fields,
    through "<fw>" - the tree's, as an ATCMD root without the module prints them (one with it: 23). The string
    fields are quoted as the ATCMD root's are (parse_wsionode() reads a 13-field line's id only when its last field
    is a whole quoted string)."""
    m = CLI_INFO_RE.search(line or "")
    if not m:
        return None
    mac, hop, path, parent, rssi, mcs, kids, up, heap, rest = m.groups()
    parent = parent if re.match(MAC_RE + "$", parent) else "00:00:00:00:00:00"
    f = [_q(mac.upper()), hop, _q(parent.upper()), rssi, kids, up, heap, mcs if mcs.isdigit() else "255", _q(path)]
    rest = rest or ""
    x = CLI_INFO_ID_RE.search(rest)
    if not x:
        return "+WSIONODE:" + ",".join(f + ["0"])
    rst = x.group(2)
    f += ["1", x.group(1), str(int(rst, 16) if rst.lower().startswith("0x") else int(rst)), _q(x.group(3))]
    if x.group(4) is None:
        # a root without the Canopy module: the line ends at the firmware id - so does the URC (no FOTA, control
        # or caps fields: unknown)
        return "+WSIONODE:" + ",".join(f)
    st = _name_index(SDK_FOTA_STATES, x.group(4))
    res = _name_index(SDK_FOTA_RES, x.group(7))
    reason = _name_index(SDK_FOTA_REASONS, x.group(8)) if x.group(8) not in (None, "-") else 0
    f += [str(st or 0), x.group(5), x.group(6), str(res or 0), str(reason or 0)]
    c = CLI_INFO_CTRL_RE.search(rest)
    op = res_c = 0
    if c:
        op = _name_index([SDK_CTRL_OPS.get(i, "") for i in range(max(SDK_CTRL_OPS) + 1)], c.group(1)) or 0
        if c.group(3) is not None:
            res_c = int(c.group(3))
        else:
            res_c = _name_index([SDK_CTRL_RES.get(i, "") for i in range(256)], c.group(2)) or 0
    f += [str(op), str(res_c)]
    cp = CLI_INFO_CANOPY_RE.search(rest)
    if cp:
        f.append(cp.group(1))
    return "+WSIONODE:" + ",".join(f)


def node_cmd(mac, op=0, arg=0):
    """The console twin of AT+WSIOTREE="<mac>" / AT+CANOPYNCTRL="<mac>",op[,arg]: `wsio info` (op 0) or `canopy nctrl` (1 reboot [delay s],
    2 clean [noreboot], 3 mcs <0..7|10|rc>); None for an op the console has none for."""
    mac = norm(mac)
    if not op:
        return "wsio info %s" % mac
    if op == 1:
        return "canopy nctrl %s reboot%s" % (mac, " %d" % arg if arg else "")
    if op == 2:
        return "canopy nctrl %s clean%s" % (mac, " noreboot" if arg & SDK_CTRL_CLEAN_F_NOREBOOT else "")
    if op == SDK_CTRL_MCS:
        return "canopy nctrl %s mcs %s" % (mac, "rc" if arg == SDK_MCS_RC else arg)
    return None


def _at_int(s):
    """An AT number as the ATCMD root reads it (atcmd_param.c atcmd_param_to_int16(): decimal, written as it prints
    it back - no sign, no leading zero), None when it is not one."""
    if s is None or not s.isdigit() or str(int(s)) != s:
        return None
    return int(s)


def at_node_twin(cmd):
    """AT+WSIOTREE="<mac>" / AT+CANOPYNCTRL="<mac>",<op>[,<arg>] -> (its console twin, None), (None, why) for an
    AT+CANOPYNCTRL the ATCMD root answers ERROR to, None when the line is neither. The root's checks
    (atcmd_canopy.c _atcmd_canopy_nctrl_set()): op 1..3, an arg 0..255 (to any op: op 1 the reboot's delay, op 2 its
    flags), op 3 with an arg and that one an MCS (0..7, 10, 255) - a twin of anything else would run something on the
    node that the ATCMD root refuses (op 3 without an arg: MCS 0)."""
    m = AT_NODE_RE.match(cmd)
    if m:
        return node_cmd(m.group(1)), None
    m = AT_NCTRL_RE.match(cmd)
    if not m:
        return None
    op, arg = _at_int(m.group(2)), _at_int(m.group(3)) if m.group(3) is not None else 0
    if op is None or not 1 <= op <= SDK_CTRL_MCS:
        return None, "op %s: not 1..3" % m.group(2)
    if arg is None or not 0 <= arg <= 255:
        return None, "arg %s: not 0..255" % m.group(3)
    if op == SDK_CTRL_MCS and (m.group(3) is None or arg not in SDK_MCS_FIXED + (SDK_MCS_RC,)):
        return None, "op 3 needs an MCS (0..7, 10, 255)"
    return node_cmd(m.group(1), op, arg), None


def send_line(seq, proto, mac, data):
    """The "@S" line of one frame: <crc32> (zlib, 8 hex digits) of "<seq> <proto> <dst> " and the payload - a
    character lost in the header is a CRC error at the root, not a frame to another protocol or node -, then the
    payload in base64."""
    dst = "all" if mac.upper() == BCAST else norm(mac)
    head = "%d %d %s" % (seq, proto, dst)
    crc = zlib.crc32(bytes(data), zlib.crc32((head + " ").encode("ascii"))) & 0xFFFFFFFF
    return "@S %s %08x %s" % (head, crc, base64.b64encode(bytes(data)).decode("ascii"))


def w_check(line):
    """A console line as the adapter takes it: "@W <text>" when it is a "@W" line whose CRC checks (the CRC field
    left out), "" for a "@W" line that does not check (mixed with another task's print, or from a root older than
    host interface version 2), the line itself for any other line."""
    if not line.startswith("@W"):
        return line
    m = W_CRC_RE.match(line)
    if not m or zlib.crc32(m.group(1).encode("ascii", "replace")) & 0xFFFFFFFF != int(m.group(2), 16):
        return ""
    return "@W " + m.group(1)


class CliAdapter(AtUartAdapter):
    name = "cli"
    title = "Sample root console (sample_wsio_tree, UART)"
    transport = "uart"
    dialect = "at"            # what Canopy's layers speak to it (translated here)
    cfg_dialect = "cli"       # its settings: `wsio cfg`
    console_dialect = "cli"   # what an operator types on its console (POST /api/console)
    CAPS = dict(AtAdapterBase.CAPS, root_fwup=False, root_control=False, set_parent=False,
                set_parent_pin=False, send_broadcast=False)
    GAPS = GAPS

    def __init__(self, canopy, cfg=None):
        super().__init__(canopy, cfg)
        self._seq = 0
        self._seq_lock = threading.Lock()
        self.host_on = False
        self.line_max = HOST_LINE_MAX
        self.root_mac = None
        self.line_retries = 0          # "@S" lines sent again after the root could not read them
        # "@W" lines dropped: CRC (mixed with another print), rx length; relinks (host interface found off)
        self.stats = {"line_retries": 0, "w_bad_crc": 0, "w_bad_len": 0, "relinks": 0, "keepalives": 0}
        self.old_host = False          # the root answered `wsioh on` as host interface version 1
        self._last_write = 0.0         # time.monotonic() of the last line to the root
        self._relinking = threading.Lock()
        self._keepalive = None

    # -- the console's lines -> Canopy ----------------------------------------------------------------
    def _line(self, line):
        """One console line: what it means as an ATCMD root's URC is handed in that way (the Log, the taps and the
        events see the URC), everything else as the root printed it."""
        if not line.strip():
            return
        s = _con(line)
        if self._last_cmd and s == self._last_cmd:
            return                        # the console's echo of our command (before `wsioh on`)
        if s.startswith("@W on 1 "):
            self.old_host = True          # a root image from before host interface version 2 (no CRC)
        w = w_check(s)
        if not w:
            self._count("w_bad_crc")
            self.c.ingest("[console] cli: a \"@W\" line that does not check dropped: %s" % s[:120], src=self,
                          tap=False)
            return
        if w is not s:
            s = line = w                  # a checked "@W" line, without its CRC field
            if s == "@W off" and self.host_on:
                # the root gave the host interface up by itself (its idle time-out): attach again
                self.host_on = False
                self._rearm_later("the root's host interface went off")
        m = W_RX_RE.match(s)
        if m:
            proto, mac, n, hexs = int(m.group(1)), m.group(2).upper(), int(m.group(3)), m.group(4).upper()
            if len(hexs) != 2 * n:
                self._count("w_bad_len")
                self.c.ingest("[console] cli: \"@W rx\" length %d with %d hex digits dropped" % (n, len(hexs)),
                              src=self, tap=False)
                return
            if proto == PROTO_APP:
                urc = '+WSIORXD:%d,"%s","%s"' % (n, mac, hexs)
            else:
                urc = '+WSIORXP:%d,%d,"%s","%s"' % (proto, n, mac, hexs)
            return self._urc(urc)
        m = W_TXRES_RE.match(s)
        if m:
            return self._urc('+WSIOEVENT:"TX_RESULT","%s",%s,%s' % (m.group(1).upper(), m.group(2), m.group(3)))
        self.c.ingest(line, src=self)
        if "] info " in s:
            urc = info_to_wsionode(s)
            if urc:
                self._urc(urc)
            return
        m = ECHO_RE.search(s)
        if m:
            self._urc('+WSIOEVENT:"PING_DONE","%s",%s,%s,%s,%s' % (m.group(1).upper(), m.group(2), m.group(3),
                                                                     m.group(4), m.group(5)))
            return
        m = TREE_HDR_RE.search(s)
        if m:
            self.root_mac = m.group(1).upper()
            return
        if BOOT_RE.search(s):
            self.host_on = False
            self.handle_events([{"t": "_boot", "reason": None}], line)
            return
        m = ROLE_UP_RE.search(s)
        if m and m.group(1) == "softap":
            self.handle_events(parse_at_urc('+WSIOEVENT:"%s"' % ("ROOT_UP" if m.group(2) == "up" else "ROOT_FAIL")),
                               line)

    def canopy_error(self, r):
        """The console prints no "+CANOPY...:<code>" line: the root does not know the command only when the console
        itself said so for `canopy` (send() below: "Unknown command: canopy", "... is not a sub-command of canopy").
        Any other failure of `canopy nctrl` (usage, busy, the tree service not started) keeps its own error."""
        if r is None or not getattr(r, "console_unknown", False):
            return None
        return super().canopy_error(r)

    def _count(self, key, n=1):
        self.stats[key] = self.stats.get(key, 0) + n
        self.c.update_source_info(self, host_stats=dict(self.stats))

    def _rearm_later(self, why):
        """`wsioh on` again on a thread of its own (the reader and a waiting command must not wait for it)."""
        def run():
            if not self._relinking.acquire(blocking=False):
                return
            try:
                self._count("relinks")
                self.c.ingest("[console] cli: %s: wsioh on" % why, src=self, tap=False)
                self.send("AT+WSIORXMODE=1", CON_REPLY_S)
            finally:
                self._relinking.release()
        threading.Thread(target=run, daemon=True, name="cli-relink").start()

    def _write_line(self, line):
        self._last_write = time.monotonic()
        return super()._write_line(line)

    def _keepalive_run(self):
        """A line to the root at least every KEEPALIVE_S while attached (its idle time-out is 120 s): `wsioh stat`,
        whose `host 0` also tells a root that is no longer attached (a reset Canopy did not see)."""
        while not self._stop.wait(5.0):
            if not self.ready or self.c.source is not self:
                continue
            if time.monotonic() - self._last_write >= KEEPALIVE_S:
                self._count("keepalives")
                self.send("AT", CON_REPLY_S)

    def _urc(self, urc):
        """A URC made from a console line: logged, to the taps (a command waiting for it, the FOTA session's link)
        and as events, as at_uart does with the root's own."""
        self.c.ingest(urc, src=self)
        self.handle_events(parse_at_urc(urc), urc)

    # -- the link ---------------------------------------------------------------------------------------
    def _link_up(self):
        r = None
        for _ in range(PROBE_TRIES):
            if self._stop.is_set():
                return
            try:
                self._write_line("")          # whatever was typed before us ends here
            except Exception:  # noqa: BLE001
                pass
            r = self.send("AT+WSIORXMODE=1", CON_REPLY_S)
            if r.ok:
                break
            time.sleep(0.5)
        else:
            why = "no answer (a sample_wsio_tree root at this baud?)"
            lines = " ".join(r.lines) if r is not None else ""
            if self.old_host:
                why = ("the root's host interface is version 1 (an image from before 11-24, no line CRC): update "
                       "the root's image")
            elif "Unknown command: wsioh" in lines:
                why = "the root's image has no `wsioh` (older than the console host interface): update it"
            elif "@W err role" in lines:
                why = "this sample_wsio_tree board is not the root (NVS system_role softap)"
            self.c.update_source_info(self, connected=False, detail="`wsioh on`: %s" % why)
            return
        self.ready = True
        self._stalled = None
        self.c.update_source_info(self, connected=True, stalled=False, detail="", host_stats=dict(self.stats))
        self.start_poller()
        if self._keepalive is None or not self._keepalive.is_alive():
            self._keepalive = threading.Thread(target=self._keepalive_run, daemon=True, name="cli-keepalive")
            self._keepalive.start()

    def on_binary_rx(self, ev):
        pass

    def _ask_moved(self):
        """The console's table names a node's parent by its STA MAC, not the BSSID its report carries: no move to
        tell from it (at_common asks a moved node's info again)."""
        return

    # -- commands: AT -> the console --------------------------------------------------------------------
    def _console(self, line, timeout=CON_REPLY_S, end=None):
        """One console line and the lines it printed up to its "OK" / "ERROR: ..." (or `end`)."""
        line = line.strip()
        # a late "OK" / "ERROR" of a command that timed out ends in the drain, not in the next command's reply
        return self.run_command(self._write_line, line, timeout, end=end or _is_end,
                                accept=lambda ln: _con(ln) != line, drain_s=0.3)

    def _next_seq(self):
        with self._seq_lock:
            self._seq = self._seq % 999999 + 1
            return self._seq

    def _send_frame(self, cmd, proto, mac, data, timeout):
        """One "@S" line -> (Result, id or None). A line the root could not read (`@W err <seq> decode|crc|...`:
        characters lost on the UART) is sent again, LINE_RETRIES times (counted in line_retries); a root that lost
        the host interface (a reset not seen) answers "Command too long" (its CLI, a line of 200 characters or more)
        or "Unknown command: @S": `wsioh on` again, once, and the line again."""
        relinked = False
        retries = 0
        while True:
            seq = self._next_seq()
            line = send_line(seq, proto, mac, data)
            if len(line) > self.line_max:
                return Result(False, error="frame too long for the console (%d characters, max %d)" % (
                    len(line), self.line_max), cmd=cmd, end="error"), None

            last = []                          # the line that ended the reply (a LineWaiter keeps it out of lines)

            def end(ln, seq=seq, last=last):
                s = _con(ln)
                m = W_SEND_RE.match(s)
                if m and (m.group(2) == str(seq) or m.group(2) == "-"):
                    last.append(s)
                    return "ok" if m.group(1) == "ok" else "error"
                if s.startswith(("Unknown command: @S", "Command too long")):
                    last.append(s)
                    return "error"
                return None
            r = self.run_command(self._write_line, line, timeout, end=end,
                                 accept=lambda ln: _con(ln).startswith(("@W ok", "@W err", "Unknown command",
                                                                       "Command too long")))
            r.cmd = cmd
            r.lines = list(r.lines) + last
            if not r.ok and not relinked and any(x.startswith(("Unknown command: @S", "Command too long"))
                                                 for x in r.lines):
                relinked = True
                self.host_on = False
                self._count("relinks")
                if self.send("AT+WSIORXMODE=1", CON_REPLY_S).ok:
                    continue
            if not r.ok and retries < LINE_RETRIES and any(W_LINE_ERR_RE.match(_con(x)) for x in r.lines):
                retries += 1
                self.line_retries += 1
                self._count("line_retries")
                continue
            break
        fid = None
        for ln in r.lines:
            m = W_SEND_RE.match(_con(ln))
            if m:
                if m.group(1) == "ok":
                    parts = m.group(3).split()
                    fid = int(parts[0]) if parts and parts[0].isdigit() else 0
                else:
                    r.error = "the root refused the frame: %s" % (m.group(3) or "?")
        return r, fid

    def send(self, cmd, timeout=3.0):
        cmd = cmd.strip()
        u = cmd.upper()
        if not u.startswith("AT"):
            return self._console(cmd, timeout)          # a console command as typed
        if u == "AT":
            r = self._console("wsioh stat", timeout)
            self._stat_lines(r)
            return self._to_at(r, cmd)
        if u == "AT+WSIORXMODE=1":
            r = self._console("wsioh on", timeout)
            for ln in r.lines:
                m = W_ON_RE.match(_con(ln))
                if m and int(m.group(1)) >= HOST_VER:
                    self.host_on = True
                    self.line_max = min(HOST_LINE_MAX, int(m.group(2)))
            if not self.host_on:
                r.ok, r.end = False, "error"
                r.error = r.error or "no `@W on` of host interface version %d" % HOST_VER
            return self._to_at(r, cmd)
        if u == "AT+WSIO?":
            r = self._console("wsioh stat", timeout)
            return self._to_at(r, cmd, self._stat_lines(r))
        if u == "AT+WSIOTREE?":
            return self._tree(cmd, timeout)
        t = at_node_twin(cmd)
        if t:
            c, why = t
            if c is None:
                return Result(False, error="the ATCMD root answers ERROR: %s" % why, cmd=cmd, end="error")
            last = []                          # the line that ended the reply (a LineWaiter keeps it out of lines)

            def end(ln, last=last):
                how = _is_end(ln)
                if how:
                    last.append(_con(ln))
                return how
            out = self._refusable(self._console(c, timeout, end=end), cmd)
            out.console_unknown = _console_unknown(last, c)
            return out
        m = AT_PING_RE.match(cmd)
        if m:
            return self._refusable(self._console("wsio ping %s %d" % (norm(m.group(1)), int(m.group(2) or 3)),
                                                 timeout), cmd)
        m = AT_SEND_RE.match(cmd)
        if m and m.group(5) is not None:
            proto = int(m.group(2), 0) if m.group(1) else PROTO_APP
            data = bytes.fromhex(m.group(5))
            if len(data) != int(m.group(4)):
                return Result(False, error="length and hex differ", cmd=cmd, end="error")
            r, fid = self._send_frame(cmd, proto, m.group(3), data, max(timeout, SEND_REPLY_S))
            return self._to_at(r, cmd, ["+WSIOSEND%s:%d" % ("P" if m.group(1) else "", fid)] if fid else [])
        for at, knob in AT_KNOB.items():
            if u.startswith(at):
                return self._knob(cmd, knob, u[len(at):], timeout)
        return Result(False, error="no console twin on a sample root for %s" % cmd.split("=")[0].split("?")[0],
                      cmd=cmd, end="error")

    def send_data(self, cmd, data, timeout=3.0):
        """AT+WSIOSEND[P] in data mode: the same "@S" line (a console line carries any frame up to the root's line
        limit); its SEND_DONE / SEND_ERROR made as the root would print them."""
        m = AT_SEND_RE.match(cmd.strip())
        if not m:
            return Result(False, error="not a send command: %s" % cmd, cmd=cmd, end="error")
        proto = int(m.group(2), 0) if m.group(1) else PROTO_APP
        mac = m.group(3).upper()
        r, fid = self._send_frame(cmd, proto, mac, data, max(timeout, SEND_REPLY_S))
        if r.ok:
            self._urc('+WSIOEVENT:"SEND_DONE","%s",%d,%d' % (mac, len(data), fid or 0))
        else:
            self._urc('+WSIOEVENT:"SEND_ERROR","%s",0,"%s"' % (mac, (r.error or r.end or "?").replace('"', "'")))
        return r

    def _stat_lines(self, r):
        """`wsioh stat` -> its +WSIO: line; `host 0` while the adapter takes the root as attached (a reset it did not
        see, the root's idle time-out it missed): `wsioh on` again."""
        out = []
        for ln in r.lines:
            m = W_STAT_RE.match(_con(ln))
            if m:
                out.append("+WSIO:" + ",".join(m.groups()[:6]))
                if m.group(7) == "0" and self.host_on:
                    self.host_on = False
                    self._rearm_later("the root's host interface is off (`wsioh stat` host 0)")
        return out

    def _to_at(self, r, cmd, lines=None):
        """A console reply as the AT command's: the lines given (its +X: answers), OK / ERROR as it ended."""
        out = Result(r.ok, lines if lines is not None else [], r.error, cmd, r.end, r.elapsed)
        if not r.ok and r.error is None:
            out.error = "the root answered ERROR"
        if not r.ok:
            for ln in r.lines:
                m = W_ERR_RE.match(_con(ln))
                if m:
                    out.error = "the root refused it: %s" % m.group(1)
        return out

    def _refusable(self, r, cmd):
        """A tree request the console refuses with a line (busy, no route, tx failed) but still ends with OK: an
        ERROR, as the ATCMD root answers it."""
        out = self._to_at(r, cmd)
        for ln in r.lines:
            if REFUSED_RE.search(_con(ln)):
                out.ok, out.end, out.error = False, "error", _con(ln)
        return out

    def _knob(self, cmd, knob, rest, timeout):
        if rest.startswith("?"):
            line = "wsioh %s" % knob
        elif rest.startswith("="):
            line = "wsioh %s %s" % (knob, rest[1:].strip())
        else:
            return Result(False, error="usage: %s=<v> or ?" % cmd, cmd=cmd, end="error")
        r = self._console(line, timeout)
        out = []
        for ln in r.lines:
            m = W_KNOB_RE.match(_con(ln))
            if m and m.group(1) == knob:
                out.append(AT_KNOB_URC[knob] + m.group(2))
        return self._to_at(r, cmd, out if rest.startswith("?") else [])

    def _tree(self, cmd, timeout):
        """`wsio tree` -> +WSIOTREE rows: <parent> the parent's STA MAC as the console names it (the root's own MAC
        for hop 1; 00:00:00:00:00:00 when the console does not know it), <age> its "seen <s>s ago" in ms. A
        "(dup)" row (a path a fresher entry holds) is left out, as the root's AT table has none."""
        r = self._console("wsio tree", max(timeout, 5.0))
        root = self.root_mac
        rows = []
        for ln in r.lines:
            s = _con(ln)
            m = TREE_HDR_RE.search(s)
            if m:
                root = self.root_mac = m.group(1).upper()
                continue
            if TREE_OFF_RE.search(s):
                return Result(False, error=s, cmd=cmd, end="error", elapsed=r.elapsed)
            m = TREE_ROW_CON_RE.search(s)
            if not m or m.group(7):
                continue
            par = m.group(3)
            if par == "root":
                par = root or "00:00:00:00:00:00"
            elif not re.match(MAC_RE + "$", par):
                par = "00:00:00:00:00:00"
            rows.append("+WSIOTREE:%s,%s,%s,%d,%s,%s" % (m.group(1).upper(), m.group(2), par.upper(),
                                                          int(m.group(6)) * 1000, m.group(4), m.group(5)))
        return self._to_at(r, cmd, rows)

    # -- what a sample root has not ---------------------------------------------------------------------
    def root_control(self, action, opts):
        raise NotSupported(ROOT_GAPS.get(action, "unknown action"))
