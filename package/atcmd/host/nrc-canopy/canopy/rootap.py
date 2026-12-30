"""The root AP's own settings (Settings -> Root AP; GET / POST /api/root/settings): the SoftAP an AT root starts and
its run-time knobs, read with the ATCMD queries and set with the ATCMD commands (NRC_MACSW sdk/apps/atcmd/atcmd_wifi.c,
docs/atcmd_wsio.md "The root SoftAP").

    field          read                 set                                     takes effect
    ssid           AT+WSOFTAP?          (AT+WSOFTAP=<freq>@<bw>,"<ssid>",...)   the next SoftAP start (Start / Restart)
    security       AT+WSOFTAP?          (AT+WSOFTAP ... ,"<security>",...)      the next SoftAP start
    password       - (never read back)  (AT+WSOFTAP ... ,"<password>")          the next SoftAP start
    freq           AT+WSOFTAP?          (AT+WSOFTAP=<freq>@<bw>,...)            the next SoftAP start
    country        AT+WCOUNTRY?         (AT+WCOUNTRY="<cc>" before the start)   the next SoftAP start
    bss_max_idle   AT+WBSSMAXIDLE?      AT+WBSSMAXIDLE=<period>[,<retry>]       the next SoftAP start (the root applies
                                                                                its value at each start)
    max_num_sta    AT+WMAXSTA?          AT+WMAXSTA=<n>                          at once (the root keeps it in NVS)
    auth_ctrl      AT+WAUTHCTRL?        AT+WAUTHCTRL=<slot>,<ti_min>,<ti_max>,<scale> | =0
                                                                                at once; a SoftAP start turns the
                                                                                build's back on
    mcs            AT+WRATECTRL?        AT+WRATECTRL=1 | AT+WRATECTRL=0 + AT+WMCS=<0..7|10>
                   AT+WMCS?                                                     at once; a SoftAP start sets the
                                                                                build's (many-station: rate control
                                                                                off, fixed MCS 0 - ATCMD_WSIO_MCS,
                                                                                atcmd_wsio_i.h)
    tx_power       AT+WTXPOWER?         AT+WTXPOWER=<dBm>,"<auto|fixed|limit>"  at once
    group_mcs      AT+WBCMCMCS?         AT+WBCMCMCS=<-1|0..7|10>                at once; modem-global, not saved: a
                                                                                reset / power return puts -1 (the
                                                                                robust default) back, a SoftAP start
                                                                                keeps it (atcmd_wifi.c)
    bcmc           AT+WSIOBCMC?         AT+WSIOBCMC=<0|1>                       at once; modem-global, not saved: each
                                                                                root start and fast connect restore
                                                                                sets 0 (atcmd_wsio_tx.c, ATCMD_WSIO_
                                                                                BCMC_AS_UNI): sent again after it
    presp          AT+WPRESP?           AT+WPRESP=<mode>[,<k>,<n>]              at once; not saved: each root start
                                                                                sets the presp_always key's (ALWAYS,
                                                                                or LEGACY): sent again after it
    grp_rekey      AT+WGRPREKEY?        AT+WGRPREKEY=<s>                        at once (the running SoftAP's); not
                                                                                saved: a start has 86400 s again

What the user sets is kept in data_dir/root_conf.json ("user"), before the config's [root]: a Start / Restart
(SoftAP) uses the SoftAP fields from there and sends the others again around AT+WSOFTAP (bss_max_idle before it,
the run-time ones after it: the start resets them). The password is written there (0600) and never answered.

bcmc is how a group frame goes to the root's children (atcmd_wsio_tx.c _atcmd_wsio_bcmc_set()): 0 one group frame
(the 3-address + 4-address pair, no ACK - what each root start sets), 1 one ACKed unicast copy per station (n times
the air time; a tree with nodes without the umac GTK slot fix). A FOTA job's broadcast pass sets 0 and puts back what
it found at its start (fota_job.py ROOT_AT_KEYS) - the value set here, since Canopy sends nothing to the root while the
job holds the link (409 BUSY_FOTA; the re-send after a root up is skipped then, api.py _on_root_ready).

presp is the root SoftAP's probe response policy (atcmd_wifi.c _atcmd_wifi_presp_set(): mode 0 legacy, 1 always, 2
prob with k / n - k uint8, n uint16 -, the rest - growth, t_full, rate_cap, ssid_filter - kept as they are and read
only); grp_rekey its group key (GTK) rekey period, s (_atcmd_wifi_grp_rekey_set(): 60 or more, 0 = 86400; the
running SoftAP's only: ERROR without one, so neither is read while the SoftAP is down - READ_NEED_SOFTAP).

group_mcs is the MCS of the root SoftAP's group data frames (a broadcast to its children: AT+WSIOBC, a group
AT+WSIOSEND; the FOTA broadcast pass raises it with --group-mcs and puts it back) - not the unicast `mcs`. It lives in
the modem until a reset and the root never saves it, so Canopy sends the saved one again after each Start / Restart
and whenever the root comes up by itself (api.py _on_root_ready), as the other run-time fields. While a FOTA session
holds a forward slot (api_wsio_tree_fslot.c) the SDK's claim is in force and AT+WBCMCMCS? reads that; the value set
here is the one the claim falls back to (api_wifi.c nrc_wifi_set_bcmc_mcs()).
"""
import json
import os
import re

