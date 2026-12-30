"""Upkeep of the session recordings (sessions/*.jsonl, model.Canopy.session_fh): an SD card must not fill up.

At start and every hour: recordings older than keep_days go, then the oldest until the directory is under max_mb (the
current file is never removed; once it alone is over half of max_mb the model starts a new one, so the old part can
go next time). Every minute: the free space of data_dir; under min_free_mb the recording stops (event center:
"storage", warning) and starts again (a new file, "storage" info) once there is min_free_mb + RESUME_SLACK_MB free.
[record] keep_days / max_mb / min_free_mb in the config; [canopy] record = no turns the recording off altogether.
"""
import os
import shutil
import threading
import time

from . import paths

DEFAULT_KEEP_DAYS = 7
DEFAULT_MAX_MB = 100
DEFAULT_MIN_FREE_MB = 200
RESUME_SLACK_MB = 50              # free space must come back this much over the floor before recording again
CHECK_S = 60
CLEANUP_S = 3600
MB = 1024 * 1024


def _num(v, default, lo=0.0):
    try:
        f = float(v)
    except (TypeError, ValueError):
        return default
    return f if f >= lo else default


class SessionKeeper(object):
    def __init__(self, canopy, evc=None, keep_days=DEFAULT_KEEP_DAYS, max_mb=DEFAULT_MAX_MB,
                 min_free_mb=DEFAULT_MIN_FREE_MB, enabled=True):
        """enabled: [canopy] record (the model was built with record=enabled); off: no upkeep, nothing written."""
        self.c = canopy
        self.evc = evc
        self.keep_days = _num(keep_days, DEFAULT_KEEP_DAYS, 0.0)
        self.max_mb = _num(max_mb, DEFAULT_MAX_MB, 1.0)
        self.min_free_mb = _num(min_free_mb, DEFAULT_MIN_FREE_MB, 0.0)
        self.enabled = bool(enabled)
        self.stopped = None               # {"reason", "free_mb", "ts"} while the recording is held for space
        self.last_cleanup = None          # {"ts", "removed", "freed_bytes"}
        self.free_fn = self._free_mb      # tests: a function -> MB free
        self._thread = None
        self._stop = threading.Event()
        self._next_cleanup = 0.0

    @staticmethod
    def _free_mb():
        try:
            return shutil.disk_usage(paths.DATA_DIR).free / float(MB)
        except OSError:
            return None

    def files(self):
        """[(name, bytes, mtime)] of the recordings, oldest first."""
        out = []
        d = paths.SESSION_DIR
        if not os.path.isdir(d):
            return out
        for n in os.listdir(d):
            p = os.path.join(d, n)
            if n.endswith(".jsonl") and os.path.isfile(p):
                try:
                    st = os.stat(p)
                except OSError:
                    continue
                out.append((n, st.st_size, st.st_mtime))
        out.sort(key=lambda f: (f[2], f[0]))
        return out

    def _current(self):
        p = self.c.session_path
        return os.path.basename(p) if p else None

    def cleanup(self, now=None):
        """Old and over-the-cap recordings removed (never the current one). -> {"removed": [names], "freed_bytes"}."""
        now = now or time.time()
        cur = self._current()
        files = self.files()
        cap = self.max_mb * MB
        # the current file alone over half the cap: a new file, so the full one can go next time
        if cur and self.enabled:
            size = next((f[1] for f in files if f[0] == cur), 0)
            if size > cap / 2:
                self.c.rollover_session()
                files = self.files()
                cur = self._current()
        removed, freed = [], 0
        keep = []
        for n, size, mtime in files:
            if n != cur and self.keep_days and now - mtime > self.keep_days * 86400:
                if self._rm(n):
                    removed.append(n)
                    freed += size
                    continue
            keep.append((n, size, mtime))
        total = sum(f[1] for f in keep)
        for n, size, mtime in keep:
            if total <= cap:
                break
            if n == cur:
                continue
            if self._rm(n):
                removed.append(n)
                freed += size
                total -= size
        self.last_cleanup = {"ts": now, "removed": len(removed), "freed_bytes": freed}
        return {"removed": removed, "freed_bytes": freed}

    @staticmethod
    def _rm(name):
        try:
            os.remove(os.path.join(paths.SESSION_DIR, name))
            return True
        except OSError:
            return False

    def check_space(self, now=None):
        """Stop the recording under min_free_mb, start it again once there is RESUME_SLACK_MB more."""
        if not self.enabled:
            return
        free = self.free_fn()
        if free is None:
            return
        now = now or time.time()
        if self.stopped is None and free < self.min_free_mb:
            self.c.set_recording(False)
            self.stopped = {"reason": "low_space", "free_mb": round(free, 1), "ts": now}
            if self.evc is not None:
                self.evc.add("storage", "warning", "session recording stopped: %.0f MB free in %s (at least %.0f MB)" %
                             (free, paths.DATA_DIR, self.min_free_mb), None,
                             {"state": "stopped", "free_mb": round(free, 1), "min_mb": self.min_free_mb}, now)
        elif self.stopped is not None and free >= self.min_free_mb + RESUME_SLACK_MB:
            self.stopped = None
            self.c.set_recording(True)
            if self.evc is not None:
                self.evc.add("storage", "info", "session recording resumed: %.0f MB free" % free, None,
                             {"state": "resumed", "free_mb": round(free, 1), "min_mb": self.min_free_mb}, now)

    def tick(self, now=None):
        now = now or time.time()
        self.check_space(now)
        if now >= self._next_cleanup:
            self._next_cleanup = now + CLEANUP_S
            self.cleanup(now)

    def start(self):
        """The upkeep thread (main.py): a cleanup at once, then the space every minute, a cleanup every hour."""
        if self._thread is not None or not self.enabled:
            return

        def run():
            while True:
                try:
                    self.tick()
                except Exception:  # noqa: BLE001 - keep going
                    pass
                if self._stop.wait(CHECK_S):
                    return
        self._thread = threading.Thread(target=run, daemon=True, name="session-keeper")
        self._thread.start()

    def stop(self):
        self._stop.set()

    def status(self):
        files = self.files()
        free = self.free_fn()
        return {"enabled": self.enabled, "recording": bool(self.c.session_fh), "current": self._current(),
                "keep_days": self.keep_days, "max_mb": self.max_mb, "min_free_mb": self.min_free_mb,
                "files": len(files), "bytes": sum(f[1] for f in files), "free_mb": free if free is None else round(free, 1),
                "stopped": self.stopped, "last_cleanup": self.last_cleanup}
