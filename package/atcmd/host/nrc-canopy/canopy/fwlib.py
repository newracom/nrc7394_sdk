"""The firmware library: node images kept under data_dir/fw/ for the FOTA chain (canopy/fota_job.py).

Each image is a `.bin` file; data_dir/fw/index.json keeps what is not in the file itself (the note, when it was
uploaded) and what is costly to recompute (md5, CRC-32, the firmware identity). A file put there by hand is indexed
the first time the library is listed.

The identity is what the node build embeds after "\x01CANOPY-FWID:" (sample_wsio_tree; the FOTA session
read_image()), read as the firmware reads it (scan_fwid): the nodes report it in LINKSTAT field 21
and in their REBOOT event, so a census tells who runs it.
"""
import hashlib
import os
import re
import threading
import time
import zlib

from . import paths

MAX_BYTES = 4 * 1024 * 1024
NAME_RE = re.compile(r"^[A-Za-z0-9_+-][A-Za-z0-9_.+-]{0,123}\.bin$", re.I)
NOTE_MAX = 500
# the firmware's marker (api_canopy_fota_tx.c ld_find_id); the library alone then tries the loose form
FWID_KEY = b"\x01CANOPY-FWID:"
FWID_KEY_LOOSE = b"CANOPY-FWID:"
FWID_MAX = 24
# what goes over the air: the Canopy FOTA of the chain (2048 x 1024 B); the key "wsio" names the link and is kept
OTA_LIMITS = {"wsio": (1024, 2048)}
INDEX = "index.json"


class FwError(ValueError):
    """A request the library refuses; `code` is the API's machine code."""

    def __init__(self, msg, code="INVALID"):
        super().__init__(msg)
        self.code = code


def scan_fwid(data, keys=(FWID_KEY,)):
    """The image identity as the firmware's ld_find_id reads it: for each key in order, every occurrence
    of it; the first one followed by an identity (printable ASCII 0x20..0x7E, at most FWID_MAX - 1 characters)
    wins, an occurrence with nothing after it is skipped. "" when none has one. The FOTA session's image_info() and
    the library's fw_identity() both read through here."""
    for key in keys:
        k = data.find(key)
        while k >= 0:
            j = k + len(key)
            out = []
            while j < len(data) and 0x20 <= data[j] < 0x7F and len(out) < FWID_MAX - 1:
                out.append(chr(data[j]))
                j += 1
            if out:
                return "".join(out)
            k = data.find(key, k + 1)
    return ""


def fw_identity(data):
    """The firmware identity: "\\x01CANOPY-FWID:", as the firmware reads it (scan_fwid); only when that has no
    identity, CANOPY-FWID: without its \\x01."""
    return scan_fwid(data, (FWID_KEY, FWID_KEY_LOOSE))


