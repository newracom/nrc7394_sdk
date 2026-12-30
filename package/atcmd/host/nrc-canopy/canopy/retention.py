"""How long Canopy keeps its files, set from the UI (Settings > Data and logs): the session recordings ([record]
keep_days / max_mb / min_free_mb), the link history ([history] days / max_mb) and the audit log ([audit] keep_months /
max_mb). The config file's values stay the base; what an admin sets is kept in data_dir/retention.json and wins over
them at the next start too - /etc/nrc-canopy.conf is never written. Every value applies at once (api.py
Api.retention_apply: the keepers' limits and a clean-up pass).
"""
import os

from . import audit, history, paths, recorder

# key -> (config section, config option, low, high, the module's default, unit)
FIELDS = {
    "record.keep_days": ("record", "keep_days", 0, 3650, recorder.DEFAULT_KEEP_DAYS, "d"),
    "record.max_mb": ("record", "max_mb", 10, 100000, recorder.DEFAULT_MAX_MB, "MB"),
    "record.min_free_mb": ("record", "min_free_mb", 0, 100000, recorder.DEFAULT_MIN_FREE_MB, "MB"),
    "history.days": ("history", "days", 1, 3650, history.DEFAULT_DAYS, "d"),
    "history.max_mb": ("history", "max_mb", 10, 100000, history.DEFAULT_MAX_MB, "MB"),
    "audit.keep_months": ("audit", "keep_months", 1, 120, audit.DEFAULT_KEEP_MONTHS, "mo"),
    "audit.max_mb": ("audit", "max_mb", 1, 10000, audit.DEFAULT_MAX_MB, "MB"),
}
ORDER = ("record.keep_days", "record.max_mb", "record.min_free_mb", "history.days", "history.max_mb",
         "audit.keep_months", "audit.max_mb")


def path():
    return os.path.join(paths.DATA_DIR, "retention.json")


def _num(v):
    """A whole number (an int, a numeric string, a float without a fraction) or None."""
    if isinstance(v, bool):
        return None
    try:
        f = float(v)
    except (TypeError, ValueError):
        return None
    return int(f) if f == int(f) else None


def conf_values(defaults):
    """The config file's values (else the modules' defaults) -> {key: number}."""
    out = {}
    for k, (sec, opt, lo, hi, dflt, _) in FIELDS.items():
        v = _num(((defaults or {}).get(sec) or {}).get(opt))
        out[k] = v if v is not None and lo <= v <= hi else dflt
    return out


def load():
    """data_dir/retention.json -> {key: number} (the valid entries; a damaged file is set aside)."""
    d, _ = paths.load_json_guarded(path(), dict)
    out = {}
    for k, v in (d or {}).items():
        n = _num(v)
        if k in FIELDS and n is not None and FIELDS[k][2] <= n <= FIELDS[k][3]:
            out[k] = n
    return out


def overlay(defaults, saved):
    """The saved values into the config's sections (defaults: the parsed config), before the keepers are made."""
    for k, v in saved.items():
        sec, opt = FIELDS[k][0], FIELDS[k][1]
        defaults.setdefault(sec, {})
        defaults[sec] = dict(defaults[sec] or {}, **{opt: str(v)})
    return defaults


def validate(changes):
    """{key: number | None (back to the config's)} -> (clean {key: number | None}, errors {key: reason})."""
    clean, errs = {}, {}
    if not isinstance(changes, dict) or not changes:
        return {}, {"values": "{key: number | null}"}
    for k, v in changes.items():
        if k not in FIELDS:
            errs[k] = "unknown"
            continue
        if v is None or v == "":
            clean[k] = None
            continue
        n = _num(v)
        lo, hi = FIELDS[k][2], FIELDS[k][3]
        if n is None:
            errs[k] = "a whole number"
        elif not lo <= n <= hi:
            errs[k] = "%d..%d" % (lo, hi)
        else:
            clean[k] = n
    return clean, errs


def save(saved):
    paths.write_json(path(), {k: saved[k] for k in ORDER if k in saved})


def describe(conf, saved, current):
    """GET /api/data/usage "retention": each field's range, the config's value, the saved one and what runs."""
    return {"file": path(), "fields": [
        {"key": k, "min": FIELDS[k][2], "max": FIELDS[k][3], "unit": FIELDS[k][5], "conf": conf.get(k),
         "saved": saved.get(k), "value": current.get(k)} for k in ORDER]}
