"""Root FOTA on an AT root (canopy/rootfw.py, AT+WSIOFWUP): the session against a fake root that keeps the
firmware's rules (atcmd_wsio_fwup.c: chunks in order, a repeat taken, VERIFY's CRC and image check, APPLY, the boot
loader's install at the reboot), the capability, /api/rootfw's refusals.

    python3 -m unittest discover tools
"""
import os
import queue
import shutil
import struct
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import paths  # noqa: E402


def make_image(size=200 * 1024, root=True, fwup=True, seed=1):
    body = bytearray((i * 7 + seed) & 0xFF for i in range(size))
    struct.pack_into("<II", body, 0, 0x104D0000, 0x0002EDE9)
    k = 4096
    if root:
        body[k:k + 10] = b"HSPI_OPEN:"
        k += 64
    if fwup:
        body[k:k + 12] = b"AT+WSIOFWUP="
    return bytes(body)


class Clock(object):
    def __init__(self):
        self.t = 1000.0

    def now(self):
        return self.t

    def sleep(self, s):
        self.t += s


class FakeRoot(object):
    """The root's side of atcmd_wsio_fwup.c, and the boot loader at the reboot."""

    def __init__(self, max_size=0x200000, has_fwup=True, running_crc=0x11111111, paced=None, byte_s=0.0):
        self.max = max_size
        self.has_fwup = has_fwup
        self.paced = paced           # <paced> in AT+WSIOFWUP? (None: an older root, no field)
        self.byte_s = byte_s         # the flash's time a byte (the chunk's round trip on the test clock)
        self.sizes = []              # the data bytes of every chunk taken
        self.flash = bytearray(b"\xff" * max_size)
        self.running_crc = running_crc
        self.sess = None
        self.cmds = []
        self.lose_answer = set()     # chunk offsets whose "send done" is lost (once), the chunk written
        self.lose_chunk = set()      # chunk offsets lost before the root (once)
        self.corrupt = None          # an offset flipped after its write
        self.rebooting = 0           # status probes still answered by the old boot after the APPLY
        self.boots = 0
        self.mute_status = 0         # AT+WSIOFWUP? queries left unanswered (the root's AT task starved)
        self.mute_on_lose = 0        # ... set by a lost answer (lose_answer)

    def status(self):
        s = self.sess
        tail = "" if self.paced is None else ",%d" % self.paced
        if s is None:
            return '+WSIOFWUP:0,0,0,"00000000","00000000",0,0,%d,"%08X"%s' % (self.max, self.running_crc, tail)
        return '+WSIOFWUP:%d,%d,%d,"%08X","%08X",%d,%d,%d,"%08X"%s' % (
            s["state"], s["size"], s["written"], s["crc"], s["found"], s["check"], s["err"], self.max,
            self.running_crc, tail)

    def at(self, cmd):
        """-> (ok, lines)"""
        self.cmds.append(cmd)
        if cmd == "AT+VER?":
            return True, ['+VER:"1.3.7-rc1.c72","%d"' % self.boots]
        if not cmd.startswith("AT+WSIOFWUP") or not self.has_fwup:
            return False, []
        if cmd == "AT+WSIOFWUP?":
            if self.mute_status:
                self.mute_status -= 1
                return None, []
            if self.rebooting:
                self.rebooting -= 1
                if not self.rebooting:
                    self._boot()
                    return None, []          # the boot: no answer this time
            return True, [self.status()]
        op = cmd.split("=", 1)[1]
        if op.startswith('"BEGIN"'):
            _, size, crc = op.split(",")
            self.sess = {"state": 1, "size": int(size), "written": 0, "crc": int(crc.strip('"'), 16), "found": 0,
                         "check": 0, "err": 0}
            return True, []
        s = self.sess
        if op == '"VERIFY"':
            if not s or s["written"] != s["size"]:
                return False, []
            img = bytes(self.flash[:s["size"]])
            s["found"] = zlib.crc32(img) & 0xFFFFFFFF
            s["check"] = 1 | (2 if b"HSPI_OPEN:" in img else 0) | (4 if b"AT+WSIOFWUP=" in img else 0)
            s["state"], s["err"] = (2, 0) if s["found"] == s["crc"] else (3, 5)
            return s["state"] == 2, [self.status()]
        if op.startswith('"APPLY"'):
            if not s or s["state"] != 2 or ((s["check"] & 6) != 6 and not op.endswith(",1")):
                return False, []
            s["state"] = 4
            self.rebooting = 1
            return True, []
        if op == '"ABORT"':
            self.sess = None
            return True, []
        return False, []

    def _boot(self):
        s = self.sess
        if s and s["state"] == 4 and zlib.crc32(bytes(self.flash[:s["size"]])) & 0xFFFFFFFF == s["crc"]:
            self.running_crc = s["crc"]
        self.sess = None
        self.boots += 1

    def chunk(self, payload):
        """-> None (lost), True / False (send done / failed)"""
        s = self.sess
        off = struct.unpack(">I", payload[:4])[0]
        data = payload[4:]
        if off in self.lose_chunk:
            self.lose_chunk.discard(off)
            return None
        if not s or s["state"] != 1:
            return False
        if off != s["written"]:
            return off + len(data) <= s["written"] and bytes(self.flash[off:off + len(data)]) == data
        self.flash[off:off + len(data)] = data
        self.sizes.append(len(data))
        if self.corrupt is not None and off <= self.corrupt < off + len(data):
            self.flash[self.corrupt] ^= 0xFF
        s["written"] += len(data)
        if off in self.lose_answer:
            self.lose_answer.discard(off)
            self.mute_status = self.mute_on_lose
            return None
        return True