def ota_info(size):
    out = {}
    for name, (chunk, most) in OTA_LIMITS.items():
        out[name] = {"chunk": chunk, "chunks": (size + chunk - 1) // chunk, "fits": 0 < size <= chunk * most}
    return out


def check_name(name):
    name = str(name or "").strip()
    if not NAME_RE.match(name):
        raise FwError("name: 1..128 of A-Z a-z 0-9 _ . + -, ending in .bin, not starting with a dot")
    return name


class FwLibrary(object):
    def __init__(self, path=None):
        self.dir = path or paths.FW_DIR
        self.lock = threading.Lock()

    # -- index ----------------------------------------------------------------------------------
    def _index_path(self):
        return os.path.join(self.dir, INDEX)

    def _load(self):
        idx, _ = paths.load_json_guarded(self._index_path(), dict)
        return idx or {}

    def _save(self, idx):
        paths.write_json(self._index_path(), idx)

    @staticmethod
    def _describe(data):
        crc = zlib.crc32(data) & 0xFFFFFFFF
        return {"size": len(data), "md5": hashlib.md5(data).hexdigest(), "crc32": "%08x" % crc,
                "fwid": fw_identity(data)}

    def _entry(self, name, meta, st):
        e = {"name": name, "size": st.st_size, "md5": meta.get("md5"), "crc32": meta.get("crc32"),
             "fwid": meta.get("fwid", ""), "uploaded": meta.get("uploaded") or st.st_mtime,
             "note": meta.get("note", ""), "mtime": st.st_mtime}
        e["ota"] = ota_info(st.st_size)
        return e

    # -- operations --------------------------------------------------------------------------------
    def list(self):
        """Every .bin in the directory, newest upload first (a file without an index entry is indexed now)."""
        with self.lock:
            if not os.path.isdir(self.dir):
                return []
            idx = self._load()
            changed = False
            out = []
            for fn in os.listdir(self.dir):
                fp = os.path.join(self.dir, fn)
                if not fn.lower().endswith(".bin") or not os.path.isfile(fp) or not NAME_RE.match(fn):
                    continue
                st = os.stat(fp)
                meta = idx.get(fn) or {}
                if meta.get("size") != st.st_size or meta.get("mtime") != st.st_mtime or not meta.get("md5"):
                    with open(fp, "rb") as f:
                        meta = dict(meta, **self._describe(f.read()))
                    meta.update(mtime=st.st_mtime, uploaded=meta.get("uploaded") or st.st_mtime)
                    idx[fn] = meta
                    changed = True
                out.append(self._entry(fn, meta, st))
            for fn in [k for k in idx if not os.path.isfile(os.path.join(self.dir, k))]:
                del idx[fn]
                changed = True
            if changed:
                try:
                    self._save(idx)
                except OSError:
                    pass
        out.sort(key=lambda e: (-(e["uploaded"] or 0), e["name"]))
        return out

    def get(self, name):
        name = check_name(name)
        for e in self.list():
            if e["name"] == name:
                return e
        raise FwError("no image %s" % name, "NOT_FOUND")

    def read(self, name):
        """(entry, bytes) of one image."""
        e = self.get(name)
        with open(os.path.join(self.dir, e["name"]), "rb") as f:
            data = f.read()
        return e, data

    def save(self, name, data, note=None, overwrite=False):
        name = check_name(name)
        if not data:
            raise FwError("empty file")
        if len(data) > MAX_BYTES:
            raise FwError("%d bytes: at most %d" % (len(data), MAX_BYTES), "TOO_LARGE")
        if note is not None and len(str(note)) > NOTE_MAX:
            raise FwError("note: at most %d characters" % NOTE_MAX)
        fp = os.path.join(self.dir, name)
        with self.lock:
            if os.path.exists(fp) and not overwrite:
                raise FwError("%s exists (overwrite=1 replaces it)" % name, "EXISTS")
            os.makedirs(self.dir, exist_ok=True)
            tmp = fp + ".part"
            with open(tmp, "wb") as f:
                f.write(data)
            os.replace(tmp, fp)
            idx = self._load()
            old = idx.get(name) or {}
            meta = self._describe(data)
            st = os.stat(fp)
            meta.update(uploaded=time.time(), mtime=st.st_mtime,
                        note=str(note) if note is not None else old.get("note", ""))
            idx[name] = meta
            self._save(idx)
        return self._entry(name, meta, st)

    def set_note(self, name, note):
        name = check_name(name)
        note = str(note or "")
        if len(note) > NOTE_MAX or "\0" in note:
            raise FwError("note: at most %d characters" % NOTE_MAX)
        fp = os.path.join(self.dir, name)
        if not os.path.isfile(fp):
            raise FwError("no image %s" % name, "NOT_FOUND")
        self.list()                       # indexed
        with self.lock:
            idx = self._load()
            meta = idx.get(name) or {}
            meta["note"] = note
            idx[name] = meta
            self._save(idx)
            st = os.stat(fp)
        return self._entry(name, meta, st)

    def delete(self, name):
        name = check_name(name)
        fp = os.path.join(self.dir, name)
        with self.lock:
            if not os.path.isfile(fp):
                raise FwError("no image %s" % name, "NOT_FOUND")
            os.remove(fp)
            idx = self._load()
            if idx.pop(name, None) is not None:
                self._save(idx)
        return name


def parse_multipart(ctype, body):
    """multipart/form-data -> {field: (filename or None, bytes)} (a small parser: one level, no nested parts)."""
    m = re.search(r'boundary="?([^";]+)"?', ctype or "")
    if not m:
        raise FwError("multipart without a boundary")
    sep = b"--" + m.group(1).encode("latin-1")
    out = {}
    for part in body.split(sep)[1:]:
        if part.startswith(b"--"):
            break
        part = part[2:] if part.startswith(b"\r\n") else part
        head, _, data = part.partition(b"\r\n\r\n")
        if data.endswith(b"\r\n"):
            data = data[:-2]
        disp = ""
        for ln in head.decode("utf-8", "replace").split("\r\n"):
            if ln.lower().startswith("content-disposition:"):
                disp = ln
        nm = re.search(r'\bname="([^"]*)"', disp)
        fn = re.search(r'\bfilename="([^"]*)"', disp)
        if nm:
            out[nm.group(1)] = (fn.group(1) if fn else None, data)
    return out
