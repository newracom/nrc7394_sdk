"""A node's neighbors (the strongest parents it heard in Smart Connection's last listen): the block decoder, its three
carriers (+WSIONBR of the SDK node info, LINKSTAT field 30 / a full LINKSTAT's candidates, EVENT NBR), the model's
neighbors / neighbors_ts with each BSSID's node key, POST /api/node/<mac>/neighbors (the node info first, CTRL NBR when
it brought none) and CTRL RCFG's nbr_n.

    python3 -m unittest discover tools
"""
import os
import shutil
import struct
import sys
import tempfile
import threading
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import paths  # noqa: E402

ROOT_AP = "8a:57:1d:f1:e1:76"
NODE = "88:57:1d:f1:e0:f1"


def entry(hop, rssi, bssid, own=NODE):
    """One block entry as nrc_wsio_tree_nbr_block() writes it (the short form when the first 3 bytes match), no
    score."""
    b = bytes(int(x, 16) for x in bssid.split(":"))
    o = bytes(int(x, 16) for x in own.split(":"))
    hf = 0x3F if hop is None else hop
    x = b[0] ^ o[0]
    if x in (0, 2) and b[1:3] == o[1:3]:
        hf |= 0x80 | (0x40 if x else 0)
        body = b[3:]
    else:
        body = b
    return bytes([hf, rssi & 0xFF]) + body


def block(entries, score=False):
    """entries: [(hop, rssi, bssid, score)] -> the block."""
    b = bytes([len(entries) | (0x80 if score else 0)])
    for hop, rssi, bssid, sc in entries:
        e = entry(hop, rssi, bssid)
        if score:
            e += struct.pack(">h", -32768 if sc is None else sc)
        b += e
    return b


def pb_varint(v):
    out = b""
    while True:
        x = v & 0x7F
        v >>= 7
        out += bytes([x | (0x80 if v else 0)])
        if not v:
            return out


def pb_bytes(field, data):
    return pb_varint(field << 3 | 2) + pb_varint(len(data)) + data


def pb_u32(field, v):
    return pb_varint(field << 3) + pb_varint(v)


