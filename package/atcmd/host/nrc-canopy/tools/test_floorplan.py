"""P5: floor plans (canopy/floorplan.py, /api/floorplans): CRUD, image types and sizes, refused SVGs, coordinates, a
node on one floor only, CSV export / import (dry run, errors, pixels), the image served with a CSP, rooms drawn on a
floor and the nodes the room auto-placement put.

    python3 -m unittest discover tools
"""
import json
import os
import shutil
import struct
import sys
import tempfile
import threading
import unittest
import urllib.error
import urllib.request
import zlib

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import paths  # noqa: E402

M1, M2 = "02:ca:10:00:00:01", "02:ca:10:00:00:02"


def png(w, h):
    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    raw = b"".join(b"\x00" + b"\x00" * w for _ in range(h))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def jpg(w, h):
    app0 = b"\xff\xe0" + struct.pack(">H", 16) + b"JFIF\x00\x01\x01\x00\x00\x01\x00\x01\x00\x00"
    sof = b"\xff\xc0" + struct.pack(">HBHHB", 11, 8, h, w, 1) + b"\x01\x11\x00"
    return b"\xff\xd8" + app0 + sof + b"\xff\xd9"


SVG = b'<?xml version="1.0"?>\n<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 800 600"><rect width="800" height="600"/></svg>'


class FloorTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy import floorplan
        self.fp = floorplan
        self.f = floorplan.Floorplans()

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def err(self, fn, *a):
        with self.assertRaises(self.fp.FloorError) as cm:
            fn(*a)
        return cm.exception.code

    def test_images(self):
        self.assertEqual(self.fp.sniff(png(40, 30)), ("png", 40, 30))
        self.assertEqual(self.fp.sniff(jpg(640, 480)), ("jpg", 640, 480))
        self.assertEqual(self.fp.sniff(SVG), ("svg", 800.0, 600.0))
        self.assertEqual(self.fp.sniff(b'<svg width="120px" height="90">x</svg>'), ("svg", 120.0, 90.0))
        for bad in (b'<svg><script>alert(1)</script></svg>', b'<svg onload="x()"></svg>',
                    b'<svg><a href="javascript:x()">a</a></svg>', b'<svg><foreignObject/></svg>', b"GIF89a....", b"hello"):
            self.assertEqual(self.err(self.fp.sniff, bad), "INVALID")
        r = self.f.set_image("floor-1", png(400, 200))          # creates the plan
        self.assertEqual((r["plan"]["type"], r["plan"]["w"], r["plan"]["h"]), ("png", 400, 200))
        self.f.set_image("floor-1", SVG)                        # another type replaces the file
        self.assertEqual(sorted(os.listdir(self.f.dir)), ["floor-1.json", "floor-1.svg"])
        data, ctype = self.f.image("floor-1")
        self.assertEqual((data, ctype), (SVG, "image/svg+xml"))
        self.assertEqual(self.err(self.f.set_image, "floor-1", b"\x00" * (self.fp.MAX_IMAGE + 1)), "TOO_LARGE")
        self.assertEqual(self.err(self.f.set_image, "../x", png(1, 1)), "INVALID")

    def test_nodes_one_floor_and_csv(self):
        self.f.update("f1", {"title": "1F"})
        self.f.set_image("f1", png(1000, 500))
        r = self.f.update("f1", {"nodes": {M1: [0.25, 0.5], M2.upper(): [1, 0]}})
        self.assertEqual(r["plan"]["nodes"], {M1: [0.25, 0.5], M2: [1.0, 0.0]})
        for bad in ({M1: [1.2, 0]}, {M1: [0, "x"]}, {"nope": [0, 0]}, {M1: [0]}):
            self.assertEqual(self.err(self.f.update, "f1", {"nodes": bad}), "INVALID")
        r = self.f.update("f2", {"nodes": {M1: [0.1, 0.1]}})
        self.assertEqual((r["result"], r["moved_from"]), ("added", {M1: "f1"}))
        self.assertEqual(self.f.get("f1")["nodes"], {M2: [1.0, 0.0]})
        lst = self.f.list()
        self.assertEqual([p["name"] for p in lst["plans"]], ["f1", "f2"])
        self.assertEqual(lst["placed"], {M1: "f2", M2: "f1"})
        self.f.update("f1", {"nodes": {M2: None}})
        self.assertEqual(self.f.get("f1")["nodes"], {})
        # CSV: export, import (fractions and pixels), a bad row stops everything
        self.f.update("f1", {"nodes": {M2: [0.5, 0.5]}})
        text = self.f.export_csv("f1", {M2: "pump"})
        self.assertIn("02:ca:10:00:00:02,pump,0.50000,0.50000,500.0,250.0", text)
        code, r = self.f.import_csv("f1", "mac,x_px,y_px\n%s,250,125\n" % M1, "merge", True)
        self.assertEqual((code, r["set"], r["applied"]), (200, 1, False))
        self.assertEqual(self.f.get("f2")["nodes"], {M1: [0.1, 0.1]})       # a dry run changes nothing
        code, r = self.f.import_csv("f1", "mac,x_px,y_px\n%s,250,125\n" % M1)
        self.assertEqual((code, r["moved_from"]), (200, {M1: "f2"}))
        self.assertEqual(self.f.get("f1")["nodes"][M1], [0.25, 0.25])
        code, r = self.f.import_csv("f1", "%s,0.3,0.3\nzz,1,1\n%s,2,2\n" % (M1, M2))
        self.assertEqual((code, len(r["errors"]), r["applied"]), (400, 2, False))
        self.assertEqual(self.f.get("f1")["nodes"][M1], [0.25, 0.25])
        code, r = self.f.import_csv("f1", "%s,0.3,0.4\n" % M1, "replace")
        self.assertEqual(self.f.get("f1")["nodes"], {M1: [0.3, 0.4]})
        self.assertEqual(self.f.delete("f1")["deleted"], "f1")
        self.assertEqual(self.err(self.f.get, "f1"), "NOT_FOUND")
        self.assertEqual(sorted(os.listdir(self.f.dir)), ["f2.json"])

    def test_rooms_and_auto(self):
        r = self.f.update("f1", {"rooms": [{"name": " Lab ", "x": 0.1, "y": 0.2, "w": 0.5, "h": 0.9}]})
        self.assertEqual(r["plan"]["rooms"], [{"name": "Lab", "x": 0.1, "y": 0.2, "w": 0.5, "h": 0.8}])   # kept inside
        self.assertNotIn("auto", r["plan"])
        for bad in ({"name": "", "x": 0, "y": 0, "w": 1, "h": 1}, {"name": "a\nb", "x": 0, "y": 0, "w": 1, "h": 1},
                    {"name": "x" * 33, "x": 0, "y": 0, "w": 1, "h": 1}, {"name": "A", "x": 0, "y": 0, "w": 0, "h": 1},
                    {"name": "A", "x": 1, "y": 0, "w": 0.5, "h": 1}, {"name": "A", "x": 0, "y": 0, "w": "x", "h": 1}, "A"):
            self.assertEqual(self.err(self.f.update, "f1", {"rooms": [bad]}), "INVALID", bad)
        dup = [{"name": "Lab", "x": 0, "y": 0, "w": 0.1, "h": 0.1}, {"name": "lab", "x": 0.5, "y": 0, "w": 0.1, "h": 0.1}]
        self.assertEqual(self.err(self.f.update, "f1", {"rooms": dup}), "INVALID")
        self.assertEqual(self.err(self.f.update, "f1", {"rooms": {}}), "INVALID")
        self.assertEqual(len(self.f.get("f1")["rooms"]), 1)                 # a refused list changes nothing
        self.assertEqual(self.f.list()["plans"][0]["rooms"], 1)
        # auto: the nodes set with auto=true; a hand placement or a removal drops one; moving floors drops it there
        r = self.f.update("f1", {"nodes": {M1: [0.2, 0.3], M2: [0.3, 0.3]}, "auto": True})
        self.assertEqual(r["plan"]["auto"], [M1, M2])
        r = self.f.update("f1", {"nodes": {M2: [0.4, 0.4]}})
        self.assertEqual(r["plan"]["auto"], [M1])
        self.f.update("f2", {"nodes": {M1: [0.5, 0.5]}})
        self.assertEqual(self.f.get("f1")["auto"], [])
        self.assertEqual(self.f.update("f1", {"rooms": []})["plan"]["rooms"], [])


class FloorHttpTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from http.server import ThreadingHTTPServer
        from canopy.httpd import make_handler
        from canopy.model import Canopy

        class Args(object):
            verbose = False
            theme = "dark"
        self.c = Canopy(period=15.0, record=False)
        self.srv = ThreadingHTTPServer(("127.0.0.1", 0), make_handler(self.c, Args()))
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        self.base = "http://127.0.0.1:%d" % self.srv.server_address[1]

    def tearDown(self):
        self.srv.shutdown()
        self.srv.server_close()
        shutil.rmtree(self.tmp, ignore_errors=True)

    def req(self, method, path, body=None, headers=None, raw=False):
        h = dict(headers or {})
        if method != "GET":     # a write names its type (urllib's default form type is refused: CSRF)
            h.setdefault("Content-Type", "application/octet-stream" if body else "application/json")
        r = urllib.request.Request(self.base + path, data=body, method=method, headers=h)
        try:
            with urllib.request.urlopen(r, timeout=10) as resp:
                data = resp.read()
                return resp.status, (data, dict(resp.headers)) if raw else json.loads(data.decode())
        except urllib.error.HTTPError as e:
            return e.code, json.loads(e.read().decode())

    def test_http(self):
        st, j = self.req("PUT", "/api/floorplans/lobby/image", SVG, {"Content-Type": "image/svg+xml"})
        self.assertEqual(st, 200, j)
        st, (data, hdr) = self.req("GET", "/api/floorplans/lobby/image", raw=True)
        self.assertEqual((st, data, hdr["Content-Type"]), (200, SVG, "image/svg+xml"))
        self.assertIn("default-src 'none'", hdr["Content-Security-Policy"])
        st, j = self.req("POST", "/api/floorplans/lobby", json.dumps({"nodes": {M1: [0.5, 0.5]}}).encode(),
                         {"Content-Type": "application/json"})
        self.assertEqual((st, j["plan"]["nodes"]), (200, {M1: [0.5, 0.5]}))
        st, (data, hdr) = self.req("GET", "/api/floorplans/lobby/export.csv", raw=True)
        self.assertTrue(data.startswith(b"\xef\xbb\xbfmac,label,x,y"))
        st, j = self.req("POST", "/api/floorplans/lobby/import?dry_run=1", b"mac,x,y\n%s,0.1,0.2\n" % M2.encode(),
                         {"Content-Type": "text/csv"})
        self.assertEqual((st, j["set"], j["applied"]), (200, 1, False))
        st, j = self.req("GET", "/api/floorplans")
        self.assertEqual((j["plans"][0]["name"], j["plans"][0]["count"], j["max_bytes"]), ("lobby", 1, 5 * 1024 * 1024))
        st, j = self.req("PUT", "/api/floorplans/lobby/image", b"\x00" * (5 * 1024 * 1024 + 1))
        self.assertEqual((st, j["code"]), (413, "TOO_LARGE"))
        st, j = self.req("PUT", "/api/floorplans/lobby/image", b"<svg><script>x</script></svg>")
        self.assertEqual((st, j["code"]), (400, "INVALID"))
        st, j = self.req("DELETE", "/api/floorplans/lobby")
        self.assertEqual(st, 200)
        st, j = self.req("GET", "/api/floorplans/lobby")
        self.assertEqual((st, j["code"]), (404, "NOT_FOUND"))


if __name__ == "__main__":
    unittest.main()
