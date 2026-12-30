"""Node labels: a name, groups (tags), a note and the Canopy override per MAC, kept in data_dir/labels.json.

    {"88:57:1d:f1:e0:f1": {"label": "pump room", "groups": ["east", "relay"], "note": "", "updated": 1793804789.0,
                           "canopy_override": false}}

room, row, col (optional, absent when empty): where the node is - a room name and a row / column in it (one line,
at most 32 / 8 / 8 characters). Set from the Nodes view or the names CSV (mac,name,room,row,col).

canopy_override: false = the operator says the node has no Canopy app (monitor-only), true = it has, absent / null =
decided from what the node sends (model.canopy_flag; a FW flag wins over it).

A node is keyed by its STA MAC; the root (a placeholder in the tree) by its SoftAP MAC. Groups are what the P3 group
control acts on (GET /api/groups). The whitelist's label / location / group of before stay as they are; a label set
here wins over the whitelist's in /api/state.
"""
import io
import re
import threading
import time

from . import csvutil
from . import paths
from .protocol import norm_mac

LABEL_MAX = 64
NOTE_MAX = 500
GROUP_MAX = 32
GROUPS_MAX = 16
MAC_RE = re.compile(r"^[0-9a-f]{2}(:[0-9a-f]{2}){5}$")
GROUP_RE = re.compile(r"^[^,;\r\n\t]{1,%d}$" % GROUP_MAX)
CSV_COLS = ("mac", "label", "groups", "note", "canopy")
NAMES_COLS = ("mac", "name", "room", "row", "col")   # the names / location CSV (Settings)
LOC_MAX = {"room": 32, "row": 8, "col": 8}
LOC_KEYS = ("room", "row", "col")
KEEP = object()                 # set(): leave the record's canopy_override as it is


def clean_override(v):
    """canopy_override: True / False, or None (no override). ValueError for anything else."""
    if v is None or (isinstance(v, str) and v.strip().lower() in ("", "null", "none", "auto")):
        return None
    if isinstance(v, bool):
        return v
    if isinstance(v, int) and v in (0, 1):
        return bool(v)
    if isinstance(v, str):
        s = v.strip().lower()
        if s in ("true", "yes", "1", "on"):
            return True
        if s in ("false", "no", "0", "off"):
            return False
    raise ValueError("canopy_override: true, false or null")


def check_mac(mac):
    m = norm_mac(mac)
    if not m or not MAC_RE.match(m):
        raise ValueError("mac: aa:bb:cc:dd:ee:ff")
    return m


def clean_loc(room=None, row=None, col=None):
    """(room, row, col) as one-line strings ("" = none). ValueError names the field."""
    out = []
    for k, v in zip(LOC_KEYS, (room, row, col)):
        v = "" if v is None else str(v).strip()
        if len(v) > LOC_MAX[k] or "\n" in v or "\r" in v:
            raise ValueError("%s: one line, at most %d characters" % (k, LOC_MAX[k]))
        out.append(v)
    return tuple(out)


def clean(label=None, groups=None, note=None):
    """(label, groups, note) validated; groups a list or a "a;b" string. ValueError names the field."""
    label = "" if label is None else str(label).strip()
    if len(label) > LABEL_MAX or "\n" in label or "\r" in label:
        raise ValueError("label: one line, at most %d characters" % LABEL_MAX)
    if groups is None:
        groups = []
    elif isinstance(groups, str):
        groups = groups.split(";")
    elif not isinstance(groups, (list, tuple)):
        raise ValueError("groups: a list of names or a \"a;b\" string")
    out = []
    for g in groups:
        g = str(g).strip()
        if not g:
            continue
        if not GROUP_RE.match(g):
            raise ValueError("groups: %r - 1..%d characters, no , ; or line break" % (g, GROUP_MAX))
        if g not in out:
            out.append(g)
    if len(out) > GROUPS_MAX:
        raise ValueError("groups: at most %d" % GROUPS_MAX)
    note = "" if note is None else str(note)
    if len(note) > NOTE_MAX:
        raise ValueError("note: at most %d characters" % NOTE_MAX)
    return label, out, note.strip()


