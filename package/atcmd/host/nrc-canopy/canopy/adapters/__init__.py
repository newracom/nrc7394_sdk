"""Interface adapters: how Canopy reaches the root (adapters/base.py has the contract).

    cli      a sample_wsio_tree root on its console UART (`wsioh` + `wsio tree|info|ping|cfg`, `canopy nctrl`; adapters/cli.py
             translates Canopy's AT dialect to them)
    at_uart  an ATCMD WSIO root on a UART (AT+WSIO*)
    at_spi   an ATCMD WSIO root on the Pi's HSPI, through wsio-console

sim (sources/atsim.py: the at_uart adapter over a simulated ATCMD root, in process) and replay are not in
ADAPTERS (no port); describe_source() reports them in the same shape.
"""
import importlib.util
import os

from .at_spi import AtSpiAdapter, find_console, spidev_present
from .at_uart import AtUartAdapter
from .base import CAP_KEYS, Adapter, NotSupported, Result
from .cli import CliAdapter
from ..compat import serial
from ..sources.replay import ReplaySource

ADAPTERS = {"cli": CliAdapter, "at_uart": AtUartAdapter, "at_spi": AtSpiAdapter}
VIRTUAL = ("sim", "replay")

__all__ = ["ADAPTERS", "Adapter", "NotSupported", "Result", "make_adapter", "describe_source", "interfaces",
           "CAP_KEYS"]


def make_adapter(name, canopy, cfg):
    cls = ADAPTERS.get(name)
    if cls is None:
        raise ValueError("unknown adapter %r (%s)" % (name, ", ".join(sorted(ADAPTERS))))
    return cls(canopy, cfg)


def _caps(d):
    out = {k: False for k in CAP_KEYS}
    out.update(d)
    return out


def describe_source(src):
    """(name, dialect, capabilities) of whatever Canopy reads from now."""
    if isinstance(src, Adapter):
        return src.name, src.dialect, src.capabilities()
    if isinstance(src, ReplaySource):
        return "replay", None, _caps({})
    return "none", None, _caps({})


def interfaces():
    """GET /api/interfaces: the adapters, the serial ports, the SPI devices."""
    ads = []
    for name in ("cli", "at_uart", "at_spi"):
        cls = ADAPTERS[name]
        a = {"name": name, "title": cls.title, "transport": cls.transport, "dialect": cls.dialect,
             "capabilities": _caps(cls.CAPS), "needs": ["port"] if name != "at_spi" else [],
             "gaps": dict(getattr(cls, "GAPS", None) or {})}
        if name == "at_spi":
            exe = find_console("wsio-console")
            a["console"] = exe
            a["available"] = bool(exe) and bool(spidev_present())
            a["needs"] = []
            a["options"] = ["console", "console_args", "fifo", "log", "log_port", "log_baud"]
        else:
            a["available"] = serial is not None
            a["options"] = ["baud", "log_port", "log_baud"]
        ads.append(a)
    from ..sources.atsim import AtSimSource
    ads.append({"name": "sim", "title": AtSimSource.title, "transport": AtSimSource.transport,
                "dialect": AtSimSource.dialect, "capabilities": _caps(AtSimSource.CAPS), "available": True, "needs": [],
                "options": ["sim_nodes", "period"]})
    ads.append({"name": "replay", "title": "Replay of a recorded session", "transport": "virtual", "dialect": None,
                "capabilities": _caps({}), "available": True, "needs": ["file"], "options": ["rate", "loop"]})
    ports = []
    if serial is not None:
        for p in serial.tools.list_ports.comports():
            ports.append({"device": p.device, "description": p.description, "hwid": p.hwid})
        ports.sort(key=lambda d: d["device"])
    spi = spidev_present()
    spidev_mod = importlib.util.find_spec("spidev") is not None     # optional (python3-spidev): only probed
    return {"adapters": ads, "serial_ports": ports, "pyserial": serial is not None,
            "spi": {"devices": spi, "present": bool(spi), "python_spidev": spidev_mod,
                    "console": find_console("wsio-console")},
            "platform": {"os": os.name}}