from . import paths

FREQ_RE = re.compile(r"^(\d{3,4}(?:\.\d)?)@([124])$")
COUNTRY_RE = re.compile(r"^[A-Z][A-Z0-9]$")
AT_UNQUOTABLE = ('"', "\r", "\n", "\0")

START_FIELDS = ("ssid", "security", "password", "country", "freq")
RUN_FIELDS = ("max_num_sta", "auth_ctrl", "mcs", "tx_power", "bss_max_idle", "group_mcs", "bcmc", "presp", "grp_rekey")
FIELDS = START_FIELDS + RUN_FIELDS
# when a set takes effect: start = the next SoftAP start; live = at once; live_reset = at once, and a SoftAP start
# puts the build's value back (Canopy sends the saved one again after each Start / Restart); live_boot = at once,
# kept over a SoftAP start, lost at a reset (Canopy sends the saved one again when the root comes up)
APPLIES = {"ssid": "start", "security": "start", "password": "start", "country": "start", "freq": "start",
           "bss_max_idle": "start", "max_num_sta": "live", "auth_ctrl": "live_reset", "mcs": "live_reset",
           "tx_power": "live", "group_mcs": "live_boot", "bcmc": "live_reset", "presp": "live_reset",
           "grp_rekey": "live_reset"}
SECURITY = ("open", "wpa2", "wpa3-sae")
SECURITY_ALIAS = {"open": "open", "wpa2": "wpa2", "wpa2-psk": "wpa2", "psk": "wpa2", "wpa3-sae": "wpa3-sae",
                  "sae": "wpa3-sae"}
MCS_FIXED = (0, 1, 2, 3, 4, 5, 6, 7, 10)
MCS_RC = "rc"
GROUP_MCS = (-1, 0, 1, 2, 3, 4, 5, 6, 7, 10)    # AT+WBCMCMCS: -1 the robust default (MCS 10 at 1 MHz)
BCMC = (0, 1)                               # AT+WSIOBCMC: 0 one group frame, 1 a unicast copy per station
# AT+WPRESP <mode> (api_wifi.h nrc_presp_mode_t; the AT command takes 0..2, a read may say 3 DIRECTED - set elsewhere)
PRESP_MODES = ("legacy", "always", "prob", "directed")
PRESP_SET = ("legacy", "always", "prob")
PRESP_K_MAX, PRESP_N_MAX = 255, 65535       # uint8 k, uint16 n (atcmd_param_to_uint8 / _uint16)
REKEY_MIN, REKEY_MAX, REKEY_DEFAULT = 60, 0xFFFFFFFF, 86400     # AT+WGRPREKEY: s >= 60, 0 = 86400 (uint32)
TXPOWER_TYPES = ("auto", "fixed", "limit")
TXPOWER_MIN, TXPOWER_MAX = 1, 30            # WIFI_TX_POWER_MIN / _MAX (sdk/api/api_wifi.h)
FREQ_MIN, FREQ_MAX = 750.0, 950.0           # the S1G bands (the root refuses a channel its country has not)
PASSWORD_MIN, PASSWORD_MAX = 8, 64          # ATCMD_WIFI_PASSWORD_LEN_MIN / _MAX
SSID_MAX = 32                               # ATCMD_WIFI_SSID_LEN_MAX (bytes)
LIMITS = {"ssid": [1, SSID_MAX], "password": [PASSWORD_MIN, PASSWORD_MAX], "freq_mhz": [FREQ_MIN, FREQ_MAX],
          "bw": [1, 2, 4], "max_num_sta": [1, 255], "auth_slot": [1, 127], "auth_ti": [1, 255],
          "auth_scale": [1, 10], "tx_power": [TXPOWER_MIN, TXPOWER_MAX], "mcs": list(MCS_FIXED) + [MCS_RC],
          "group_mcs": list(GROUP_MCS), "bcmc": list(BCMC), "presp_mode": list(PRESP_SET),
          "presp_k": [0, PRESP_K_MAX], "presp_n": [0, PRESP_N_MAX], "grp_rekey": [REKEY_MIN, REKEY_MAX],
          "bss_max_idle_period": [0, 65535], "bss_max_idle_retry": [1, 100], "security": list(SECURITY),
          "tx_power_type": list(TXPOWER_TYPES)}

