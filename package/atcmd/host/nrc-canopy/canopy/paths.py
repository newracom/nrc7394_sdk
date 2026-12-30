"""Where the UI and the run-time data live.

The package sits next to static/ (the repository, and /usr/lib/nrc-canopy in the deb). Run-time data (sessions/,
whitelist.csv, profiles/, labels.json, root_conf.json, fw/, alerts.json, history/, snapshots/,
floorplan/) goes to data_dir: the repository root unless
the config or --data-dir says otherwise (the deb: /var/lib/nrc-canopy). configure() runs once at start, before the
model is built.
"""
import json
import os
import shutil
import sys
import time

PKG_DIR = os.path.dirname(os.path.abspath(__file__))
BASE_DIR = os.path.dirname(PKG_DIR)

STATIC_DIR = os.path.join(BASE_DIR, "static")
DATA_DIR = BASE_DIR
SESSION_DIR = os.path.join(DATA_DIR, "sessions")
WHITELIST_FILE = os.path.join(DATA_DIR, "whitelist.csv")
PROFILE_DIR = os.path.join(DATA_DIR, "profiles")
LABELS_FILE = os.path.join(DATA_DIR, "labels.json")
ROOT_CONF_FILE = os.path.join(DATA_DIR, "root_conf.json")
IFACE_FILE = os.path.join(DATA_DIR, "interface.json")  # the last UI connect (Api.remember_iface)
FW_DIR = os.path.join(DATA_DIR, "fw")                # the firmware library (canopy/fwlib.py)
ALERTS_FILE = os.path.join(DATA_DIR, "alerts.json")  # alert rules and SMTP settings (canopy/alerts.py)
HISTORY_DIR = os.path.join(DATA_DIR, "history")      # link history, a file a day (canopy/history.py)
SNAPSHOT_DIR = os.path.join(DATA_DIR, "snapshots")   # saved tree snapshots (diff)
FLOORPLAN_DIR = os.path.join(DATA_DIR, "floorplan")  # floor plans: images and node positions (canopy/floorplan.py)
AP_RULE_FILE = os.path.join(DATA_DIR, "ap_rule.json")  # a relay's SoftAP MAC -> its STA MAC (canopy/aprule.py)
POLL_FILE = os.path.join(DATA_DIR, "poll.json")        # the AT poll periods set from the UI (canopy/control.py)
REPORT_FILE = os.path.join(DATA_DIR, "report.json")    # the tree's report settings sent last (canopy/control.py)
DATA_PKG_DIR = os.path.join(PKG_DIR, "data")       # read-only data shipped with the package (setting keys)


def configure(data_dir=None, static_dir=None):
    global STATIC_DIR, DATA_DIR, SESSION_DIR, WHITELIST_FILE, PROFILE_DIR, LABELS_FILE, ROOT_CONF_FILE, FW_DIR, IFACE_FILE
    global ALERTS_FILE, HISTORY_DIR, SNAPSHOT_DIR, FLOORPLAN_DIR, AP_RULE_FILE, POLL_FILE, REPORT_FILE
    if static_dir:
        STATIC_DIR = os.path.abspath(os.path.expanduser(static_dir))
    if data_dir:
        DATA_DIR = os.path.abspath(os.path.expanduser(data_dir))
        os.makedirs(DATA_DIR, exist_ok=True)
    SESSION_DIR = os.path.join(DATA_DIR, "sessions")
    WHITELIST_FILE = os.path.join(DATA_DIR, "whitelist.csv")
    PROFILE_DIR = os.path.join(DATA_DIR, "profiles")
    LABELS_FILE = os.path.join(DATA_DIR, "labels.json")
    ROOT_CONF_FILE = os.path.join(DATA_DIR, "root_conf.json")
    IFACE_FILE = os.path.join(DATA_DIR, "interface.json")
    FW_DIR = os.path.join(DATA_DIR, "fw")
    ALERTS_FILE = os.path.join(DATA_DIR, "alerts.json")
    HISTORY_DIR = os.path.join(DATA_DIR, "history")
    SNAPSHOT_DIR = os.path.join(DATA_DIR, "snapshots")
    FLOORPLAN_DIR = os.path.join(DATA_DIR, "floorplan")
    AP_RULE_FILE = os.path.join(DATA_DIR, "ap_rule.json")
    POLL_FILE = os.path.join(DATA_DIR, "poll.json")
    REPORT_FILE = os.path.join(DATA_DIR, "report.json")


def build_id():
    """The BUILD file packaging/build_deb.sh writes next to the package (e.g. "SDK 1.3.7-rc1.c72 (62f79d8)");
    None when run from a source tree."""
    try:
        with open(os.path.join(BASE_DIR, "BUILD"), "r", encoding="utf-8") as f:
            return f.readline().strip() or None
    except OSError:
        return None


def read_json(path, default=None):
    try:
        with open(path, "r", encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return default


def warn(text):
    sys.stderr.write("canopy: warning: %s\n" % text)
    sys.stderr.flush()


def set_aside(path, why, copy=False):
    """Keep a damaged data file as <path>.corrupt-<YYYYmmdd-HHMMSS>: moved (copy=False: the next save writes a fresh
    file next to it) or copied (the file stays where it is). -> the new name, None when that failed."""
    dst = base = "%s.corrupt-%s" % (path, time.strftime("%Y%m%d-%H%M%S"))
    n = 1
    while os.path.exists(dst):
        dst = "%s-%d" % (base, n)
        n += 1
    try:
        if copy:
            shutil.copy2(path, dst)
        else:
            os.replace(path, dst)
    except OSError as e:
        warn("%s: %s; could not keep a copy (%s)" % (path, why, e))
        return None
    warn("%s: %s; kept as %s" % (path, why, dst))
    return dst


def load_json_guarded(path, kind=dict):
    """Read a data file that a later save rewrites whole (labels.json, root_conf.json). -> (value, writable).
    Missing: (None, True). Not JSON or not a `kind`: moved aside (set_aside) and (None, True), so the next save does
    not destroy what was in it; (None, False) when it could not be moved - the caller must then not save over it."""
    try:
        with open(path, "r", encoding="utf-8") as f:
            text = f.read()
    except FileNotFoundError:
        return None, True
    except ValueError:                            # not UTF-8
        return None, set_aside(path, "not UTF-8 text") is not None
    except OSError as e:                          # there but unreadable (permissions): leave it alone
        warn("%s: %s; not overwriting it" % (path, e))
        return None, False
    try:
        obj = json.loads(text)
    except ValueError as e:
        return None, set_aside(path, "not JSON (%s)" % e) is not None
    if not isinstance(obj, kind):
        return None, set_aside(path, "not a JSON %s" % ("object" if kind is dict else kind.__name__)) is not None
    return obj, True


def write_json(path, obj, mode=None):
    """Write through a temporary file and rename: a crash leaves the old file, never half a new one. mode (0o600 for
    a file with a secret in it): the temporary file is created with it, so the secret is never readable to others."""
    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    tmp = path + ".tmp"
    if mode is None:
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(obj, f, ensure_ascii=False, indent=1)
    else:
        try:
            os.remove(tmp)                # a stale one keeps its own mode through O_CREAT
        except FileNotFoundError:
            pass
        fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, mode)
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump(obj, f, ensure_ascii=False, indent=1)
    os.replace(tmp, path)
    if mode is not None:
        try:
            os.chmod(path, mode)
        except OSError:
            pass
