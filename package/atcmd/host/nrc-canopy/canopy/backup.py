"""Backup and restore of what an operator made in data_dir: GET /api/backup (a zip), POST /api/restore (a zip in: the
dry run lists its items against what is here, then the chosen items are written, after an automatic backup of the
current state in data_dir/backups/).

    manifest.json                 {"format": "canopy-backup", "version": 1, "created", "canopy", "host", "items",
                                   "masked", "images"}
    config/nrc-canopy.conf        the config in use (secrets "****" when masked); listed by a restore, never written
    data/labels.json alerts.json users.json sites.json root_conf.json whitelist.csv ap_rule.json
    data/profiles/<name>.json  data/snapshots/<name>.json  data/floorplan/<name>.json [+ <name>.png|jpg|svg]

users.json carries password hashes only. Masked (the default): the SMTP password in alerts.json, the site tokens in
sites.json and the root SoftAP password saved in root_conf.json are "****", and a restore keeps the ones here. A
restore merges by file: a profile, snapshot or floor plan of the same name is replaced, the others stay. 64 MiB at
most either way.

Before a restore writes, the current state goes to data_dir/backups/auto-<time>.zip; a state too large for that is
saved without the floor plan images, or not at all, with a warning instead of a refused restore.
"""
import io
import json
import os
import re
import socket
import time
import zipfile
import zlib

from . import __version__, paths

MAX_BYTES = 64 * 1024 * 1024
MAX_ENTRIES = 5000
AUTO_KEEP = 5
MASK = "****"
FORMAT = "canopy-backup"
NAME = r"[A-Za-z0-9_-][A-Za-z0-9_.-]{0,63}"
SINGLE = {"labels": "labels.json", "alerts": "alerts.json", "users": "users.json", "sites": "sites.json",
          "root_conf": "root_conf.json", "whitelist": "whitelist.csv", "ap_rule": "ap_rule.json"}
MULTI = {"profiles": ("profiles", re.compile(r"^(%s)\.json$" % NAME)),
         "snapshots": ("snapshots", re.compile(r"^(%s)\.json$" % NAME)),
         "floorplans": ("floorplan", re.compile(r"^(%s)\.(json|png|jpg|svg)$" % NAME))}
# labels.json carries the groups and notes too
ITEMS = ("labels", "profiles", "alerts", "floorplans", "snapshots", "users", "sites", "whitelist", "root_conf",
         "ap_rule", "config")
SECRET_ITEMS = ("alerts", "sites", "root_conf")       # their secrets "****" in a masked backup
CONF_SECRET_RE = re.compile(r"^\s*(password|psk|token|secret|smtp_password)\s*=", re.I)


class BackupError(Exception):
    def __init__(self, code, text, status=400):
        Exception.__init__(self, text)
        self.code = code
        self.status = status


SECTION_RE = re.compile(r"^\s*\[([^\]]+)\]")
USERINFO_RE = re.compile(r"^([A-Za-z][A-Za-z0-9+.-]*://)[^/@\s]*@")


def _mask_site(value):
    """A [sites] value "URL [token]": the token after the URL and a user:password@ in the URL masked."""
    parts = value.split()
    if not parts:
        return value
    url = USERINFO_RE.sub(lambda m: m.group(1) + MASK + "@", parts[0])
    return " ".join([url] + ([MASK] if len(parts) > 1 else []))


def _mask_conf(text):
    """The config with its secrets "****": password / psk / token / secret keys anywhere, and in [sites] every
    value's token and URL credentials (name = URL [token])."""
    out, section = [], ""
    for ln in text.splitlines():
        s = SECTION_RE.match(ln)
        if s:
            section = s.group(1).strip().lower()
            out.append(ln)
            continue
        m = CONF_SECRET_RE.match(ln)
        if m and ln.split("=", 1)[1].strip():
            out.append(ln[:ln.index("=") + 1] + " " + MASK)
        elif section == "sites" and "=" in ln and not ln.lstrip().startswith(("#", ";")):
            k, v = ln.split("=", 1)
            out.append("%s= %s" % (k, _mask_site(v.strip())) if v.strip() else ln)
        else:
            out.append(ln)
    return "\n".join(out) + "\n"


