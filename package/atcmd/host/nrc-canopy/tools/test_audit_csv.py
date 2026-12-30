"""The audit log's caps (refusals per address, the current month's file, the user string), refused reads recorded,
and CSV cells safe in a spreadsheet in every export (canopy/csvutil.py) that import back as they were.

    python3 -m unittest discover tools
"""
import csv
import io
import json
import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from canopy import audit, csvutil, paths  # noqa: E402

M1 = "02:ca:10:00:00:01"


class CsvCellTest(unittest.TestCase):
    def test_cells(self):
        c = csvutil.cell
        for bad in ("=1+1", "+cmd", "-2+3", "@SUM(A1)", "\tx", "=HYPERLINK(\"x\")"):
            self.assertEqual(c(bad), "'" + bad)
        for ok in ("-72", "+5", "1e3", "-0.5", "plain", "", None, -72, 1.5, "a=b"):
            self.assertEqual(c(ok), ok)
        for v in ("=x", "'=x", "''=x", "'-72", "-72", "abc", "'plain", "@a"):
            self.assertEqual(csvutil.unquote(c(v)), v, v)
        self.assertEqual(c("'" * 3000 + "=x")[:2], "''")          # no recursion limit


class AuditCapsTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_refusals_per_address(self):
        a = audit.AuditLog()
        for k in range(audit.REFUSED_PER_MIN + 5):
            a.record(None, "10.0.0.9", "settings.apply", None, "", 403, "FORBIDDEN", ts=1000.0 + k)
        a.record(None, "10.0.0.8", "settings.apply", None, "", 401, "UNAUTHORIZED", ts=1010.0)
        a.record("adm", "10.0.0.9", "settings.apply", None, "", 200, ts=1011.0)           # not a refusal: written
        recs = a.query(limit=1000)["records"]
        self.assertEqual(len([r for r in recs if r["ip"] == "10.0.0.9" and r["status"] == 403]),
                         audit.REFUSED_PER_MIN)
        self.assertEqual(len(recs), audit.REFUSED_PER_MIN + 2)
        r = a.record(None, "10.0.0.9", "x", None, "", 403, ts=1100.0)                     # a minute on: again
        self.assertIn("+5 refusals", r["summary"])

    def test_month_cap_and_user(self):
        a = audit.AuditLog(max_mb=1)
        a.month_max = 2000
        for k in range(40):
            a.record("u", "1.2.3.4", "label.set", "m", "x" * 50, 200)
        size = sum(f[2] for f in a.files())
        self.assertLessEqual(size, 2000)
        self.assertIn("full", a.query()["error"])
        self.assertGreater(a.dropped, 0)
        self.assertEqual(audit.clean_user("a\x00b\nc" + "x" * 100), "a?b?c" + "x" * 59)
        self.assertEqual(len(audit.clean_user("y" * 500)), audit.USER_MAX)
        self.assertEqual(audit.clean_user({"x": 1}), '{"x": 1}')

    def test_audit_csv_cells(self):
        a = audit.AuditLog()
        a.record("=cmd|' /C calc'!A0", "1.2.3.4", "auth.login", "@x", "-1+2", 401)
        rows = list(csv.reader(io.StringIO(a.csv())))
        self.assertTrue(rows[1][1].startswith("'="))
        self.assertTrue(rows[1][4].startswith("'@"))
        self.assertTrue(rows[1][7].startswith("'-"))


class ExportsTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.api import Api
        from canopy.model import Canopy
        self.c = Canopy(period=15.0, record=False)
        self.api = Api(self.c)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_labels_round_trip(self):
        self.api.label_post(M1, {"label": "=HYPERLINK(\"http://x\")", "groups": ["+g"], "note": "@n"})
        text = self.c.labels.export_csv()
        row = list(csv.reader(io.StringIO(text)))[1]
        self.assertEqual(row[1][:2], "'=")
        self.assertEqual(row[3][:2], "'@")
        self.api.label_delete(M1)
        code, s = self.api.labels_import(text, "merge")
        self.assertEqual(code, 200, s)
        self.assertEqual(self.c.labels.get(M1)["label"], "=HYPERLINK(\"http://x\")")
        self.assertEqual(self.c.labels.get(M1)["note"], "@n")

    def test_events_and_diff_csv(self):
        from canopy.snapshots import diff_csv
        self.api.label_post(M1, {"label": "-1+1"})
        self.c.ingest_event({"t": "rep", "mac": M1, "hop": 1, "bssid": "02:ca:20:00:00:00", "rssi": -60,
                             "macs": "%s|00:00:00:00:00:00|%s" % (M1, M1)})
        d = {"added": [{"mac": M1, "label": "=evil", "status": "online", "parent_label": "@p", "hop": 1}],
             "removed": [], "parent": [], "hop": [], "rssi": [{"mac": M1, "label": "x", "from": -70, "to": -80,
                                                                "delta": -10}], "status": []}
        rows = list(csv.reader(io.StringIO(diff_csv(d))))
        self.assertTrue(any(c.startswith("'=") for c in rows[1]))
        self.assertIn("-80", rows[-1])                                  # a number stays a number
        self.api.evc.add("rule", "warning", "=cmd", M1, {}, None)
        rows = list(csv.reader(io.StringIO(self.api.events_csv({}))))
        self.assertTrue(any(c == "'=cmd" for r in rows for c in r), rows[-1])


class RefusedReadTest(unittest.TestCase):
    def test_get_refusal_recorded(self):
        from test_auth import Server
        tmp = tempfile.mkdtemp(prefix="canopy-test-")
        s = Server(tmp, "basic")
        try:
            s.api.auth.users.set("admin", "admin", "admin-pass-1")
            s.api.auth.users.set("vic", "viewer", "viewer-pass-1")
            st, j, _ = s.req("GET", "/api/state", headers={"X-Canopy-UI": "1"})
            self.assertEqual(st, 401)
            st, j, _ = s.req("GET", "/api/audit", basic=("vic", "viewer-pass-1"))
            self.assertEqual(st, 403)
            recs = s.api.audit.query()["records"]
            got = {(r["action"], r["target"], r["status"]) for r in recs}
            self.assertIn(("read", "/api/state", 401), got)
            self.assertIn(("read", "/api/audit", 403), got)
            self.assertEqual(json.dumps(sorted(r["user"] or "" for r in recs)).count("vic"), 1)
        finally:
            s.close()
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
