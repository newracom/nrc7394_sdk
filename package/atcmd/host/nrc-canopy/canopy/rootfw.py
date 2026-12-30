"""Root FOTA on an AT root: the root's own firmware from the firmware library over its AT link (AT+WSIOFWUP,
docs/atcmd_wsio.md "Root firmware update"). GET/POST /api/rootfw.

    check     AT+WSIOFWUP? (the root has it, the FOTA area's size, the running image's CRC), AT+VER?
    begin     AT+WSIOFWUP="BEGIN",<size>,"<crc32>": nothing staged can install any more
    transfer  the chunks as wsio-console's `sendp 65534 all <offset BE32 + data>` (AT+WSIOSENDP data mode, the
              transfer the Canopy FOTA session uses), one at a time, each until its "send done"; a refusal or no
              answer: AT+WSIOFWUP? <written> says where to go on from. An older root (no <paced>) on a slow flash
              gets small chunks and quiet between them (SLOW_RTT_S / OLD_CHUNK / OLD_GAP), the request may set its
              own (chunk, gap)
    verify    AT+WSIOFWUP="VERIFY": the CRC-32 over the FOTA area, an ATCMD HSPI root image with AT+WSIOFWUP
              (else only with force)
    apply     AT+WSIOFWUP="APPLY": the root marks the image and reboots; the boot loader installs it
    confirm   the link given back; AT+WSIOFWUP? again until the root answers from its new boot: installed when its
              running CRC is the image's

Before the apply the root runs its image as before (an abort or a failure leaves it so). The session owns the AT
link from the check to the apply (model.Canopy.fota_job_link / link_owner, as a FOTA chain job does).
"""
import re
import struct
import threading
import time
import zlib

PROTO = 0xFFFE              # ATCMD_WSIO_PROTO_FWUP: taken by the root, never sent
CHUNK = 1024                # data bytes per chunk (the root takes up to 1491)
MIN_SIZE = 64 * 1024
AT_S = 5.0                  # an AT command's answer
VERIFY_S = 30.0             # VERIFY / APPLY: a CRC over the whole FOTA area
CHUNK_S = 5.0               # one chunk's "send done"
CHUNK_TRIES = 8             # failures in a row before the session gives up
# A chunk without its answer is not a session gone: the root's AT task (priority 2) gets no CPU while its SAE task
# (priority 29) computes a join storm's commits (~1.5 s each; field 11-13: ~1 a second for 2 min) and wsio-console
# waits on the root's OK meanwhile. AT+WSIOFWUP? is asked again after each wait (65 s in all, under the root's
# 120 s idle end of the session); the session goes on from the root's <written> while it is still receiving, and
# gives up only on an answer that says the session ended (idle, failed) or no answer at all.
STATUS_WAITS_S = (5.0, 10.0, 20.0, 30.0)
ABORT_S = 15.0              # the ABORT of a session that gives up (the root may still be busy)
REBOOT_HOLD_S = 8.0         # after the APPLY, before the first probe (the root's reboot is 0.5 s after its OK)
REBOOT_WAIT_S = 300.0       # the boot loader's copy and the root's boot
PROBE_S = 5.0
# A root without <paced> 1 in its AT+WSIOFWUP? (atcmd_wsio_fwup.c before 11-12) writes a chunk to its flash in one
# call with every IRQ masked: a 1 KB chunk masked them 0.57 s on the 200-node field root (0.55 ms a byte), and the
# chunks back to back kept them masked ~97 % of the time until its watchdog reset it (11-11). Once a chunk's round
# trip shows such a flash (SLOW_RTT_S), that root gets OLD_CHUNK bytes a chunk and OLD_GAP times the chunk's round
# trip of quiet after each (the IRQs masked ~70 ms at a time, about a third of the time). A root with <paced> 1
# writes a chunk a piece at a time with rests of its own: 1 KB chunks back to back.
SLOW_RTT_S = 0.2
OLD_CHUNK = 128
OLD_GAP = 2.0
# The session holds the link for up to ~40 min: the pollers are off (model.Canopy.link_busy), the session reads the
# root's node table itself between two chunks every TREE_READ_S - the root's memory, no air time (the node info
# queries, which go over the air, stay off) - so that the tree's statuses do not age through the update.
TREE_READ_S = 60.0
CHUNK_MIN, CHUNK_MAX = 16, 1024     # the request's "chunk"
GAP_MAX = 10.0                      # the request's "gap"