class FakeLink(object):
    """fota_link's ConsoleLink as wsio-console speaks: cmd(line), line(timeout) -> (tag, text)."""

    def __init__(self, root, clock):
        self.root = root
        self.clock = clock
        self.q = queue.Queue()
        self.closed = False

    def cmd(self, line):
        if line.startswith("at "):
            ok, lines = self.root.at(line[3:])
            for t in lines:
                self.q.put(("AT", t))
            if ok is not None:
                self.q.put(("AT", "OK" if ok else "ERROR"))
        elif line.startswith("sendp "):
            _, proto, dst, hx = line.split(" ", 3)
            assert int(proto) == 0xFFFE and dst == "all"
            payload = bytes.fromhex(hx)
            self.clock.sleep(self.root.byte_s * (len(payload) - 4))     # the root's flash write
            r = self.root.chunk(payload)
            if r is True:
                self.q.put(("EVT", "send done ff:ff:ff:ff:ff:ff %d B" % len(payload)))
            elif r is False:
                self.q.put(("EVT", "send FAILED ff:ff:ff:ff:ff:ff: bad parameter"))
        else:
            raise AssertionError(line)

    def line(self, timeout):
        try:
            return self.q.get_nowait()
        except queue.Empty:
            self.clock.sleep(timeout)
            return None

    def close(self):
        self.closed = True


class FakeCanopy(object):
    def __init__(self, source):
        self.source = source
        self.fota_job_link = False
        self.link_owner = None
        self.fota_loading = False
        self.lines = []

    def ingest(self, line, ts=None, src=None, tap=True):
        self.lines.append(line)


def at_source():
    from canopy.adapters.at_common import AtAdapterBase
    src = object.__new__(AtAdapterBase)
    src.name = "at_spi"
    return src


class RootFwTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy import fwlib, rootfw
        self.rootfw = rootfw
        self.lib = fwlib.FwLibrary()
        self.clock = Clock()
        self.root = FakeRoot()
        self.c = FakeCanopy(at_source())
        self.links = []

        def mk(canopy, src):
            ln = FakeLink(self.root, self.clock)
            self.links.append(ln)
            return ln
        self.up = rootfw.RootFwUpdate(self.c, self.lib, link_factory=mk, clock=self.clock.now,
                                      sleep=self.clock.sleep)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def run_job(self, data, name="root_new.bin", **kw):
        self.lib.save(name, data)
        r = self.up.start(name, **kw)
        self.assertTrue(r["ok"])
        self.up.thread.join(30)
        self.assertFalse(self.up.thread.is_alive())
        self.assertFalse(self.c.fota_job_link)         # ... and given back
        self.assertIsNone(self.c.link_owner)
        return self.up.state()

    def test_parse(self):
        d = self.rootfw.parse_fwup('+WSIOFWUP:2,1215744,1215744,"0A0B0C0D","0A0B0C0D",7,0,1966080,"DEADBEEF"')
        self.assertEqual((d["state"], d["written"], d["crc32"], d["check"], d["running_crc32"]),
                         ("verified", 1215744, "0a0b0c0d", 7, "deadbeef"))
        d = self.rootfw.parse_fwup('+WSIOFWUP:3,10,10,"00000001","00000002",1,5,100')
        self.assertEqual((d["state"], d["error"], d["running_crc32"]), ("failed", "crc", None))
        self.assertIsNone(self.rootfw.parse_fwup("+WSIOTREE:1"))
        self.assertIsNone(d["paced"])
        d = self.rootfw.parse_fwup('+WSIOFWUP:0,0,0,"00000000","00000000",0,0,1986560,"309D590C",1')
        self.assertEqual((d["running_crc32"], d["paced"]), ("309d590c", True))
        d = self.rootfw.parse_fwup('+WSIOFWUP:0,0,0,"00000000","00000000",0,0,1986560,"309D590C"')
        self.assertIsNone(d["paced"])

    def test_old_root_slow_flash_paced(self):
        """11-11: an older root (no <paced>) on the field root's flash (0.55 ms a byte, IRQs off the whole chunk):
        after two slow 1 KB chunks, OLD_CHUNK chunks with OLD_GAP x their round trip of quiet after each"""
        rf = self.rootfw
        self.root.byte_s = 0.00055
        data = make_image()
        t0 = self.clock.t
        st = self.run_job(data)
        self.assertEqual(st["result"], "installed", st)
        self.assertEqual(st["pace"], "slow flash")
        self.assertEqual((st["chunk"], st["gap"]), (rf.OLD_CHUNK, rf.OLD_GAP))
        self.assertEqual(self.root.sizes[:2], [1024, 1024])
        self.assertTrue(all(n <= rf.OLD_CHUNK for n in self.root.sizes[2:]))
        self.assertEqual(bytes(self.root.flash[:len(data)]), data)
        # the flash had about a third of the time: quiet twice as long as the writes
        flash = self.root.byte_s * len(data)
        self.assertGreater(self.clock.t - t0, flash * (1 + rf.OLD_GAP) * 0.95)
        self.assertTrue(any("slow" in x for x in self.c.lines))

    def test_old_root_fast_flash_not_paced(self):
        """the bench root's flash (35 us a byte): 1 KB chunks back to back, as before"""
        self.root.byte_s = 0.000035
        st = self.run_job(make_image())
        self.assertEqual(st["result"], "installed", st)
        self.assertIsNone(st["pace"])
        self.assertEqual(set(self.root.sizes[:-1]), {1024})

    def test_paced_root_not_paced_here(self):
        """a root with <paced> 1 rests by itself: 1 KB chunks back to back however long they take"""
        self.root.paced = 1
        self.root.byte_s = 0.0011
        st = self.run_job(make_image())
        self.assertEqual(st["result"], "installed", st)
        self.assertEqual((st["pace"], st["chunk"], st["gap"]), ("root", 1024, 0.0))
        self.assertEqual(set(self.root.sizes[:-1]), {1024})

    def test_busy_flag_and_tree_reads(self):
        """rootfw_busy from the start to the end (the confirm included); the session reads the root's node table
        itself every TREE_READ_S (no node info over the air), its lines kept out of the session's answers"""
        import threading
        rf = self.rootfw
        src = self.c.source
        reads = []
        seen = []
        src._info_lock = threading.Lock()

        def read_tree():
            reads.append(self.clock.t)
            for ln in self.links:
                if not ln.closed:
                    ln.q.put(("AT", "+WSIOTREE:\"02:00:00:00:00:01\",1"))
                    ln.q.put(("AT", "OK"))
        src._read_tree = read_tree
        orig_mk = self.up.make_link

        def mk(canopy, s):
            ln = orig_mk(canopy, s)
            ln.ad = src
            return ln
        self.up.make_link = mk
        orig_chunk = self.root.chunk

        def chunk(payload):
            seen.append(self.c.rootfw_busy)
            return orig_chunk(payload)
        self.root.chunk = chunk
        self.root.byte_s = 0.00055                      # an older root's slow flash: ~20 min on the test clock
        st = self.run_job(make_image())
        self.assertEqual(st["result"], "installed", st)
        self.assertTrue(all(seen))
        self.assertFalse(self.c.rootfw_busy)
        self.assertGreater(len(reads), 3)
        self.assertTrue(all(b - a >= rf.TREE_READ_S for a, b in zip(reads, reads[1:])))

    def test_busy_flag_cleared_on_failure(self):
        self.root.has_fwup = False
        st = self.run_job(make_image())
        self.assertEqual(st["phase"], "failed")
        self.assertFalse(self.c.rootfw_busy)

    def test_operator_pace(self):
        from canopy.rootfw import RootFwError
        self.root.byte_s = 0.00055
        data = make_image()
        self.lib.save("p.bin", data)
        for bad in ({"chunk": 8}, {"chunk": 4096}, {"gap": -1}, {"gap": "x"}):
            with self.assertRaises(RootFwError):
                self.up.request(dict(bad, fw="p.bin"))
        r = self.up.request({"fw": "p.bin", "chunk": 256, "gap": 1})
        self.assertTrue(r["ok"])
        self.up.thread.join(30)
        st = self.up.state()
        self.assertEqual(st["result"], "installed", st)
        self.assertEqual((st["pace"], st["chunk"], st["gap"]), ("operator", 256, 1.0))
        self.assertEqual(set(self.root.sizes[:-1]), {256})

    def test_caps(self):
        from canopy.adapters import describe_source
        _, dialect, caps = describe_source(at_source())
        self.assertEqual(dialect, "at")
        self.assertTrue(caps["root_fwup"])
        self.assertNotIn("fota", caps)                    # the cap of before (the Root FOTA view reads root_fwup)
        self.assertFalse(describe_source(None)[2]["root_fwup"])

    def test_installed(self):
        data = make_image()
        st = self.run_job(data)
        crc = zlib.crc32(data) & 0xFFFFFFFF
        self.assertEqual(st["phase"], "done", st)
        self.assertEqual(st["result"], "installed")
        self.assertTrue(st["installed"])
        self.assertEqual(st["running_before"], "11111111")
        self.assertEqual(st["running_after"], "%08x" % crc)
        # GET /api/rootfw root.running_crc32: the new boot's, not the check's
        self.assertEqual(st["root"]["running_crc32"], "%08x" % crc)
        self.assertEqual(st["root"]["state"], "idle")
        self.assertEqual(bytes(self.root.flash[:len(data)]), data)
        self.assertEqual(st["written"], len(data))
        self.assertEqual(st["pct"], 100)
        self.assertIn('AT+WSIOFWUP="BEGIN",%d,"%08X"' % (len(data), crc), self.root.cmds)
        self.assertIn('AT+WSIOFWUP="APPLY"', self.root.cmds)
        self.assertEqual(self.root.boots, 1)

    def test_resume_after_lost_answers(self):
        data = make_image()
        self.root.lose_answer = {3 * 1024, 50 * 1024}     # written, the answer lost: sent again, taken as a repeat
        self.root.lose_chunk = {7 * 1024}                  # never reached the root: AT+WSIOFWUP? says go on from it
        st = self.run_job(data)
        self.assertEqual(st["result"], "installed", st)
        self.assertEqual(st["retries"], 3)
        self.assertEqual(bytes(self.root.flash[:len(data)]), data)

    def test_busy_root_answers_late(self):
        """field 11-13: a join storm starves the root's AT task - a chunk and the status queries unanswered for a
        while: asked again with longer waits, the session goes on from the root's <written>"""
        data = make_image()
        self.root.lose_answer = {3 * 1024}
        self.root.mute_on_lose = 2
        st = self.run_job(data)
        self.assertEqual(st["result"], "installed", st)
        self.assertEqual(st["retries"], 1)
        self.assertEqual(bytes(self.root.flash[:len(data)]), data)
        logs = " | ".join(x["text"] for x in st["log"])
        self.assertEqual(logs.count("not answered"), 2)
        self.assertIn("answers again", logs)

    def test_busy_root_no_answer_gives_up(self):
        rf = self.rootfw
        self.root.lose_answer = {3 * 1024}
        self.root.mute_on_lose = 99
        t0 = self.clock.t
        st = self.run_job(make_image())
        self.assertEqual(st["phase"], "failed")
        self.assertIn("no answer from the root for %d s" % int(rf.CHUNK_S + sum(rf.STATUS_WAITS_S)), st["error"])
        self.assertGreaterEqual(self.clock.t - t0, rf.CHUNK_S + sum(rf.STATUS_WAITS_S))
        self.assertLess(rf.CHUNK_S + sum(rf.STATUS_WAITS_S), 120)          # under the root's idle end
        self.assertEqual(self.root.cmds[-1], 'AT+WSIOFWUP="ABORT"')

    def test_session_ended_on_the_root(self):
        """an answer that says the session ended (the root's idle end, error 8): given up at once"""
        orig = self.root.chunk

        def chunk(payload):
            if struct.unpack(">I", payload[:4])[0] == 5 * 1024:
                self.root.sess.update(state=3, err=8)
                return None
            return orig(payload)
        self.root.chunk = chunk
        st = self.run_job(make_image())
        self.assertEqual(st["phase"], "failed")
        self.assertIn("session is gone (failed, idle)", st["error"])
        self.assertEqual(st["retries"], 1)

    def test_verify_crc_fails_no_apply(self):
        data = make_image()
        self.root.corrupt = 9000
        st = self.run_job(data)
        self.assertEqual(st["phase"], "failed")
        self.assertIn("VERIFY failed", st["error"])
        self.assertNotIn('AT+WSIOFWUP="APPLY"', self.root.cmds)
        self.assertEqual(self.root.cmds[-1], 'AT+WSIOFWUP="ABORT"')     # the root drops what it staged
        self.assertEqual(self.root.running_crc, 0x11111111)             # the old image runs on

    def test_node_image_refused(self):
        from canopy.rootfw import RootFwError
        data = make_image(root=False)
        self.lib.save("node.bin", data)
        with self.assertRaises(RootFwError) as cm:
            self.up.start("node.bin")
        self.assertEqual(cm.exception.status, 400)
        self.assertIn("HSPI", str(cm.exception))
        self.assertEqual(self.root.cmds, [])                             # nothing sent
        dry = self.up.start("node.bin", dry_run=True)
        self.assertFalse(dry["ok"])
        st = self.run_job(data, name="node2.bin", force=True)           # forced: applied with ,1
        self.assertEqual(st["result"], "installed")
        self.assertIn('AT+WSIOFWUP="APPLY",1', self.root.cmds)

    def test_no_fwup_image_needs_force(self):
        """an image without AT+WSIOFWUP (an older root): refused, or forced (APPLY,1); the root comes back without
        AT+WSIOFWUP?: unconfirmed"""
        from canopy.rootfw import RootFwError
        data = make_image(fwup=False)
        self.lib.save("old.bin", data)
        with self.assertRaises(RootFwError) as cm:
            self.up.start("old.bin")
        self.assertIn("USB", str(cm.exception))
        orig = self.root._boot

        def old_boot():
            orig()
            self.root.has_fwup = False
        self.root._boot = old_boot
        st = self.run_job(data, name="old2.bin", force=True)
        self.assertIn('AT+WSIOFWUP="APPLY",1', self.root.cmds)
        self.assertEqual(st["result"], "unconfirmed")
        self.assertTrue(st["warnings"])

    def test_not_a_firmware(self):
        from canopy.rootfw import RootFwError
        self.lib.save("junk.bin", b"\x00" * (100 * 1024))
        with self.assertRaises(RootFwError):
            self.up.start("junk.bin", force=True)

    def test_root_without_fwup(self):
        self.root.has_fwup = False
        st = self.run_job(make_image())
        self.assertEqual(st["phase"], "failed")
        self.assertIn("USB", st["error"])
        self.assertFalse(any(c.startswith('AT+WSIOFWUP="BEGIN"') for c in self.root.cmds))

    def test_too_big(self):
        self.root.max = 100 * 1024
        st = self.run_job(make_image(size=150 * 1024))
        self.assertEqual(st["phase"], "failed")
        self.assertIn("does not fit", st["error"])

    def test_no_apply(self):
        st = self.run_job(make_image(), apply=False)
        self.assertEqual((st["phase"], st["result"]), ("done", "verified"))
        self.assertNotIn('AT+WSIOFWUP="APPLY"', self.root.cmds)

    def test_abort(self):
        data = make_image(size=400 * 1024)
        orig = self.root.chunk

        def slow(payload):
            if struct.unpack(">I", payload[:4])[0] == 10 * 1024:
                self.up.stop.set()                   # an abort while chunks go
            return orig(payload)
        self.root.chunk = slow
        st = self.run_job(data)
        self.assertEqual(st["phase"], "aborted")
        self.assertEqual(self.root.cmds[-1], 'AT+WSIOFWUP="ABORT"')
        self.assertNotIn('AT+WSIOFWUP="VERIFY"', self.root.cmds)

    def test_busy_and_not_supported(self):
        from canopy.rootfw import RootFwError
        self.lib.save("a.bin", make_image())
        self.c.fota_job_link = True
        with self.assertRaises(RootFwError) as cm:
            self.up.start("a.bin")
        self.assertEqual(cm.exception.status, 409)
        self.c.fota_job_link = False
        self.c.source = None
        with self.assertRaises(RootFwError) as cm:
            self.up.start("a.bin")
        self.assertEqual(cm.exception.status, 501)

    def test_not_installed(self):
        data = make_image()
        orig = self.root._boot

        def bad_boot():                          # the boot loader did not install it: the old image runs
            self.root.sess = None
            self.root.boots += 1
        self.root._boot = bad_boot
        st = self.run_job(data)
        self.root._boot = orig
        self.assertEqual(st["result"], "not installed")
        self.assertFalse(st["installed"])
        self.assertEqual(st["root"]["running_crc32"], "11111111")     # the old image still runs


if __name__ == "__main__":
    unittest.main()
