"""Command line entry point.

    python3 -m canopy [--config FILE] [--port HTTP_PORT] [--sim | --replay FILE | --serial DEV]
    python3 -m canopy [--config FILE] --add-user NAME [--role viewer|operator|admin]
    canopy_server.py  [--http HTTP_PORT] [--sim | --replay FILE | --port DEV]      (the options of before)

A command-line option wins over the config file ([server], [interface], [canopy], [paths]); both are optional.
"""
import argparse
import os
from http.server import ThreadingHTTPServer

from . import paths
from .config import DEFAULT_CONFIG_PATH, DEFAULT_HTTP_PORT, Config
from .protocol import DEFAULT_BAUD
from .adapters import ADAPTERS
from .api import Api
from .model import Canopy
from .sources.replay import ReplaySource
from .sources.atsim import AtSimSource
from .httpd import make_handler


def build_parser(legacy=False):
    ap = argparse.ArgumentParser(prog="canopy_server.py" if legacy else "python3 -m canopy",
                                 description="Canopy -- HaLow relay tree monitor (web UI + JSON API)")
    ap.add_argument("--config", metavar="FILE",
                    help="ini configuration (default: %s if it exists)" % DEFAULT_CONFIG_PATH)
    src = ap.add_mutually_exclusive_group()
    if legacy:
        src.add_argument("--port", dest="serial", help="serial port of the root AP console (e.g. COM12 or /dev/ttyUSB0)")
        ap.add_argument("--http", type=int, default=None, help="HTTP port (default %d)" % DEFAULT_HTTP_PORT)
    else:
        src.add_argument("--serial", metavar="DEV", help="serial port of the root (e.g. /dev/ttyUSB0, COM12)")
        ap.add_argument("--port", "--http", dest="http", type=int, default=None,
                        help="HTTP port (default %d)" % DEFAULT_HTTP_PORT)
    src.add_argument("--replay", metavar="FILE", help="replay a .log or sessions/*.jsonl file")
    src.add_argument("--sim", action="store_true", help="simulate an ATCMD root and a 30-node tree (no hardware; --sim-nodes)")
    ap.add_argument("--adapter", choices=sorted(ADAPTERS),
                    help="how the root is reached (default: cli - a sample_wsio_tree root's console - with --serial, "
                         "else the config's)")
    ap.add_argument("--log-port", metavar="DEV", help="a second UART read into the log (the root's debug console)")
    ap.add_argument("--baud", type=int, default=None, help="serial baud (default %d: the root console)" % DEFAULT_BAUD)
    ap.add_argument("--bind", default=None, help="bind address (default 127.0.0.1; the deb's config: 0.0.0.0)")
    ap.add_argument("--data-dir", default=None, help="sessions, whitelist, profiles (default: the checkout)")
    ap.add_argument("--period", type=float, default=None, help="report period seconds (default 300; sim 15)")
    ap.add_argument("--sim-nodes", type=int, default=None, help="--sim: the nodes, the root one of them (2..200, default 30)")
    ap.add_argument("--sim-seed", type=int, default=None)
    ap.add_argument("--replay-rate", type=float, default=50.0, help="lines/s for plain-text replay")
    ap.add_argument("--replay-loop", action="store_true")
    ap.add_argument("--theme", choices=("light", "dark"), default=None,
                    help="initial UI theme (default dark); a choice made in the browser is remembered there")
    ap.add_argument("--no-record", action="store_true", help="do not write sessions/*.jsonl")
    ap.add_argument("--verbose", action="store_true")
    ap.add_argument("--add-user", metavar="NAME",
                    help="create or change a login (data_dir/users.json; [auth] mode = basic) and exit; the password "
                         "is asked for, or read from the first line of stdin when that is not a terminal")
    ap.add_argument("--role", choices=("viewer", "operator", "admin"), default=None,
                    help="--add-user: the role (default: admin for a new user, unchanged otherwise)")
    return ap


def add_user(name, role):
    """--add-user: one user into data_dir/users.json. -> exit status."""
    import getpass
    import sys
    from . import auth
    users = auth.Users()
    exists = users.get(name) is not None
    if sys.stdin.isatty():
        pw = getpass.getpass("password for %s: " % name)
        if getpass.getpass("again: ") != pw:
            print("the two passwords differ", file=sys.stderr)
            return 1
    else:
        pw = sys.stdin.readline().rstrip("\r\n")
    try:
        view, how = users.set(name, role or (None if exists else "admin"), pw)
    except auth.AuthError as e:
        print("%s: %s" % (e.code, e), file=sys.stderr)
        return 1
    except OSError as e:
        print("not saved: %s" % e, file=sys.stderr)
        return 1
    print("%s %s (%s) in %s" % (name, how, view["role"], users.path))
    return 0