# the queries, in the order sent; each answers one line
READ_COMMANDS = ("AT+WSOFTAP?", "AT+WCOUNTRY?", "AT+WMAXSTA?", "AT+WAUTHCTRL?", "AT+WRATECTRL?", "AT+WMCS?",
                 "AT+WTXPOWER?", "AT+WBSSMAXIDLE?", "AT+WBCMCMCS?", "AT+WSIOBCMC?", "AT+WPRESP?", "AT+WGRPREKEY?")
# the running SoftAP's: not asked while AT+WSOFTAP? says none runs (AT+WGRPREKEY? answers ERROR then)
READ_NEED_SOFTAP = ("AT+WPRESP?", "AT+WGRPREKEY?")
SOFTAP_RE = re.compile(r'\+WSOFTAP:(\d+),([\d.]+),"([^"]*)","([^"]*)"')
COUNTRY_RD_RE = re.compile(r'\+WCOUNTRY:"?([A-Za-z0-9]{2})"?')
MAXSTA_RE = re.compile(r"\+WMAXSTA:(\d+)")
AUTHCTRL_RE = re.compile(r"\+WAUTHCTRL:(\d+),(\d+),(\d+),(\d+),(\d+)")
RATECTRL_RE = re.compile(r"\+WRATECTRL:(\d)")
MCS_RE = re.compile(r"\+WMCS:(\d+),(\d+),(\d+),(\d+)")
TXPOWER_RE = re.compile(r'\+WTXPOWER:(\d+),(\d+),"([a-z]+)",(\d+)')
BSSMAXIDLE_RE = re.compile(r"\+WBSSMAXIDLE:(\d+),(\d+)")
BCMCMCS_RE = re.compile(r"\+WBCMCMCS:(-?\d+)")
WSIOBCMC_RE = re.compile(r"\+WSIOBCMC:(\d+)")
PRESP_RE = re.compile(r"\+WPRESP:(\d+),(\d+),(\d+),(\d+),(\d+),(\d+),(\d+)")
GRPREKEY_RE = re.compile(r"\+WGRPREKEY:(\d+)")

# The root's fast connect (AT+WFASTCONN, Settings -> Network "Fast connect"): off in the
# firmware until the host turns it on (NVS fast_connect); the root arms it at each SoftAP
# start. Canopy's setting (data_dir/root_conf.json "fast_connect", else the key table's
# default, 1) is made the root's before each Start / Restart (api.py).
FASTCONN_QUERY = "AT+WFASTCONN?"
FASTCONN_RE = re.compile(r"\+WFASTCONN:(\d+)")
FASTCONN_NOTSUPP = ("NOTSUPP", "not in this build")


# The root's own counters and stations (the root stat poll, adapters/at_common.py; read-only, no air time):
#   AT+WSIOSTAT?  four lines (atcmd_wsio_tx.c _atcmd_wsio_stat_get(), docs/atcmd_wsio.md "AT+WSIOSTAT?"):
#     +WSIOSTAT:"AT",<tx ok>,<tx err>,<rx frames>,<rx dropped>,<rx queued>
#     +WSIOSTAT:"TXRES",<acked>,<no ack>,<unconfirmed>,<dropped>
#     +WSIOSTAT:"L2",<tx ok>,<tx err>,<rx dispatched>,<rx unhandled>,<fwd up>,<fwd down>,<fwd drop>,
#                    <unknown ucast flood>,<unknown ucast drop>
#     +WSIOSTAT:"SYS",<stations>,<heap free>,<heap min free>          (bytes: xPortGetFreeHeapSize() / ...MinimumEver...)
#   AT+WSTAINFO?  one line per station of the running SoftAP (atcmd_wifi.c _atcmd_wifi_stainfo_get(); ERROR without a
#                 SoftAP): +WSTAINFO:<aid>,"<mac>",<rssi>,<snr>,<tx mcs>,<rx mcs> - the root's side of the link, as the
#                 root last received from the station - or only <aid>,"<mac>" in a build without INCLUDE_STA_SIG_INFO
WSIOSTAT_QUERY = "AT+WSIOSTAT?"
STAINFO_QUERY = "AT+WSTAINFO?"
WSIOSTAT_RE = re.compile(r'\+WSIOSTAT:"(AT|TXRES|L2|SYS)",(\d+(?:,\d+)*)')
WSIOSTAT_FIELDS = {
    "AT": ("tx_ok", "tx_err", "rx_frames", "rx_drop", "rx_queued"),
    "TXRES": ("acked", "no_ack", "unconfirmed", "dropped"),
    "L2": ("tx_ok", "tx_err", "rx_dispatched", "rx_unhandled", "fwd_up", "fwd_down", "fwd_drop", "ucast_flood",
           "ucast_drop"),
    "SYS": ("stations", "heap_free", "heap_min"),
}
STAINFO_RE = re.compile(r'\+WSTAINFO:(\d+),"?([0-9A-Fa-f]{2}(?::[0-9A-Fa-f]{2}){5})"?(?:,(-?\d+),(-?\d+),(-?\d+),'
                        r'(-?\d+))?')