class DecodeTest(unittest.TestCase):
    def test_block_short_la_full_score(self):
        from canopy.protocol import decode_nbr_block
        b = block([(1, -55, "8a:57:1d:01:02:03", -70), (0, -60, ROOT_AP, None), (2, -71, "1c:e8:9e:cd:cf:74", -88),
                   (None, -80, "88:57:1d:aa:bb:cc", None)], score=True)
        self.assertEqual(len(b), 1 + 7 + 7 + 10 + 7)       # two short (LA), one full, one short (same first byte)
        out = decode_nbr_block(NODE, b)
        self.assertEqual(out, [
            {"bssid": "8a:57:1d:01:02:03", "rssi": -55, "hop": 1, "score": -70},
            {"bssid": ROOT_AP, "rssi": -60, "hop": 0, "score": None},
            {"bssid": "1c:e8:9e:cd:cf:74", "rssi": -71, "hop": 2, "score": -88},
            {"bssid": "88:57:1d:aa:bb:cc", "rssi": -80, "hop": None, "score": None}])
        nos = decode_nbr_block(NODE, block([(1, -55, "8a:57:1d:01:02:03", None)]))
        self.assertEqual(nos, [{"bssid": "8a:57:1d:01:02:03", "rssi": -55, "hop": 1, "score": None}])
        self.assertEqual(decode_nbr_block(NODE, b"\x00"), [])          # none heard
        self.assertIsNone(decode_nbr_block(NODE, b[:-1]))               # cut short
        self.assertIsNone(decode_nbr_block(NODE, b""))
        self.assertIsNone(decode_nbr_block("bad", b))

    def test_linkstat_field30_and_candidates(self):
        from canopy.adapters.wsio_app import decode_app_frame
        mac6 = bytes(int(x, 16) for x in NODE.split(":"))
        base = pb_bytes(1, mac6) + pb_u32(3, 2) + pb_varint(4 << 3) + pb_varint(121)     # hop 2, rssi -61 (zigzag)
        nb = block([(1, -55, "8a:57:1d:01:02:03", None), (0, -60, ROOT_AP, None)])
        ev, _ = decode_app_frame(NODE, bytes([0x03]) + base + pb_u32(28, 0) + pb_bytes(30, nb))
        self.assertEqual(ev["nbr"], [{"bssid": "8a:57:1d:01:02:03", "rssi": -55, "hop": 1, "score": None},
                                     {"bssid": ROOT_AP, "rssi": -60, "hop": 0, "score": None}])
        self.assertEqual(ev["report_mode"], "periodic")
        # a full report: no field 30, its candidates (field 6) - the strongest 5
        cands = b""
        for i, r in enumerate((-80, -50, -70, -65, -90, -60)):
            c = pb_bytes(1, bytes([0x8a, 0x57, 0x1d, 0, 0, i])) + pb_varint(2 << 3) + pb_varint((-r << 1) - 1) + \
                pb_varint(3 << 3) + pb_varint(2)
            cands += pb_bytes(6, c)
        ev, _ = decode_app_frame(NODE, bytes([0x03]) + base + cands)
        self.assertEqual([e["rssi"] for e in ev["nbr"]], [-50, -60, -65, -70, -80])
        self.assertEqual(ev["nbr"][0], {"bssid": "8a:57:1d:00:00:01", "rssi": -50, "hop": 1, "score": None})
        ev, _ = decode_app_frame(NODE, bytes([0x03]) + base)
        self.assertNotIn("nbr", ev)                                     # an older brief report: none

    def test_event_nbr(self):
        from canopy.adapters.wsio_app import decode_app_frame
        nb = block([(1, -55, "8a:57:1d:01:02:03", -71)], score=True)
        ev, txt = decode_app_frame(NODE, bytes([0x06, 0x07, 0x12, 0x34]) + nb)
        self.assertEqual((ev["t"], ev["mac"], ev["via"], ev["aseq"]), ("nbr", NODE, "app", 0x1234))
        self.assertEqual(ev["nbr"], [{"bssid": "8a:57:1d:01:02:03", "rssi": -55, "hop": 1, "score": -71}])
        ev, _ = decode_app_frame(NODE, bytes([0x06, 0x07, 0, 1, 0x80]))
        self.assertEqual(ev["nbr"], [])
        ev, _ = decode_app_frame(NODE, bytes([0x06, 0x07, 0, 1, 0x81, 0x81]))      # cut short
        self.assertIsNone(ev)

    def test_wsionbr_urc(self):
        from canopy.adapters.wsio_app import URC_PREFIXES, parse_at_urc
        nb = block([(1, -55, "8a:57:1d:01:02:03", -71), (0, -60, ROOT_AP, None)], score=True)
        line = '+WSIONBR:"%s","%s"' % (NODE.upper(), nb.hex().upper())
        self.assertTrue(line.startswith(URC_PREFIXES))
        (ev,) = parse_at_urc(line)
        self.assertEqual((ev["t"], ev["mac"], ev["src"], ev["via"]), ("nbr", NODE, "sdk", "sdk"))
        self.assertEqual(ev["nbr"][1], {"bssid": ROOT_AP, "rssi": -60, "hop": 0, "score": None})
        self.assertEqual(parse_at_urc('+WSIONBR:"%s","81"' % NODE.upper()), [])
        self.assertEqual(parse_at_urc('+WSIONBR:"%s","8"' % NODE.upper()), [])

    def test_rcfg(self):
        from canopy.adapters.wsio_app import decode_app_frame
        from canopy.control import Control, parse_report
        r = parse_report({"report_mode": "periodic", "report_period_s": 60, "nbr_n": 3})
        self.assertEqual(r, ("periodic", 0, 60, 3))
        self.assertEqual(Control._app_frame("report", None, 0x0102, r).hex(), "051901020000003c03")
        r = parse_report({"report_mode": "poll"})
        self.assertEqual(Control._app_frame("report", None, 1, r).hex(), "0519000101000000")   # no byte 7: kept
        for bad in ({"report_mode": "poll", "nbr_n": 6}, {"report_mode": "query", "nbr_n": 2}):
            with self.assertRaises(ValueError):
                parse_report(bad)
        ev, _ = decode_app_frame(NODE, bytes.fromhex("0581000100190000003c02"))
        self.assertEqual((ev["rcfg"], ev["report_mode"], ev["report_period"], ev["nbr_n"]), ("ok", "periodic", 60, 2))
        ev, _ = decode_app_frame(NODE, bytes.fromhex("0581000100190000003c"))    # an older node: 9 bytes
        self.assertNotIn("nbr_n", ev)

    def test_auth(self):
        from canopy import auth
        self.assertEqual(auth.need("POST", "/api/node/%s/neighbors" % NODE), "operator")


