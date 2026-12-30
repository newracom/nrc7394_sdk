"""Floor plans (P5): an image per floor and where each node sits on it, data_dir/floorplan/.

    <name>.json   {"name", "title", "image": "<name>.png|jpg|svg" | null, "type", "w", "h", "bytes", "order",
                   "nodes": {mac: [x, y]}, "updated", "image_updated",
                   "rooms": [{"name", "x", "y", "w", "h"}], "auto": [mac]}
    <name>.<ext>  the image (PNG, JPEG or SVG, at most MAX_IMAGE bytes)

rooms: rectangles drawn on the floor, named as the nodes' room (labels.json); x / y / w / h fractions like the
nodes'. auto: the nodes the room auto-placement put where they are (a node placed by hand drops out), so a later
auto-placement can leave the hand-placed ones alone. Both absent in an older file.

x / y are fractions of the image's width / height (0..1), so a replaced image of another resolution keeps the
positions. A node sits on one floor: placing it on one takes it off the others. An SVG with a script, an event
attribute or a javascript: URL is refused, and every image is served with a CSP that runs nothing.
"""
import io
import json
import os
import re
import struct
import threading
import time

from . import csvutil
from . import paths
from .protocol import norm_mac

NAME_RE = re.compile(r"^[A-Za-z0-9_-][A-Za-z0-9_.-]{0,63}$")
MAC_RE = re.compile(r"^[0-9a-f]{2}(:[0-9a-f]{2}){5}$")
MAX_IMAGE = 5 * 1024 * 1024
MAX_PLANS = 32
TYPES = {"png": "image/png", "jpg": "image/jpeg", "svg": "image/svg+xml"}
SVG_BAD_RE = re.compile(br"<\s*script|javascript\s*:|\son[a-z]+\s*=|<\s*foreignObject", re.I)
CSV_COLS = ("mac", "label", "x", "y", "x_px", "y_px")
MAX_ROOMS = 200
ROOM_NAME_MAX = 32          # labels.LOC_MAX["room"]


class FloorError(Exception):
    def __init__(self, code, text, status=400):
        Exception.__init__(self, text)
        self.code, self.status = code, status


def sniff(data):
    """-> (type, w, h) of a PNG / JPEG / SVG image (w / h None when the file does not say)."""
    if data[:8] == b"\x89PNG\r\n\x1a\n" and len(data) >= 24 and data[12:16] == b"IHDR":
        w, h = struct.unpack(">II", data[16:24])
        return "png", w, h
    if data[:3] == b"\xff\xd8\xff":
        i = 2
        while i + 9 < len(data):
            if data[i] != 0xFF:
                i += 1
                continue
            m = data[i + 1]
            if m in (0xD8, 0x01) or 0xD0 <= m <= 0xD7:
                i += 2
                continue
            seg = struct.unpack(">H", data[i + 2:i + 4])[0]
            if 0xC0 <= m <= 0xCF and m not in (0xC4, 0xC8, 0xCC):
                h, w = struct.unpack(">HH", data[i + 5:i + 9])
                return "jpg", w, h
            i += 2 + seg
        return "jpg", None, None
    head = data[:4096].lstrip(b"\xef\xbb\xbf \t\r\n")
    if head.startswith(b"<") and re.search(br"<svg[\s>]", data[:65536], re.I):
        if SVG_BAD_RE.search(data):
            raise FloorError("INVALID", "svg: scripts, event attributes, javascript: URLs and foreignObject are not "
                                        "allowed")
        m = re.search(br"<svg\b[^>]*>", data, re.I | re.S)
        tag = m.group(0) if m else b""
        vb = re.search(br'viewBox\s*=\s*["\']\s*[-\d.eE]+[\s,]+[-\d.eE]+[\s,]+([\d.eE]+)[\s,]+([\d.eE]+)', tag)
        if vb:
            return "svg", float(vb.group(1)), float(vb.group(2))
        wm = re.search(br'\swidth\s*=\s*["\']\s*([\d.]+)', tag)
        hm = re.search(br'\sheight\s*=\s*["\']\s*([\d.]+)', tag)
        return "svg", float(wm.group(1)) if wm else None, float(hm.group(1)) if hm else None
    raise FloorError("INVALID", "image: PNG, JPEG or SVG")


