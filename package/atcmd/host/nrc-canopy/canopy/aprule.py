"""A relay's SoftAP MAC -> its STA MAC (Settings -> Relay MAC; data_dir/ap_rule.json; GET / POST /api/aprule).

A relay is one device with two MACs: its STA (the node: what reports, what the root lists) and its SoftAP (the
parent its children report as their BSSID). When nothing says which SoftAP is whose (the SDK node info of an ATCMD
root carries no SoftAP MAC), a child's parent stays an unknown placeholder "? cd:cf:74" next to the relay node
1c:e8:9e:cd:cf:75. The user's rule says how the two relate on this fleet; a placeholder whose rule-mapped STA MAC is a
known node is that node (its children are drawn under it), an unknown mapped MAC leaves the placeholder as it is, and
the root's own SoftAP is never mapped (its other vif is not a node).

    kind     value   STA from the SoftAP MAC                       e.g.
    offset   N       the last octet + N (mod 256; N = -128..127)   +1: 1c:e8:9e:cd:cf:74 -> 1c:e8:9e:cd:cf:75
    xor      X       the last octet ^ X (X = 1..255)               0x01: ..:74 -> ..:75, ..:75 -> ..:74
    la       -       the first octet without bit 0x02 (the SoftAP is the STA with the locally administered bit set)
                                                                   8a:57:1d:f1:e0:f1 -> 88:57:1d:f1:e0:f1
    none     -       no rule: only a report's own SoftAP MAC places a relay

Without the file: offset +1 (as observed on this fleet: cf:74 -> cf:75, d3:6c -> d3:6d).
"""
import re

from . import paths

KINDS = ("offset", "xor", "la", "none")
DEFAULT = {"kind": "offset", "value": 1}
MAC_RE = re.compile(r"^[0-9a-f]{2}(:[0-9a-f]{2}){5}$")


class RuleError(ValueError):
    pass


def validate(rule):
    """A rule from a request -> {"kind", "value"}; RuleError with the reason."""
    if not isinstance(rule, dict):
        raise RuleError("rule: an object {kind, value}")
    kind = str(rule.get("kind") or "").strip().lower()
    if kind not in KINDS:
        raise RuleError("kind: one of %s" % ", ".join(KINDS))
    if kind in ("la", "none"):
        return {"kind": kind, "value": None}
    v = rule.get("value")
    if isinstance(v, bool):
        raise RuleError("value: a number")
    try:
        n = v if isinstance(v, int) else int(str(v).strip(), 0)
    except (TypeError, ValueError):
        raise RuleError("value: a number (%s)" % ("-128..127, e.g. 1 or -1" if kind == "offset" else "1..255, e.g. 0x01"))
    if kind == "offset" and not (-128 <= n <= 127 and n != 0):
        raise RuleError("value: -128..127, not 0")
    if kind == "xor" and not 1 <= n <= 255:
        raise RuleError("value: 1..255")
    return {"kind": kind, "value": n}


def sta_of(rule, ap):
    """The STA MAC the rule gives for a SoftAP MAC (lower case, colons), None when it gives none."""
    if not rule or not ap or not MAC_RE.match(ap):
        return None
    b = [int(x, 16) for x in ap.split(":")]
    k = rule.get("kind")
    if k == "offset":
        b[5] = (b[5] + int(rule["value"])) % 256
    elif k == "xor":
        b[5] ^= int(rule["value"])
    elif k == "la":
        if not b[0] & 0x02:
            return None                       # not a locally administered address: no STA behind it by this rule
        b[0] &= ~0x02
    else:
        return None
    sta = ":".join("%02x" % x for x in b)
    return None if sta == ap else sta


def ap_of(rule, sta):
    """The SoftAP MAC the rule gives for a relay's STA MAC (its inverse; lower case, colons), None when it gives
    none."""
    if not rule or not sta or not MAC_RE.match(sta):
        return None
    b = [int(x, 16) for x in sta.split(":")]
    k = rule.get("kind")
    if k == "offset":
        b[5] = (b[5] - int(rule["value"])) % 256
    elif k == "xor":
        b[5] ^= int(rule["value"])
    elif k == "la":
        if b[0] & 0x02:
            return None
        b[0] |= 0x02
    else:
        return None
    ap = ":".join("%02x" % x for x in b)
    return None if ap == sta else ap


def describe(rule):
    """The rule in one line: "STA = SoftAP + 1 (last octet)"."""
    k = (rule or {}).get("kind")
    if k == "offset":
        return "STA = SoftAP %+d (last octet)" % rule["value"]
    if k == "xor":
        return "STA = SoftAP ^ 0x%02x (last octet)" % rule["value"]
    if k == "la":
        return "STA = SoftAP without bit 0x02 of the first octet"
    return "none"


def load():
    """The rule in force: data_dir/ap_rule.json, else DEFAULT; a damaged file is set aside (DEFAULT)."""
    v, _ = paths.load_json_guarded(paths.AP_RULE_FILE, dict)
    if v is None:
        return dict(DEFAULT), False
    try:
        return validate(v.get("rule") or v), True
    except RuleError:
        paths.warn("%s: not a rule; the default (%s) in force" % (paths.AP_RULE_FILE, describe(DEFAULT)))
        return dict(DEFAULT), False


def save(rule):
    paths.write_json(paths.AP_RULE_FILE, {"rule": rule})
