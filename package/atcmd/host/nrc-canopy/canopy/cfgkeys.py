"""The tree settings' key table (canopy/data/wsio_cfg_keys.json, tools/gen_cfg_keys.py): validation, the command
per dialect, parsing what the root prints back.

    cli  wsio cfg                    -> "[WSIO-TREE] cfg <key> <value>[ (next start)]" per key
         wsio cfg <key> <value>      -> "... cfg <key> <value>", or "... cfg <key> <value>: unknown key or value
                                        out of range"
    at   AT+WSIOCFG?                 -> +WSIOCFG:"<key>",<value>,<live> per key, OK
         AT+WSIOCFG="<key>",<value>  -> OK | ERROR
"""
import json
import os
import re

from . import paths

KEYS_FILE = "wsio_cfg_keys.json"
CLI_CFG_RE = re.compile(r"\bcfg ([A-Za-z0-9_]+)\s+(\S+?)( \(next start\))?\s*$")
CLI_CFG_FAIL_RE = re.compile(r"\bcfg ([A-Za-z0-9_]+)(?: \S+)?: (unknown key.*)$")
AT_CFG_RE = re.compile(r'^\+WSIOCFG:"([A-Za-z0-9_]+)",("?)([^",]*)\2(?:,(\d))?\s*$')
OUI_RE = re.compile(r"^([0-9a-fA-F]{2}):?([0-9a-fA-F]{2}):?([0-9a-fA-F]{2})$")
NODE_KEY_ERROR = "a node's setting: the root's AT+WSIOCFG does not reach the nodes - set it on the nodes (Settings > " \
                 "Nodes > Node values: sample_wsio_tree's CTRL CFG)"
# ---- a node's keys over sample_wsio_tree's CTRL CFG (protocol.py APP_CTRL_CFG) ----------------------------------
# A key by its id (the generated table's "id"), a status id by "st.<name>" (the table's "status_ids"). The keys a
# remote SET does not write carry "remote_ro" (tools/gen_cfg_keys.py REMOTE_RO, kept by hand in sync with
# sample_wsio_tree multi_role_ctrl.c s_cfg_ro[]): refused here before anything goes on air.
ST_PREFIX = "st."
# a status id with "nv" (MR_CFG_NV_*: the node's fast connect, its relay's max children) is written too: its value
# saved for the next boot, NV_ERASE the saved one erased (the build's again)
NV_ERASE = -1
CFG_RO_ERROR = "not written remotely (the node's console still writes it): it can cut a node off its tree"
# "remote_unicast" (multi_role_ctrl.c s_cfg_unicast[], 0x89): a broadcast SET does not write the key - no node
# answers a broadcast, and a wrong value moves or drops the node; "remote_min": the lowest value a remote SET writes
CFG_UNICAST_ERROR = "not written by a broadcast (no node answers one): send it unicast, one node at a time"
BOOL_WORDS = {"1": True, "0": False, "on": True, "off": False, "true": True, "false": False, "yes": True, "no": False}

_cache = {}


def load():
    path = os.path.join(paths.DATA_PKG_DIR, KEYS_FILE)
    st = os.stat(path)
    if _cache.get("mtime") != st.st_mtime:
        with open(path, "r", encoding="utf-8") as f:
            doc = json.load(f)
        by_id = {k["id"]: k for k in doc["keys"] if isinstance(k.get("id"), int)}
        for s in doc.get("status_ids") or []:
            by_id[s["id"]] = dict(s, key=ST_PREFIX + s["name"], status=True)
        _cache.update(mtime=st.st_mtime, doc=doc, by_key={k["key"]: k for k in doc["keys"]}, by_id=by_id,
                      by_cfg={m["key"]: m for m in by_id.values()})
    return _cache["doc"]


def cfg_by_id(i):
    """A node key's or a status id's entry by its CTRL CFG id (status ids: key "st.<name>", status True), None."""
    load()
    return _cache["by_id"].get(i)


def cfg_name(i):
    """The name an id goes by in Canopy ("sig_min", "st.bmt"); an id the table does not know: "id<n>"."""
    m = cfg_by_id(i)
    return m["key"] if m else "id%d" % i


def node_cfg_keys():
    """The keys a node's CTRL CFG reaches: the ones with an id of a node's scope (node / both)."""
    return [m for m in all_keys() if isinstance(m.get("id"), int) and m.get("scope") in ("node", "both")]


