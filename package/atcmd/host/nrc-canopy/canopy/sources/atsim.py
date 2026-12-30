"""The simulator: an ATCMD WSIO root over a simulated tree, in process, behind the AT adapter's parsing and request code.

AtSimSource is an AT adapter (the at_uart adapter's line handling, canopy/adapters/at_common.py's polls, node info /
control, parent control, ping, settings, root control, root firmware update and FOTA chain link): what Canopy sends
goes to SimRoot - canopy/sources/atroot.py's Root, written after the firmware's answers - instead of a serial port,
and what SimRoot prints comes back as a serial reader would hand it in. Only the dialect a current ATCMD root speaks
(AT+WSIO*, AT+CANOPY*, +WSIONODE, sample_wsio_tree's application frames) is spoken.

The link is the simulator's own, not the adapter's: it overrides open, close, relink, _write_line, send_data (its own
raw path, no AT_DRAIN_S wait) and _link_up. Not exercised here: the serial reader's _feed binary-skip path and the
data-mode write (AT+WSIOSEND, OK, then the bytes). SimTree answers in hex always, after a root reset too, where a
real root comes back in binary RX mode until the host sends AT+WSIORXMODE=1 again.

SimTree is the tree behind the root: `n_nodes` nodes (SIM_NODES_DEFAULT, up to SIM_NODES_MAX) in a multi-hop relay
tree (up to hop 4, a relay has up to 6 children; two of three nodes are relays), each with its SoftAP BSSID and AID
path. Every node sends a LINKSTAT report every `period` s (jittered; a node set to the poll report mode only when
asked), now and then roams to a shallower relay (a flaky node often, a pinned one never), now and then reboots (a
REBOOT event when it is back, its subtree away meanwhile); a few stop for good after a few reports (stale / lost), a
few run another application (in the root's table, node info, no reports), one is built without the Canopy module
(its node controls refused). The root resets (ATZ, POST /api/sim/rootreboot, a root firmware update): the tree drops
and re-joins hop by hop. The node controls (reboot, clean, MCS), the parent control (once / pin / unpin; a parent the
node has not heard is taken, probed and dropped later when it does not answer), the app CTRL (light, report mode,
report request, test REBOOT, CFG: a node's tree settings by id - live / next start / RO / range) and the FOTA chain
(canopy/sources/sim_wsio.py's nodes, real time) act on it.

Simplified: no radio model (an RSSI random
walk per node, the candidates a few random relays), no alerts (parent lost), no neighbor answer to CTRL NBR (the
neighbors come from the reports' candidates), the FOTA net's topology is the tree's at the start (a later roam does
not move a node in it), the root's table is never truncated.
"""
import heapq
import queue
import random
import threading
import time

from .. import cfgkeys
from ..adapters.at_uart import AtUartAdapter
from ..protocol import APP_CFG_ITEMS_MAX, APP_CFG_ST_BASE, APP_CTRL_CFG, APP_EV_CFG
from .atroot import ZERO_MAC, Root, fld, fota_net, macb, net_urc, zz

SIM_NODES_DEFAULT = 30
SIM_NODES_MAX = 200
SIM_PERIOD_DEFAULT_S = 15.0
SIM_HOP_MAX = 4
SIM_KIDS_MAX = 6
ROOT_AP = "02:CA:10:00:00:10"                 # the root's SoftAP (the hop-1 nodes' parent BSSID, its ROOT_UP MAC)
SIM_FW = ("a1b2c3d-sim", "a1b2c3d-sim", "a1b2c3d-sim", "9f8e7d6-sim")
# the adapter's polls on the simulator unless the connect says otherwise: the table every 10 s, the nodes' info
# every 120 s after 20 s (a real root's 300 s / 300 s would leave the demo without node info for minutes)
SIM_POLL = {"tree_poll_s": 10, "node_poll_s": 120, "node_poll_delay_s": 20}
REJOIN_S = (1.0, 1.5)                         # after a root start: a node back this long + per hop (and jitter)
REBOOT_DOWN_S = (4.0, 8.0)                    # a node's reboot: away this long
PARENT_ROAM_S = (1.5, 4.0)                    # a parent control: the roam this long after its answer
T_CTRL, CTRL_ACK, T_EVENT = 0x05, 0x81, 0x06
CTRL_SET, CTRL_GET, CTRL_REBOOT, CTRL_RCFG = 0x01, 0x02, 0x10, 0x19
RMODE_POLL = 1
# CTRL CFG / EVENT CFG (canopy/protocol.py APP_CTRL_CFG / APP_EV_CFG; multi_role_wsio_app.h MR_CFG_*)
CTRL_CFG, EV_CFG = APP_CTRL_CFG, APP_EV_CFG
CFG_ITEMS_MAX = APP_CFG_ITEMS_MAX
CFG_ST_BASE = APP_CFG_ST_BASE
# the test build's field diagnostics (multi_role_wsio_app.h): CTRL SCINFO / STAT -> ACK + EVENT SCINFO / STAT
CTRL_SCINFO, CTRL_STAT, EV_SCINFO, EV_STAT = 0x14, 0x16, 0x04, 0x06
APP_CTRL_OPS = (CTRL_SET, CTRL_GET, CTRL_REBOOT, CTRL_RCFG, CTRL_CFG, CTRL_SCINFO, CTRL_STAT)   # the nodes answer
CFG_NOACK_JITTER_S = 20
# MR_CFG_NV_*: the node's own saved settings, GET and SET (wsio_node.c s_nv[]: id -> range; -1 erases)
CFG_NV_IDS = {0x89: (0, 1), 0x8a: (1, 255)}                       # MR_DIAG_JITTER_S: a NOACK request's jitter 0 means this


def cfg_node_keys():
    return cfgkeys.node_cfg_keys()


def cfg_status_ids():
    return cfgkeys.status_ids()


def cfg_key_by_id(i):
    m = cfgkeys.cfg_by_id(i)
    return None if m is None or m.get("status") or m.get("scope") not in ("node", "both") else m