def fake_at(canopy, answer):
    """An AT root: every command OK, then `answer(cmd)` -> the lines the root prints for it (in order)."""
    from canopy.adapters.at_common import AtAdapterBase
    from canopy.adapters.base import Result
    from canopy.adapters.wsio_app import parse_at_urc

    class FakeAt(AtAdapterBase):
        def __init__(self, c, cfg_):
            super().__init__(c, cfg_)
            self.name = "at_uart"
            self.cmds = []

        def open(self, cfg_):
            self.ready = True

        def close(self):
            self.stop_poller()

        def _write_line(self, line):
            return "sent"

        def send(self, cmd, timeout=3.0):
            self.cmds.append(cmd)
            lines = answer(cmd) or []

            def later():
                for line in lines:
                    self.c.ingest(line, src=self)
                    self.handle_events(parse_at_urc(line), line)
            if lines:
                threading.Timer(0.05, later).start()
            return Result(True, cmd=cmd, end="ok")
    return FakeAt(canopy, {"root": {}})


def wsionode(m, parent):
    return ('+WSIONODE:"%s",2,"%s",-61,0,3600,41984,7,"3.1",1,12,16,"afb81dd",0,0,0,0,0,0,255,7,0,"00:00:00:00:00:00"'
            % (m.upper(), parent.upper()))


