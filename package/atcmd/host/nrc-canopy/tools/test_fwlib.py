"""The firmware library (canopy/fwlib.py) and /api/fw over HTTP: upload (raw PUT, raw POST, multipart), list, note,
delete, the size limit and the codes.

    python3 -m unittest discover tools
"""
import json
import os
import shutil
import sys
import tempfile
import threading
import unittest
import urllib.error
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import paths  # noqa: E402

IMG = b"\x00" * 1000 + b"\x01CANOPY-FWID:4999153-mh200s1\x00" + b"\xff" * 3000


class FwLibTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy import fwlib
        self.fwlib = fwlib
        self.lib = fwlib.FwLibrary()

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_identity(self):
        self.assertEqual(self.fwlib.fw_identity(IMG), "4999153-mh200s1")
        self.assertEqual(self.fwlib.fw_identity(b"..CANOPY-FWID:abc\n"), "abc")
        self.assertEqual(self.fwlib.fw_identity(b"no id"), "")
        self.assertEqual(len(self.fwlib.fw_identity(b"\x01CANOPY-FWID:" + b"x" * 80)), self.fwlib.FWID_MAX - 1)

    def test_identity_as_firmware(self):
        """The identity as the firmware reads it (api_canopy_fota_tx.c ld_find_id, re-written below):
        "\\x01CANOPY-FWID:"; every occurrence of the marker, one with no identity after it skipped; printable ASCII,
        at most FWID_MAX - 1 characters. The FOTA session's reader (fota_at.image_info) gives exactly that; the
        library's (fw_identity) too, and only when that is "" the loose "CANOPY-FWID:" without its \\x01. An image
        with the earlier marker "\\x01WSIO-FWID:" alone has no identity."""
        from canopy.fota_at import image_info
        idmax = self.fwlib.FWID_MAX

        def firmware(img):
            key = b"\x01CANOPY-FWID:"
            k = len(key)
            i = 0
            while i + k < len(img):
                if img[i:i + k] == key:
                    j = 0
                    while j < idmax - 1 and i + k + j < len(img) and 0x20 <= img[i + k + j] < 0x7F:
                        j += 1
                    if j:
                        return img[i + k:i + k + j].decode()
                i += 1
            return ""

        pad, tail = b"\x00" * 64, b"\xff" * 64
        new = b"\x01CANOPY-FWID:1.3.7-rc3.c54-0d5e88e\x00"
        old = b"\x01WSIO-FWID:1.3.7-rc3.c54-f7bac66\x00"
        n_id = "1.3.7-rc3.c54-0d5e88e"
        cases = (
            ("marker", pad + new + tail, n_id),
            ("earlier marker only", pad + old + tail, ""),
            ("both, earlier first", pad + old + new + tail, n_id),
            ("both, earlier last", pad + new + old + tail, n_id),
            ("neither", pad + b"FWID:1.2.3\x00" + tail, ""),
            ("empty + earlier marker with an id", pad + b"\x01CANOPY-FWID:\x00" + old + tail, ""),
            ("empty, then one with an id", pad + b"\x01CANOPY-FWID:\x00" + b"\x01CANOPY-FWID:new-2\x00" + tail, "new-2"),
            ("long id", pad + b"\x01CANOPY-FWID:" + b"x" * 80 + tail, "x" * (idmax - 1)),
            ("id at the image's tail", pad + b"\x01CANOPY-FWID:abc", "abc"),
            ("marker at the image's tail", pad + b"\x01CANOPY-FWID:", ""),
            ("space, comma, quote", pad + b"\x01CANOPY-FWID:a b,c\"d\x00" + tail, "a b,c\"d"),
            ("terminators", pad + b"\x01CANOPY-FWID:a\x7fb\x01CANOPY-FWID:c\x80d\n" + tail, "a"),
        )
        for name, img, want in cases:
            self.assertEqual(firmware(img), want, name)
            self.assertEqual(image_info(img)[2], want, name)
            self.assertEqual(self.fwlib.fw_identity(img), want, name)
        # without the \x01 the firmware and the FOTA session read nothing; the library reads the marker's loose
        # form (never the earlier marker's)
        for img, lib in ((b"..CANOPY-FWID:loose\n", "loose"), (b"..WSIO-FWID:old\n", ""),
                         (b"..WSIO-FWID:old\n..CANOPY-FWID:new\n", "new"),
                         (pad + old + b"CANOPY-FWID:new\x00" + tail, "new")):
            self.assertEqual(firmware(img), "", img)
            self.assertEqual(image_info(img)[2], "", img)
            self.assertEqual(self.fwlib.fw_identity(img), lib, img)

    def test_identity_bench_images(self):
        """The bench's node images (the base build with the earlier marker: no identity; the new one), when
        CANOPY_BENCH_IMG names the directory they are in."""
        from canopy.fota_at import image_info
        d = os.environ.get("CANOPY_BENCH_IMG")
        if not d:
            self.skipTest("CANOPY_BENCH_IMG is not set")
        cases = (("base_node_f7bac6645f.bin", ""), ("new_node_0d5e88e81e.bin", "1.3.7-rc3.c54-0d5e88e"))
        if not all(os.path.isfile(os.path.join(d, f)) for f, _ in cases):
            self.skipTest("the bench images are not in %s" % d)
        for f, want in cases:
            with open(os.path.join(d, f), "rb") as fh:
                img = fh.read()
            self.assertEqual(self.fwlib.fw_identity(img), want, f)
            self.assertEqual(image_info(img)[2], want, f)

    def test_crud(self):
        e = self.lib.save("node_a.bin", IMG, note="first")
        self.assertEqual(e["fwid"], "4999153-mh200s1")
        self.assertEqual(e["size"], len(IMG))
        self.assertEqual(len(e["md5"]), 32)
        self.assertTrue(e["ota"]["wsio"]["fits"])
        with self.assertRaises(self.fwlib.FwError) as cm:
            self.lib.save("node_a.bin", IMG)
        self.assertEqual(cm.exception.code, "EXISTS")
        self.lib.save("node_a.bin", IMG + b"1", overwrite=True)
        self.assertEqual(self.lib.get("node_a.bin")["note"], "first")       # kept over an overwrite
        self.assertEqual(self.lib.set_note("node_a.bin", "second")["note"], "second")
        self.assertEqual([x["name"] for x in self.fwlib.FwLibrary().list()], ["node_a.bin"])
        self.lib.delete("node_a.bin")
        self.assertEqual(self.lib.list(), [])
        with self.assertRaises(self.fwlib.FwError) as cm:
            self.lib.delete("node_a.bin")
        self.assertEqual(cm.exception.code, "NOT_FOUND")

    def test_refusals(self):
        for name in ("a.hex", ".x.bin", "../x.bin", "a b.bin", ""):
            with self.assertRaises(self.fwlib.FwError):
                self.lib.save(name, IMG)
        with self.assertRaises(self.fwlib.FwError):
            self.lib.save("e.bin", b"")
        with self.assertRaises(self.fwlib.FwError) as cm:
            self.lib.save("big.bin", b"\0" * (self.fwlib.MAX_BYTES + 1))
        self.assertEqual(cm.exception.code, "TOO_LARGE")
        self.assertFalse(self.fwlib.ota_info(2048 * 1024 + 1)["wsio"]["fits"])
        self.assertEqual(sorted(self.fwlib.ota_info(1000)), ["wsio"])         # the Canopy FOTA's "canopy": removed

    def test_hand_copied_file_indexed(self):
        os.makedirs(self.lib.dir)
        with open(os.path.join(self.lib.dir, "manual.bin"), "wb") as f:
            f.write(IMG)
        e = self.lib.list()[0]
        self.assertEqual((e["name"], e["fwid"]), ("manual.bin", "4999153-mh200s1"))
        with open(os.path.join(self.lib.dir, "index.json")) as f:
            self.assertIn("manual.bin", json.load(f))

    def test_multipart(self):
        b = (b"--XyZ\r\nContent-Disposition: form-data; name=\"file\"; filename=\"m.bin\"\r\n"
             b"Content-Type: application/octet-stream\r\n\r\n" + IMG + b"\r\n--XyZ\r\n"
             b"Content-Disposition: form-data; name=\"note\"\r\n\r\nhello\r\n--XyZ--\r\n")
        form = self.fwlib.parse_multipart("multipart/form-data; boundary=XyZ", b)
        self.assertEqual(form["file"], ("m.bin", IMG))
        self.assertEqual(form["note"], (None, b"hello"))