def status_ids():
    load()
    return [m for m in _cache["by_id"].values() if m.get("status")]


def cfg_key(k):
    """A key of a node's CTRL CFG by name ("sig_min", "st.bmt") or id (24, "24", "0x80") -> its entry; ValueError
    with the reason (unknown, the root's own)."""
    load()
    m = None
    if isinstance(k, int) and not isinstance(k, bool):
        m = _cache["by_id"].get(k)
    else:
        s = str(k if k is not None else "").strip()
        m = _cache["by_cfg"].get(s)
        if m is None and re.match(r"^(0x[0-9a-fA-F]+|\d+)$", s):
            m = _cache["by_id"].get(int(s, 0))
    if m is None:
        raise ValueError("unknown key")
    if not m.get("status") and m.get("scope") not in ("node", "both"):
        raise ValueError("the root's own key (AT+WSIOCFG / Settings), not a node's")
    return m


def cfg_value(m, v, broadcast=False):
    """A SET value for a node key -> the i32 the frame carries; ValueError (a status id, a key not written remotely
    or - broadcast - not by a broadcast, out of the key's range) - checked before anything goes on air."""
    if m.get("remote_ro"):
        raise ValueError(CFG_RO_ERROR)
    if broadcast and m.get("remote_unicast"):
        raise ValueError(CFG_UNICAST_ERROR)
    if m.get("status") and m.get("nv"):
        # the node's own saved setting (MR_CFG_NV_*): its range, or -1 - the saved one erased, the build's again;
        # saved for the node's next boot either way (result NEXT)
        if isinstance(v, bool):
            raise ValueError("a number")
        try:
            n = int(v) if isinstance(v, int) else int(str(v).strip(), 0)
        except (TypeError, ValueError):
            raise ValueError("a number")
        lo, hi = m.get("range") or (0, 255)
        if n != NV_ERASE and not lo <= n <= hi:
            raise ValueError("%d..%d, or -1 (none saved: the build's)" % (lo, hi))
        return n
    if m.get("status"):
        raise ValueError("a status value: read only")
    if m["type"] == "oui":
        raise ValueError(CFG_RO_ERROR)
    v = int(coerce(m, v))
    if m.get("remote_min") is not None and v < m["remote_min"]:
        raise ValueError("%d or more remotely (%d: the node's console): it can cut a node off its tree"
                         % (m["remote_min"], v))
    return v


def meta(key):
    load()
    return _cache["by_key"].get(key)


def all_keys():
    return load()["keys"]


def node_key(m):
    """A node's own key (scope "node": Smart Connection's, the uplink's, the relay's): the root's AT+WSIOCFG does not
    reach the nodes, so the root's Settings neither shows nor sets one (the firmware's AT+WSIOCFG answers +WSIOCFG:3
    to it too); a sample_wsio_tree node takes it over its CTRL CFG (cfg_key / cfg_value, control.py action "cfg")."""
    return m.get("scope") == "node"


def root_keys():
    """The keys Settings shows and sets: the root's own (scope root / both) and the console's."""
    return [m for m in all_keys() if not node_key(m)]


def coerce(m, v):
    """A value from JSON or from the root's text -> the key's Python value; ValueError with the reason."""
    t = m["type"]
    if t == "bool":
        if isinstance(v, bool):
            return v
        if isinstance(v, int):
            if v in (0, 1):
                return bool(v)
            raise ValueError("0/1, on/off or true/false")
        b = BOOL_WORDS.get(str(v).strip().lower())
        if b is None:
            raise ValueError("0/1, on/off or true/false")
        return b
    if t == "oui":
        mo = OUI_RE.match(str(v).strip())
        if not mo:
            raise ValueError("an OUI, xx:xx:xx")
        return ":".join(g.lower() for g in mo.groups())
    if t == "str":
        s = str(v)
        if not s or len(s) > 63 or "\n" in s or "\r" in s:
            raise ValueError("1..63 characters, one line")
        return s
    if isinstance(v, bool):
        raise ValueError("a number")
    try:
        n = int(v) if isinstance(v, int) else int(str(v).strip(), 0)
    except (TypeError, ValueError):
        raise ValueError("a number")
    rng = m.get("range")
    if rng and not rng[0] <= n <= rng[1]:
        raise ValueError("%d..%d" % (rng[0], rng[1]))
    if m.get("enum") and n not in [e[0] for e in m["enum"]]:
        raise ValueError("one of %s" % ", ".join(str(e[0]) for e in m["enum"]))
    return n