class ModelApiTest(unittest.TestCase):
    RELAY, RELAY_AP, LEAF = "88:57:1d:f1:e0:10", "8a:57:1d:f1:e0:10", "88:57:1d:f1:e0:20"

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.api import Api
        from canopy.model import Canopy
        self.c = Canopy(period=60.0, record=False)
        self.api = Api(self.c)
        self.c.ingest_event({"t": "root", "state": "up", "mac": ROOT_AP})
        self.c.ingest_event({"t": "rep", "mac": self.RELAY, "hop": 1, "bssid": ROOT_AP, "rssi": -50,
                             "macs": "%s|%s|%s" % (self.RELAY, self.RELAY_AP, self.RELAY)})
        self.c.ingest_event({"t": "rep", "mac": self.LEAF, "hop": 2, "bssid": self.RELAY_AP, "rssi": -60})

    def tearDown(self):
        self.c.set_source(None, {"type": "none", "connected": False})
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_state_neighbors(self):
        nodes = self.c.snapshot()["nodes"]
        self.assertNotIn("neighbors", nodes[self.LEAF])                  # nothing heard yet: absent
        other = "1c:e8:9e:cd:cf:74"
        t0 = time.time()
        self.c.ingest_event({"t": "nbr", "mac": self.LEAF, "via": "sdk", "src": "sdk",
                             "nbr": [{"bssid": self.RELAY_AP, "rssi": -60, "hop": 1, "score": -70},
                                     {"bssid": ROOT_AP, "rssi": -75, "hop": 0, "score": None},
                                     {"bssid": other, "rssi": -82, "hop": 2, "score": None}]})
        d = self.c.snapshot()["nodes"][self.LEAF]
        self.assertEqual(d["neighbors"], [
            {"bssid": self.RELAY_AP, "node": self.RELAY, "rssi": -60, "hop": 1, "score": -70},
            {"bssid": ROOT_AP, "node": "ph:" + ROOT_AP, "rssi": -75, "hop": 0, "score": None},
            {"bssid": other, "node": None, "rssi": -82, "hop": 2, "score": None}])
        self.assertGreaterEqual(d["neighbors_ts"], t0 - 1)
        self.assertEqual(d["neighbors_via"], "sdk")
        self.assertNotIn("nbr", self.c.snapshot()["nodes"][self.LEAF]["ext"])
        # a later LINKSTAT with them replaces the list; the relay MAC rule (offset +1) names a known node
        sta = "1c:e8:9e:cd:cf:75"
        self.c.ingest_event({"t": "rep", "mac": sta, "hop": 1, "bssid": ROOT_AP, "rssi": -55})
        self.c.ingest_event({"t": "rep", "mac": self.LEAF, "hop": 2, "bssid": self.RELAY_AP, "rssi": -61,
                             "nbr": [{"bssid": other, "rssi": -80, "hop": 1, "score": None}]})
        d = self.c.snapshot()["nodes"][self.LEAF]
        self.assertEqual(d["neighbors"], [{"bssid": other, "node": sta, "rssi": -80, "hop": 1, "score": None}])
        self.assertIsNone(d["neighbors_via"])                           # a report without "via" (no adapter)

    def test_post_info_path(self):
        nb = block([(1, -55, self.RELAY_AP, -70)], score=True)

        def answer(cmd):
            if cmd.startswith("AT+WSIOTREE="):
                return ['+WSIONBR:"%s","%s"' % (self.LEAF.upper(), nb.hex().upper()), wsionode(self.LEAF, self.RELAY_AP)]
            return None
        ad = fake_at(self.c, answer)
        self.c.set_source(ad, {"type": "serial", "adapter": "at_uart", "connected": True})
        code, out = self.api.node_neighbors(self.LEAF)
        self.assertEqual((code, out["ok"], out["sent"], out["via"]), (200, True, True, "info"), out)
        self.assertEqual(ad.cmds, ['AT+WSIOTREE="%s"' % self.LEAF.upper()])
        d = self.c.snapshot()["nodes"][self.LEAF]
        self.assertEqual(d["neighbors"], [{"bssid": self.RELAY_AP, "node": self.RELAY, "rssi": -55, "hop": 1,
                                           "score": -70}])

    def test_post_app_fallback(self):
        """A root or a node without the info's neighbors: CTRL NBR goes (no ACK asked); its EVENT NBR lands later."""
        def answer(cmd):
            if cmd.startswith("AT+WSIOTREE="):
                return [wsionode(self.LEAF, self.RELAY_AP)]
            if cmd.startswith("AT+WSIOSEND="):
                ev = bytes([0x06, 0x07, 0, 1]) + block([(0, -66, ROOT_AP, -80)], score=True)
                return ['+WSIORXD:%d,"%s","%s"' % (len(ev), self.LEAF.upper(), ev.hex().upper())]
            return None
        ad = fake_at(self.c, answer)
        self.c.set_source(ad, {"type": "serial", "adapter": "at_uart", "connected": True})
        code, out = self.api.node_neighbors(self.LEAF)
        self.assertEqual((code, out["ok"], out["sent"], out["via"]), (200, True, True, "app"), out)
        self.assertEqual(len(ad.cmds), 2)
        self.assertRegex(ad.cmds[1], r'^AT\+WSIOSEND="%s",6,"051A[0-9A-F]{4}0002"$' % self.LEAF.upper())
        for _ in range(20):
            d = self.c.snapshot()["nodes"][self.LEAF]
            if d.get("neighbors"):
                break
            time.sleep(0.05)
        self.assertEqual(d["neighbors"], [{"bssid": ROOT_AP, "node": "ph:" + ROOT_AP, "rssi": -66, "hop": 0,
                                           "score": -80}])
        self.assertEqual(d["neighbors_via"], "app")

    def test_post_checks(self):
        code, out = self.api.node_neighbors("zz")
        self.assertEqual(code, 400)
        code, out = self.api.node_neighbors(self.LEAF)                   # no source
        self.assertEqual((code, out["sent"]), (501, False))


if __name__ == "__main__":
    unittest.main()
