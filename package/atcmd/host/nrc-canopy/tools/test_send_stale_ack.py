"""The Send job never credits a try with an ACK that came before the try went out (SWQV-2061): the ACK hook keeps
every app CTRL ACK by (mac, seq) across jobs, so a later job that sends the
same (mac, seq) must not find the old one (bench: job 382, try 6 marked ok by an ACK 2486 s older than it,
the node not even associated). An ACK after the write still counts, so does a late ACK of an earlier try of the row.
Stubs only (tools/test_send_resend.py's AT root).

    python3 -m unittest discover tools
"""
import os
import sys
import time
import unittest
from unittest import mock

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, TOP)
sys.path.insert(0, os.path.join(TOP, "tools"))

import test_send_resend as tsr  # noqa: E402

STALE_S = 2486.0            # the bench case: the ACK 2486 s older than the try
SEQ = 17531


def old_ack(ctl, mac, seq, age=STALE_S):
    """An app CTRL ACK of an older job kept by the hook: (mac, seq) seen `age` s ago."""
    with ctl.ack_lock:
        ctl.acks[(mac, seq)] = (time.time() - age, 1, {"cmd": "app_ctrl", "mac": mac, "aseq": seq, "res": 1})


class AtStaleAckTest(tsr.Base):
    def test_old_ack_same_seq_not_ok(self):
        """A raw CTRL carries its own seq: the old ACK kept for (mac, that seq) must not make the try ok; nothing
        answers, so the row is no_ack (parent code: ok, rtt 0)."""
        api = self.api()
        ad = tsr.at_src(self.c, lambda mac, k, seq, seqs: None)
        m = self.MACS[0]
        old_ack(api.ctl, m, SEQ)
        j = self.run_job(api, dict(tsr.FAST, action="raw", hex="0501%04x01" % SEQ, targets=[m]))
        r = j["rows"][0]
        self.assertEqual(ad.sent, [(m, SEQ)])
        self.assertEqual((r["status"], r["tries"]), ("no_ack", 1))
        self.assertIsNone(r.get("rtt_ms"))

    def test_old_ack_seq_not_drawn_again(self):
        """The measured case: a resend job draws a seq whose old ACK from that node is still kept. The seq is not
        used (another one is drawn) and the old ACK never makes a try ok: the silent node ends no_ack after every
        try (parent code: ok after 1 try)."""
        api = self.api()
        m = self.MACS[0]
        ad = tsr.at_src(self.c, lambda mac, k, seq, seqs: None if mac == m else seq)
        old_ack(api.ctl, m, SEQ)
        draws = [SEQ]
        nxt = [1000]

        def randint(a, b):
            if draws:
                return draws.pop(0)                 # the first draw hits the kept seq
            nxt[0] += 1
            return nxt[0]
        from canopy import control
        with mock.patch.object(control.random, "randint", side_effect=randint):
            j = self.run_job(api, dict(tsr.FAST, action="light_on", targets=[m], resend=1))
        r = j["rows"][0]
        self.assertEqual((r["status"], r["tries"]), ("no_ack", 2))
        self.assertNotIn(SEQ, [s for mm, s in ad.sent if mm == m])

    def test_ack_after_send_ok(self):
        """Old ACKs of this node kept (other seqs): a normal ACK of the try still makes it ok, a real RTT."""
        api = self.api()
        m = self.MACS[0]
        for s in range(1, 50):
            old_ack(api.ctl, m, s)
        tsr.at_src(self.c, lambda mac, k, seq, seqs: seq)
        j = self.run_job(api, dict(tsr.FAST, action="light_on", targets="all"))
        self.assertEqual(j["counts"], {"ok": 3})
        r = self.rows(j)[m]
        self.assertEqual((r["status"], r["tries"]), ("ok", 1))
        self.assertIsNotNone(r["rtt_ms"])
        self.assertGreaterEqual(r["rtt_ms"], 0)

    def test_late_ack_of_earlier_try_counts(self):
        """With old ACKs kept, try 1's ACK coming only after try 2 went out still makes the row ok (ack_try 1), the
        RTT that of try 1."""
        api = self.api()
        m = self.MACS[0]
        for s in range(1, 50):
            old_ack(api.ctl, m, s)
        ad = tsr.at_src(self.c, lambda mac, k, seq, seqs: (seqs[0] if k == 2 else None) if mac == m else seq)
        j = self.run_job(api, dict(tsr.FAST, action="light_off", targets="all", resend=3))
        r = self.rows(j)[m]
        self.assertEqual((r["status"], r["tries"], r["ack_try"]), ("ok", 2, 1))
        self.assertIsNotNone(r["rtt_ms"])
        self.assertGreaterEqual(r["rtt_ms"], 0)
        self.assertEqual([mm for mm, _ in ad.sent].count(m), 2)


class RttTest(unittest.TestCase):
    def test_negative_not_shown_as_zero(self):
        from canopy.control import Control
        self.assertIsNone(Control._rtt({"sent_ts": 100.0, "ack_ts": 99.0}))
        self.assertEqual(Control._rtt({"sent_ts": 100.0, "ack_ts": 100.0}), 0)
        self.assertEqual(Control._rtt({"sent_ts": 100.0, "ack_ts": 100.012}), 12)
        self.assertIsNone(Control._rtt({"sent_ts": 100.0}))


if __name__ == "__main__":
    unittest.main()