def _mac(i, kind):
    """Node i's MACs: its SoftAP 02:CA:10:00:<i>:10, its STA one more in the last octet (the relay MAC rule's
    default, canopy/aprule.py: offset +1); the root is node 0."""
    return "02:CA:10:00:%02X:%02X" % (i, 0x10 if kind == "ap" else 0x11)


def _p16(v):
    return bytes([(v >> 8) & 0xFF, v & 0xFF])


class SimTree(object):
    """The nodes behind the simulated root. Every method under self.lock; `emit(line)` is the root's output."""

    def __init__(self, n_nodes=SIM_NODES_DEFAULT, period=SIM_PERIOD_DEFAULT_S, seed=None):
        self.rng = random.Random(seed)
        self.period = max(1.0, float(period))
        self.lock = threading.RLock()
        self.nodes = {}
        self.order = []
        self.root_next_aid = 1
        self.root_up = True
        self.emit = lambda line: None
        self.root = None                     # SimRoot (its ident, net)
        self.pending = []                    # heap (ts, n, fn)
        self._n = 0
        self.cfg_op = True                   # the nodes know CTRL CFG (False: an older firmware, the op unknown)
        self._build(max(2, min(SIM_NODES_MAX, int(n_nodes))))

    # -- topology ------------------------------------------------------------------------------------------------------
    def _build(self, n):
        rng = self.rng
        now = time.time()
        for i in range(1, n):
            cands = [None] + [m for m in self.order if self.nodes[m]["relay"] and self.nodes[m]["hop"] < SIM_HOP_MAX
                              and len(self.nodes[m]["kids"]) < SIM_KIDS_MAX]
            cands = [c for c in cands if c is not None or self._root_kids() < 3 * SIM_KIDS_MAX]
            weights = [4.0 / (1 + (self.nodes[c]["hop"] if c else 0)) for c in cands]
            parent = rng.choices(cands, weights)[0]
            sta = _mac(i, "sta")
            relay = i % 3 != 2
            self.nodes[sta] = {
                "i": i, "sta": sta, "ap": _mac(i, "ap") if relay else None, "relay": relay, "parent": None, "hop": 0,
                "aid": 0, "next_aid": 1, "kids": [], "rssi": rng.randint(-82, -45), "heap": rng.randint(180, 260),
                "fw": rng.choice(SIM_FW), "light": 0, "rmode": 0, "rperiod": int(self.period), "nbr_n": 5, "seq": 0,
                "roam": 0, "reports": 0, "next_rep": now + 0.5 + i * (2.5 / n), "heard": now, "join_at": now,
                "down_until": 0.0, "dead": False, "stop_after": None, "flaky": False, "other_app": False,
                "no_canopy": False}
            self._attach(sta, parent)
            self.order.append(sta)
        macs = list(self.order)
        rng.shuffle(macs)
        if len(macs) >= 10:
            leaves = [m for m in macs if not self.nodes[m]["relay"]]
            for m in leaves[:3]:
                self.nodes[m]["stop_after"] = rng.randint(2, 4)       # stale, then lost (a leaf: no subtree)
            for m in leaves[3:3 + max(1, n // 15)]:
                self.nodes[m]["other_app"] = True                      # another application: no reports
            for m in leaves[4 + max(1, n // 15):5 + max(1, n // 15)]:
                self.nodes[m]["no_canopy"] = True                      # built without the Canopy module
            relays = [m for m in macs if self.nodes[m]["relay"] and self.nodes[m]["hop"] >= 2]
            if relays:
                self.nodes[relays[0]]["flaky"] = True                  # roams often

    def start(self):
        """The hop-1 nodes' STA_CONNECT, a moment after the start (the root's own stations)."""
        with self.lock:
            for m in self.order:
                if self.nodes[m]["parent"] is None:
                    self.later(1.0 + self.rng.random(), lambda m=m: self._joined(m))

    def _root_kids(self):
        return sum(1 for m in self.order if self.nodes[m]["parent"] is None)

    def _attach(self, sta, parent):
        """Associate to parent's SoftAP (None: the root's): the next AID there; the hops of the subtree follow."""
        n = self.nodes[sta]
        n["parent"] = parent
        if parent is None:
            n["aid"], self.root_next_aid = self.root_next_aid, self.root_next_aid + 1
        else:
            p = self.nodes[parent]
            n["aid"], p["next_aid"] = p["next_aid"], p["next_aid"] + 1
            p["kids"].append(sta)
        self._rehop(sta)

    def _detach(self, sta):
        p = self.nodes[sta]["parent"]
        if p is not None and sta in self.nodes[p]["kids"]:
            self.nodes[p]["kids"].remove(sta)

    def _rehop(self, sta):
        n = self.nodes[sta]
        n["hop"] = 1 if n["parent"] is None else self.nodes[n["parent"]]["hop"] + 1
        for k in n["kids"]:
            self._rehop(k)

    def bssid(self, sta):
        """The SoftAP BSSID a node hangs on."""
        p = self.nodes[sta]["parent"]
        return ROOT_AP if p is None else self.nodes[p]["ap"]

    def path(self, sta):
        """The AID path from the root's child down to the node."""
        out = []
        while sta is not None:
            out.append(str(self.nodes[sta]["aid"]))
            sta = self.nodes[sta]["parent"]
        return ".".join(reversed(out))

    def subtree(self, sta):
        out, todo = set(), [sta]
        while todo:
            m = todo.pop()
            out.add(m)
            todo.extend(self.nodes[m]["kids"])
        return out

    def by_bssid(self, bssid):
        """The node whose SoftAP is `bssid` -> its STA MAC, "" for the root's, None for no such relay."""
        b = (bssid or "").upper()
        if b == ROOT_AP:
            return ""
        for m in self.order:
            if self.nodes[m]["ap"] == b:
                return m
        return None

    def reachable(self, sta, now=None):
        """The node is on the air and has its path to the root (itself and every relay above it up)."""
        if not self.root_up:
            return False
        now = time.time() if now is None else now
        while sta is not None:
            n = self.nodes[sta]
            if n["dead"] or now < n["down_until"] or now < n["join_at"]:
                return False
            sta = n["parent"]
        return True

    def topo(self):
        """The root's view for Root: [(sta, hop, parent bssid, own SoftAP or None)] of the nodes reachable now."""
        with self.lock:
            now = time.time()
            return [(m, self.nodes[m]["hop"], self.bssid(m), self.nodes[m]["ap"]) for m in self.order
                    if self.reachable(m, now)]

    def table_row(self, sta, now):
        n = self.nodes[sta]
        kids = sum(1 for k in n["kids"] if self.reachable(k, now))
        return '+WSIOTREE:"%s",%d,"%s",%d,%d,%d' % (sta, n["hop"], self.bssid(sta),
                                                     int(max(0.0, now - n["heard"]) * 1000), n["rssi"], kids)

    # -- scheduling ----------------------------------------------------------------------------------------------------
    def later(self, delay, fn):
        with self.lock:
            self._n += 1
            heapq.heappush(self.pending, (time.time() + max(0.0, delay), self._n, fn))

    def run_due(self):
        while True:
            with self.lock:
                if not self.pending or self.pending[0][0] > time.time():
                    return
                _, _, fn = heapq.heappop(self.pending)
            try:
                fn()
            except Exception:  # noqa: BLE001 - one bad event must not stop the tree
                pass

    # -- what the root prints ------------------------------------------------------------------------------------------
    def frame(self, sta, data):
        """A frame of node `sta` as the root hands it to the host (+WSIORXD, hex: the host asks for hex)."""
        self.emit('+WSIORXD:%d,"%s","%s"' % (len(data), sta, data.hex().upper()))

    def _ident(self, sta):
        with self.lock:                          # SimRoot.ident: the tree's, under tree.lock only (an RLock)
            return self.root.ident.setdefault(sta, {"boots": 1, "t_boot": time.time(), "rst": 0x01, "caps": 7,
                                                    "pin": 0, "pin_bssid": ZERO_MAC})

    def linkstat(self, sta):
        """sample_wsio_tree's LINKSTAT: link_status.proto's fields, the candidates (the parent and up to three more
        relays, weaker), and the sample's 15..29 (light, boots, reset cause, uptime, fw, heap, report seq, roams,
        report mode / period)."""
        n, st = self.nodes[sta], self._ident(sta)
        rng = random.Random("%s/%d" % (sta, n["reports"]))
        b = fld(1, 2, macb(sta)) + fld(2, 2, macb(self.bssid(sta))) + fld(3, 0, n["hop"]) + fld(4, 0, zz(n["rssi"]))
        b += fld(5, 2, fld(1, 0, 1) + fld(2, 0, 1) + fld(3, 0, 0))
        others = [m for m in self.order if m != sta and self.nodes[m]["relay"] and m not in self.subtree(sta)]
        cands = [(self.bssid(sta), n["rssi"], n["hop"] - 1)]
        for m in rng.sample(others, min(3, len(others))):
            cands.append((self.nodes[m]["ap"], max(-95, n["rssi"] - rng.randint(2, 20)), self.nodes[m]["hop"]))
        for bssid, rssi, hop in cands:
            b += fld(6, 2, fld(1, 2, macb(bssid)) + fld(2, 0, zz(rssi)) + fld(3, 0, zz(hop)))
        fw = self.root.node_fw(sta).encode()
        up = int(time.time() - st["t_boot"])
        b += fld(15, 0, n["light"]) + fld(17, 0, st["boots"]) + fld(18, 0, st["rst"]) + fld(19, 0, max(0, up))
        b += fld(21, 2, fw) + fld(22, 0, n["heap"]) + fld(23, 0, n["seq"]) + fld(24, 0, n["roam"])
        b += fld(28, 0, n["rmode"]) + fld(29, 0, n["rperiod"])
        return bytes([0x03]) + b

    def report(self, sta):
        n = self.nodes[sta]
        rng = self.rng
        n["rssi"] = max(-92, min(-40, n["rssi"] + rng.randint(-3, 3)))
        n["heap"] = max(60, min(300, n["heap"] + rng.randint(-3, 3)))
        n["reports"] += 1
        n["seq"] = (n["seq"] + 1) & 0xFFFF
        n["heard"] = time.time()
        self.frame(sta, self.linkstat(sta))

    def reboot_event(self, sta, reason):
        st = self._ident(sta)
        idb = self.root.node_fw(sta).encode()[:23]
        self.frame(sta, bytes([0x06, 0x01]) + st["boots"].to_bytes(4, "big") + bytes([reason & 0xFF, len(idb)]) + idb)

    def _sta_event(self, sta, joined):
        if self.nodes[sta]["parent"] is None and self.root_up:
            self.emit('+WEVENT:"%s","%s"' % ("STA_CONNECT" if joined else "STA_DISCONNECT", sta))

    # -- what happens to a node ----------------------------------------------------------------------------------------
    def reboot(self, sta, rst=0x10, delay=1.0, reason=None):
        """The node resets `delay` s from now, is away REBOOT_DOWN_S (its subtree with it), comes back with a REBOOT
        event (reason: the reset cause, default rst's) and reports again."""
        def down():
            with self.lock:
                n = self.nodes[sta]
                was = self.reachable(sta)
                if was:
                    self._sta_event(sta, False)
                st = self._ident(sta)
                away = self.rng.uniform(*REBOOT_DOWN_S)
                n["down_until"] = time.time() + away
                st["boots"] += 1
                st["t_boot"] = n["down_until"]
                st["rst"] = rst
                n["seq"] = 0
                if n.get("cfg_next"):
                    n["cfg"].update(n["cfg_next"])      # CTRL CFG's NEXT values: in force from this start
                    n["cfg_next"] = {}
                self.later(away + 0.05, lambda: self._back(sta, rst if reason is None else reason))
        self.later(delay, down)

    def _back(self, sta, reason):
        with self.lock:
            if not self.reachable(sta):
                return
            n = self.nodes[sta]
            n["heard"] = time.time()
            self._sta_event(sta, True)
            if not n["other_app"]:
                self.reboot_event(sta, reason)
                n["next_rep"] = time.time() + 2.0

    def move(self, sta, newp):
        """The node re-associates under newp's SoftAP (None: the root's): a roam (its subtree's paths change)."""
        with self.lock:
            n = self.nodes[sta]
            if n["parent"] == newp:
                return False
            if newp is not None and (newp in self.subtree(sta) or self.nodes[newp]["hop"] >= SIM_HOP_MAX):
                return False
            self._sta_event(sta, False)
            self._detach(sta)
            self._attach(sta, newp)
            n["roam"] += 1
            n["rssi"] = self.rng.randint(-75, -50)
            n["heard"] = time.time()
            self._sta_event(sta, True)
            if not n["other_app"] and self.reachable(sta):
                self.later(self.rng.uniform(0.5, 1.5), lambda: self._report_if_up(sta))
            return True

    def _report_if_up(self, sta):
        with self.lock:
            if self.reachable(sta):
                self.report(sta)

    def roam(self, sta):
        """A roam of its own to a shallower relay (or the root), never while pinned."""
        with self.lock:
            n = self.nodes[sta]
            if self._ident(sta)["pin"] & 1:
                return
            sub = self.subtree(sta)
            cands = [None] + [m for m in self.order if self.nodes[m]["relay"] and m not in sub and
                              self.nodes[m]["hop"] < n["hop"] and len(self.nodes[m]["kids"]) < SIM_KIDS_MAX and
                              self.reachable(m)]
            cands = [c for c in cands if c != n["parent"]]
            if cands:
                self.move(sta, self.rng.choice(cands))

    def parent_request(self, sta, bssid, mode):
        """AT+CANOPYPARENT on the node -> its <ctrl result> (0 taken, 1 refused); a taken once / pin roams later."""
        with self.lock:
            st = self._ident(sta)
            if not st["caps"] & 4:
                return 1
            if mode == 2:
                st["pin"], st["pin_bssid"] = 0, ZERO_MAC
                return 0
            target = self.by_bssid(bssid)
            if target and (target in self.subtree(sta) or self.nodes[target]["hop"] >= SIM_HOP_MAX):
                return 1                                   # its own subtree, past hop_max
            if mode == 0 and st["pin"] & 1 and st["pin_bssid"] != bssid.upper():
                return 1                                   # a once while pinned elsewhere: unpin first
            if mode == 1:
                st["pin"], st["pin_bssid"] = (st["pin"] & ~4) | 1, bssid.upper()
            else:
                st["pin"] = (st["pin"] & ~4) | 2
            self.later(self.rng.uniform(*PARENT_ROAM_S), lambda: self._parent_roam(sta, bssid.upper(), mode))
            return 0

    def _parent_roam(self, sta, bssid, mode):
        """The roam a parent control asked for, at the node's next scan: a parent it does not hear (no such relay,
        or not on the air) did not answer the directed probe - the request is dropped (a once, a pin lifted; <pin>
        bit 2)."""
        with self.lock:
            st = self._ident(sta)
            target = self.by_bssid(bssid)
            heard = target is not None and (target == "" or self.reachable(target))
            ok = heard and (target == "" or (target not in self.subtree(sta) and
                                             self.nodes[target]["hop"] < SIM_HOP_MAX))
            if not ok:
                if mode == 1:
                    st["pin"], st["pin_bssid"] = 4, ZERO_MAC
                else:
                    st["pin"] = (st["pin"] & ~2) | 4
                return
            self.move(sta, target or None)
            if mode == 0:
                st["pin"] &= ~2

    def clean(self, sta):
        """The clean procedure: the node's NVS settings back to the defaults (parent pin, MCS setting)."""
        with self.lock:
            st = self._ident(sta)
            st["pin"], st["pin_bssid"] = 0, ZERO_MAC
            st.pop("mcs_cfg", None)

    def root_down(self):
        """The root's SoftAP went (a reset, AT+WSOFTAP=0): no node has its path."""
        with self.lock:
            self.root_up = False

    def root_back(self):
        """The root's SoftAP is up again: the nodes re-join hop by hop."""
        with self.lock:
            if self.root_up:
                return
            self.root_up = True
            now = time.time()
            for m in self.order:
                n = self.nodes[m]
                n["join_at"] = now + REJOIN_S[0] + REJOIN_S[1] * (n["hop"] - 1) + self.rng.random() * 2.0
                n["next_rep"] = n["join_at"] + 0.5 + self.rng.random()
                n["heard"] = n["join_at"]
                if n["parent"] is None:
                    self.later(n["join_at"] - now, lambda m=m: self._joined(m))

    def _joined(self, sta):
        with self.lock:
            if self.reachable(sta):
                self._sta_event(sta, True)

    def tick(self):
        """Reports due, and what comes with them now and then (a roam, a reboot, a node going stale)."""
        rng = self.rng
        with self.lock:
            now = time.time()
            for m in self.order:
                n = self.nodes[m]
                if n["next_rep"] > now or not self.reachable(m, now):
                    continue
                n["next_rep"] = now + self.period * rng.uniform(0.9, 1.1)
                n["heard"] = now                               # the tree's own heartbeat / report
                if n["other_app"] or n["rmode"] == RMODE_POLL:
                    continue
                if n["stop_after"] is not None and n["reports"] >= n["stop_after"]:
                    n["dead"] = True                           # gone for good: stale, then lost
                    continue
                self.report(m)
                if rng.random() < (0.25 if n["flaky"] else 0.03):
                    self.later(rng.uniform(1, 5), lambda m=m: self.roam(m))
                if rng.random() < 0.01:
                    self.reboot(m, rst=rng.choice([0x01, 0x02, 0x08]), delay=rng.uniform(1, 5))

    def whitelist_csv(self):
        """Names for the demo (the labels a site would import): the root by its SoftAP, each node by its STA."""
        rows = ["mac,label,location,group", "%s,ROOT,Server room,core" % ROOT_AP.lower()]
        zones = ["Dock", "Aisle", "Cooler", "Yard", "Office"]
        for m in self.order:
            i = self.nodes[m]["i"]
            z = zones[i % len(zones)]
            rows.append("%s,N%02d,%s %d,%s" % (m.lower(), i, z, 1 + i // len(zones), z.lower()))
        return "\n".join(rows) + "\n"


class SimRoot(Root):
    """canopy/sources/atroot.py's Root over a SimTree: its table, stations, node answers, controls and resets are the
    tree's. The nodes' identity (ident: boots, caps, pin) is the tree's state: read and written under tree.lock only
    (SimTree._ident, _node_answer); the command path (under the adapter's wlock) does not touch it. tree_out is
    Root's, under its own lock."""

    def __init__(self, tree, out, rng=None):
        self.tree = tree
        super().__init__(out, nodes=[], root_mac=ROOT_AP, rng=rng or random.Random())
        tree.root = self
        for m in tree.order:
            self.ident[m] = {"boots": self.rng.randint(1, 9), "t_boot": time.time() - self.rng.randint(100, 200000),
                             "rst": 0x01, "caps": 0 if tree.nodes[m]["no_canopy"] else 7, "pin": 0,
                             "pin_bssid": ZERO_MAC}

    @property
    def topo(self):
        return self.tree.topo()

    @topo.setter
    def topo(self, value):
        pass                                     # the tree's, always (Root.__init__ sets one)

    def node_path(self, node):
        with self.tree.lock:
            return self.tree.path(node[0])

    def handle(self, cmd):
        u = cmd.strip().upper()
        if u == "AT+WSIOTREE?" and self.ap_up and not self.tree_out:
            with self.tree.lock:
                now = time.time()
                return [self.tree.table_row(m, now) for m in self.tree.order if self.tree.reachable(m, now)], "OK"
        was = self.ap_up
        out = super().handle(cmd)
        if was and not self.ap_up:
            self.tree.root_down()
        elif not was and self.ap_up:
            self.tree.root_back()
        return out

    def reboot(self, reason="0x1"):
        self.tree.root_down()
        super().reboot(reason)
        if self.ap_up:
            self.tree.root_back()

    def parent_answer(self, sta, bssid, mode):
        time.sleep(self.rng.uniform(*self.info_delay))
        self._tree_done()
        if not any(x[0] == sta for x in self.topo):
            return                               # not reached: no answer
        if sta in self.no_probe and mode != 2:
            self._node_answer(sta, 4, 0, 2)      # a node without the directed probe: unknown parent, nothing moves
            return
        res = self.tree.parent_request(sta, bssid, mode)
        self._node_answer(sta, 4, 0, res)

    def _node_answer(self, sta, op, arg, res=None):
        """The node's +WSIONODE (23 fields with the Canopy module on the root, else 13) and what the control does:
        op 1 reboot, op 2 the clean procedure (and a reboot unless bit 0 of arg), op 3 the MCS setting; a node built
        without the Canopy module refuses them (result 1)."""
        tree = self.tree
        with tree.lock:
            n = tree.nodes.get(sta)
            if n is None:
                return
            st = tree._ident(sta)
            if op in (1, 2, 3) and res is None:
                res = 1 if not st["caps"] & 1 else 0
            if op == 3 and res == 0:
                st["mcs_cfg"] = arg
            cfg = st.get("mcs_cfg", 255)
            mcs = arg if op == 3 else (cfg if cfg != 255 else 7)
            kids = sum(1 for k in n["kids"] if tree.reachable(k))
            line = '+WSIONODE:"%s",%d,"%s",%d,%d,%d,%d,%d,"%s",1,%d,%d,"%s"' % (
                sta, n["hop"], tree.bssid(sta), n["rssi"], kids, max(0, int(time.time() - st["t_boot"])),
                n["heap"] * 1024, mcs, tree.path(sta), st["boots"], st["rst"], self.node_fw(sta))
            if self.canopy:
                f = self.net.nodes.get(sta) if self.net is not None else None
                fst = {1: 1, 2: 2, 5: 5}.get(getattr(f, "state", 0), 0)
                pct = len(f.have) * 100 // f.total if f is not None and f.total else 0
                line += ',%d,%d,%d,0,0,%d,%d,%d,%d,"%s"' % (
                    fst, pct, (f.sess or 0) if f is not None else 0, op, (res if res is not None else 0) if op else 255,
                    st["caps"], st["pin"], st["pin_bssid"])
            self.out(line)
            if res == 0 and op == 2:
                tree.clean(sta)
            if res == 0 and (op == 1 or (op == 2 and not arg & 1)):
                tree.reboot(sta, rst=0x10, delay=arg if op == 1 and arg else 1.0)

    def to_net(self, proto, mac, data):
        """A frame from the host: the app CTRL the nodes answer here (light SET, GET / report request, REBOOT,
        RCFG), anything else (FSLOT, the FOTA protocol) to the FOTA net."""
        if proto is None and len(data) >= 5 and data[0] == T_CTRL and data[1] in APP_CTRL_OPS:
            self._app_ctrl(mac, data)
            return
        if self.net is not None:
            super().to_net(proto, mac, data)

    def bc_deliver(self, proto, data):
        """AT+WSIOBC: the app CTRL (protocol 0x0100) to every node the root reaches, as the RBC envelope hands it to
        the app's receiver - each node takes it once and answers what the CTRL says (nothing in its no-ACK form)."""
        if proto == 0x0100 and len(data) >= 5 and data[0] == T_CTRL and data[1] in APP_CTRL_OPS:
            self._app_ctrl("FF:FF:FF:FF:FF:FF", data)
        elif self.net is not None:
            super().bc_deliver(proto, data)

    def _app_ctrl(self, mac, b):
        """The app CTRL at the nodes (multi_role_wsio_app.h): SET / REBOOT always ACKed, GET REPORT a report within the
        spread, GET / RCFG with MR_CTRL_F_NOACK (0x02, GET byte 3, RCFG byte 4) taken without an ACK."""
        tree = self.tree
        op, seq = b[1], b[2:4]
        if op == CTRL_CFG:
            return self._app_cfg(mac, b)
        if op in (CTRL_SCINFO, CTRL_STAT):
            return self._app_diag(mac, b)
        noack = (op == CTRL_GET and b[4] & 0x02) or (op == CTRL_RCFG and len(b) >= 6 and b[5] & 0x02) or \
            (op == CTRL_SET and len(b) >= 6 and b[5] & 0x02)
        with tree.lock:
            if mac in ("FF:FF:FF:FF:FF:FF", "ALL"):
                targets = [m for m in tree.order if tree.reachable(m)]
            else:
                targets = [mac] if mac in tree.nodes and tree.reachable(mac) else []
            for m in targets:
                n = tree.nodes[m]
                if n["other_app"]:
                    continue                                  # another application: no CTRL
                d = 0.1 + 0.03 * n["hop"]
                if op == CTRL_GET and b[4] & 0x01:
                    spread = ((b[5] << 8 | b[6]) if len(b) >= 7 else 3000) / 1000.0
                    tree.later(self.rng.uniform(0.1, max(0.2, spread)), lambda m=m: tree._report_if_up(m))
                    continue
                if op == CTRL_SET:
                    n["light"] = b[4]
                if op == CTRL_RCFG:
                    if b[4] != 0xFF:
                        n["rmode"] = b[4]
                        per = b[6] << 8 | b[7] if len(b) >= 8 else 0
                        if per:
                            n["rperiod"] = per
                        if len(b) >= 9:
                            n["nbr_n"] = b[8]
                    ack = bytes([T_CTRL, CTRL_ACK]) + seq + bytes([0, CTRL_RCFG, 0, n["rmode"]]) + \
                        _p16(n["rperiod"]) + bytes([n["nbr_n"]])
                else:
                    ack = bytes([T_CTRL, CTRL_ACK]) + seq + bytes([n["light"]])
                if noack:
                    continue
                tree.later(d, lambda m=m, ack=ack: tree.frame(m, ack))
                if op == CTRL_REBOOT:
                    tree.reboot(m, rst=0x10, delay=d + 1.0)

    def _app_diag(self, mac, b):
        """CTRL SCINFO / STAT at one node (multi_role_ctrl.c node_diag(): ACK unless NOACK, the EVENT after the jitter
        - 0 at once): EVENT STAT (49 bytes: the 37 and the relay slot's 12) / SCINFO (23 + 11 per candidate) from the
        node's state. A node of another application does not know the op: nothing."""
        tree = self.tree
        op, seq = b[1], b[2:4]
        noack = len(b) >= 6 and bool(b[5] & 0x02)
        jitter = b[6] if len(b) >= 7 else (CFG_NOACK_JITTER_S if noack else 0)
        with tree.lock:
            if mac not in tree.nodes or not tree.reachable(mac) or tree.nodes[mac]["other_app"]:
                return
            n, st = tree.nodes[mac], tree._ident(mac)
            d = 0.1 + 0.03 * n["hop"]
            if not noack:
                tree.later(d, lambda a=bytes([T_CTRL, CTRL_ACK]) + seq + bytes([n["light"]]): tree.frame(mac, a))
            up = max(0, int(time.time() - st["t_boot"]))
            if op == CTRL_STAT:
                ev = bytes([T_EVENT, EV_STAT]) + seq + bytes([1]) + up.to_bytes(4, "big") + \
                    (n["heap"] * 1024).to_bytes(4, "big") + ((n["heap"] - 40) * 1024).to_bytes(4, "big") + \
                    st["boots"].to_bytes(4, "big") + bytes([st["rst"], n["hop"] & 0xFF, n["rssi"] & 0xFF]) + \
                    _p16(n["roam"]) + _p16(n["roam"]) + _p16(n.get("loss", 1)) + _p16(n.get("silent", 1)) + \
                    _p16(n.get("loss_reason", 4)) + (max(0, up - 60)).to_bytes(4, "big") + \
                    bytes([0]) + _p16(0) * 5 + bytes([0])
            else:
                cands = [(tree.nodes[m]["ap"], max(-95, n["rssi"] - 6 - 3 * i), tree.nodes[m]["hop"])
                         for i, m in enumerate(x for x in tree.order if tree.nodes[x]["relay"] and x != mac
                                               and tree.nodes[x].get("ap"))][:3]
                score = 1000 + 2 * n["rssi"] - 40 * n["hop"]
                ev = bytes([T_EVENT, EV_SCINFO]) + seq + bytes([0x03, n["hop"] & 0xFF, n["rssi"] & 0xFF]) + \
                    macb(tree.bssid(mac)) + bytes([100 - 10 * n["hop"], 90 - 10 * n["hop"]]) + \
                    (score & 0xFFFF).to_bytes(2, "big") + bytes([(-85) & 0xFF, 5, 3, 6, len(cands) + 1, 4,
                                                                 len(cands)])
                for ap_, rssi, hop in cands:
                    ev += macb(ap_) + bytes([rssi & 0xFF, (100 - 10 * hop) & 0xFF, hop & 0xFF]) + \
                        ((1000 + 2 * rssi - 40 * (hop + 1)) & 0xFFFF).to_bytes(2, "big")
            tree.later(d + 0.02 + (self.rng.uniform(0, jitter) if jitter else 0), lambda ev=ev: tree.frame(mac, ev))

    def _app_cfg(self, mac, b):
        """CTRL CFG at the nodes (multi_role_ctrl.c, docs/sample_smart_conn_l2.md "CFG, op 0x1b"): 05 1b seq sub
        flags jitter items. The ACK (req 0 ok / 1 toomany / 2 bad, n), unless NOACK; the EVENT CFG for a GET always,
        for a SET unless NOACK, after the jitter (NOACK and 0: MR_DIAG_JITTER_S). Each node keeps its values by id
        (n["cfg"], the key table's defaults first): a live key's SET in force at once (LIVE), a start key's saved for
        the next start (NEXT: the value in force stays until the node reboots), the remote RO keys / a status id RO,
        out of range RANGE, an id it does not know KEY. Status ids answered from the node's state (a leaf: no own
        relay BI / BSS max idle, NA)."""
        tree = self.tree
        if len(b) < 7:
            return
        seq, sub, flags, jitter = b[2:4], b[4], b[5], b[6]
        noack = bool(flags & 0x02)
        body = b[7:]
        req, items = 0, []
        if sub == 1:
            items = [(i, None) for i in body]
            if len(items) > CFG_ITEMS_MAX:
                req = 1
            elif not items and noack:
                req = 2                                     # every key from every node: refused
        elif sub == 2:
            if len(body) % 5:
                req = 2
            items = [(body[o], int.from_bytes(body[o + 1:o + 5], "big", signed=True))
                     for o in range(0, len(body) - len(body) % 5, 5)]
            if not items:
                req = 2
            elif len(items) > CFG_ITEMS_MAX:
                req = 1
        else:
            req = 2
        with tree.lock:
            if mac in ("FF:FF:FF:FF:FF:FF", "ALL"):
                targets = [m for m in tree.order if tree.reachable(m)]
            else:
                targets = [mac] if mac in tree.nodes and tree.reachable(mac) else []
            for m in targets:
                n = tree.nodes[m]
                if n["other_app"]:
                    continue
                if not tree.cfg_op:
                    # an older node: CTRL CFG an op it does not know - ACKed with its light state, no EVENT
                    if not noack:
                        tree.later(0.1, lambda m=m, a=bytes([T_CTRL, CTRL_ACK]) + seq + bytes([n["light"]]):
                                   tree.frame(m, a))
                    continue
                d = 0.1 + 0.03 * n["hop"]
                if not noack:
                    ack = bytes([T_CTRL, CTRL_ACK]) + seq + bytes([n["light"], CTRL_CFG, req, len(items) & 0xFF])
                    tree.later(d, lambda m=m, ack=ack: tree.frame(m, ack))
                if req:
                    continue
                if sub == 2 and noack:
                    self._cfg_apply(n, items, True)         # applied, no answer
                    continue
                its = items if items or sub == 2 else [(k["id"], None) for k in cfg_node_keys()] + \
                    [(s["id"], None) for s in cfg_status_ids()]
                out = self._cfg_apply(n, its) if sub == 2 else [self._cfg_get(n, i) for i, _ in its]
                ev = bytes([T_EVENT, EV_CFG]) + seq + bytes([sub, len(out)]) + b"".join(
                    bytes([i, r]) + (v & 0xFFFFFFFF).to_bytes(4, "big") for i, r, v in out)
                j = jitter if jitter or not noack else CFG_NOACK_JITTER_S
                tree.later(d + 0.02 + (self.rng.uniform(0, j) if j else 0), lambda m=m, ev=ev: tree.frame(m, ev))

    @staticmethod
    def _cfg_vals(n):
        if n.get("cfg") is None:
            n["cfg"] = {k["id"]: int(k["default"]) if isinstance(k.get("default"), int) else 0
                        for k in cfg_node_keys()}
            n["cfg_next"] = {}
        return n["cfg"]

    def _cfg_get(self, n, i):
        vals = self._cfg_vals(n)
        if i >= CFG_ST_BASE:
            if i in CFG_NV_IDS:
                # the node's own saved setting (MR_CFG_NV_*): result NEXT, -1 none saved (the build's)
                return i, 1, n.setdefault("cfg_nv", {}).get(i, -1)
            st = {0x80: 5, 0x81: n.get("bi_tu", 1000) if n["hop"] > 0 else None,
                  0x82: (n.get("relay_bi_tu", 1000) if n["relay"] else None), 0x83: n.get("bcn_gap_ms", 900),
                  0x84: 0, 0x85: 1, 0x86: (vals.get(10, 300) if n["relay"] else None),
                  # the parent's BSS max idle (1000 TU) and the time since its last beacon (ms)
                  0x87: 300 if n["hop"] > 0 else None,
                  0x88: (int((time.time() - n["heard"]) * 1000) % 1000 if n["hop"] > 0 else None)}
            if i not in st:
                return i, 3, 0
            return (i, 7, 0) if st[i] is None else (i, 0, st[i])
        k = cfg_key_by_id(i)
        if k is None or i not in vals:
            return i, 3, 0
        return i, 0 if k.get("live") else 1, n["cfg_next"].get(i, vals[i])

    def _cfg_apply(self, n, items, bc=False):
        """bc: the broadcast form - the keys that go to one node at a time (remote_unicast) are not written (RO);
        0x8a and beacon-loss detection off (remote_min) never remotely."""
        vals = self._cfg_vals(n)
        out = []
        for i, v in items:
            k = cfgkeys.cfg_by_id(i)
            if k is not None and (k.get("remote_ro") or (bc and k.get("remote_unicast")) or
                                  (k.get("remote_min") is not None and v < k["remote_min"])):
                out.append((i, 5, n.setdefault("cfg_nv", {}).get(i, -1) if i in CFG_NV_IDS else
                            vals.get(i, 0) if i < CFG_ST_BASE else 0))
                continue
            if i in CFG_NV_IDS:
                lo, hi = CFG_NV_IDS[i]
                if v != -1 and not lo <= v <= hi:
                    out.append((i, 2, n.setdefault("cfg_nv", {}).get(i, -1)))
                    continue
                if v == -1:
                    n.setdefault("cfg_nv", {}).pop(i, None)       # erased: the build's again
                else:
                    n.setdefault("cfg_nv", {})[i] = v
                out.append((i, 1, v))
                continue
            k = cfg_key_by_id(i)
            if i >= CFG_ST_BASE or (k is not None and k.get("remote_ro")):
                out.append((i, 5, vals.get(i, 0) if i < CFG_ST_BASE else 0))
                continue
            if k is None or i not in vals:
                out.append((i, 3, 0))
                continue
            lo, hi = (k.get("range") or [None, None])[:2] if k.get("range") else (None, None)
            if k["type"] == "bool":
                lo, hi = 0, 1
            if (lo is not None and v < lo) or (hi is not None and v > hi):
                out.append((i, 2, vals[i]))
                continue
            if k.get("live"):
                vals[i] = v
                out.append((i, 0, v))
            else:
                n["cfg_next"][i] = v                    # saved (its value answered); in force from the next start
                out.append((i, 1, v))
        return out

    def fota_rebooted(self, mac, fw):
        """The FOTA net's node took the new image and rebooted: the tree's node too (its REBOOT carries the id)."""
        with self.tree.lock:
            if mac in self.tree.nodes:
                self.tree.reboot(mac, rst=0x10, delay=0.0, reason=4)


class AtSimSource(AtUartAdapter):
    """The simulator as a Canopy source: the at_uart adapter's line handling and every AT root path, over SimRoot
    in process. cfg: sim_nodes (2..SIM_NODES_MAX), period (s), seed, and the adapter's poll options."""
    name = "sim"
    title = "Simulated ATCMD root and tree"
    transport = "virtual"

    def __init__(self, canopy, cfg=None):
        cfg = dict(SIM_POLL, **{k: v for k, v in (cfg or {}).items() if v not in (None, "")})
        super().__init__(canopy, cfg)
        self.tree = None
        self.root = None
        self.q = queue.Queue()

    def source_info(self):
        return {"type": "sim", "adapter": "sim", "connected": False, "detail": "starting"}

    # -- the link ------------------------------------------------------------------------------------------------------
    def open(self, cfg):
        try:
            n = int(cfg.get("sim_nodes") or SIM_NODES_DEFAULT)
        except (TypeError, ValueError):
            n = SIM_NODES_DEFAULT
        try:
            period = float(cfg.get("period") or SIM_PERIOD_DEFAULT_S)
        except (TypeError, ValueError):
            period = SIM_PERIOD_DEFAULT_S
        seed = cfg.get("seed")
        self.tree = SimTree(n, period, seed)
        self.root = SimRoot(self.tree, self.q.put, random.Random(None if seed is None else "%s/root" % seed))
        self.tree.emit = self.q.put
        with self.tree.lock:
            topo = self.tree.topo()
        self.root.net = fota_net(topo, speed=1.0, fw=SIM_FW[0], quirks=True, seed=seed, reboot_event=False,
                                 on_reboot=self.root.fota_rebooted)
        for m, node in self.tree.nodes.items():
            if m in self.root.net.nodes:
                self.root.net.nodes[m].fw = node["fw"]
        self._stop.clear()
        if not self.c.whitelist:
            self.c.load_whitelist_csv(self.tree.whitelist_csv(), save=False)
        for target, nm in ((self._reader_run, "sim-root"), (self._tree_run, "sim-tree"), (self._net_run, "sim-net")):
            threading.Thread(target=target, daemon=True, name=nm).start()
        self.tree.start()
        self.c.update_source_info(self, connected=False, detail="probing AT")
        self.c.ingest("[console] sim: a simulated ATCMD root, %d nodes, reports every %g s" % (
            len(self.tree.order), self.tree.period), src=self)
        threading.Thread(target=self._link_up, daemon=True, name="sim-init").start()

    def close(self):
        self._stop.set()
        self.stop_poller()
        if self.root is not None and self.root.net is not None:
            self.root.net.close()
        self.ready = False
        self.c.update_source_info(self, connected=False)

    def relink(self, why):
        return False                          # nothing to reopen in process

    def _reader_run(self):
        """What the root prints, line by line, as the serial reader hands it in."""
        while not self._stop.is_set():
            try:
                line = self.q.get(timeout=0.25)
            except queue.Empty:
                continue
            try:
                self._line(line)
            except Exception as e:  # noqa: BLE001 - a bad line must not stop the reader
                self.c.ingest("[console] sim: line dropped: %s: %s" % (type(e).__name__, e), src=self, tap=False)

    def _tree_run(self):
        while not self._stop.wait(0.25):
            self.tree.run_due()
            self.tree.tick()

    def _net_run(self):
        """The FOTA net's answers, as the root prints them (Root.net_pump, until the source stops)."""
        net = self.root.net
        while not self._stop.is_set():
            x = net.line(0.5)
            if x is None:
                continue
            if x[0] == "RXP" and not self.root.wsio_vals["WSIOPROTO"]:
                continue
            if x[0] == "EVT" and x[1].startswith("tx result") and not self.root.wsio_vals["WSIOTXRES"]:
                continue
            u = net_urc(*x)
            if u:
                self.q.put(u)

    # -- commands ------------------------------------------------------------------------------------------------------
    def _write_line(self, line):
        if self._stop.is_set() or self.root is None:
            raise RuntimeError("sim: not running")
        with self.wlock:
            lines, final = self.root.handle(line)
            for x in lines:
                self.q.put(x)
            if final:
                self.q.put(final)
        return "sent"

    def send_data(self, cmd, data, timeout=3.0):
        """A data-mode command's OK, then its bytes to the root (the root's own image, AT+WSIOFWUP's protocol 0xFFFE:
        taken by the root, never sent; else the FOTA net)."""
        cmd = cmd.strip()

        def end(ln):
            s = ln.strip()
            return "ok" if s == "OK" else ("error" if s == "ERROR" or s.startswith("+CME ERROR") else None)

        def raw():
            with self.wlock:
                w = self.root.data_wait
                if w is None:
                    raise RuntimeError("sim: no data-mode send waiting")
                proto, mac, n = w
                self.root.data_wait = None
                chunk = bytes(data)[:n]
                if proto == 0xFFFE:
                    self.root.fw_id = getattr(self.root, "fw_id", 0) + 1
                    if self.root.fwup_chunk(chunk):
                        self.q.put('+WSIOEVENT:"SEND_DONE","FF:FF:FF:FF:FF:FF",%d,%d' % (n, self.root.fw_id))
                    else:
                        self.q.put('+WSIOEVENT:"SEND_ERROR","FF:FF:FF:FF:FF:FF",%d,"bad parameter"' % n)
                    return
                self.root.to_net(proto, mac, chunk)
        from ..adapters.wsio_app import URC_PREFIXES
        return self.run_command(self._write_line, cmd, timeout, end=end,
                                accept=lambda ln: not ln.startswith(URC_PREFIXES) and ln.strip() != cmd,
                                after_ok=raw)

    def _link_up(self):
        super()._link_up()
        if self.ready:
            self.c.update_source_info(self, connected=True, stalled=False, detail="simulated tree")

    # -- the simulator's own -------------------------------------------------------------------------------------------
    def root_reboot(self):
        """The root resets by itself (a power cut): +BOOT, its SoftAP back from the fast connect record."""
        if self.root is None:
            return False
        threading.Thread(target=self.root.reboot, daemon=True, name="sim-rootreboot").start()
        return True