def parse_wsiostat(lines):
    """AT+WSIOSTAT?'s lines -> {"at": {...}, "txres": {...}, "l2": {...}, "sys": {...}} (the groups it printed)."""
    out = {}
    for ln in lines or []:
        m = WSIOSTAT_RE.search(str(ln))
        if m:
            vals = [int(x) for x in m.group(2).split(",")]
            out[m.group(1).lower()] = dict(zip(WSIOSTAT_FIELDS[m.group(1)], vals))
    return out


def parse_stainfo(lines):
    """AT+WSTAINFO's lines -> [{mac, aid, rssi, snr, tx_mcs, rx_mcs}] (the four None in a build without the station
    signal info)."""
    out = []
    for ln in lines or []:
        m = STAINFO_RE.search(str(ln))
        if m:
            sig = [int(x) if x is not None else None for x in m.groups()[2:]]
            out.append({"mac": m.group(2).lower(), "aid": int(m.group(1)), "rssi": sig[0], "snr": sig[1],
                        "tx_mcs": sig[2], "rx_mcs": sig[3]})
    return out


def fast_connect_cmd(v):
    """The command that sets the root's fast connect to v (0 off and records erased, 1 on)."""
    return "AT+WFASTCONN=%d" % v


def parse_fast_connect(lines):
    """AT+WFASTCONN?'s reply lines -> 0 / 1 (<enabled>), None when the line is not there."""
    for ln in lines or []:
        m = FASTCONN_RE.search(str(ln))
        if m:
            return 1 if int(m.group(1)) else 0
    return None


class Invalid(ValueError):
    pass


def _int(v, lo, hi, what="a number"):
    if isinstance(v, bool):
        raise Invalid(what)
    try:
        n = v if isinstance(v, int) else int(str(v).strip(), 10)
    except (TypeError, ValueError):
        raise Invalid(what)
    if not lo <= n <= hi:
        raise Invalid("%d..%d" % (lo, hi))
    return n


def _bool(v):
    if isinstance(v, bool):
        return v
    s = str(v).strip().lower()
    if s in ("1", "on", "true", "yes"):
        return True
    if s in ("0", "off", "false", "no"):
        return False
    raise Invalid("true / false")


def _text(v, lo, hi):
    if not isinstance(v, str):
        raise Invalid("text")
    if any(c in v for c in AT_UNQUOTABLE):
        raise Invalid('no " (double quote), CR, LF or NUL')
    n = len(v.encode("utf-8"))
    if not lo <= n <= hi:
        raise Invalid("%d..%d bytes" % (lo, hi))
    return v


def norm_security(v):
    s = SECURITY_ALIAS.get(str(v or "").strip().lower())
    if s is None:
        raise Invalid("one of %s" % ", ".join(SECURITY))
    return s


def norm_freq(v):
    m = FREQ_RE.match(str(v or "").strip())
    if not m:
        raise Invalid("<MHz>@<bandwidth 1|2|4>, e.g. 918.0@4")
    f = float(m.group(1))
    if not FREQ_MIN <= f <= FREQ_MAX:
        raise Invalid("%g..%g MHz" % (FREQ_MIN, FREQ_MAX))
    return "%.1f@%s" % (f, m.group(2))


