#!/usr/bin/env python3
"""Canopy Console -- monitor a Wi-Fi HaLow relay tree from the root AP's UART.

Compatibility entry point: the code lives in the canopy/ package (python3 -m canopy).

    python canopy_server.py --sim                      # demo without hardware
    python canopy_server.py --port COM12               # live root AP (console 115200)
    python canopy_server.py --replay sessions/x.jsonl  # replay a recording
"""
import sys

from canopy.main import main

if __name__ == "__main__":
    sys.exit(main(legacy=True))
