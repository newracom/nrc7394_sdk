"""The ini configuration (/etc/nrc-canopy.conf in the deb; --config FILE).

Every key is optional: a missing file or key takes the default below, and a command-line option wins over both.
"""
import configparser
import os
import sys

DEFAULT_CONFIG_PATH = "/etc/nrc-canopy.conf"
DEFAULT_HTTP_PORT = 8090        # 8080 is left to other host programs

DEFAULTS = {
    "server": {
        "port": str(DEFAULT_HTTP_PORT),
        "bind": "127.0.0.1",
        # names a request's Host may carry besides this machine's own (loopback, hostname, hostname.local, the bind
        # address; any IP address with a wildcard bind): a DNS name pointed at the Pi, space or comma separated; *: any
        "hosts": "",
        "theme": "dark",
        "verbose": "no",
    },
    "interface": {
        # cli (a sample_wsio_tree root's console UART), at_uart (ATCMD over UART), at_spi (ATCMD over the Pi's HSPI through
        # wsio-console), sim, none
        "adapter": "none",
        "port": "",             # serial device, or the spidev device for at_spi
        "baud": "115200",
        "log_port": "",         # optional: a second UART whose lines go to the log (the root's debug console)
        "log_baud": "115200",
        "console": "wsio-console",      # at_spi: the wsio-console binary (PATH or an absolute path)
        "console_args": "-n -x",        # at_spi: keep the running SoftAP, log every frame's bytes
        "fifo": "",             # at_spi: talk to a wsio-console already running (its stdin FIFO ...)
        "log": "",              # ... and its log file) instead of starting one
        "tree_poll_s": "10",    # at_*: the root's node table (AT+WSIOTREE?, its memory) this often; 0 never
        "node_poll_s": "300",   # at_*: every node's SDK info (one air round trip each) spread over this; 0 never
        "node_poll_delay_s": "300",     # at_*: ... not before this long after the link up or a root restart
        "root_stat_poll_s": "60",       # at_*: the root's heap and counters (AT+WSIOSTAT?, its memory); 0 never
        "sta_info_poll_s": "300",       # at_*: the root side of each station's link (AT+WSTAINFO, its memory); 0 never
    },
    "app": {
        # what the nodes' application gives beyond the SDK (node info, reboot, clean, FOTA work on any node):
        # controls = the sample application's features the Send card offers - light (CTRL SET), ctrl (ping / reboot
        # as the app CTRL instead of the SDK node info / control); empty or none: an application without them
        "controls": "light",
        # 1: the AT poller asks every node for a LINKSTAT (the app's report request) instead of its SDK node info
        "linkstat_poll": "0",
        # the tree's hop max (NRC_WSIO_TREE_HOP_MAX, 4): a move's plan warns past it
        "hop_max": "4",
        # a Send's resend rounds when the request gives none (0..5): the unicast nodes without an ACK sent again;
        # empty: control.RESEND_DEFAULT (0, one try)
        "send_resend": "",
    },
    "canopy": {
        # a key no one reads (psk of before) is ignored
        "period": "",           # report period s; empty: 300 (sim 15)
        "record": "yes",
        "sim_nodes": "30",
    },
    "record": {
        # the session recordings (sessions/*.jsonl; [canopy] record turns them on): canopy/recorder.py
        "keep_days": "7",       # older files are removed (hourly)
        "max_mb": "100",        # the directory's cap: the oldest files go first
        "min_free_mb": "200",   # less free in data_dir: the recording stops (event center warning) until there is more
    },
    "auth": {
        # none: no login, every request may do everything (a LAN of its own; bind 127.0.0.1 otherwise)
        # basic: users in data_dir/users.json (python3 -m canopy --add-user NAME), roles viewer / operator / admin
        "mode": "none",
        "session_hours": "12",
    },
    # other roots' Canopy shown in this UI (canopy/sites.py): name = http://host:8090 [token]
    "sites": {},
    "audit": {
        # data_dir/audit/YYYYMM.jsonl: every request that changes something
        "keep_months": "12",
        "max_mb": "50",
    },
    "paths": {
        "data_dir": "",         # empty: the directory the canopy package sits in (a source checkout)
        "static_dir": "",
    },
    "history": {
        # link history (data_dir/history/YYYYMMDD.jsonl): the changes of every node's parent, hop, RSSI, status
        "enabled": "yes",
        "days": "14",           # files older than this are removed
        "max_mb": "200",        # the directory's cap: the oldest files go first (an SD card: keep it bounded)
        "rssi_step_db": "3",    # an RSSI is written when it moved this much since the value last written
    },
    "root": {
        # AT adapters, POST /api/root/start: the root SoftAP (sample_wsio_tree's network by default)
        "country": "US",
        "freq": "918.0@4",
        "ssid": "wsio_tree",
        "security": "wpa3-sae",
        "password": "wsio_tree_12345678",
        # canopy/rootauto.py: the root up without its SoftAP (fc clear + a reset, ...) and last wanted running ->
        # started again after the grace delay (a fast connect restore wins); 0 = never
        "auto_start": "1",
        "auto_start_after_s": "20",
        "auto_start_tries": "3",        # failures in a row before the critical event and the cool-down
        "auto_start_retry_s": "60",     # after a failed try, doubled each time
        "auto_start_cooldown_s": "1800",
    },
}


class Config(object):
    def __init__(self, path=None):
        self.cp = configparser.ConfigParser(interpolation=None)
        self.cp.read_dict(DEFAULTS)
        self.path = None
        self.loaded = False
        if path:
            self.path = path
            if os.path.isfile(path):
                with open(path, "r", encoding="utf-8") as f:
                    self.cp.read_file(f)
                self.loaded = True
            else:
                sys.stderr.write("canopy: config %s not found, using defaults\n" % path)

    def get(self, section, key, fallback=None):
        try:
            v = self.cp.get(section, key)
        except (configparser.NoSectionError, configparser.NoOptionError):
            return fallback
        v = v.strip()
        return v if v != "" else fallback

    def getint(self, section, key, fallback=None):
        v = self.get(section, key)
        try:
            return int(v) if v is not None else fallback
        except ValueError:
            return fallback

    def getfloat(self, section, key, fallback=None):
        v = self.get(section, key)
        try:
            return float(v) if v is not None else fallback
        except ValueError:
            return fallback

    def getbool(self, section, key, fallback=False):
        v = self.get(section, key)
        if v is None:
            return fallback
        return v.lower() in ("1", "yes", "true", "on")

    def section(self, section):
        return dict(self.cp.items(section)) if self.cp.has_section(section) else {}

    def as_dict(self):
        return {s: dict(self.cp.items(s)) for s in self.cp.sections()}