def norm_mcs(v):
    if isinstance(v, str) and v.strip().lower() in (MCS_RC, "rate_control", "auto", "255"):
        return MCS_RC
    if v == 255 and not isinstance(v, bool):
        return MCS_RC
    n = _int(v, 0, 10, "0..7, 10 or rc")
    if n not in MCS_FIXED:
        raise Invalid("0..7, 10 or rc")
    return n


def norm_group_mcs(v):
    if isinstance(v, str) and v.strip().lower() in ("default", "robust"):
        return -1
    n = _int(v, -1, 10, "-1 (default), 0..7 or 10")
    if n not in GROUP_MCS:
        raise Invalid("-1 (default), 0..7 or 10")
    return n


def norm_bcmc(v):
    if isinstance(v, str) and v.strip().lower() in ("group", "unicast"):
        return 0 if v.strip().lower() == "group" else 1
    return _int(v, 0, 1, "0 (one group frame) or 1 (a unicast copy per station)")


def norm_rekey(v):
    n = _int(v, 0, REKEY_MAX, "seconds: 0 (86400) or %d.." % REKEY_MIN)
    if n == 0:
        return REKEY_DEFAULT
    if n < REKEY_MIN:
        raise Invalid("seconds: 0 (86400) or %d..%d" % (REKEY_MIN, REKEY_MAX))
    return n


def norm_presp(v):
    if not isinstance(v, dict):
        raise Invalid("an object {mode, k, n}")
    unknown = set(v) - {"mode", "k", "n"}
    if unknown:
        raise Invalid("unknown: %s" % ", ".join(sorted(unknown)))
    mode = v.get("mode")
    if isinstance(mode, int) and not isinstance(mode, bool) and 0 <= mode < len(PRESP_SET):
        mode = PRESP_SET[mode]
    mode = str(mode or "").strip().lower()
    if mode not in PRESP_SET:
        raise Invalid("mode: one of %s" % ", ".join(PRESP_SET))
    if mode != "prob":
        return {"mode": mode}
    out = {"mode": mode}
    for k, hi in (("k", PRESP_K_MAX), ("n", PRESP_N_MAX)):
        if v.get(k) in (None, ""):
            raise Invalid("%s: required for prob" % k)
        try:
            out[k] = _int(v[k], 0, hi)
        except Invalid as e:
            raise Invalid("%s: %s" % (k, e))
    return out


def coerce(field, v):
    """One field's value from a request -> its normalised value; Invalid with the reason."""
    if field == "ssid":
        return _text(v, 1, SSID_MAX)
    if field == "password":
        s = _text(v, PASSWORD_MIN, PASSWORD_MAX)
        if any(not 32 <= ord(c) < 127 for c in s):
            raise Invalid("printable ASCII")
        return s
    if field == "security":
        return norm_security(v)
    if field == "country":
        s = str(v or "").strip().upper()
        if not COUNTRY_RE.match(s):
            raise Invalid("a two-letter code (US, EU, JP, K1, K2, ...)")
        return "K2" if s == "KR" else s           # as AT+WCOUNTRY takes it (and AT+WCOUNTRY? answers)
    if field == "freq":
        return norm_freq(v)
    if field == "max_num_sta":
        return _int(v, 1, 255)
    if field == "mcs":
        return norm_mcs(v)
    if field == "group_mcs":
        return norm_group_mcs(v)
    if field == "bcmc":
        return norm_bcmc(v)
    if field == "grp_rekey":
        return norm_rekey(v)
    if field == "presp":
        return norm_presp(v)
    if not isinstance(v, dict):
        raise Invalid("an object")
    if field == "auth_ctrl":
        unknown = set(v) - {"enable", "slot", "ti_min", "ti_max", "scale"}
        if unknown:
            raise Invalid("unknown: %s" % ", ".join(sorted(unknown)))
        if "enable" not in v:
            raise Invalid("enable: required")
        on = _bool(v["enable"])
        if not on:
            return {"enable": False}
        out = {"enable": True}
        for k, lo, hi in (("slot", 1, 127), ("ti_min", 1, 127), ("ti_max", 1, 255)):
            if v.get(k) in (None, ""):
                raise Invalid("%s: required" % k)
            try:
                out[k] = _int(v[k], lo, hi)
            except Invalid as e:
                raise Invalid("%s: %s" % (k, e))
        if out["ti_max"] < out["ti_min"]:
            raise Invalid("ti_max: at least ti_min (%d)" % out["ti_min"])
        sc = v.get("scale", 1)
        try:
            out["scale"] = _int(sc, 1, 10)
        except Invalid:
            out["scale"] = None
        if out["scale"] not in (1, 10):
            raise Invalid("scale: 1 or 10")
        return out
    if field == "tx_power":
        unknown = set(v) - {"type", "power"}
        if unknown:
            raise Invalid("unknown: %s" % ", ".join(sorted(unknown)))
        typ = str(v.get("type") or "").strip().lower()
        if typ not in TXPOWER_TYPES:
            raise Invalid("type: one of %s" % ", ".join(TXPOWER_TYPES))
        if typ == "auto":
            return {"type": "auto"}
        try:
            return {"type": typ, "power": _int(v.get("power"), TXPOWER_MIN, TXPOWER_MAX)}
        except Invalid as e:
            raise Invalid("power: %s dBm" % e)
    if field == "bss_max_idle":
        unknown = set(v) - {"period", "retry"}
        if unknown:
            raise Invalid("unknown: %s" % ", ".join(sorted(unknown)))
        try:
            period = _int(v.get("period"), 0, 65535)
        except Invalid as e:
            raise Invalid("period: %s s" % e)
        if period == 0:
            return {"period": 0}
        try:
            retry = _int(v.get("retry", 3), 1, 100)
        except Invalid as e:
            raise Invalid("retry: %s" % e)
        return {"period": period, "retry": retry}
    raise Invalid("unknown field")


