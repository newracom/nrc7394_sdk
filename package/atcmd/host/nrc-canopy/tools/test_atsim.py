"""The simulator (canopy/sources/atsim.py): an ATCMD root over a simulated multi-hop tree, behind the at_uart
adapter's code - its tree, reports, node info, controls, parent control, root reset and the app CTRL.

    python3 -m unittest discover tools
"""
import os
import shutil
import sys
import tempfile
import time
import unittest

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, TOP)

from canopy import paths  # noqa: E402
from canopy.sources import atsim  # noqa: E402


def wait(pred, timeout=10.0, step=0.05):
    end = time.time() + timeout
    while time.time() < end:
        v = pred()
        if v:
            return v
        time.sleep(step)
    return pred()


class TreeTest(unittest.TestCase):
    """SimTree on its own: the topology rules."""

    def test_multi_hop(self):
        for n in (2, 30, atsim.SIM_NODES_MAX):
            t = atsim.SimTree(n, seed=7)
            self.assertEqual(len(t.order), n - 1)                    # the root counts as one of n
            hops = {t.nodes[m]["hop"] for m in t.order}
            self.assertLessEqual(max(hops), atsim.SIM_HOP_MAX)
            for m in t.order:
                p = t.nodes[m]["parent"]
                self.assertTrue(p is None or t.nodes[p]["relay"])
                self.assertLessEqual(len(t.nodes[m]["kids"]), atsim.SIM_KIDS_MAX)
                self.assertEqual(len(t.path(m).split(".")), t.nodes[m]["hop"])
            if n >= 30:
                self.assertGreater(max(hops), 1)
        self.assertEqual(len(atsim.SimTree(10 ** 6).order), atsim.SIM_NODES_MAX - 1)

    def test_move_keeps_paths(self):
        t = atsim.SimTree(30, seed=3)
        deep = [m for m in t.order if t.nodes[m]["hop"] >= 2]
        m = deep[0]
        sub = t.subtree(m)
        self.assertTrue(t.move(m, None))
        self.assertEqual(t.nodes[m]["hop"], 1)
        self.assertEqual(t.bssid(m), atsim.ROOT_AP)
        for k in sub:
            self.assertEqual(len(t.path(k).split(".")), t.nodes[k]["hop"])
        self.assertFalse(t.move(m, None))                          # already there
        relay = [x for x in t.order if t.nodes[x]["relay"] and x in sub and x != m]
        if relay:
            self.assertFalse(t.move(m, relay[0]))                  # its own subtree


class SourceTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.model import Canopy
        self.c = Canopy(period=60.0, record=False)
        self.src = atsim.AtSimSource(self.c, {"sim_nodes": 20, "period": 2, "seed": 5, "node_poll_delay_s": 1,
                                              "tree_poll_s": 2})
        self.raw = []
        self.c.add_tap(self.raw.append, self.src)
        self.c.set_source(self.src, self.src.source_info())

    def tearDown(self):
        self.c.set_source(None, {"type": "none", "connected": False})
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_describe_and_tree(self):
        from canopy.adapters import describe_source
        name, dialect, caps = describe_source(self.src)
        self.assertEqual((name, dialect), ("sim", "at"))
        for k in ("tree_query", "set_parent", "root_control", "root_fwup", "fota_chain", "send_unicast"):
            self.assertTrue(caps.get(k), k)
        self.assertTrue(wait(lambda: self.src.ready))
        t = self.src.tree
        live = [m for m in t.order if not t.nodes[m]["other_app"] and t.nodes[m]["stop_after"] is None]
        # reports from every hop come in (LINKSTAT, the hex +WSIORXD), the table read shows the tree
        self.assertTrue(wait(lambda: all(self.reports(m) for m in live[:6]), 15))
        hops = {t.nodes[m]["hop"] for m in live}
        self.assertGreater(max(hops), 1)

    def test_node_control_and_parent(self):
        self.assertTrue(wait(lambda: self.src.ready))
        t = self.src.tree
        m = [x for x in t.order if t.nodes[x]["hop"] >= 2 and not t.nodes[x]["no_canopy"]][0]
        r = self.src.send('AT+WSIOTREE="%s"' % m, 3.0)
        self.assertTrue(r.ok, r)
        self.assertTrue(wait(lambda: any(ln.startswith('+WSIONODE:"%s"' % m) for ln in self.lines())))
        node = [ln for ln in self.lines() if ln.startswith('+WSIONODE:"%s"' % m)][-1]
        self.assertIn('"%s"' % t.path(m), node)
        # a parent the node does not hear (no such relay): taken, then dropped (pin bit 2)
        r = self.src.send('AT+CANOPYPARENT="%s","02:CA:10:00:FF:10",1' % m, 3.0)
        self.assertTrue(r.ok, r)
        self.assertTrue(wait(lambda: self.src.root.ident[m]["pin"] == 4, 8))
        # the root's AP: taken, moved
        r = self.src.send('AT+CANOPYPARENT="%s","%s",0' % (m, atsim.ROOT_AP), 3.0)
        self.assertTrue(r.ok, r)
        self.assertTrue(wait(lambda: t.nodes[m]["hop"] == 1, 8))
        # reboot: away, then a REBOOT event and its boot count up
        boots = self.src.root.ident[m]["boots"]
        time.sleep(0.5)
        r = self.src.send('AT+CANOPYNCTRL="%s",1,0' % m, 3.0)
        self.assertTrue(r.ok, r)
        self.assertTrue(wait(lambda: self.src.root.ident[m]["boots"] == boots + 1, 8))

    def test_root_reset(self):
        self.assertTrue(wait(lambda: self.src.ready))
        self.src.root.boot_delay = (0.2, 0.2)
        self.assertTrue(self.src.root_reboot())
        self.assertTrue(wait(lambda: any(ln.startswith("+BOOT:") for ln in self.lines()), 5))
        self.assertTrue(wait(lambda: self.src.root.ap_up, 5))
        self.assertTrue(wait(lambda: len(self.src.tree.topo()) == len([m for m in self.src.tree.order
                                                                     if not self.src.tree.nodes[m]["dead"]]), 15))

    def test_app_ctrl(self):
        self.assertTrue(wait(lambda: self.src.ready))
        t = self.src.tree
        m = [x for x in t.order if not t.nodes[x]["other_app"] and t.nodes[x]["stop_after"] is None][0]
        r = self.src.send('AT+WSIOSEND="%s",5,"0501002A01"' % m, 3.0)
        self.assertTrue(r.ok, r)
        self.assertTrue(wait(lambda: t.nodes[m]["light"] == 1))
        self.assertTrue(wait(lambda: any(ln.startswith('+WSIORXD:5,"%s","0581002A01"' % m) for ln in self.lines())))

    def lines(self):
        return [ln.strip() for ln in list(self.raw)]

    def reports(self, mac):
        n = self.c.nodes.get(mac) or self.c.nodes.get(mac.lower())
        return getattr(n, "reports", 0)


if __name__ == "__main__":
    unittest.main()