STATES = {0: "idle", 1: "receiving", 2: "verified", 3: "failed", 4: "applying"}
ERRORS = {0: None, 1: "state", 2: "chunk order", 3: "range", 4: "flash", 5: "crc", 6: "image", 7: "not a root",
          8: "idle"}
CHK_VECTOR, CHK_ROOT, CHK_FWUP = 1, 2, 4
PHASES = ("check", "begin", "transfer", "verify", "apply", "confirm")
ACTIVE = set(PHASES)

HEX8 = r'"?([0-9A-Fa-f]{8})"?'
FWUP_RE = re.compile(r'^\+WSIOFWUP:\s*(\d+),(\d+),(\d+),' + HEX8 + ',' + HEX8 + r',(\d+),(\d+),(\d+)(?:,' + HEX8 +
                     r'(?:,(\d+))?)?')
VER_RE = re.compile(r'^\+VER:\s*(.*)$')
SEND_DONE_RE = re.compile(r'^send done \S+ (\d+) B')
SEND_FAIL_RE = re.compile(r'^send FAILED \S+:?\s*(.*)$')


class RootFwError(Exception):
    def __init__(self, msg, status=409, code="CONFLICT"):
        super().__init__(msg)
        self.status = status
        self.code = code


def parse_fwup(text):
    """+WSIOFWUP:<state>,<size>,<written>,"<crc>","<crc found>",<check>,<error>,<max>[,"<running crc>"[,<paced>]]
    -> dict ("paced": None from a root that does not tell)."""
    m = FWUP_RE.match((text or "").strip())
    if not m:
        return None
    g = m.groups()
    st = int(g[0])
    return {"state": STATES.get(st, str(st)), "state_n": st, "size": int(g[1]), "written": int(g[2]),
            "crc32": g[3].lower(), "crc32_found": g[4].lower(), "check": int(g[5]), "error_n": int(g[6]),
            "error": ERRORS.get(int(g[6]), str(g[6])), "max": int(g[7]),
            "running_crc32": g[8].lower() if g[8] else None, "paced": None if g[9] is None else g[9] != "0"}


def image_check(data):
    """What the root's VERIFY will find, from the bytes: {vector, root, fwup} (CHK_* of atcmd_wsio_fwup.c)."""
    vec = False
    if len(data) >= 8:
        sp, reset = struct.unpack_from("<II", data, 0)
        vec = (sp & 0xFF000000) == 0x10000000 and not sp & 3 and bool(reset & 1) and reset > 0x10000
    return {"vector": vec, "root": b"HSPI_OPEN:" in data, "fwup": b"AT+WSIOFWUP=" in data}


def chunk_line(off, data):
    return "sendp %d all %s" % (PROTO, (struct.pack(">I", off) + data).hex())