def validate(changes):
    """{key: value} -> (normalised {key: value}, errors {key: reason}); a node's key is an error (node_key)."""
    out, errs = {}, {}
    if not isinstance(changes, dict) or not changes:
        return out, {"_": "changes: an object {key: value}"}
    for k, v in changes.items():
        m = meta(k)
        if m is None:
            errs[k] = "unknown key"
            continue
        if node_key(m):
            errs[k] = NODE_KEY_ERROR
            continue
        try:
            out[k] = coerce(m, v)
        except ValueError as e:
            errs[k] = str(e)
    return out, errs


def wire(m, v):
    """The value as the command takes it."""
    if m["type"] == "bool":
        return "1" if v else "0"
    return str(v)


def command(dialect, m, v):
    """The command that sets key m to v in that dialect, None when there is none (a FW gap / a local key)."""
    if m.get("source") == "console":
        return None
    if dialect not in (m.get("dialects") or []):
        return None
    if m.get("write", {}).get(dialect):
        return m["write"][dialect].format(key=m["key"], value=wire(m, v))
    if dialect == "cli":
        return "wsio cfg %s %s" % (m["key"], wire(m, v))
    val = '"%s"' % wire(m, v) if m["type"] == "oui" else wire(m, v)
    return 'AT+WSIOCFG="%s",%s' % (m["key"], val)


def read_commands(dialect, only=None):
    """The commands that read the keys in force: [(cmd, keys it answers or None for the WSIOCFG table)]. only: the
    keys wanted (None: every key) - the table when one of them is the table's, a key's own command when it is
    wanted; none of the root's among them (Canopy's own keys): no command."""
    own = {m["key"]: (m.get("read") or {}).get(dialect) for m in root_keys()}
    cmds = []
    if only is None or any(m["key"] in only and m["source"] == "wsio_cfg" and not own[m["key"]] for m in root_keys()):
        cmds.append(("wsio cfg" if dialect == "cli" else "AT+WSIOCFG?", None))
    for m in root_keys():
        if own[m["key"]] and (only is None or m["key"] in only):
            cmds.append((own[m["key"]]["cmd"], [m["key"]]))
    return cmds


def parse_values(dialect, lines, keys=None):
    """Reply lines -> {key: {"value", "live"}}; keys: the extra keys a dedicated read command answers."""
    out = {}
    if keys:
        for k in keys:
            m = meta(k)
            rx = re.compile(m["read"][dialect]["re"])
            for ln in lines:
                mo = rx.search(ln.strip())
                if mo:
                    try:
                        out[k] = {"value": coerce(m, mo.group(1)), "live": m.get("live")}
                    except ValueError:
                        out[k] = {"value": mo.group(1), "live": m.get("live"), "unparsed": True}
                    break
        return out
    for ln in lines:
        s = ln.strip()
        if dialect == "cli":
            mo = CLI_CFG_RE.search(s)
            if not mo or s.endswith(":"):
                continue
            # the full listing marks the start settings " (next start)"; the rest take effect at once
            k, raw, live = mo.group(1), mo.group(2), not mo.group(3)
        else:
            mo = AT_CFG_RE.match(s)
            if not mo:
                continue
            k, raw = mo.group(1), mo.group(3)
            live = None if mo.group(4) is None else mo.group(4) == "1"
        m = meta(k)
        if m is None:
            out[k] = {"value": raw, "live": live, "unknown": True}
            continue
        try:
            out[k] = {"value": coerce(m, raw), "live": live}
        except ValueError:
            out[k] = {"value": raw, "live": live, "unparsed": True}
    return out


def cli_set_failed(lines, key):
    """A CLI `wsio cfg <key> <value>` reply that refuses it -> the reason, else None."""
    for ln in lines:
        mo = CLI_CFG_FAIL_RE.search(ln.strip())
        if mo and mo.group(1) == key:
            return mo.group(2)
        if "unknown command" in ln.lower() or "usage: wsio" in ln.lower():
            return ln.strip()
    return None