def validate(changes):
    """{field: value} -> (normalised {field: value}, errors {field: reason})."""
    if not isinstance(changes, dict) or not changes:
        return {}, {"_": "changes: an object {field: value}"}
    out, errs = {}, {}
    for k, v in changes.items():
        if k not in FIELDS:
            errs[k] = "unknown field (one of %s)" % ", ".join(FIELDS)
            continue
        try:
            out[k] = coerce(k, v)
        except Invalid as e:
            errs[k] = str(e)
    return out, errs


def set_commands(field, v):
    """The commands that set a run-time field now ([] for a SoftAP field: AT+WSOFTAP carries it)."""
    if field == "max_num_sta":
        return ["AT+WMAXSTA=%d" % v]
    if field == "bss_max_idle":
        return ["AT+WBSSMAXIDLE=0"] if not v["period"] else ["AT+WBSSMAXIDLE=%d,%d" % (v["period"], v["retry"])]
    if field == "auth_ctrl":
        if not v["enable"]:
            return ["AT+WAUTHCTRL=0"]
        return ["AT+WAUTHCTRL=%d,%d,%d,%d" % (v["slot"], v["ti_min"], v["ti_max"], v["scale"])]
    if field == "mcs":
        return ["AT+WRATECTRL=1"] if v == MCS_RC else ["AT+WRATECTRL=0", "AT+WMCS=%d" % v]
    if field == "tx_power":
        if v["type"] == "auto":
            return ['AT+WTXPOWER=%d,"auto"' % TXPOWER_MAX]
        return ['AT+WTXPOWER=%d,"%s"' % (v["power"], v["type"])]
    if field == "group_mcs":
        return ["AT+WBCMCMCS=%d" % v]
    if field == "bcmc":
        return ["AT+WSIOBCMC=%d" % v]
    if field == "grp_rekey":
        return ["AT+WGRPREKEY=%d" % v]
    if field == "presp":
        mode = PRESP_SET.index(v["mode"])
        return ["AT+WPRESP=%d,%d,%d" % (mode, v["k"], v["n"])] if v["mode"] == "prob" else ["AT+WPRESP=%d" % mode]
    return []


# around AT+WSOFTAP at a Start / Restart: bss_max_idle before (the start applies it), the rest after (the start
# resets auth control and the MCS to the build's; max_num_sta and the TX power set on the running SoftAP; the group
# MCS outlives a start but not a reset - a root up by itself gets the same list, api.py _on_root_ready; the root's
# start sets its group frame form, probe response policy and GTK period: the saved ones after it)
BEFORE_START = ("bss_max_idle",)
AFTER_START = ("max_num_sta", "auth_ctrl", "mcs", "tx_power", "group_mcs", "bcmc", "presp", "grp_rekey")


def start_extras(saved):
    """The saved run-time fields -> (commands before AT+WSOFTAP, commands after it)."""
    saved = saved or {}
    before, after = [], []
    for f in BEFORE_START:
        if f in saved:
            before += set_commands(f, saved[f])
    for f in AFTER_START:
        if f in saved:
            after += set_commands(f, saved[f])
    return before, after


