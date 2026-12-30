"""Saved tree snapshots (P5): data_dir/snapshots/<name>.json, what GET /api/snapshot/diff compares against.

    {"name", "ts" (the time the state is of), "saved_at", "note", "source": "live" | "history",
     "nodes": {mac: [status, parent, hop, rssi]}, "labels": {mac: label}, "counts": {...}}

The statuses are the link history's (online / stale / gone / left / unreported). At most MAX_SNAPSHOTS files.
"""
import io
import os
import re
import threading
import time

from . import csvutil
from . import paths

NAME_RE = re.compile(r"^[A-Za-z0-9_-][A-Za-z0-9_.-]{0,63}$")
MAX_SNAPSHOTS = 200
DIFF_KINDS = ("added", "removed", "parent", "hop", "status", "rssi")
CSV_COLS = ("change", "mac", "label", "before", "after", "delta")


class SnapError(Exception):
    def __init__(self, code, text, status=400):
        Exception.__init__(self, text)
        self.code, self.status = code, status


class Snapshots(object):
    def __init__(self, dirpath=None):
        self.dir = dirpath or paths.SNAPSHOT_DIR
        self.lock = threading.Lock()

    def _check(self, name):
        name = str(name or "")
        if not NAME_RE.match(name):
            raise SnapError("INVALID", "name: 1-64 of A-Z a-z 0-9 _ . -, not starting with a dot")
        return name

    def _path(self, name):
        return os.path.join(self.dir, name + ".json")

    def names(self):
        try:
            return sorted(n[:-5] for n in os.listdir(self.dir) if n.endswith(".json") and NAME_RE.match(n[:-5]))
        except OSError:
            return []

    def save(self, name, state, labels, ts, note="", source="live", overwrite=True):
        name = self._check(name)
        note = str(note or "")
        if len(note) > 500:
            raise SnapError("INVALID", "note: at most 500 characters")
        with self.lock:
            exists = os.path.isfile(self._path(name))
            if exists and not overwrite:
                raise SnapError("EXISTS", "%s exists (overwrite: true replaces it)" % name, 409)
            if not exists and len(self.names()) >= MAX_SNAPSHOTS:
                raise SnapError("INVALID", "at most %d snapshots: delete some" % MAX_SNAPSHOTS)
            counts = {}
            for v in state.values():
                counts[v[0]] = counts.get(v[0], 0) + 1
            d = {"name": name, "ts": ts, "saved_at": time.time(), "note": note, "source": source,
                 "nodes": {m: list(v) for m, v in state.items()},
                 "labels": {m: labels.get(m) for m in state if labels.get(m)}, "counts": counts}
            paths.write_json(self._path(name), d)
            return d

    def get(self, name):
        name = self._check(name)
        d, _ = paths.load_json_guarded(self._path(name), dict)
        if not d or not isinstance(d.get("nodes"), dict):
            raise SnapError("NOT_FOUND", "%s: no such snapshot" % name, 404)
        d.setdefault("name", name)
        return d

    def list(self):
        out = []
        for n in self.names():
            try:
                d = self.get(n)
            except SnapError:
                continue
            out.append({"name": n, "ts": d.get("ts"), "saved_at": d.get("saved_at"), "note": d.get("note", ""),
                        "source": d.get("source"), "count": len(d["nodes"]), "counts": d.get("counts") or {}})
        out.sort(key=lambda s: -(s["ts"] or 0))
        return out

    def delete(self, name):
        name = self._check(name)
        with self.lock:
            try:
                os.remove(self._path(name))
            except FileNotFoundError:
                raise SnapError("NOT_FOUND", "%s: no such snapshot" % name, 404)
        return {"ok": True, "deleted": name}


def diff_csv(d):
    """The diff's rows as CSV (UTF-8; the caller adds the BOM)."""
    buf = io.StringIO()
    w = csvutil.writer(buf, lineterminator="\r\n")
    w.writerow(CSV_COLS)
    for r in d["added"]:
        w.writerow(["added", r["mac"], r["label"] or "", "", "%s / %s / hop %s" % (r["status"], r["parent_label"] or "",
                                                                                 r["hop"]), ""])
    for r in d["removed"]:
        w.writerow(["removed", r["mac"], r["label"] or "", "%s / %s / hop %s" % (r["status"], r["parent_label"] or "",
                                                                                  r["hop"]), "", ""])
    for r in d["parent"]:
        w.writerow(["parent", r["mac"], r["label"] or "", r["from_label"] or r["from"] or "",
                    r["to_label"] or r["to"] or "", ""])
    for k in ("hop", "rssi"):
        for r in d[k]:
            w.writerow([k, r["mac"], r["label"] or "", r["from"], r["to"], r["delta"]])
    for r in d["status"]:
        w.writerow(["status", r["mac"], r["label"] or "", r["from"], r["to"], ""])
    return buf.getvalue()
