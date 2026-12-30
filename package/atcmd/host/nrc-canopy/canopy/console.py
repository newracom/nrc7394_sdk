"""The consoles of the Log view: one raw line to the root (POST /api/console, in its dialect: AT or the root's CLI),
one line to the root's debug UART (POST /api/logport: the log port's CLI), and the log as a file (GET /api/log/export).

- A line that resets, stops or reconfigures the root - or reboots / cleans a node - is sent only with confirm true:
  without it the answer is 409 CONFIRM_REQUIRED and the reason (danger()).
- urc_s: after the command's reply, the lines of the root that came meanwhile and for that long (URCs: a node's
  +WSIONODE answer comes after the OK, events, a ping's replies), apart from the reply. The command itself is sent
  under the adapter's command lock like the poller's (one at a time); the root's table rows of the poller are left
  out of the URCs.
"""
import re
import threading
import time

from .adapters.wsio_app import CON_LINE_RE, TREE_ROW_RE, TREE_TRUNC_RE

URC_MAX_S = 10.0
# a line that has its time already (wsio-console's log: "[YYYY-MM-DD ]HH:MM:SS.mmm [TAG ] ...", wsio_app.CON_LINE_RE)
STAMPED_RE = re.compile(r"^(\d{4}-\d\d-\d\d )?\d\d:\d\d:\d\d\.\d{3} ")
URC_MAX_LINES = 400

# AT (any adapter speaking AT): ATZ, factory reset, the SoftAP / WSIO / radio / UART / flash / FOTA set commands, the
# node reboot / clean of AT+CANOPYNCTRL="<mac>",1|2, a deauth / disconnect
_AT_DANGER = (
    (re.compile(r"^ATZ\s*$", re.I), "resets the root"),
    (re.compile(r"^AT&F", re.I), "factory reset of the root's settings"),
    (re.compile(r"^AT\+WSOFTAP=", re.I), "starts / stops the root SoftAP (every node re-joins)"),
    (re.compile(r"^AT\+WSIO=", re.I), "turns the root's WSIO service on / off"),
    (re.compile(r"^AT\+W(DEAUTH|DISCONN)=", re.I), "disconnects stations"),
    (re.compile(r"^AT\+W(COUNTRY|FASTCONN|DEEPSLEEP|MAXSTA|AUTHCTRL|GRPREKEY|RELAY|BSSMAXIDLE|TXPOWER|RFCAL|XTAL)=",
                re.I), "changes the root's radio / network setting"),
    (re.compile(r"^AT\+(FWUPDATE|FWBINDL|UART|SFUSER|SFSYSUSER|CFG)=", re.I),
     "changes the root's firmware, flash or UART"),
    (re.compile(r"^AT\+WSIOCFG=", re.I), "changes a tree setting"),
    # the MAC quoted or not (atcmd_wsio.c _atcmd_wsio_parse_mac() takes both)
    (re.compile(r'^AT\+CANOPYNCTRL=(?:"[^"]*"|[^",]*)\s*,\s*[12]\b', re.I), "reboots / cleans that node"),
)
# CLI (a Canopy root's console, a debug UART): reboot, fast connect / NVS erase, settings, FOTA, node control
_CLI_DANGER = (
    (re.compile(r"^(reboot|reset|restart)\b", re.I), "resets the device"),
    (re.compile(r"^fc\s+clear\b", re.I), "erases the fast connect record"),
    (re.compile(r"^(nvs|factory)\b", re.I), "changes / erases the saved settings"),
    (re.compile(r"^wsio\s+(cfg\s+set|stop|start)\b", re.I), "changes the tree"),
    (re.compile(r"^canopy\s+nctrl\b", re.I), "controls a node"),
    (re.compile(r"^canopy\s+fota\b", re.I), "FOTA"),
    (re.compile(r"^wsioscan\b", re.I), "changes the scan at the next boot"),
)


def danger(line, dialect):
    """Why `line` needs a confirmation (a short reason), or None. dialect "at" / "cli" / None (both checked). An AT
    line in the cli dialect is checked as AT too: the cli adapter (a sample root) runs a typed AT command's console
    twin (adapters/cli.py send(): AT+CANOPYNCTRL -> `canopy nctrl`)."""
    s = (line or "").strip()
    if dialect == "at":
        rules = _AT_DANGER
    elif dialect == "cli":
        rules = _CLI_DANGER + (_AT_DANGER if s[:2].upper() == "AT" else ())
    else:
        rules = _AT_DANGER + _CLI_DANGER
    for rx, why in rules:
        if rx.search(s):
            return why
    return None


def _text_of(line):
    m = CON_LINE_RE.match(line)
    return (m.group(1), m.group(2)) if m else ("", line)


class UrcTap(object):
    """A Canopy line tap: the source's lines from now on, for console_run's URCs."""

    def __init__(self):
        self.lock = threading.Lock()
        self.lines = []

    def __call__(self, line):
        with self.lock:
            if len(self.lines) < URC_MAX_LINES:
                self.lines.append((time.time(), line))


def urcs_of(tapped, reply, cmd, keep_tree=False):
    """The tapped lines that are not the command's own reply: its echo, its reply lines, OK / ERROR, wsio-console's
    [CMD ] line; the poller's table rows unless the command was a table read itself."""
    own = {x.strip() for x in (reply or [])} | {"OK", "ERROR", (cmd or "").strip()}
    out = []
    for ts, line in tapped:
        tag, text = _text_of(line)
        t = text.strip()
        if not t or tag == "CMD" or t in own or t.startswith("at "):
            continue
        if not keep_tree and (TREE_ROW_RE.match(t) or TREE_TRUNC_RE.match(t)):
            continue
        out.append({"ts": ts, "line": line})
    return out


def log_text(canopy, since=None, parsed_only=False):
    """The console stream Canopy keeps in memory (its last GLOBAL_EVENTS lines) as text, one line each:
    <local date time.ms> <line>; a line with its own time (wsio-console's) keeps that one, no second stamp in front.
    since: epoch s, only lines after it."""
    with canopy.lock:
        evs = list(canopy.events)
    out = []
    for e in evs:
        if since is not None and e["ts"] <= since:
            continue
        if parsed_only and e.get("kind") == "log":
            continue
        lt = time.localtime(e["ts"])
        raw = str(e.get("raw", "")).replace("\r", " ").replace("\n", " ")
        m = STAMPED_RE.match(raw)
        if m and m.group(1):
            out.append(raw)                     # wsio-console's lines carry their own date and time
        elif m:
            out.append("%s %s" % (time.strftime("%Y-%m-%d", lt), raw))     # ... or the time only
        else:
            out.append("%s.%03d %s" % (time.strftime("%Y-%m-%d %H:%M:%S", lt), int((e["ts"] % 1) * 1000), raw))
    return "\n".join(out) + ("\n" if out else "")