def start_mismatch(saved, device):
    """The saved SoftAP fields the running root does not run (it was started with others: only a SoftAP restart
    brings the saved ones; Canopy never restarts it by itself) -> [{field, saved, running}]."""
    out = []
    if not device.get("softap"):
        return out
    for f in ("ssid", "security", "freq", "country"):
        if f in (saved or {}) and device.get(f) is not None and device[f] != saved[f]:
            out.append({"field": f, "saved": saved[f], "running": device[f]})
    return out


def parse(cmd, lines):
    """One query's reply lines -> {field: value} (what it answers; {} when the line is not there)."""
    text = [str(x).strip() for x in lines or []]

    def find(rx):
        for ln in text:
            m = rx.search(ln)
            if m:
                return m
        return None
    if cmd == "AT+WSOFTAP?":
        m = find(SOFTAP_RE)
        if not m:
            return {"softap": False}          # OK and no line: the SoftAP does not run
        sec = SECURITY_ALIAS.get(m.group(4).lower(), m.group(4).lower())
        return {"softap": True, "ssid": m.group(3), "security": sec,
                "freq": "%.1f@%s" % (float(m.group(2)), m.group(1))}
    if cmd == "AT+WCOUNTRY?":
        m = find(COUNTRY_RD_RE)
        return {"country": m.group(1).upper()} if m else {}
    if cmd == "AT+WMAXSTA?":
        m = find(MAXSTA_RE)
        return {"max_num_sta": int(m.group(1))} if m else {}
    if cmd == "AT+WAUTHCTRL?":
        m = find(AUTHCTRL_RE)
        if not m:
            return {}
        on, slot, lo, hi, sc = (int(x) for x in m.groups())
        return {"auth_ctrl": {"enable": bool(on), "slot": slot, "ti_min": lo, "ti_max": hi, "scale": sc} if on
                else {"enable": False}}
    if cmd == "AT+WRATECTRL?":
        m = find(RATECTRL_RE)
        return {"_rc": m.group(1) == "1"} if m else {}
    if cmd == "AT+WMCS?":
        m = find(MCS_RE)
        return {"_mcs_tx": int(m.group(1))} if m else {}
    if cmd == "AT+WTXPOWER?":
        m = find(TXPOWER_RE)
        if not m:
            return {}
        typ = m.group(3)
        tp = {"type": typ} if typ == "auto" else {"type": typ, "power": int(m.group(4))}
        return {"tx_power": tp, "_tx_power_now": int(m.group(1))}
    if cmd == "AT+WBSSMAXIDLE?":
        m = find(BSSMAXIDLE_RE)
        if not m:
            return {}
        p, r = int(m.group(1)), int(m.group(2))
        return {"bss_max_idle": {"period": 0} if not p else {"period": p, "retry": r}}
    if cmd == "AT+WBCMCMCS?":
        m = find(BCMCMCS_RE)
        return {"group_mcs": int(m.group(1))} if m else {}
    if cmd == "AT+WSIOBCMC?":
        m = find(WSIOBCMC_RE)
        return {"bcmc": int(m.group(1))} if m else {}
    if cmd == "AT+WGRPREKEY?":
        m = find(GRPREKEY_RE)
        return {"grp_rekey": int(m.group(1))} if m else {}
    if cmd == "AT+WPRESP?":
        m = find(PRESP_RE)
        if not m:
            return {}
        mode, k, n, growth, t_full, cap, ssid = (int(x) for x in m.groups())
        name = PRESP_MODES[mode] if mode < len(PRESP_MODES) else str(mode)
        p = {"mode": name, "k": k, "n": n} if name == "prob" else {"mode": name}
        # the rest of the policy, kept by a set: shown, never set here
        return {"presp": p, "_presp_more": {"k": k, "n": n, "growth": growth, "t_full": t_full, "rate_cap": cap,
                                            "ssid_filter": ssid}}
    return {}


def finish(device):
    """The queries' raw answers merged -> the device values by field (rate control + MCS as one `mcs`)."""
    d = dict(device)
    rc, tx = d.pop("_rc", None), d.pop("_mcs_tx", None)
    if rc is True:
        d["mcs"] = MCS_RC
    elif rc is False and tx is not None:
        d["mcs"] = tx
    return d


def config_values(root):
    """The config's [root] -> the SoftAP fields it sets (normalised where it parses; the password as given)."""
    out = {}
    for k in START_FIELDS:
        v = (root or {}).get(k)
        if v in (None, ""):
            continue
        try:
            out[k] = coerce(k, str(v)) if k != "password" else str(v)
        except Invalid:
            out[k] = str(v)
    return out


