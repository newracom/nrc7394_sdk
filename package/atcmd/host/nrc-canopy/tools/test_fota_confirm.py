"""The FOTA job's confirmation of the nodes on the new image (canopy/fota_at.py), field 11-06: 204 nodes updated by
the root's log, the job's reboot watch counted 173 and its census 78.

- a query the root refuses at once (ERROR: no route to a node still re-joining, busy) is sent again within its wait
- an answer that comes late (after its query's wait, another node asked meanwhile) counts: in the reboot watch, and
  in the census round it came in
- the census asks the targets that did not answer again (CENSUS_ROUNDS), and takes the ones the watch saw on the
  image without asking
- the session's idle hook (the job's own node table read) runs between queries; what it leaves in the line queue
  is handled and its OK does not end the session's next AT command

    python3 -m unittest discover tools
"""
import os
import queue
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import fota_at as fa  # noqa: E402

IMG_ID = "1.3.7-rc1.c73-abcdef0"


def urc(mac, fw):
    return ('+WSIONODE:"%s",1,"8A:57:1D:F1:E0:F0",-61,1,30,41984,7,"3",1,12,16,"%s",0,0,0,0,0,0,3' % (mac, fw))


class Con(object):
    """The session's link: every query's fate from `plan` (mac -> list of "error" / "ok" / "late" / "none", one per
    query; "late": its answer comes with the next query of any node)."""

    def __init__(self, plan, fw=IMG_ID):
        self.q = queue.Queue()
        self.plan = {m: list(v) for m, v in plan.items()}
        self.fw = fw
        self.asked = []
        self.later = []

    def line(self, timeout):
        try:
            return self.q.get(timeout=max(timeout, 0) / 50.0)
        except queue.Empty:
            return None

    def cmd(self, line):
        if line.startswith("at AT+WSIOTREE="):
            self.info(line.split('"')[1])
        elif line.startswith("at "):
            self.q.put(("AT", "OK"))

    def info(self, mac):
        mac = mac.upper()
        self.asked.append(mac)
        for x in self.later:
            self.q.put(("AT", urc(x, self.fw)))
        self.later = []
        what = (self.plan.get(mac) or ["none"]).pop(0) if self.plan.get(mac) else "none"
        if what == "error":
            self.q.put(("AT", "ERROR"))
            return
        self.q.put(("AT", "OK"))
        if what == "ok":
            self.q.put(("AT", urc(mac, self.fw)))
        elif what == "late":
            self.later.append(mac)


def session(con, targets):
    args = fa.Options()
    f = fa.Fota(con, args, speed=50.0)
    f.id = IMG_ID
    f.targets = {m: {"hop": 1, "done": True} for m in targets}
    return f


M1, M2, M3 = "02:CA:10:00:00:01", "02:CA:10:00:00:02", "02:CA:10:00:00:03"


class FotaConfirmTest(unittest.TestCase):
    def test_error_is_asked_again(self):
        con = Con({M1: ["error", "error", "ok"]})
        f = session(con, [M1])
        self.assertIsNotNone(f.node_info(M1))
        self.assertEqual(con.asked, [M1, M1, M1])

    def test_late_answer_counts_in_the_watch(self):
        con = Con({M1: ["late"], M2: ["ok"]})
        f = session(con, [M1, M2])
        f.apply_sent = True
        f.applied = {M1: (True, 0), M2: (True, 0)}
        f.applied_at = {M1: 0.0, M2: 0.0}
        self.assertIsNone(f.node_info(M1))          # its answer is not there in time ...
        f.node_info(M2)                             # ... it comes while M2 is asked
        self.assertEqual(f.reboots.get(M1), IMG_ID)
        self.assertEqual(f.reboots.get(M2), IMG_ID)

    def test_census_rounds_and_watch_results(self):
        con = Con({M2: ["none", "ok"], M3: ["late"]})
        f = session(con, [M1, M2, M3])
        # M1: seen on the image by the reboot watch - not asked again
        f.reboots[M1] = IMG_ID
        f.infos[M1] = {"fw": IMG_ID, "fota": None, "boots": 2}
        old_gap = fa.CENSUS_ROUND_GAP_S
        fa.CENSUS_ROUND_GAP_S = 0.1
        try:
            run, other, silent = f.census(IMG_ID)
        finally:
            fa.CENSUS_ROUND_GAP_S = old_gap
        self.assertEqual(run, [M1, M2, M3])
        self.assertEqual(silent, [])
        self.assertNotIn(M1, con.asked)
        self.assertEqual(con.asked.count(M2), 2)        # silent in round 1, asked again

    def test_idle_hook_drained(self):
        con = Con({M1: ["ok"]})
        f = session(con, [M1])
        calls = []

        def idle():
            calls.append(1)
            con.q.put(("AT", "+WSIOTREE:\"02:CA:10:00:00:09\",1,\"8A:57:1D:F1:E0:F0\",100,-50,0"))
            con.q.put(("AT", "OK"))         # the table read's own OK, left in the session's queue
            return True
        f.idle = idle
        f.idle_point()
        self.assertEqual(calls, [1])
        self.assertTrue(con.q.empty())
        self.assertEqual(f.at_resp, [])
        # not due: nothing drained, nothing reset
        f.idle = lambda: False
        f.at_resp = ["x"]
        f.idle_point()
        self.assertEqual(f.at_resp, ["x"])


class JobTreeReadTest(unittest.TestCase):
    """canopy/fota_job.py _idle_tree_read: the job reads the root's table itself, at most every JOB_TREE_POLL_S."""

    def test_rate_and_source(self):
        from canopy.fota_job import JOB_TREE_POLL_S, FotaJob

        class Ad(object):
            def __init__(self):
                self.reads = 0

            def poll_periods(self):
                return (10.0, 300.0, 300.0)

            def poll_tree(self):
                self.reads += 1

        class C(object):
            source = None

        class Link(object):
            pass
        ad, c, link = Ad(), C(), Link()
        link.ad = ad
        c.source = ad
        job = FotaJob(c, None)
        job.link = link
        job._tree_t = 0.0
        self.assertTrue(job._idle_tree_read())
        self.assertFalse(job._idle_tree_read())          # not due again yet
        self.assertEqual(ad.reads, 1)
        job._tree_t -= JOB_TREE_POLL_S
        c.source = object()                              # another source now: nothing read
        self.assertFalse(job._idle_tree_read())
        c.source = ad
        ad.poll_periods = lambda: (0.0, 300.0, 300.0)    # the table read turned off
        self.assertFalse(job._idle_tree_read())
        self.assertEqual(ad.reads, 1)


if __name__ == "__main__":
    unittest.main()