class Labels(object):
    def __init__(self, path=None):
        self.path = path or paths.LABELS_FILE
        self.lock = threading.Lock()
        self.d = {}
        # a damaged labels.json is set aside (labels.json.corrupt-<ts>) and the labels start empty; should that
        # fail, saving is refused rather than writing over the only copy
        raw, self.writable = paths.load_json_guarded(self.path, dict)
        skipped = 0
        for mac, r in (raw or {}).items():
            try:
                m = check_mac(mac)
                label, groups, note = clean(r.get("label"), r.get("groups"), r.get("note"))
                ov = clean_override(r.get("canopy_override"))
                loc = clean_loc(r.get("room"), r.get("row"), r.get("col"))
            except (ValueError, AttributeError):
                skipped += 1
                continue
            self.d[m] = self._rec(label, groups, note, ov, r.get("updated"), loc)
        if skipped:
            # the next save leaves those records out: keep the file as it was next to it
            paths.set_aside(self.path, "%d record(s) not valid, left out" % skipped, copy=True)

    def reload(self):
        """Read labels.json again (a restore wrote it)."""
        fresh = Labels(self.path)
        with self.lock:
            self.d, self.writable = fresh.d, fresh.writable

    def _check_writable(self):
        if not self.writable:
            raise OSError("%s is damaged and could not be set aside: not overwriting it (move it away and restart)" %
                          self.path)

    @staticmethod
    def _rec(label, groups, note, override, updated, loc=("", "", "")):
        r = {"label": label, "groups": groups, "note": note, "updated": updated}
        if override is not None:
            r["canopy_override"] = override
        for k, v in zip(LOC_KEYS, loc):
            if v:
                r[k] = v
        return r

    @staticmethod
    def _loc(r):
        return tuple(r.get(k, "") for k in LOC_KEYS) if r else ("", "", "")

    @staticmethod
    def _key(r):
        return r["label"], r["groups"], r["note"], r.get("canopy_override"), Labels._loc(r)

    def _save(self):
        self._check_writable()
        paths.write_json(self.path, self.d)

    def all(self):
        with self.lock:
            return {m: dict(r, groups=list(r["groups"])) for m, r in self.d.items()}

    def get(self, mac):
        with self.lock:
            r = self.d.get(norm_mac(mac))
            return dict(r, groups=list(r["groups"])) if r else None

    def set(self, mac, label=None, groups=None, note=None, canopy_override=KEEP, room=KEEP, row=KEEP, col=KEEP):
        """Upsert; a record left with no label, group, note, location or override is removed. canopy_override and
        room / row / col KEEP (the default) leave them as they were. -> (record or None,
        "added"|"updated"|"unchanged"|"removed")."""
        m = check_mac(mac)
        label, groups, note = clean(label, groups, note)
        ov = KEEP if canopy_override is KEEP else clean_override(canopy_override)
        given = [None if v is KEEP else v for v in (room, row, col)]
        newloc = clean_loc(*given)
        self._check_writable()
        with self.lock:
            old = self.d.get(m)
            if ov is KEEP:
                ov = old.get("canopy_override") if old else None
            oldloc = self._loc(old)
            loc = tuple(oldloc[i] if v is KEEP else newloc[i] for i, v in enumerate((room, row, col)))
            if not label and not groups and not note and ov is None and not any(loc):
                if old is None:
                    return None, "unchanged"
                del self.d[m]
                self._save()
                return None, "removed"
            if old and self._key(old) == (label, groups, note, ov, loc):
                return dict(old), "unchanged"
            rec = self._rec(label, groups, note, ov, time.time(), loc)
            self.d[m] = rec
            self._save()
            return dict(rec), "updated" if old else "added"

    def overrides(self):
        """{mac: canopy_override} of the records that have one."""
        with self.lock:
            return {m: r["canopy_override"] for m, r in self.d.items() if r.get("canopy_override") is not None}

    def delete(self, mac):
        m = check_mac(mac)
        self._check_writable()
        with self.lock:
            if m not in self.d:
                return False
            del self.d[m]
            self._save()
            return True

    def groups(self):
        """{group: [macs]}, names sorted."""
        out = {}
        with self.lock:
            for m, r in sorted(self.d.items()):
                for g in r["groups"]:
                    out.setdefault(g, []).append(m)
        return dict(sorted(out.items(), key=lambda kv: kv[0].lower()))

    # -- CSV: mac,label,groups(;),note,canopy -------------------------------------------------------------
    def export_csv(self):
        buf = io.StringIO()
        w = csvutil.writer(buf, lineterminator="\r\n")
        w.writerow(CSV_COLS)
        for m, r in sorted(self.all().items()):
            ov = r.get("canopy_override")
            w.writerow([m, r["label"], ";".join(r["groups"]), r["note"], "" if ov is None else ("yes" if ov else "no")])
        return buf.getvalue()

    def export_names_csv(self):
        """mac,name,room,row,col: the records with a name or a location."""
        buf = io.StringIO()
        w = csvutil.writer(buf, lineterminator="\r\n")
        w.writerow(NAMES_COLS)
        for m, r in sorted(self.all().items()):
            loc = self._loc(r)
            if r["label"] or any(loc):
                w.writerow([m, r["label"]] + list(loc))
        return buf.getvalue()

    @staticmethod
    def _names_header(row):
        """A header row naming the names CSV's columns ({column: index}), else None. "label" is "name"."""
        cols = [c.strip().lower().lstrip("\ufeff") for c in row]
        if not cols or cols[0] not in ("mac", "sta", "sta_mac") or not set(cols) & {"name", "room", "row", "col"}:
            return None
        return dict((("label" if c == "name" else c), i) for i, c in enumerate(cols) if c)

    def import_csv(self, text, mode="merge", dry_run=False):
        """Rows mac,label,groups,note[,canopy] (a header row and # comments skipped; groups ";"-separated; canopy
        yes / no / empty = no override, a row without the column keeps the override the MAC has). merge: the rows
        are set (an empty row removes that MAC's record); replace: the file becomes the whole set. Every row is
        checked first: one bad row and nothing is written (summary "errors" lists them by line)."""
        if mode not in ("merge", "replace"):
            raise ValueError("mode: merge | replace")
        text = (text or "").lstrip("﻿")
        # A names CSV (a header mac,name,room,row,col - any of them, in any order) sets only its columns: the
        # groups, note and override a MAC has stay (and "replace" is a merge for it)
        rows, errors, seen, first, hdr = [], [], {}, True, None
        cur = self.all()
        rdr = csvutil.reader(io.StringIO(text))
        for row in rdr:
            i = rdr.line_num
            if not row or not "".join(row).strip() or row[0].strip().startswith("#"):
                continue
            if first and row[0].strip().lower().lstrip("\ufeff") in ("mac", "sta", "sta_mac"):
                first = False
                hdr = self._names_header(row)
                if hdr:
                    mode = "merge"
                continue
            first = False
            try:
                if hdr:
                    cell = lambda k: row[hdr[k]].strip() if k in hdr and hdr[k] < len(row) else None
                    m = check_mac(row[0])
                    old = cur.get(m) or {"label": "", "groups": [], "note": ""}
                    label, groups, note = clean(cell("label") if "label" in hdr else old["label"],
                                                old["groups"], old["note"])
                    ov = KEEP
                    oldloc = self._loc(cur.get(m))
                    loc = clean_loc(*[cell(k) if k in hdr else oldloc[j] for j, k in enumerate(LOC_KEYS)])
                else:
                    has_ov = len(row) >= 5
                    row = [c for c in row] + ["", "", "", ""]
                    m = check_mac(row[0])
                    label, groups, note = clean(row[1], row[2], row[3])
                    ov = clean_override(row[4]) if has_ov else KEEP
                    loc = self._loc(cur.get(m))          # the label CSV has no location: kept
            except ValueError as e:
                errors.append({"line": i, "mac": row[0].strip(), "error": str(e)})
                continue
            if m in seen:
                errors.append({"line": i, "mac": m, "error": "duplicate of line %d" % seen[m]})
                continue
            seen[m] = i
            rows.append((m, label, groups, note, ov, loc))
        summary = {"rows": len(rows), "added": 0, "updated": 0, "unchanged": 0, "removed": 0, "errors": errors,
                   "mode": mode, "dry_run": bool(dry_run)}
        new = {} if mode == "replace" else {m: self._key(r) for m, r in cur.items()}
        for m, label, groups, note, ov, loc in rows:
            old = cur.get(m)
            if ov is KEEP:
                ov = old.get("canopy_override") if old else None
            empty = not label and not groups and not note and ov is None and not any(loc)
            if empty:
                if m in new:
                    del new[m]
                if old:
                    summary["removed"] += 1
                continue
            new[m] = (label, groups, note, ov, loc)
            if old is None:
                summary["added"] += 1
            elif self._key(old) == (label, groups, note, ov, loc):
                summary["unchanged"] += 1
            else:
                summary["updated"] += 1
        if mode == "replace":
            summary["removed"] += sum(1 for m in cur if m not in new and m not in seen)
        summary["ok"] = not errors
        if errors or dry_run:
            summary["applied"] = False
            return summary
        self._check_writable()
        now = time.time()
        with self.lock:
            d = {}
            for m, (label, groups, note, ov, loc) in new.items():
                old = self.d.get(m)
                same = old and self._key(old) == (label, groups, note, ov, loc)
                d[m] = dict(old) if same else self._rec(label, groups, note, ov, now, loc)
            self.d = d
            self._save()
        summary["applied"] = True
        summary["count"] = len(new)
        return summary