# -- the S1G channel plan per country (canopy/data/s1g_channels.json, tools/gen_channels.py from the firmware's
# umac/umac_s1g_channel.c): the channels AT+WSOFTAP takes in that country ---------------------------------------------
CHANNELS_FILE = "s1g_channels.json"
_plan = {}


def channel_plan():
    """The file as generated: {"countries": [{cc, name, channels: [{ch, mhz, bw, op, freq[, ext]}]}], "aliases"}."""
    path = os.path.join(paths.DATA_PKG_DIR, CHANNELS_FILE)
    try:
        mt = os.stat(path).st_mtime
    except OSError:
        return {"countries": [], "aliases": {}}
    if _plan.get("mtime") != mt:
        with open(path, "r", encoding="utf-8") as f:
            _plan.update(mtime=mt, doc=json.load(f))
    return _plan["doc"]


def country_channels(cc):
    """The channels of a country code (KR = K2), None for a country the plan does not know."""
    doc = channel_plan()
    cc = (doc.get("aliases") or {}).get(cc, cc)
    for c in doc.get("countries") or []:
        if c["cc"] == cc:
            return c["channels"]
    return None


def check_channel(cc, freq):
    """None when freq (<MHz>@<bw>) is a channel of country cc (or the plan does not know cc), else the reason."""
    chans = country_channels(cc)
    if chans is None or not freq:
        return None
    if any(c["freq"] == freq for c in chans):
        return None
    return "not a channel of %s (Settings -> Root AP lists them)" % cc



# -- the channel switch (POST /api/root/csa): AT+WSIO="CSA",<count>,<non-S1G channel> (atcmd_wsio.c _atcmd_wsio_csa(),
# docs/atcmd_wsio.md): the running root SoftAP announces the switch in its beacons, <count> beacons later it moves -
# at the target channel's bandwidth - and its tree with it, associated (every relay counts the same count down to its
# own children; a relay with its beacon off does not move: its rejoin finds the tree again). count 1..255, "a few
# beacons per hop" (5 hops: 15). The channel is the plan's non-S1G number of the S1G channel ("csa",
# tools/gen_channels.py). The root rewrites its own fast connect record at the move; the host's saved SoftAP channel
# is its own: Canopy saves the new one as the next Start's.
CSA_COUNT_MIN, CSA_COUNT_MAX = 1, 255
CSA_BEACONS_PER_HOP = 3
CSA_COUNT_DEFAULT = 15


def csa_count_for(hops):
    """The default count for a tree `hops` deep: CSA_BEACONS_PER_HOP a hop, CSA_COUNT_DEFAULT at least."""
    return max(CSA_COUNT_DEFAULT, min(CSA_COUNT_MAX, CSA_BEACONS_PER_HOP * int(hops or 0)))


def csa_channel(cc, freq):
    """(the non-S1G channel AT+WSIO="CSA" takes for freq in country cc, None) or (None, why not)."""
    chans = country_channels(cc)
    if chans is None:
        return None, "the channel plan does not know country %s" % cc
    for c in chans:
        if c["freq"] == freq:
            if not c.get("csa"):
                return None, "%s has no channel switch number in the plan" % freq
            return c["csa"], None
    return None, "not a channel of %s (Settings -> Root AP lists them)" % cc


def csa_command(count, ch):
    return 'AT+WSIO="CSA",%d,%d' % (count, ch)


# -- the root's tree settings in NVS (POST /api/root/wsiocfg): AT+WSIOCFG="save" | "load" | "reset" (atcmd_wsio_cfg.c
# _atcmd_wsio_cfg_op()) -> +WSIOCFG:"<op>",<keys> OK. save: every root key as in force saved; load: the saved ones in
# force now; reset: every saved setting erased - a node's saved earlier on this module too (cfg_nvs_erase()) - and the
# root's keys back to their defaults now. ERROR +WSIOCFG:<code> (4 the NVS, 5 no memory).
WSIOCFG_OPS = ("save", "load", "reset")
WSIOCFG_OP_RE = re.compile(r'\+WSIOCFG:"(save|load|reset)",(-?\d+)')


def wsiocfg_command(op):
    return 'AT+WSIOCFG="%s"' % op


def parse_wsiocfg_op(lines):
    """The reply's +WSIOCFG:"<op>",<keys> -> keys (None when the line is not there)."""
    for ln in lines or []:
        m = WSIOCFG_OP_RE.search(str(ln))
        if m:
            return int(m.group(2))
    return None