def resolve(args, cfg):
    """Fill every option the command line left out from the config (and its defaults)."""
    if args.http is None:
        args.http = cfg.getint("server", "port", DEFAULT_HTTP_PORT)
    if args.bind is None:
        args.bind = cfg.get("server", "bind", "127.0.0.1")
    args.hosts = cfg.get("server", "hosts", "")
    if args.theme is None:
        args.theme = cfg.get("server", "theme", "dark")
        if args.theme not in ("light", "dark"):
            args.theme = "dark"
    args.verbose = args.verbose or cfg.getbool("server", "verbose")
    if args.baud is None:
        args.baud = cfg.getint("interface", "baud", DEFAULT_BAUD)
    if args.period is None:
        args.period = cfg.getfloat("canopy", "period", None)
    if args.sim_nodes is None:
        args.sim_nodes = cfg.getint("canopy", "sim_nodes", 30)
    args.record = not args.no_record and cfg.getbool("canopy", "record", True)
    if args.data_dir is None:
        args.data_dir = cfg.get("paths", "data_dir", None)
    args.static_dir = cfg.get("paths", "static_dir", None)
    return args


def main(argv=None, legacy=False):
    args = build_parser(legacy).parse_args(argv)
    cfg_path = args.config or (DEFAULT_CONFIG_PATH if os.path.isfile(DEFAULT_CONFIG_PATH) else None)
    cfg = Config(cfg_path)
    resolve(args, cfg)
    paths.configure(args.data_dir, args.static_dir)
    if args.add_user:
        return add_user(args.add_user, args.role)

    period = args.period if args.period is not None else (15.0 if args.sim else 300.0)
    canopy = Canopy(period=period, record=args.record)

    api = Api(canopy, {"interface": cfg.section("interface"), "root": cfg.section("root"), "app": cfg.section("app"),
                       "history": cfg.section("history"), "record": cfg.section("record"),
                       "auth": cfg.section("auth"), "audit": cfg.section("audit"),
                       "config_path": cfg.path if cfg.loaded else None, "sites": cfg.section("sites"),
                       "sim_nodes": args.sim_nodes})
    api.start_background()
    if args.sim:
        sim = AtSimSource(canopy, {"sim_nodes": args.sim_nodes, "period": period, "seed": args.sim_seed})
        canopy.set_source(sim, sim.source_info())
    elif args.replay:
        canopy.set_source(ReplaySource(canopy, args.replay, args.replay_rate, args.replay_loop),
                          {"type": "replay", "file": os.path.basename(args.replay), "connected": False, "detail": ""})
    else:
        adapter = args.adapter or ("cli" if args.serial else cfg.get("interface", "adapter", "none"))
        port = args.serial or cfg.get("interface", "port")
        if adapter == "sim":
            sim = AtSimSource(canopy, {"sim_nodes": args.sim_nodes, "period": period, "seed": args.sim_seed})
            canopy.set_source(sim, sim.source_info())
        elif adapter in ADAPTERS and (port or adapter == "at_spi"):
            code, res = api.connect({"adapter": adapter, "port": port, "baud": args.baud,
                                     "log_port": args.log_port or cfg.get("interface", "log_port")}, remember=False)
            if code != 200:
                print("interface %s %s: %s" % (adapter, port or "", res.get("error")), flush=True)
        elif adapter == "none":
            # neither the command line nor the config names one: the last connect made in the UI
            last = api.remembered_iface()
            if last:
                code, res = api.connect(dict(last), remember=False)
                print("interface %s %s: the last UI connect (%s)%s" % (
                    last.get("adapter"), last.get("port") or "", paths.IFACE_FILE,
                    "" if code == 200 else ": " + str(res.get("error"))), flush=True)

    httpd = ThreadingHTTPServer((args.bind, args.http), make_handler(canopy, args, api))
    httpd.daemon_threads = True
    print("Canopy: http://%s:%d/  (source: %s, data: %s%s, login: %s)" %
          (args.bind, args.http, canopy.source_info.get("type"), paths.DATA_DIR,
           ", config: %s" % cfg.path if cfg.loaded else "", api.auth.mode), flush=True)
    if api.auth.setup_needed():
        print("[auth] mode = basic and no user yet: open the UI to set the admin password, or "
              "python3 -m canopy --add-user admin", flush=True)
        print("[auth] the first admin from another host needs this one-time setup token: %s" % api.auth.setup_token(),
              flush=True)
    if canopy.session_path:
        print("recording session -> %s" % canopy.session_path, flush=True)
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        canopy.set_source(None, {"type": "none", "connected": False})
        httpd.server_close()
    return 0