def _read(path):
    try:
        with open(path, "rb") as f:
            return f.read()
    except OSError:
        return None


def _mask_json(item, data):
    """alerts.json: the SMTP password; sites.json: the tokens; root_conf.json: the saved SoftAP password."""
    try:
        d = json.loads(data.decode("utf-8"))
    except (ValueError, UnicodeDecodeError):
        return data
    if item == "alerts" and isinstance(d.get("smtp"), dict) and d["smtp"].get("password"):
        d["smtp"]["password"] = MASK
    if item == "sites" and isinstance(d.get("sites"), dict):
        for s in d["sites"].values():
            if isinstance(s, dict) and s.get("token"):
                s["token"] = MASK
    if item == "root_conf" and isinstance(d.get("user"), dict) and d["user"].get("password"):
        d["user"]["password"] = MASK
    return json.dumps(d, ensure_ascii=False, indent=1).encode("utf-8")


def build(config_path=None, mask=True, images=True):
    """-> (zip bytes, manifest)."""
    buf = io.BytesIO()
    items, total = {}, 0
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as z:
        def add(arc, data, item):
            nonlocal total
            total += len(data)
            if total > MAX_BYTES:
                raise BackupError("TOO_LARGE", "the backup would be over %d MiB (leave the floor plan images out)" %
                                  (MAX_BYTES // 1048576), 413)
            z.writestr(arc, data)
            items[item] = items.get(item, 0) + 1
        for item, fn in SINGLE.items():
            data = _read(os.path.join(paths.DATA_DIR, fn))
            if data is not None:
                add("data/" + fn, _mask_json(item, data) if mask and item in SECRET_ITEMS else data, item)
        for item, (sub, rx) in MULTI.items():
            d = os.path.join(paths.DATA_DIR, sub)
            if not os.path.isdir(d):
                continue
            for n in sorted(os.listdir(d)):
                m = rx.match(n)
                if not m or (item == "floorplans" and not images and m.group(2) != "json"):
                    continue
                data = _read(os.path.join(d, n))
                if data is not None:
                    add("data/%s/%s" % (sub, n), data, item)
        if config_path and os.path.isfile(config_path):
            data = _read(config_path)
            if data is not None:
                text = data.decode("utf-8", "replace")
                add("config/nrc-canopy.conf", (_mask_conf(text) if mask else text).encode("utf-8"), "config")
        man = {"format": FORMAT, "version": 1, "created": time.time(), "canopy": __version__,
               "host": socket.gethostname(), "items": items, "masked": bool(mask), "images": bool(images)}
        z.writestr("manifest.json", json.dumps(man, indent=1))
    return buf.getvalue(), man


def _item_of(name):
    """A zip entry -> (item, path under data_dir or None for config), or (None, None) when not one of ours."""
    if name == "config/nrc-canopy.conf":
        return "config", None
    if not name.startswith("data/"):
        return None, None
    rel = name[5:]
    for item, fn in SINGLE.items():
        if rel == fn:
            return item, fn
    for item, (sub, rx) in MULTI.items():
        if rel.startswith(sub + "/") and rx.match(rel[len(sub) + 1:]):
            return item, rel
    return None, None


def read(data):
    """A backup zip -> (manifest, {item: [(arcname, rel, bytes)]}, skipped names). BackupError when not one."""
    if len(data) > MAX_BYTES:
        raise BackupError("TOO_LARGE", "at most %d MiB" % (MAX_BYTES // 1048576), 413)
    try:
        z = zipfile.ZipFile(io.BytesIO(data))
        infos = z.infolist()
    except (zipfile.BadZipFile, ValueError, OSError) as e:
        raise BackupError("INVALID", "not a zip file (%s)" % e)
    if len(infos) > MAX_ENTRIES or sum(i.file_size for i in infos) > MAX_BYTES:
        raise BackupError("TOO_LARGE", "the zip unpacks to more than %d MiB or %d files" % (
            MAX_BYTES // 1048576, MAX_ENTRIES), 413)
    try:
        man = json.loads(z.read("manifest.json").decode("utf-8"))
    except (KeyError, ValueError, UnicodeDecodeError, zipfile.BadZipFile, zlib.error, NotImplementedError,
            RuntimeError, EOFError):
        raise BackupError("INVALID", "no readable manifest.json: not a Canopy backup")
    if not isinstance(man, dict) or man.get("format") != FORMAT:
        raise BackupError("INVALID", "manifest.json: not a Canopy backup")
    items, skipped = {}, []
    for i in infos:
        if i.filename == "manifest.json" or i.is_dir():
            continue
        item, rel = _item_of(i.filename)
        if item is None:
            skipped.append(i.filename)
            continue
        try:
            items.setdefault(item, []).append((i.filename, rel, z.read(i)))
        except (zipfile.BadZipFile, zlib.error, NotImplementedError, RuntimeError, EOFError, ValueError) as e:
            # a damaged entry (CRC, truncated deflate), an unknown compression, an encrypted one
            raise BackupError("INVALID", "%s: cannot be read (%s)" % (i.filename, e))
    return man, items, skipped


def _state(rel, data):
    cur = _read(os.path.join(paths.DATA_DIR, rel))
    return "new" if cur is None else ("same" if cur == data else "differs")


def plan(data):
    """The dry run: every item with its files and how they compare to what is here."""
    man, items, skipped = read(data)
    out = []
    for item in ITEMS:
        files = items.get(item)
        if not files:
            continue
        e = {"item": item, "files": len(files), "bytes": sum(len(f[2]) for f in files), "new": 0, "same": 0,
             "differs": 0, "errors": [], "restorable": item != "config"}
        for arc, rel, b in files:
            if rel is None:
                continue
            if rel.endswith(".json"):
                try:
                    json.loads(b.decode("utf-8"))
                except (ValueError, UnicodeDecodeError):
                    e["errors"].append("%s: not JSON" % arc)
                    continue
            e[_state(rel, b)] += 1
        if e["errors"]:
            e["restorable"] = False
        e["state"] = "read_only" if item == "config" else ("same" if not e["new"] and not e["differs"]
                                                           else "differs" if e["differs"] else "new")
        out.append(e)
    return man, items, out, skipped


def _keep_secret(item, data):
    """A masked secret in the backup: the one here stays."""
    if item not in SECRET_ITEMS:
        return data
    try:
        d = json.loads(data.decode("utf-8"))
        cur = json.loads((_read(os.path.join(paths.DATA_DIR, SINGLE[item])) or b"{}").decode("utf-8"))
    except (ValueError, UnicodeDecodeError):
        return data
    if item == "alerts" and isinstance(d.get("smtp"), dict) and d["smtp"].get("password") == MASK:
        d["smtp"]["password"] = ((cur.get("smtp") or {}).get("password")) or ""
    if item == "sites" and isinstance(d.get("sites"), dict):
        for n, s in d["sites"].items():
            if isinstance(s, dict) and s.get("token") == MASK:
                s["token"] = (((cur.get("sites") or {}).get(n)) or {}).get("token") or ""
    if item == "root_conf" and isinstance(d.get("user"), dict) and d["user"].get("password") == MASK:
        pw = (cur.get("user") or {}).get("password") if isinstance(cur.get("user"), dict) else None
        if pw:
            d["user"]["password"] = pw
        else:
            d["user"].pop("password")           # none here: the config's [root] password again
    return json.dumps(d, ensure_ascii=False, indent=1).encode("utf-8")


def _write(rel, data):
    p = os.path.join(paths.DATA_DIR, rel)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    tmp = p + ".tmp"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, p)
    if rel in ("users.json", "sites.json", "alerts.json", "root_conf.json"):
        try:
            os.chmod(p, 0o600)
        except OSError:
            pass


def auto_backup(config_path=None, images=True):
    """The current state before a restore: data_dir/backups/auto-<time>.zip (the last AUTO_KEEP kept), written to a
    temporary name and renamed (a crash leaves no half zip among them). -> its name."""
    d = os.path.join(paths.DATA_DIR, "backups")
    os.makedirs(d, exist_ok=True)
    data, _ = build(config_path, mask=False, images=images)
    stamp, k = time.strftime("%Y%m%d-%H%M%S"), 1
    name = "auto-%s.zip" % stamp
    while os.path.exists(os.path.join(d, name)):     # two restores in one second: keep both
        k += 1
        name = "auto-%s-%d.zip" % (stamp, k)
    p = os.path.join(d, name)
    tmp = p + ".tmp"
    try:
        fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
        with os.fdopen(fd, "wb") as f:
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, p)
    except OSError:
        try:
            os.remove(tmp)
        except OSError:
            pass
        raise
    old = sorted(n for n in os.listdir(d) if n.startswith("auto-") and n.endswith(".zip"))
    for n in old[:-AUTO_KEEP]:
        try:
            os.remove(os.path.join(d, n))
        except OSError:
            pass
    return name


def _auto(config_path, skip):
    """The automatic backup before a restore -> (name or None, note or None). A state over MAX_BYTES does not stop
    the restore: again without the floor plan images, then none (note "images" / "too_large"); skip: none ("skipped")."""
    if skip:
        return None, "skipped"
    try:
        return auto_backup(config_path), None
    except BackupError as e:
        if e.code != "TOO_LARGE":
            raise
    try:
        return auto_backup(config_path, images=False), "images"
    except BackupError as e:
        if e.code != "TOO_LARGE":
            raise
    return None, "too_large"


def restore(data, select=None, check=None, config_path=None, skip_auto_backup=False, written=None):
    """Write the chosen items (None: every restorable one). check(items: {item: [(arc, rel, bytes)]}) may refuse with
    a BackupError before anything is written (users: an admin must stay). `written` (a set) gets every item a file
    of which was written, also when a later write fails. -> {restored, files, auto_backup, auto_backup_note,
    warnings, skipped}."""
    written = set() if written is None else written
    man, items, entries, skipped = plan(data)
    ok = {e["item"] for e in entries if e["restorable"]}
    want = set(select) if select else set(ok)
    bad = sorted(want - ok)
    if bad:
        raise BackupError("INVALID", "select: not restorable from this backup: %s" % ", ".join(bad))
    chosen = {i: items[i] for i in want}
    if check:
        check(chosen)
    auto, note = _auto(config_path, skip_auto_backup)
    warnings = []
    if note == "images":
        warnings.append("the automatic backup left the floor plan images out (over %d MiB with them)" %
                        (MAX_BYTES // 1048576))
    elif note == "too_large":
        warnings.append("no automatic backup: the current state is over %d MiB" % (MAX_BYTES // 1048576))
    elif note == "skipped":
        warnings.append("no automatic backup (skip_auto_backup)")
    n = 0
    for item in sorted(chosen):
        for arc, rel, b in chosen[item]:
            written.add(item)       # before the first change on disk: a failure later still reloads it
            if item in SECRET_ITEMS and man.get("masked"):
                b = _keep_secret(item, b)
            if item == "floorplans" and not rel.endswith(".json"):
                # one image a floor: another type of the same floor goes
                base = rel.rsplit(".", 1)[0]
                for ext in ("png", "jpg", "svg"):
                    other = "%s.%s" % (base, ext)
                    if other != rel and os.path.isfile(os.path.join(paths.DATA_DIR, other)):
                        os.remove(os.path.join(paths.DATA_DIR, other))
            _write(rel, b)
            n += 1
    return {"restored": sorted(chosen), "files": n, "auto_backup": auto, "auto_backup_note": note,
            "warnings": warnings, "skipped": skipped}