class RootFwUpdate(object):
    def __init__(self, canopy, fwlib, link_factory=None, clock=time.monotonic, sleep=time.sleep):
        self.c = canopy
        self.fw = fwlib
        if link_factory is None:
            from .fota_link import make_link
            link_factory = make_link
        self.make_link = link_factory
        self.clock = clock
        self.sleep = sleep
        self.lock = threading.Lock()
        self.stop = threading.Event()
        self.thread = None
        self.n = 0
        self.st = {"id": 0, "phase": "idle", "log": []}

    # -- state ---------------------------------------------------------------------------------------------------------
    def state(self):
        with self.lock:
            out = dict(self.st)
            out["log"] = list(self.st.get("log", []))
            out["running"] = self.running()
            out["chunk"] = self.st.get("chunk") or CHUNK
            return out

    def running(self):
        return self.thread is not None and self.thread.is_alive()

    def _set(self, **kw):
        with self.lock:
            self.st.update(kw)

    def _log(self, text):
        with self.lock:
            log = self.st.setdefault("log", [])
            log.append({"ts": time.time(), "text": text})
            del log[:-200]
        try:
            self.c.ingest("[rootfw] " + text, tap=False)
        except Exception:  # noqa: BLE001
            pass

    # -- requests ------------------------------------------------------------------------------------------------------
    def request(self, b):
        op = (b or {}).get("op") or "start"
        if op == "abort":
            return self.abort()
        if op != "start":
            raise RootFwError("op: start or abort", 400, "INVALID")
        chunk, gap = b.get("chunk"), b.get("gap")
        try:
            chunk = None if chunk in (None, "") else int(chunk)
            gap = None if gap in (None, "") else float(gap)
        except (TypeError, ValueError):
            raise RootFwError("chunk: bytes %d..%d, gap: 0..%g" % (CHUNK_MIN, CHUNK_MAX, GAP_MAX), 400, "INVALID")
        if (chunk is not None and not CHUNK_MIN <= chunk <= CHUNK_MAX) or (gap is not None and not 0 <= gap <= GAP_MAX):
            raise RootFwError("chunk: bytes %d..%d, gap: 0..%g" % (CHUNK_MIN, CHUNK_MAX, GAP_MAX), 400, "INVALID")
        return self.start(b.get("fw"), bool(b.get("force")), b.get("apply", True) not in (False, 0, "0", "no"),
                          bool(b.get("dry_run")), chunk=chunk, gap=gap)

    def start(self, name, force=False, apply=True, dry_run=False, chunk=None, gap=None):
        """chunk / gap: the operator's pace (bytes a chunk; quiet after each chunk, times its round trip), else the
        root's own (<paced>) or the slow-flash pace of an older root (OLD_CHUNK / OLD_GAP)"""
        from .adapters import describe_source
        src = self.c.source
        aname, dialect, caps = describe_source(src)
        if not caps.get("root_fwup"):
            raise RootFwError((getattr(src, "GAPS", None) or {}).get("root_fwup") or
                              "%s: no root firmware update (an AT root has it: at_spi / at_uart)" % aname, 501,
                              "NOT_SUPPORTED")
        if not name:
            raise RootFwError("fw: an image of the firmware library (GET /api/fw)", 400, "INVALID")
        entry, data = self.fw.read(name)
        chk = image_check(data)
        problems = []
        if len(data) < MIN_SIZE:
            problems.append("smaller than %d B: not a root image" % MIN_SIZE)
        if not chk["vector"]:
            problems.append("no XIP vector table: not a firmware image")
        if not chk["root"] and not force:
            problems.append("not an ATCMD HSPI root image (no HSPI_OPEN:) - a node or UART image would cut the "
                            "root off its host; force to send it anyway")
        if not chk["fwup"] and not force:
            problems.append("the image has no AT+WSIOFWUP: the root's next update would need USB (an older root image; force to send it anyway)")
        warnings = [] if chk["fwup"] else ["the image has no AT+WSIOFWUP: the root's next update needs USB"]
        plan = {"image": {k: entry.get(k) for k in ("name", "size", "md5", "crc32")}, "check": chk,
                "chunks": (len(data) + CHUNK - 1) // CHUNK, "force": force, "apply": apply, "warnings": warnings,
                "problems": problems, "adapter": aname}
        if dry_run or problems:
            if problems and not dry_run:
                raise RootFwError("; ".join(problems), 400, "INVALID")
            return dict(plan, ok=not problems, dry_run=True)
        with self.lock:
            if self.running():
                raise RootFwError("a root firmware update runs (POST /api/rootfw op abort)")
            if self.c.fota_job_link:
                raise RootFwError("the root's link is busy: a FOTA chain job or image load runs")
            self.n += 1
            self.stop.clear()
            self.st = {"id": self.n, "phase": "check", "started": time.time(), "ended": None, "result": None,
                       "error": None, "image": plan["image"], "check": chk, "warnings": warnings, "force": force,
                       "apply": apply, "adapter": aname, "size": len(data), "written": 0, "pct": 0,
                       "rate_bps": None, "eta_s": None, "retries": 0, "root": None, "ver_before": None,
                       "ver_after": None, "running_before": None, "running_after": None, "installed": None,
                       "chunk": chunk or CHUNK, "gap": gap or 0.0,
                       "pace": "operator" if chunk is not None or gap is not None else None,
                       "log": []}
            self.thread = threading.Thread(target=self._run, args=(src, data), daemon=True, name="rootfw")
            # the link is the session's before its thread runs (as fota_job.py's); everything else on the root
            # waits until the session ends, its reboot and confirm included (model.Canopy.link_busy)
            self.c.fota_job_link = True
            self.c.link_owner = self.thread
            self.c.rootfw_busy = True
            try:
                self.thread.start()
            except RuntimeError:
                self._release()
                self.c.rootfw_busy = False
                raise
        return dict(plan, ok=True, id=self.n)

    def abort(self):
        with self.lock:
            run = self.running()
            phase = self.st.get("phase")
        if not run:
            return {"ok": True, "running": False}
        if phase in ("apply", "confirm"):
            raise RootFwError("too late: the root applies the image (its reboot installs it)")
        self.stop.set()
        return {"ok": True, "running": True, "aborting": True}

    # -- the session ---------------------------------------------------------------------------------------------------
    def _release(self):
        self.c.fota_job_link = False
        self.c.link_owner = None

    def _lines(self, link, until, timeout):
        """link lines until `until(tag, text)` returns non-None (that value) or the timeout (None)."""
        end = self.clock() + timeout
        while True:
            left = end - self.clock()
            if left <= 0:
                return None
            x = link.line(min(left, 0.5))
            if x is None:
                continue
            r = until(x[0], x[1])
            if r is not None:
                return r

    def _at(self, link, cmd, timeout=AT_S):
        """(ok | None on no answer, the answer lines)"""
        got = []

        def until(tag, text):
            if tag != "AT":
                return None
            t = text.strip()
            if t in ("OK", "ERROR"):
                return t
            got.append(t)
            return None
        link.cmd("at " + cmd)
        r = self._lines(link, until, timeout)
        return (None if r is None else r == "OK"), got

    def _status(self, link, timeout=AT_S):
        ok, lines = self._at(link, "AT+WSIOFWUP?", timeout)
        for t in lines:
            d = parse_fwup(t)
            if d:
                return ok, d
        return ok, None

    def _version(self, link):
        ok, lines = self._at(link, "AT+VER?")
        for t in lines:
            m = VER_RE.match(t)
            if m:
                return m.group(1)
        return None

    def _run(self, src, data):
        link = None
        released = False
        try:
            link = self.make_link(self.c, src)
            if link is None:
                raise RootFwError("no AT link to the root")
            crc = zlib.crc32(data) & 0xFFFFFFFF
            ok, st = self._status(link)
            if not ok or st is None:
                raise RootFwError("the root has no AT+WSIOFWUP (its firmware predates it: update it once over USB)"
                                  if ok is False else "the root does not answer AT+WSIOFWUP?")
            if len(data) > st["max"]:
                raise RootFwError("%d B does not fit the root's FOTA area (%d B)" % (len(data), st["max"]))
            ver = self._version(link)
            self._set(root=st, ver_before=ver, running_before=st["running_crc32"])
            if self.st.get("pace") is None and st["paced"]:
                self._set(pace="root")
            self._log("root %s, running crc %s, FOTA area %d B, %s" % (
                ver or "?", st["running_crc32"] or "?", st["max"],
                {"root": "the root paces its flash", "operator": "chunk %d B, gap %gx" % (
                    self.st["chunk"], self.st["gap"])}.get(self.st.get("pace"),
                                                           "an older root: paced here if its flash is slow")))

            self._set(phase="begin")
            ok, _ = self._at(link, 'AT+WSIOFWUP="BEGIN",%d,"%08X"' % (len(data), crc), AT_S)
            if not ok:
                raise RootFwError("BEGIN refused" if ok is False else "BEGIN: no answer")
            self._log("begin %d B crc32 %08x" % (len(data), crc))

            self._set(phase="transfer")
            self._transfer(link, data)

            self._set(phase="verify")
            ok, lines = self._at(link, 'AT+WSIOFWUP="VERIFY"', VERIFY_S)
            st = next((d for d in (parse_fwup(t) for t in lines) if d), None)
            self._set(root=st)
            if not ok or not st or st["state"] != "verified":
                raise RootFwError("VERIFY failed: %s" % (
                    "crc %s, expected %08x" % (st["crc32_found"], crc) if st and st["error"] == "crc"
                    else (st["error"] if st else "no answer")))
            if st["check"] & (CHK_ROOT | CHK_FWUP) != CHK_ROOT | CHK_FWUP and not self.st.get("force"):
                raise RootFwError("the root found no ATCMD HSPI root with AT+WSIOFWUP in the image (force to apply anyway)")
            self._log("verified: crc32 %s, check 0x%x" % (st["crc32_found"], st["check"]))

            if not self.st.get("apply"):
                self._set(phase="done", result="verified")
                self._log("staged and verified, not applied (an abort or a new BEGIN drops it)")
                return
            if self.stop.is_set():
                raise RootFwError("aborted")

            self._set(phase="apply")
            ok, _ = self._at(link, 'AT+WSIOFWUP="APPLY"%s' % (",1" if self.st.get("force") else ""), VERIFY_S)
            if ok is False:
                raise RootFwError("APPLY refused")
            t_apply = time.time()
            self._log("applied: the root reboots, its boot loader installs the image")
            self._set(phase="confirm", applied=t_apply)
            # the link back to the adapter: its reboot / relink handling and pollers go on as for any root reset
            link.close()
            link = None
            self._release()
            released = True
            self._confirm(src, crc)
        except RootFwError as e:
            self._abort_root(link)
            self._set(phase="failed" if str(e) != "aborted" else "aborted", result="failed", error=str(e))
            self._log("FAILED: %s" % e if str(e) != "aborted" else "aborted")
        except Exception as e:  # noqa: BLE001
            self._abort_root(link)
            self._set(phase="failed", result="failed", error="%s: %s" % (type(e).__name__, e))
            self._log("FAILED: %s: %s" % (type(e).__name__, e))
        finally:
            if link is not None:
                try:
                    link.close()
                except Exception:  # noqa: BLE001
                    pass
            if not released:
                self._release()
            self.c.rootfw_busy = False
            self._set(ended=time.time())

    def _status_patient(self, link, off, why):
        """AT+WSIOFWUP? after a chunk without its answer, again after each of STATUS_WAITS_S: the root's status, or
        None (no answer at all)"""
        t0 = self.clock() - CHUNK_S         # the chunk's own wait included
        for i, w in enumerate(STATUS_WAITS_S):
            if self.stop.is_set():
                raise RootFwError("aborted")
            ok, st = self._status(link, w)
            waited = self.clock() - t0
            if st is not None:
                if i:
                    self._log("chunk at %d: the root answers again after %d s" % (off, int(waited)))
                return st
            self._log("chunk at %d: %s, AT+WSIOFWUP? not answered (%d s so far, try %d/%d)" % (
                off, why, int(waited), i + 1, len(STATUS_WAITS_S)))
        return None

    def _tree_read(self, link):
        """Between two chunks, every TREE_READ_S: the root's node table (AT+WSIOTREE?) from the session's own thread
        (it owns the link). Not the poller's poll_tree(): that one asks moved nodes their info over the air. Its
        lines are drained from the session's queue: a late OK must not end the session's next command."""
        ad = getattr(link, "ad", None)
        if ad is None or self.c.source is not ad or not hasattr(ad, "_read_tree"):
            return False
        now = self.clock()
        if now - getattr(self, "_tree_t", now) < TREE_READ_S:
            return False
        self._tree_t = now
        lock = getattr(ad, "_info_lock", None)
        got = lock.acquire(timeout=1.0) if lock is not None else False
        try:
            ad._read_tree()
        except Exception:  # noqa: BLE001  (a table read is no reason to stop the update)
            pass
        finally:
            if got:
                lock.release()
        while link.line(0) is not None:
            pass
        return True

    def _abort_root(self, link):
        """A session that stops before the apply: the root drops what it staged (its FOTA info erased)."""
        if link is None or self.st.get("phase") in ("confirm", "apply"):
            return
        try:
            self._at(link, 'AT+WSIOFWUP="ABORT"', ABORT_S)
        except Exception:  # noqa: BLE001
            pass

    def _transfer(self, link, data):
        size = len(data)
        off = 0
        fails = 0
        t0 = self.clock()
        last_log = -1
        chunk, gap = self.st.get("chunk") or CHUNK, self.st.get("gap") or 0.0
        slow = 0                    # chunks in a row slower than SLOW_RTT_S (two: an older root's slow flash)
        self._tree_t = self.clock()
        while off < size:
            if self.stop.is_set():
                raise RootFwError("aborted")
            part = data[off:off + chunk]
            want = len(part) + 4
            t_chunk = self.clock()
            link.cmd(chunk_line(off, part))

            def until(tag, text):
                if tag == "EVT":
                    m = SEND_DONE_RE.match(text)
                    if m and int(m.group(1)) == want:
                        return "ok"
                    m = SEND_FAIL_RE.match(text)
                    if m:
                        return "fail: " + m.group(1)
                elif tag == "ERR":
                    return "fail: " + text
                return None
            r = self._lines(link, until, CHUNK_S)
            if r == "ok":
                off += len(part)
                fails = 0
                rtt = self.clock() - t_chunk
                slow = slow + 1 if rtt > SLOW_RTT_S else 0
                if self.st.get("pace") is None and slow >= 2 and chunk > OLD_CHUNK:
                    # an older root on a slow flash: its IRQs off the whole chunk long
                    chunk, gap = OLD_CHUNK, OLD_GAP
                    self._set(pace="slow flash", chunk=chunk, gap=gap)
                    self._log("a %d B chunk took %d ms (an older root's flash, IRQs off all along): %d B chunks, "
                              "%gx their time of quiet after each" % (len(part), int(rtt * 1000), chunk, gap))
                if gap > 0 and off < size:
                    self.sleep(rtt * gap)
                self._tree_read(link)
            else:
                fails += 1
                self._set(retries=self.st.get("retries", 0) + 1)
                st = self._status_patient(link, off, r or "no answer")
                if st is None:
                    raise RootFwError("chunk at %d: %s; no answer from the root for %d s (busy: a join storm? its "
                                      "session ends after 120 s idle)" % (off, r or "no answer",
                                                                        int(CHUNK_S + sum(STATUS_WAITS_S))))
                if st["state"] != "receiving":
                    raise RootFwError("chunk at %d: %s; the root's session is gone (%s%s)" % (
                        off, r or "no answer", st["state"], ", %s" % st["error"] if st["error"] else ""))
                self._log("chunk at %d: %s; the root has %d B, going on from there" % (off, r or "no answer",
                                                                                     st["written"]))
                off = st["written"]
                if fails >= CHUNK_TRIES:
                    raise RootFwError("%d chunks in a row failed at %d" % (fails, off))
            el = max(self.clock() - t0, 1e-3)
            rate = off / el
            self._set(written=off, pct=int(100 * off / size), rate_bps=int(rate),
                      eta_s=int((size - off) / rate) if rate > 0 else None)
            p10 = 10 * off // size
            if p10 != last_log:
                last_log = p10
                self._log("transfer %d%% (%d / %d B)" % (100 * off // size, off, size))
        ok, st = self._status(link)
        if not st or st["written"] != size:
            raise RootFwError("the root has %s of %d B" % (st["written"] if st else "?", size))

    def _confirm(self, src, crc):
        """The root's new boot: AT+WSIOFWUP? answered from it (no session: state idle) with its running CRC."""
        self.sleep(REBOOT_HOLD_S)
        end = self.clock() + REBOOT_WAIT_S
        want = "%08x" % crc
        refused = 0
        while self.clock() < end:
            if self.c.source is not src:
                self._set(phase="done", result="unconfirmed", error="the adapter was replaced before the root "
                                                                    "came back")
                return
            link = None
            try:
                link = self.make_link(self.c, src)
                ok, st = self._status(link, PROBE_S)
                refused = refused + 1 if ok is False else 0
                if refused >= 3:
                    # an image without AT+WSIOFWUP (forced): it answers, its CRC unknown (three times: not a root
                    # still starting its WSIO commands)
                    ver = self._version(link)
                    with self.lock:
                        root = dict(self.st.get("root") or {}, running_crc32=None)
                    self._set(phase="done", result="unconfirmed", ver_after=ver, installed=None, root=root)
                    self._log("the root is back (%s) without AT+WSIOFWUP: not confirmed by its CRC" % (ver or "?"))
                    return
                if st is not None and st["state"] != "applying":
                    ver = self._version(link)
                    inst = st["running_crc32"] == want
                    # root: its new boot's answer (the check's was from before the apply)
                    self._set(phase="done", result="installed" if inst else "not installed", ver_after=ver,
                              root=st, running_after=st["running_crc32"], installed=inst,
                              error=None if inst else "the root runs crc %s, not the image's %s" % (
                                  st["running_crc32"], want))
                    self._log("the root is back: %s, running crc %s - %s" % (
                        ver or "?", st["running_crc32"], "the new image" if inst else "NOT the new image"))
                    return
            except Exception:  # noqa: BLE001  (the link restarts around the root's boot)
                pass
            finally:
                if link is not None:
                    try:
                        link.close()
                    except Exception:  # noqa: BLE001
                        pass
            self.sleep(PROBE_S)
        self._set(phase="failed", result="no answer", error="the root did not answer within %d s of the apply" %
                  int(REBOOT_WAIT_S))
        self._log("FAILED: no answer from the root %d s after the apply" % int(REBOOT_WAIT_S))
