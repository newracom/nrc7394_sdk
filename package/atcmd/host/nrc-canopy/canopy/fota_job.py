"""The FOTA chain as one background job: targets -> broadcast passes -> repair -> apply -> census.

One backend, "wsio" (the value names the root's link and is kept), for every root with the chain (an AT dialect:
at_uart, at_spi, cli, sim):

  wsio    an ATCMD root (at_uart, at_spi, the simulator AtSimSource) or a sample root (cli): the Canopy FOTA session
          (canopy/fota_at.py, the host as the sender) over a link (canopy/fota_link.py). Steps: targets,
          prepare (FSLOT relay / level slots, the root's group settings), bcast (INFO, the erase wait, N full passes and the union rounds),
          repair (unicast sweeps), apply (APPLY per complete target with a spread; the reboot watched by the SDK
          node info - AT+WSIOTREE="<mac>", its firmware identity - and REBOOT events), restore (the root's AT values
          found at the start put back), census (the SDK node info per target, FWID; node_info off: a report request).
          A field script may also stops / starts the gateway services, resets a root that hangs
          (GPIO), deauthenticates fast-connect ghosts and runs a second (unicast) tool for the top-up: those are
          the Pi's own and are not part of this job (docs/adapters.md "FOTA chain").

One job at a time. GET /api/fota/job = state(); POST {action: start | abort | skip_step}.
"""
import copy
import random
import re
import threading
import time

from . import fota_at as fa
from .fota_link import make_link
from .targets import SUMMARY_KEYS, resolve

STEPS = {"wsio": ["targets", "prepare", "bcast", "repair", "apply", "restore", "census"]}
LOG_KEEP = 400
PROGRESS_EVENT_S = 1.0        # at most one progress event per second on the event stream
SNAP_S = 0.5                  # the Canopy FOTA session's numbers copied into the state at most this often
ROOT_AT_KEYS = (("WSIOBCMC", "AT+WSIOBCMC"), ("WBCMCMCS", "AT+WBCMCMCS"), ("WBCMCBUF", "AT+WBCMCBUF"))
JOB_TREE_POLL_S = 30.0       # the root's node table read by the job itself at most this often (_idle_tree_read)

# the options a start takes: name -> type ; Options() has the wsio defaults
WSIO_OPTS = {
    "slots": str,             # relay | level | none   (-> relay_slots auto / level_slots W / neither)
    "level_w": int, "level_dup": int, "relay_group": bool, "bcast_passes": int, "bcast_until_med": int,
    "pace": int, "slot_ms": int, "copy_ms": int, "group_mcs": int, "ch_bw": int, "legacy_airtime": bool,
    "group_frames": int, "slot_ttl": int, "erase_wait": int, "mode": str, "force": bool, "session": int,
    "repair_sweeps": int, "repair_queries": int,
    "apply": bool, "apply_delay_s": int, "apply_spread_s": int, "apply_hop_step_s": int, "apply_wait_s": int,
    "apply_all": bool, "census": bool, "census_spread_ms": int, "restore": bool, "abort_after_apply": bool,
    "node_info": bool,
}
WSIO_DEFAULTS = {"slots": "relay", "level_w": fa.LEVEL_W_DEFAULT_MS, "relay_group": True, "bcast_passes": 2,
                 "apply": True, "apply_delay_s": 5, "apply_spread_s": 595, "apply_hop_step_s": 0,
                 "apply_wait_s": 1200, "apply_all": False, "census": True, "census_spread_ms": 0, "restore": True,
                 "abort_after_apply": False, "node_info": True}


class JobError(Exception):
    def __init__(self, msg, code="INVALID", status=400):
        super().__init__(msg)
        self.code = code
        self.status = status


def _coerce(name, typ, v):
    if typ is bool:
        if isinstance(v, bool):
            return v
        if str(v).lower() in ("1", "true", "on", "yes"):
            return True
        if str(v).lower() in ("0", "false", "off", "no", ""):
            return False
        raise JobError("options.%s: true / false" % name)
    if typ is int:
        if isinstance(v, bool):
            raise JobError("options.%s: an integer" % name)
        try:
            return int(v)
        except (TypeError, ValueError):
            raise JobError("options.%s: an integer" % name)
    return str(v)


def backend_of(canopy):
    """("wsio" | None, the source's name): the Canopy FOTA session on a root that has the chain (an AT dialect)."""
    from .adapters import describe_source
    name, dialect, caps = describe_source(canopy.source)
    if not caps.get("fota_chain") or dialect != "at":
        return None, name
    return "wsio", name