def coord(v, name):
    try:
        f = float(v)
    except (TypeError, ValueError):
        raise FloorError("INVALID", "%s: a number 0..1" % name)
    if not (0.0 <= f <= 1.0):
        raise FloorError("INVALID", "%s: 0..1 (a fraction of the image)" % name)
    return round(f, 5)


def clean_rooms(v):
    """rooms: [{name, x, y, w, h}] -> the list as stored; a name once (case aside), the rectangle kept on the floor."""
    if not isinstance(v, list):
        raise FloorError("INVALID", "rooms: [{name, x, y, w, h}]")
    if len(v) > MAX_ROOMS:
        raise FloorError("INVALID", "rooms: at most %d" % MAX_ROOMS)
    out, seen = [], set()
    for i, r in enumerate(v):
        if not isinstance(r, dict):
            raise FloorError("INVALID", "rooms[%d]: {name, x, y, w, h}" % i)
        name = str(r.get("name") or "").strip()
        if not (1 <= len(name) <= ROOM_NAME_MAX) or "\n" in name or "\r" in name:
            raise FloorError("INVALID", "rooms[%d].name: 1-%d characters, one line" % (i, ROOM_NAME_MAX))
        if name.lower() in seen:
            raise FloorError("INVALID", "rooms[%d].name: %s is on the floor already" % (i, name))
        seen.add(name.lower())
        x, y = coord(r.get("x"), "rooms[%d].x" % i), coord(r.get("y"), "rooms[%d].y" % i)
        w, h = coord(r.get("w"), "rooms[%d].w" % i), coord(r.get("h"), "rooms[%d].h" % i)
        w, h = round(min(w, 1.0 - x), 5), round(min(h, 1.0 - y), 5)
        if w <= 0 or h <= 0:
            raise FloorError("INVALID", "rooms[%d]: a width and a height inside the floor" % i)
        out.append({"name": name, "x": x, "y": y, "w": w, "h": h})
    return out


