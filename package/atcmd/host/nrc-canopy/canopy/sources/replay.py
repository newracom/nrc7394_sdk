"""Replay of a session recording or a plain text capture."""
import json
import threading


class ReplaySource(threading.Thread):
    def __init__(self, canopy, path, rate=50.0, loop=False):
        super().__init__(daemon=True, name="replay")
        self.c, self.path, self.rate, self.loop = canopy, path, rate, loop
        self._stop = threading.Event()

    def stop(self):
        self._stop.set()

    def run(self):
        self.c.update_source_info(self, connected=True, detail="replaying")
        while not self._stop.is_set():
            last_ts = None
            try:
                with open(self.path, "r", encoding="utf-8", errors="replace") as f:
                    for line in f:
                        if self._stop.is_set():
                            break
                        line = line.rstrip("\r\n")
                        raw, ts = line, None
                        if line.startswith("{"):
                            try:
                                rec = json.loads(line)
                                if isinstance(rec, dict) and "raw" in rec:
                                    raw, ts = rec["raw"], rec.get("ts")
                            except ValueError:
                                pass
                        if ts is not None and last_ts is not None:
                            self._stop.wait(min(max(ts - last_ts, 0.0), 2.0))
                        else:
                            self._stop.wait(1.0 / self.rate if self.rate > 0 else 0)
                        if ts is not None:
                            last_ts = ts
                        self.c.ingest(raw, src=self)
            except OSError as e:
                self.c.ingest("[console] replay error: %s" % e, src=self)
                break
            if not self.loop:
                break
        self.c.update_source_info(self, connected=False, detail="replay finished")