class FotaJob(object):
    def __init__(self, canopy, fwlib):
        self.c = canopy
        self.fw = fwlib
        self.lock = threading.RLock()
        self.thread = None
        self.ctl = None
        self.fota = None             # the Canopy FOTA session (fota_at.Fota) while it runs
        self.link = None
        self.n = 0
        self.skip_req = False
        self.abort_req = False
        self._last_ev = 0.0
        self._snap_t = 0.0
        self.link_factory = None     # tests: a callable(canopy, source) -> link, instead of fota_link.make_link
        self.st = self._blank()

    @staticmethod
    def _blank():
        return {"id": 0, "state": "idle", "backend": None, "adapter": None, "image": None, "targets": None,
                "options": None, "steps": [], "step": None, "pass": None, "chunk": None, "pace_ms": None,
                "round": 0, "hops": {}, "counters": {"tx_chunks": 0, "tx_err": 0, "nacks": 0}, "complete": 0,
                "incomplete": [], "nodes": {}, "apply": None, "census": None, "restore": None, "eta_s": None,
                "started": None, "finished": None, "error": None, "code": None, "warnings": [], "log": []}

    # -- state -------------------------------------------------------------------------------------
    def running(self):
        return self.thread is not None and self.thread.is_alive()

    def owns_link(self):
        """A wsio job holds the AT link: the poller and other AT commands stay off it meanwhile."""
        return self.running() and self.st.get("backend") == "wsio"

    def state(self):
        """A copy of the job's state. The Canopy FOTA session's own tables (targets, applied, reboots, ...) are the
        job thread's: they are never read here, only the snapshot that thread takes of them (_snap) under the lock."""
        with self.lock:
            s = copy.deepcopy({k: v for k, v in self.st.items() if k != "log"})
            s["log"] = list(self.st["log"])[-200:]
            s["running"] = self.running()
            s["now"] = time.time()
            if s["state"] == "running":
                s["eta_s"] = self._eta() if s.get("backend") == "wsio" else s.get("eta_s")
                w = s.get("wait")
                if w and w.get("seconds") is not None:
                    sp = self.fota.speed if (self.fota is not None and s.get("backend") == "wsio") else 1.0
                    total = w["seconds"] / sp
                    s["wait"] = dict(w, total_s=round(total, 1),
                                     left_s=round(max(0.0, total - (time.time() - w["since"])), 1))
            return s

    def _snap(self, force=False):
        """The job thread's copy of the Canopy FOTA session's numbers into the state (at most every SNAP_S, or
        now)."""
        f = self.fota
        now = time.time()
        if f is None or self.st.get("backend") != "wsio" or (not force and now - self._snap_t < SNAP_S):
            return
        self._snap_t = now
        counters = {"tx_chunks": f.tx_chunks, "tx_err": f.tx_err, "nacks": f.nacks}
        hops = {str(h): v for h, v in sorted(f.hop_table().items())}
        complete = sum(1 for t in f.targets.values() if t["done"])
        nodes = self._wsio_nodes(f)
        with self.lock:
            self.st.update(counters=counters, hops=hops, complete=complete, nodes=nodes)

    def _wsio_nodes(self, f):
        out = {}
        for m, t in f.targets.items():
            r = {"hop": t["hop"], "done": t["done"], "pct": 100 if t["done"] else t["pct"], "silent": t["silent"],
                 "erasing": t["erasing"], "st": fa.ST_NAMES[t["st"]] if t["st"] is not None and t["st"] < 6 else None}
            if m in f.applied:
                r["apply"] = "ok" if f.applied[m][0] else ("no_answer" if f.applied[m][1] is None else "refused")
            if m in f.reboots:
                r["booted"] = f.reboots[m]
            if m in f.reports:
                r["fw"] = f.reports[m].get("fw")
            out[m.lower()] = r
        return out

    def _log(self, msg):
        ts = time.time()
        with self.lock:
            self.st["log"].append({"ts": ts, "text": msg})
            del self.st["log"][:-LOG_KEEP]
        self.c.ingest("[fota] " + msg)

    def _event(self, kind, force=False, **data):
        now = time.time()
        if not force and now - self._last_ev < PROGRESS_EVENT_S:
            return
        self._last_ev = now
        d = dict(data, t="job", job=self.st["id"], kind=kind, step=self.st["step"], state=self.st["state"])
        with self.c.lock:
            self.c._push_event("job", "[fota-job] %s %s" % (kind, " ".join("%s=%s" % (k, v) for k, v in
                                                                          sorted(data.items()))), d, now)

    def _step(self, name, status, note=None):
        with self.lock:
            for x in self.st["steps"]:
                if x["name"] == name:
                    x["status"] = status
                    if status == "running":
                        x["t0"] = time.time()
                        self.st["step"] = name
                    elif status in ("done", "skipped", "failed"):
                        x["t1"] = time.time()
                    if note:
                        x["note"] = note
        self._snap(force=True)
        self._event("step", force=True, name=name, status=status)

    # -- requests ---------------------------------------------------------------------------------
    def request(self, b):
        action = b.get("action") or "start"
        if action == "start":
            return self.start(b)
        if action == "abort":
            return self.abort()
        if action == "skip_step":
            return self.skip()
        raise JobError("action: start | abort | skip_step")

    def abort(self):
        with self.lock:
            if not self.running():
                raise JobError("no job running", "NO_JOB", 409)
            self.abort_req = True
            if self.ctl is not None:
                self.ctl.abort = True
        self._log("abort requested")
        return {"ok": True, "action": "abort", "step": self.st["step"]}

    def skip(self):
        with self.lock:
            if not self.running():
                raise JobError("no job running", "NO_JOB", 409)
            step = self.st["step"]
            if step in ("targets", "prepare", "restore"):
                raise JobError("step %s cannot be skipped" % step, "INVALID", 409)
            self.skip_req = True
            if self.ctl is not None:
                self.ctl.skip = True
        self._log("skip of step %s requested" % step)
        return {"ok": True, "action": "skip_step", "step": step}

    def _options(self, backend, raw):
        raw = dict(raw or {})
        spec = WSIO_OPTS
        out = dict(WSIO_DEFAULTS)
        warnings = []
        for k, v in raw.items():
            if k not in spec:
                warnings.append("options.%s: not used by the %s backend" % (k, backend))
                continue
            if v is None or v == "":
                out.pop(k, None)
                continue
            out[k] = _coerce(k, spec[k], v)
        if out["slots"] not in ("relay", "level", "none"):
            raise JobError("options.slots: relay | level | none")
        if out.get("mode") == "copies" and out["slots"] == "level":
            raise JobError("options: level slots need mode bcast")
        return out, warnings

    def _wsio_args(self, o, img_len):
        """The job's options as the tool's (fota_at.Options), checked as the tool checks them."""
        a = fa.Options()
        m = {"relay_group": "relay_group", "bcast_passes": "bcast_passes", "bcast_until_med": "bcast_until_med",
             "pace": "pace", "slot_ms": "slot_ms", "copy_ms": "copy_ms", "group_mcs": "group_mcs", "ch_bw": "ch_bw",
             "legacy_airtime": "legacy_airtime", "group_frames": "group_frames", "slot_ttl": "slot_ttl",
             "erase_wait": "erase_wait", "mode": "mode", "force": "force", "session": "session",
             "repair_sweeps": "repair_sweeps", "repair_queries": "repair_queries", "level_dup": "level_dup",
             "apply_delay_s": "delay", "apply_spread_s": "spread", "apply_hop_step_s": "hop_step",
             "apply_wait_s": "wait", "apply_all": "all", "census_spread_ms": "census_spread",
             "node_info": "node_info"}
        for k, t in m.items():
            if k in o:
                setattr(a, t, o[k])
        a.relay_slots = "auto" if o["slots"] == "relay" else "off"
        a.level_slots = o.get("level_w", fa.LEVEL_W_DEFAULT_MS) if o["slots"] == "level" else None
        try:
            fa.check_send_options(a, img_len)
        except fa.FotaError as e:
            raise JobError("options: %s" % e)
        return a

    def start(self, b):
        backend, adapter = backend_of(self.c)
        if backend is None:
            raise JobError("%s: no FOTA on this source" % adapter, "NOT_SUPPORTED_BY_DIALECT" if adapter != "none"
                           else "NO_SOURCE", 501)
        opts_in = dict(b.get("options") or {})
        opts_in.pop("backend", None)
        name = b.get("image")
        if not name:
            raise JobError("image: a name from GET /api/fw")
        try:
            entry, data = self.fw.read(name)
        except ValueError as e:
            raise JobError(str(e), getattr(e, "code", "INVALID"), 404 if getattr(e, "code", "") == "NOT_FOUND" else 400)
        if not entry["ota"][backend]["fits"]:
            raise JobError("image %s is too large for the %s FOTA (%d chunks of %d B, at most 2048)" % (
                name, backend, entry["ota"][backend]["chunks"], entry["ota"][backend]["chunk"]))
        try:
            tg = resolve(self.c, b.get("targets"))
        except ValueError as e:
            raise JobError(str(e))
        if not tg["macs"]:
            raise JobError("no target (offline: %d, monitor-only: %d)" % (len(tg["offline"]), len(tg["skipped"])),
                           "NO_TARGET")
        opts, warnings = self._options(backend, opts_in)
        args = self._wsio_args(opts, len(data))
        depth = max([h for h in tg["hop_of"].values() if h is not None] + [1])
        if args.delay + (depth - 1) * args.hop_step > fa.APPLY_MAX_S:
            raise JobError("options: apply delay + hop steps past %u s (the nodes' session idle close)" %
                           fa.APPLY_MAX_S)
        plan = self.plan(backend, adapter, entry, data, tg, opts, args)
        plan["warnings"] = warnings + plan.get("warnings", [])
        if b.get("dry_run"):
            plan.update(ok=True, dry_run=True)
            return plan
        with self.lock:
            if self.running():
                raise JobError("a FOTA job is running (abort it first)", "BUSY_JOB", 409)
            if getattr(self.c, "send_job", None) is not None and self.c.send_job.running():
                raise JobError("a send is running", "BUSY_JOB", 409)
            self.n += 1
            self.abort_req = self.skip_req = False
            st = self._blank()
            st.update(id=self.n, state="running", backend=backend, adapter=adapter,
                      image={k: entry[k] for k in ("name", "size", "md5", "crc32", "fwid")},
                      targets={k: tg[k] for k in SUMMARY_KEYS},
                      options=opts, started=time.time(), warnings=plan["warnings"], plan=plan.get("estimate"),
                      steps=[{"name": s, "status": "pending", "t0": None, "t1": None} for s in STEPS[backend]])
            st["targets"]["macs"] = tg["macs"]
            self.st = st
            self.fota = None
            self.thread = threading.Thread(target=self._run, args=(entry, data, tg, opts, args),
                                           daemon=True, name="fota-job")
            # the AT link is the job's before its thread runs: no console line, setting or send slips in between
            # the start and the session's first command (adapters/base.py run_line_command checks the owner)
            self.c.fota_job_link = True
            self.c.link_owner = self.thread
            try:
                self.thread.start()
            except RuntimeError:
                self.c.fota_job_link = False
                self.c.link_owner = None
                raise
        self._event("start", force=True, backend=backend, image=entry["name"], targets=tg["count"])
        return {"ok": True, "job": self.st["id"], "backend": backend, "plan": plan}

    # -- the plan (dry run, and the estimate shown while running) ----------------------------------
    def _tree_from_snapshot(self, tg):
        """{MAC: (hop, parent MAC or None, children)} from what Canopy knows (the session reads the root's table)."""
        nodes = self.c.snapshot()["nodes"]
        tree = {}
        for m, d in nodes.items():
            if d.get("placeholder") or not isinstance(d.get("hop"), int) or d["hop"] < 1:
                continue
            p = d.get("parent")
            par = None if (not p or str(p).startswith("ph:")) else p.upper()
            kids = len([c for c in d.get("children") or [] if not str(c).startswith("ph:")]) or d.get("kids") or 0
            tree[m.upper()] = (d["hop"], par, kids)
        return tree

    def plan(self, backend, adapter, entry, data, tg, opts, args):
        out = {"backend": backend, "adapter": adapter, "steps": STEPS[backend],
               "image": {k: entry[k] for k in ("name", "size", "md5", "crc32", "fwid")},
               "targets": {k: tg[k] for k in SUMMARY_KEYS},
               "options": opts, "warnings": []}
        f = fa.Fota(None, args)
        f.img, f.crc, f.id = fa.image_info(data)
        f.chunks = (len(data) + fa.CHUNK - 1) // fa.CHUNK
        f.tree = self._tree_from_snapshot(tg)
        for m, h in tg["hop_of"].items():
            f.targets[m.upper()] = dict(f.new_target(), hop=h if h is not None else 1)
        f.session = args.session or 0
        est = {"chunks": f.chunks, "erase_wait_s": args.erase_wait, "window_ms": f.window()}
        pace = args.pace if args.pace is not None else 20
        relays = []
        if args.relay_slots == "auto":
            rel, left = fa.topo_order(f.tree, f.relays())
            group = args.relay_group
            if rel:
                unit = f.grp_ms() if group else args.copy_ms
                copies = {m: 1 for m in rel} if group else {m: f.children(m) for m in rel}
                slot, p = fa.plan_slots(rel, {m: f.tree[m][1] for m in rel}, copies, args.slot_ms, unit, group)
                if slot is not None:
                    n = p["n"]
                    auto = int(-(-((n + f.root_width(slot)) * slot * fa.PACE_MARGIN) // 1))
                    pace = max(args.pace or 0, auto) if args.pace is not None else auto
                    est.update(slot_ms=slot, slots_n=n)
                    relays = [{"mac": m.lower(), "hop": f.tree[m][0], "k": p[m]["k"], "w": p[m]["w"],
                               "kpe": p[m]["kpe"]} for m in rel]
            if left:
                out["warnings"].append("relay slots: %d relay(s) whose parent chain does not reach the root in "
                                       "Canopy's tree (the session reads the root's own table)" % len(left))
        elif args.level_slots:
            depth = max([t["hop"] for t in f.targets.values()] + [1])
            auto = int(-(-((depth + 1) * args.level_slots * fa.PACE_MARGIN) // 1))
            pace = max(args.pace, auto) if args.pace is not None else auto
            est.update(level_w=args.level_slots, depth=depth)
        passes = max(1, args.bcast_passes)
        rnd = f.window() / 1000.0 + 2.0
        est.update(pace_ms=pace, pass_s=round(f.chunks * pace / 1000.0, 1), passes=passes,
                   bcast_s=round(args.erase_wait + passes * (f.chunks * pace / 1000.0 + rnd), 1),
                   air_model=f.air_model(), relays=relays)
        if opts.get("apply"):
            est["apply_s"] = round(len(tg["macs"]) * 1.5 + min(fa.APPLY_MAX_S, args.delay + args.spread) +
                                   (args.wait if args.wait else 0), 1)
        info = f.info_frame().hex()
        cmds = ["proto 2", "txres on", "hex on", "tree"]
        if args.relay_slots == "auto":
            cmds.append("sendhex <relay> 0517<seq><k><k_parent><n><slot_ms><ttl><flags> x %d relays" % len(relays))
        elif args.level_slots:
            cmds.append("sendhex <target> 0517<seq>000000<W><ttl>%02x x %d targets" %
                        (fa.FSLOT_F_LEVEL | (fa.FSLOT_F_GROUP if args.relay_group else 0), len(tg["macs"])))
        if args.group_mcs is not None:
            cmds.append("at AT+WBCMCMCS=%d" % args.group_mcs)
        if args.mode == "bcast":
            cmds += ["at AT+WBCMCBUF=0", "at AT+WSIOBCMC=0 (each pass), =1 after it"]
        cmds += ["sendp 2 all %s (INFO x3, then every 10 s)" % info,
                 "sendp %d all 21<sess><idx><len><1024 B> x %d chunks x %d pass(es)" % (
                     fa.RBC_PROTO if args.level_slots else fa.PROTO, f.chunks, passes),
                 "sendp 2 all 22<sess><round><window ms> (END, then the targets NACK)",
                 "sendp 2 <node> 22.. / 21.. (unicast repair, %d sweeps x %d queries)" % (args.repair_sweeps,
                                                                                           args.repair_queries)]
        if opts.get("apply"):
            cmds.append("sendp 2 <node> 26<sess>%04x%04x%02x (APPLY to each complete target)" % (
                args.delay, min(args.spread, fa.APPLY_MAX_S - args.delay), args.hop_step & 0xFF))
            if args.node_info:
                cmds.append('at AT+WSIOTREE="<node>" (reboot watch: each accepted target once its reboot is due, '
                            'every %g s, until its fw is the image identity)' % fa.NODE_INFO_EVERY_S)
        if opts.get("census"):
            cmds.append('at AT+WSIOTREE="<node>" (SDK node info per target: FWID)' if args.node_info else
                        "sendhex all 0502<seq>03<spread ms> (report request: FWID per node)")
        out["commands"] = cmds
        if adapter == "at_uart":
            out["commands_at"] = ['AT+WSIOPROTO=2', 'AT+WSIOTXRES=1', 'AT+WSIOTREE?',
                                  'AT+WSIOSEND="<relay>",13,"0517..." (inline, <= 40 B)',
                                  'AT+WSIOSENDP=2,"FF:FF:FF:FF:FF:FF",%d,"%s"' % (len(info) // 2, info.upper()),
                                  'AT+WSIOSENDP=2,"FF:FF:FF:FF:FF:FF",1031 + 1031 raw bytes (data mode)']
        out["estimate"] = est
        return out

    # -- running -----------------------------------------------------------------------------------
    def _finish(self, state, error=None, code=None):
        with self.lock:
            self.st["state"] = state
            self.st["finished"] = time.time()
            self.st["error"] = error
            self.st["code"] = code
            if self.fota is not None:
                f = self.fota
                self.st["counters"] = {"tx_chunks": f.tx_chunks, "tx_err": f.tx_err, "nacks": f.nacks}
                self.st["hops"] = {str(h): v for h, v in sorted(f.hop_table().items())}
                self.st["complete"] = sum(1 for t in f.targets.values() if t["done"])
                self.st["incomplete"] = sorted(m.lower() for m in f.pending())
                self.st["nodes"] = self._wsio_nodes(f)
            for x in self.st["steps"]:
                if x["status"] == "running":
                    x["status"] = "failed" if state == "failed" else "aborted" if state == "aborted" else "done"
                    x["t1"] = time.time()
            self.st["step"] = None
            self.st["eta_s"] = None
        self._log("job %d %s%s" % (self.st["id"], state, (": " + error) if error else ""))
        self._event("end", force=True, result=state)

    def _run(self, entry, data, tg, opts, args):
        try:
            if tg["skipped"]:
                self._log("skipped (monitor-only, no Canopy app): %d - %s" % (
                    len(tg["skipped"]), " ".join(s["mac"] for s in tg["skipped"][:20])))
            self._run_wsio(entry, data, tg, opts, args)
        except fa.FotaAbort:
            self._finish("aborted")
        except (fa.FotaError, JobError, RuntimeError, ValueError, OSError) as e:
            self._finish("failed", str(e))
        except Exception as e:  # noqa: BLE001
            self._finish("failed", "%s: %s" % (type(e).__name__, e))
        finally:
            with self.lock:
                if self.link is not None:
                    try:
                        self.link.close()
                    except Exception:  # noqa: BLE001
                        pass
                self.link = None
                self.ctl = None
                self.c.fota_job_link = False
                self.c.link_owner = None

    # .. wsio ..........................................................................................
    def _progress(self, kind, **kw):
        with self.lock:
            st = self.st
            if kind == "pass":
                st["chunk"] = {"pos": 0, "size": kw["size"]}
                st["pass_label"] = kw["label"]
                st["pace_ms"] = kw.get("pace_ms")
            elif kind == "passes":
                st["pass"] = {"full": kw.get("full"), "passes": kw.get("passes"), "union": kw.get("union")}
            elif kind == "chunk":
                st["chunk"] = {"pos": kw["pos"], "size": kw["size"]}
            elif kind in ("round", "round_done"):
                st["round"] = kw["round"]
                if kind == "round_done":
                    st["union"] = kw.get("union")
            elif kind == "repair":
                st["repair"] = {"sweep": kw["sweep"], "sweeps": kw["sweeps"], "pos": kw["pos"], "size": kw["size"]}
            elif kind == "apply":
                st["apply"] = dict(st.get("apply") or {}, pos=kw["pos"], size=kw["size"])
            elif kind in ("erase_wait", "reboot_wait", "census_wait"):
                st["wait"] = {"kind": kind, "seconds": kw.get("seconds"), "since": time.time()}
            st["eta_s"] = self._eta()
        self._snap(force=kind not in ("chunk", "repair", "apply"))
        self._event(kind, force=kind in ("pass", "round_done", "passes"), **{k: v for k, v in kw.items()
                                                                              if k != "mac"})

    def _eta(self):
        """Seconds left in the running step (broadcast: the pass and the passes after it at the pace; repair: the
        nodes left x ~the per-node time; waits: what is left of them), real time."""
        st = self.st
        f = self.fota
        sp = f.speed if f is not None else 1.0
        step = st.get("step")
        w = st.get("wait")
        if w and w.get("seconds") is not None and step in ("bcast", "apply", "census"):
            left = w["seconds"] / sp - (time.time() - w["since"])
            if left > 0 and (w["kind"] != "erase_wait" or step == "bcast"):
                return round(left, 1)
        if step == "bcast" and st.get("chunk") and st.get("pace_ms"):
            c = st["chunk"]
            p = st.get("pass") or {}
            more = 0
            if p.get("full") and p.get("passes"):
                more = (p["passes"] - p["full"]) * (f.chunks if f else c["size"])
            return round((c["size"] - c["pos"] + more) * st["pace_ms"] / 1000.0 / sp, 1)
        if step == "repair" and st.get("repair"):
            r = st["repair"]
            return round((r["size"] - r["pos"]) * 6.0 / sp, 1)
        return None

    def _check(self):
        if self.abort_req:
            raise fa.FotaAbort()

    def _skipped(self):
        if self.skip_req:
            self.skip_req = False
            return True
        return False

    def _idle_tree_read(self):
        """The session's idle hook (fota_at.Fota.idle_point): the root's node table read from the job's own thread
        (it owns the AT link, the poller's read is off: model.Canopy.fota_job_link) every JOB_TREE_POLL_S at most -
        else the tree map's statuses age through a job of an hour (field 11-06: online decayed to stale). The read is
        the root's memory (no air time); the nodes' FOTA frames keep their rows young at the root. True: read."""
        ad = getattr(self.link, "ad", None)
        if ad is None or self.c.source is not ad or not hasattr(ad, "poll_tree") or not ad.poll_periods()[0]:
            return False
        now = time.monotonic()
        if now - self._tree_t < max(JOB_TREE_POLL_S, ad.poll_periods()[0]):
            return False
        self._tree_t = now
        ad.poll_tree()
        return True

    def _run_wsio(self, entry, data, tg, opts, args):
        st = self.st
        link = (self.link_factory or make_link)(self.c, self.c.source)
        if link is None:
            raise JobError("no FOTA link for %s" % st["adapter"])
        speed = float(getattr(link, "speed", 1.0))
        self.link = link
        ctl = fa.Control()
        self.ctl = ctl
        f = fa.Fota(link, args, log=self._log, on_progress=self._progress, control=ctl, speed=speed)
        self.fota = f
        self._tree_t = time.monotonic()
        f.idle = self._idle_tree_read
        f.img, f.crc, f.id = fa.image_info(data)
        f.chunks = (len(data) + fa.CHUNK - 1) // fa.CHUNK
        f.force = args.force
        f.pace_ms = args.pace if args.pace is not None else 20
        found = {}
        aborted = False
        try:
            # targets: the job's list (hop from Canopy), then the root's table for the topology and the hops
            self._step("targets", "running")
            fa.setup(f)
            fa.get_targets(f, {m.upper(): tg["hop_of"].get(m) for m in tg["macs"]}, tree=True)
            hops = {}
            for t in f.targets.values():
                hops[str(t["hop"])] = hops.get(str(t["hop"]), 0) + 1
            with self.lock:
                st["targets"]["hops"] = hops
                st["targets"]["in_table"] = sum(1 for m in f.targets if m in f.tree)
            self._log("targets %d: hop %s (%d in the root's table)" % (
                len(f.targets), "/".join("%s:%d" % kv for kv in sorted(hops.items())), st["targets"]["in_table"]))
            self._step("targets", "done")
            # prepare: the root's values to put back, the slots, the root's group settings
            self._step("prepare", "running")
            for name, cmd in ROOT_AT_KEYS:
                ok, lines = f.at_wait(cmd + "?")
                for ln in lines:
                    m = re.match(r"^\+%s:\s*(-?\d+)" % name, ln)
                    if ok and m:
                        found[name] = int(m.group(1))
            with self.lock:
                st["restore"] = {"found": dict(found)}
            f.session = args.session or random.randint(1, 0xFFFF)
            with self.lock:
                st["session"] = f.session
            f.prepare()
            with self.lock:
                st["pace_ms"] = f.pace_ms
                st["slots"] = {"set": len(f.fslot), "tried": len(f.fslot_tried), "n": f.fslot_n,
                               "slot_ms": f.fslot_slot}
            self._step("prepare", "done")
            # bcast
            self._step("bcast", "running")
            try:
                f.broadcast()
                self._step("bcast", "done")
            except fa.FotaSkip:
                self._step("bcast", "skipped")
            ctl.enabled = False
            f.broadcast_end()
            ctl.enabled = True
            self._check()
            # repair
            self._step("repair", "running")
            try:
                f.repair()
                self._step("repair", "done")
            except fa.FotaSkip:
                self._step("repair", "skipped")
            ctl.enabled = False
            f.done()
            ctl.enabled = True
            with self.lock:
                st["incomplete"] = sorted(m.lower() for m in f.pending())
                st["complete"] = len(f.targets) - len(f.pending())
            # apply: the APPLY loop runs with the control off (fota_at.Fota.apply); a skip asked meanwhile ends the
            # REBOOT watch, and when there is none it is dropped here (it must not end the census instead)
            if opts.get("apply"):
                self._step("apply", "running")
                try:
                    f.apply(args.delay, args.spread, args.hop_step, args.all, args.wait)
                    self._step("apply", "done")
                except fa.FotaSkip:
                    self._step("apply", "skipped", "the REBOOT watch")
                finally:
                    with self.lock:
                        st["apply"] = {"sent": len(f.applied), "accepted": sum(1 for v in f.applied.values() if v[0]),
                                       "refused": sorted(m.lower() for m, v in f.applied.items() if not v[0]),
                                       "rebooted": sorted(m.lower() for m in f.reboots if f.reboots[m] == f.id)}
                        ctl.skip = self.skip_req = False
            else:
                self._step("apply", "skipped", "off")
            # restore: the console's per-session settings off, the root's values found back
            self._step("restore", "running")
            ctl.enabled = False
            self._restore(f, found, opts)
            ctl.enabled = True
            self._step("restore", "done")
            self._check()
            # census
            if opts.get("census") and f.id:
                self._step("census", "running")
                try:
                    run, other, silent = f.census(f.id, args.census_spread)
                    with self.lock:
                        st["census"] = {"ident": f.id, "running": len(run), "other": {m.lower(): v for m, v in
                                                                                     other.items()},
                                        "silent": sorted(m.lower() for m in silent), "targets": len(f.targets),
                                        "versions": self._versions(f)}
                        # rebooted into the image: what the reboot watch saw and what the census found since
                        if st.get("apply"):
                            st["apply"]["rebooted"] = sorted(
                                set(st["apply"].get("rebooted") or []) |
                                {m.lower() for m, v in f.applied.items() if v[0] and m in run})
                    self._step("census", "done")
                except fa.FotaSkip:
                    self._step("census", "skipped")
            else:
                self._step("census", "skipped", "no FWID in the image" if not f.id else "off")
            self._finish("done")
        except fa.FotaAbort:
            aborted = True
            ctl.enabled = False
            try:
                if f.apply_sent and not opts.get("abort_after_apply"):
                    # a node that took the APPLY reboots into the new image on its own timer; what an ABORT does to
                    # it then is not known on the field firmware (HW check): none is sent unless asked for
                    self._log("abort after the APPLY went out: no ABORT to the nodes (abort_after_apply off); "
                              "the nodes that accepted it still reboot into the new image")
                elif f.in_session or f.session:
                    f.abort()
            finally:
                f.cleanup()
                self._restore(f, found, opts)
                self._step("restore", "done", "after the abort")
            self._finish("aborted")
        except Exception:
            ctl.enabled = False
            try:
                f.cleanup()
                self._restore(f, found, opts)
            except Exception:  # noqa: BLE001
                pass
            raise
        finally:
            if not aborted:
                ctl.enabled = False

    def _versions(self, f):
        out = {}
        for r in f.reports.values():
            out[r.get("fw") or "?"] = out.get(r.get("fw") or "?", 0) + 1
        return out

    def _restore(self, f, found, opts):
        try:
            fa.teardown(f)
        except Exception:  # noqa: BLE001
            pass
        if not opts.get("restore") or not found:
            return
        res = {}
        for name, cmd in ROOT_AT_KEYS:
            if name not in found:
                continue
            ok, lines = f.at_wait(cmd + "?")
            now = None
            for ln in lines:
                m = re.match(r"^\+%s:\s*(-?\d+)" % name, ln)
                if ok and m:
                    now = int(m.group(1))
            if now != found[name]:
                ok2, _ = f.at_wait("%s=%d" % (cmd, found[name]))
                res[name] = {"was": found[name], "found": now, "set": ok2}
                self._log("root %s = %s, put back to %d%s" % (name, now, found[name], "" if ok2 else " (refused)"))
            else:
                res[name] = {"was": found[name], "found": now, "set": None}
        with self.lock:
            self.st["restore"] = {"found": dict(found), "result": res}