class Floorplans(object):
    def __init__(self, dirpath=None):
        self.dir = dirpath or paths.FLOORPLAN_DIR
        self.lock = threading.RLock()

    # -- files ------------------------------------------------------------------------------------------
    def _check(self, name):
        name = str(name or "")
        if not NAME_RE.match(name):
            raise FloorError("INVALID", "name: 1-64 of A-Z a-z 0-9 _ . -, not starting with a dot")
        return name

    def _path(self, name):
        return os.path.join(self.dir, name + ".json")

    def _load(self, name):
        p = self._path(name)
        if not os.path.isfile(p):
            raise FloorError("NOT_FOUND", "%s: no such floor plan" % name, 404)
        d, _ = paths.load_json_guarded(p, dict)
        if not d:
            raise FloorError("NOT_FOUND", "%s: unreadable (set aside)" % name, 404)
        d.setdefault("name", name)
        d.setdefault("nodes", {})
        return d

    def _save(self, d):
        d["updated"] = time.time()
        paths.write_json(self._path(d["name"]), d)

    def names(self):
        try:
            return sorted(n[:-5] for n in os.listdir(self.dir) if n.endswith(".json") and NAME_RE.match(n[:-5]))
        except OSError:
            return []

    # -- read ---------------------------------------------------------------------------------------------
    @staticmethod
    def summary(d):
        return {"name": d["name"], "title": d.get("title") or d["name"], "image": d.get("image"),
                "type": d.get("type"), "w": d.get("w"), "h": d.get("h"), "bytes": d.get("bytes"),
                "order": d.get("order", 0), "count": len(d.get("nodes") or {}), "updated": d.get("updated"),
                "image_updated": d.get("image_updated"), "rooms": len(d.get("rooms") or [])}

    def list(self):
        with self.lock:
            plans, placed = [], {}
            for n in self.names():
                try:
                    d = self._load(n)
                except FloorError:
                    continue
                plans.append(self.summary(d))
                for m in d["nodes"]:
                    placed[m] = n
            plans.sort(key=lambda p: (p["order"] or 0, p["name"]))
            return {"plans": plans, "placed": placed, "dir": self.dir, "max_bytes": MAX_IMAGE, "max_plans": MAX_PLANS}

    def get(self, name):
        with self.lock:
            return self._load(self._check(name))

    def image(self, name):
        with self.lock:
            d = self._load(self._check(name))
            if not d.get("image"):
                raise FloorError("NOT_FOUND", "%s: no image yet" % name, 404)
            with open(os.path.join(self.dir, d["image"]), "rb") as f:
                return f.read(), TYPES.get(d.get("type"), "application/octet-stream")

    # -- write --------------------------------------------------------------------------------------------
    def _new(self, name):
        if len(self.names()) >= MAX_PLANS:
            raise FloorError("INVALID", "at most %d floor plans" % MAX_PLANS)
        return {"name": name, "title": name, "image": None, "type": None, "w": None, "h": None, "bytes": None,
                "order": len(self.names()), "nodes": {}, "updated": None, "image_updated": None}

    def update(self, name, b, create=True):
        """POST /api/floorplans/<name>: {title, order, nodes: {mac: [x, y] | null}, replace, rooms: [{name, x, y, w,
        h}] (the whole list), auto: true (the nodes set here were placed by the room auto-placement)}. Validated whole
        first."""
        name = self._check(name)
        nodes = b.get("nodes")
        if nodes is not None and not isinstance(nodes, dict):
            raise FloorError("INVALID", "nodes: {mac: [x, y] or null}")
        clean = {}
        for k, v in (nodes or {}).items():
            m = norm_mac(k)
            if not m or not MAC_RE.match(m):
                raise FloorError("INVALID", "nodes: %r is not a MAC" % k)
            if v is None:
                clean[m] = None
                continue
            if not isinstance(v, (list, tuple)) or len(v) != 2:
                raise FloorError("INVALID", "nodes.%s: [x, y]" % m)
            clean[m] = [coord(v[0], "nodes.%s x" % m), coord(v[1], "nodes.%s y" % m)]
        title = b.get("title")
        if title is not None:
            title = str(title).strip()
            if not (1 <= len(title) <= 64) or "\n" in title:
                raise FloorError("INVALID", "title: 1-64 characters, one line")
        order = b.get("order")
        if order is not None:
            try:
                order = int(order)
            except (TypeError, ValueError):
                raise FloorError("INVALID", "order: an integer")
        rooms = b.get("rooms")
        if rooms is not None:
            rooms = clean_rooms(rooms)
        auto = bool(b.get("auto"))
        with self.lock:
            try:
                d = self._load(name)
                result = "updated"
            except FloorError as e:
                if e.status != 404 or not create:
                    raise
                d = self._new(name)
                result = "added"
            if title is not None:
                d["title"] = title
            if order is not None:
                d["order"] = order
            if rooms is not None:
                d["rooms"] = rooms
            if b.get("replace"):
                d["nodes"] = {}
            moved = {}
            autos = set(d.get("auto") or ())
            for m, v in clean.items():
                if v is None:
                    d["nodes"].pop(m, None)
                else:
                    d["nodes"][m] = v
                if v is not None and auto:
                    autos.add(m)
                else:
                    autos.discard(m)
            autos &= set(d["nodes"])
            if autos or "auto" in d:
                d["auto"] = sorted(autos)
            # a node sits on one floor: off the others
            placed = [m for m, v in clean.items() if v is not None]
            if placed:
                for other in self.names():
                    if other == name:
                        continue
                    try:
                        od = self._load(other)
                    except FloorError:
                        continue
                    hit = [m for m in placed if m in od["nodes"]]
                    for m in hit:
                        od["nodes"].pop(m)
                        moved[m] = other
                    if hit and od.get("auto"):
                        od["auto"] = [m for m in od["auto"] if m in od["nodes"]]
                    if hit:
                        self._save(od)
            self._save(d)
            return {"ok": True, "result": result, "plan": d, "moved_from": moved}

    def set_image(self, name, data):
        name = self._check(name)
        if len(data) > MAX_IMAGE:
            raise FloorError("TOO_LARGE", "%d bytes: at most %d" % (len(data), MAX_IMAGE), 413)
        if not data:
            raise FloorError("INVALID", "image: empty")
        typ, w, h = sniff(data)
        with self.lock:
            try:
                d = self._load(name)
            except FloorError as e:
                if e.status != 404:
                    raise
                d = self._new(name)
            os.makedirs(self.dir, exist_ok=True)
            fn = "%s.%s" % (name, typ)
            tmp = os.path.join(self.dir, fn + ".tmp")
            with open(tmp, "wb") as f:
                f.write(data)
            os.replace(tmp, os.path.join(self.dir, fn))
            old = d.get("image")
            if old and old != fn:
                try:
                    os.remove(os.path.join(self.dir, old))
                except OSError:
                    pass
            d.update(image=fn, type=typ, w=w, h=h, bytes=len(data), image_updated=time.time())
            self._save(d)
            return {"ok": True, "plan": d}

    def delete(self, name):
        name = self._check(name)
        with self.lock:
            d = self._load(name)
            for fn in (d.get("image"), name + ".json"):
                if fn:
                    try:
                        os.remove(os.path.join(self.dir, fn))
                    except OSError:
                        pass
            return {"ok": True, "deleted": name}

    # -- CSV ----------------------------------------------------------------------------------------------
    def export_csv(self, name, labels=None):
        d = self.get(name)
        buf = io.StringIO()
        w = csvutil.writer(buf, lineterminator="\r\n")
        w.writerow(CSV_COLS)
        for m, (x, y) in sorted(d["nodes"].items()):
            w.writerow([m, (labels or {}).get(m, ""), "%.5f" % x, "%.5f" % y,
                        "" if not d.get("w") else round(x * d["w"], 1), "" if not d.get("h") else round(y * d["h"], 1)])
        return buf.getvalue()

    def import_csv(self, name, text, mode="merge", dry_run=False):
        """mac,x,y (fractions 0..1) or x_px,y_px (pixels of the image); a header row names the columns, else
        mac,x,y. merge: each row sets (a MAC alone removes it); replace: the file is the whole set."""
        name = self._check(name)
        mode = mode or "merge"
        if mode not in ("merge", "replace"):
            raise FloorError("INVALID", "mode: merge or replace")
        d = self.get(name)
        cols = None
        rows, errors, seen = {}, [], set()
        for ln, row in enumerate(csvutil.reader(io.StringIO(text.lstrip("﻿"))), 1):
            if not row or not "".join(row).strip() or row[0].strip().startswith("#"):
                continue
            cells = [c.strip() for c in row]
            if cols is None and cells[0].lower() == "mac":
                cols = {c.lower(): i for i, c in enumerate(cells)}
                continue
            c = cols or {"mac": 0, "x": 1, "y": 2}
            get = lambda k: cells[c[k]] if k in c and c[k] < len(cells) else ""   # noqa: E731
            m = norm_mac(get("mac"))
            if not m or not MAC_RE.match(m):
                errors.append({"line": ln, "mac": get("mac"), "error": "mac: aa:bb:cc:dd:ee:ff"})
                continue
            if m in seen:
                errors.append({"line": ln, "mac": m, "error": "the MAC is on an earlier line"})
                continue
            seen.add(m)
            x, y = get("x"), get("y")
            try:
                if x == "" and y == "" and (get("x_px") or get("y_px")):
                    if not d.get("w") or not d.get("h"):
                        raise FloorError("INVALID", "x_px / y_px: the image's size is not known; use x, y (0..1)")
                    x, y = float(get("x_px")) / d["w"], float(get("y_px")) / d["h"]
                if x == "" and y == "":
                    rows[m] = None
                else:
                    rows[m] = [coord(x, "x"), coord(y, "y")]
            except (FloorError, ValueError) as e:
                errors.append({"line": ln, "mac": m, "error": str(e)})
        out = {"mode": mode, "dry_run": dry_run, "rows": len(rows) + len(errors), "errors": errors,
               "set": sum(1 for v in rows.values() if v is not None), "removed": sum(1 for v in rows.values() if v is None)}
        if errors:
            out.update(ok=False, applied=False, code="INVALID")
            return 400, out
        if mode == "replace":
            out["removed"] = len([m for m in d["nodes"] if m not in rows or rows[m] is None])
        if dry_run:
            out.update(ok=True, applied=False)
            return 200, out
        res = self.update(name, {"nodes": rows, "replace": mode == "replace"}, create=False)
        out.update(ok=True, applied=True, moved_from=res["moved_from"], count=len(res["plan"]["nodes"]))
        return 200, out