class FwHttpTest(unittest.TestCase):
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

    def req(self, method, path, body=None, headers=None):
        h = dict(headers or {})
        if method != "GET":     # a write names its type (urllib's default form type is refused: CSRF)
            h.setdefault("Content-Type", "application/octet-stream" if body else "application/json")
        r = urllib.request.Request(self.base + path, data=body, method=method, headers=h)
        try:
            with urllib.request.urlopen(r, timeout=10) as resp:
                return resp.status, json.loads(resp.read().decode())
        except urllib.error.HTTPError as e:
            return e.code, json.loads(e.read().decode())

    def test_put_list_note_delete(self):
        st, j = self.req("PUT", "/api/fw/node.bin?note=n1", IMG, {"Content-Type": "application/octet-stream"})
        self.assertEqual(st, 200, j)
        self.assertEqual(j["file"]["fwid"], "4999153-mh200s1")
        st, j = self.req("PUT", "/api/fw/node.bin", IMG)
        self.assertEqual((st, j["code"]), (409, "EXISTS"))
        st, j = self.req("POST", "/api/fw", IMG, {"X-Filename": "raw.bin"})
        self.assertEqual(st, 200, j)
        st, j = self.req("GET", "/api/fw")
        self.assertEqual(sorted(f["name"] for f in j["files"]), ["node.bin", "raw.bin"])
        st, j = self.req("POST", "/api/fw/node.bin", json.dumps({"note": "메모"}).encode(),
                         {"Content-Type": "application/json"})
        self.assertEqual((st, j["file"]["note"]), (200, "메모"))
        st, j = self.req("GET", "/api/fw/node.bin")
        self.assertEqual(j["note"], "메모")
        st, j = self.req("DELETE", "/api/fw/node.bin")
        self.assertEqual(st, 200)
        st, j = self.req("DELETE", "/api/fw/node.bin")
        self.assertEqual((st, j["code"]), (404, "NOT_FOUND"))
        st, j = self.req("PUT", "/api/fw/x.txt", IMG)
        self.assertEqual((st, j["code"]), (400, "INVALID"))

    def test_too_large_not_read(self):
        from canopy.fwlib import MAX_BYTES
        st, j = self.req("PUT", "/api/fw/big.bin", b"\0" * (MAX_BYTES + 1))
        self.assertEqual((st, j["code"]), (413, "TOO_LARGE"))


if __name__ == "__main__":
    unittest.main()
