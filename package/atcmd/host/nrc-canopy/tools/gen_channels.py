#!/usr/bin/env python3
"""Generate canopy/data/s1g_channels.json (Settings -> Root AP's channel list) from the firmware tree.

    python3 tools/gen_channels.py [--src <SDK source tree>] [-o canopy/data/s1g_channels.json]

The channels per country are the root's own: umac/umac_s1g_channel.c's CHANNEL_MAPPING_TABLE per country (the
standalone build: CONFIG_NEW_CHANNEL_CTX = n, the tables before its #else), the countries system/system_common.c
_country_codes[] (what AT+WCOUNTRY takes: sdk/apps/atcmd/wifi_api.h UMAC_COUNTRY_CODES 1), and the K2 rule of
sdk/apps/atcmd/wifi_api.c wifi_api_get_supported_channels() (two channels left out, two moved to 2 MHz). A deprecated
country (an empty table) is left out. --src defaults to the repo this directory sits in.
"""
import argparse
import datetime
import json
import os
import re
import subprocess
import sys

CH_C = "umac/umac_s1g_channel.c"
CC_C = "system/system_common.c"
API_C = "sdk/apps/atcmd/wifi_api.c"
BW = {"BW_1M": 1, "BW_2M": 2, "BW_4M": 4}
NAMES = {"US": "United States", "JP": "Japan", "K1": "Korea (USN1, 921-923 MHz, LBT)",
         "K2": "Korea (USN5, 925-931 MHz, MIC)", "EU": "Europe", "NZ": "New Zealand", "AU": "Australia",
         "TW": "Taiwan", "SG": "Singapore", "T2": "Taiwan (NCC band)"}
# table name suffix (nons1g_cc_ch_mapping_table_<x>) per COUNTRY_CODE_* index name, as nons1g_cc_ch_mapping_table[]
TABLE_RE = re.compile(r"CHANNEL_MAPPING_TABLE\s+nons1g_cc_ch_mapping_table_(\w+)\s*\[\]\s*=\s*\{(.*?)\n\};", re.S)
ROW_RE = re.compile(r"\{\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*(BW_\dM|0)\s*,\s*(\d+)\s*,"
                    r"\s*(\d+)\s*,\s*(-?\d+)\s*,\s*(-?\d+)\s*\}")
CC_RE = re.compile(r"\{\s*COUNTRY_CODE_(\w+)\s*,\s*\"(\w\w)\"\s*\}")
ORDER_RE = re.compile(r"nons1g_cc_ch_mapping_table\[COUNTRY_CODE_MAX\]\s*=\s*\{(.*?)\};", re.S)


def read(src, rel):
    with open(os.path.join(src, rel), "r", encoding="utf-8", errors="replace") as f:
        return f.read()


def git(src, *args):
    try:
        return subprocess.check_output(["git", "-C", src] + list(args), universal_newlines=True,
                                       stderr=subprocess.DEVNULL).strip()
    except (OSError, subprocess.CalledProcessError):
        return None


def strip_comments(s):
    s = re.sub(r"/\*.*?\*/", "", s, flags=re.S)
    return re.sub(r"//[^\n]*", "", s)


def tables(text):
    """The standalone build's tables (before `#else` of `#if !defined(INCLUDE_NEW_CHANNEL_CTX)`) -> {suffix: rows}."""
    head = text.split("#else", 1)[0]
    out = {}
    for m in TABLE_RE.finditer(head):
        rows = []
        for r in ROW_RE.finditer(strip_comments(m.group(2))):
            s1g, nons1g, _cca, idx, op, bw = int(r.group(1)), int(r.group(2)), r.group(3), int(r.group(4)), \
                int(r.group(5)), r.group(6)
            if not s1g:
                break
            rows.append({"s1g": s1g, "ch": idx, "op": op, "bw": BW[bw], "nons1g": nons1g_channel(nons1g)})
        out[m.group(1)] = rows
    return out


def nons1g_channel(f):
    """A row's non-S1G frequency (MHz) -> the non-S1G channel number a channel switch announces (AT+WSIO="CSA",<count>,
    <ch>; sdk/api/api_wifi.c nrc_wifi_softap_chan_switch_freq(): 5 GHz (f - 5000) / 5, 2.4 GHz (f - 2407) / 5), None
    for another frequency."""
    if f >= 5000:
        return (f - 5000) // 5
    if 2412 <= f < 2484:
        return (f - 2407) // 5
    return None


def k2_rule(rows):
    """wifi_api_get_supported_channels() for K2: 924.5 / 931.5 left out, 928.0 / 930.0 as 2 MHz 10 lower."""
    out = []
    for r in rows:
        if r["s1g"] in (9245, 9315):
            continue
        if r["s1g"] in (9280, 9300):
            # moved by the API, not by the table: its CSA channel is not the row's (none offered)
            r = dict(r, bw=2, s1g=r["s1g"] - 10, nons1g=None)
        out.append(r)
    return out


def build(src):
    ch_text = read(src, CH_C)
    tabs = tables(ch_text)
    order = [x.strip() for x in strip_comments(ORDER_RE.search(ch_text).group(1)).split(",") if x.strip()]
    order = [x.replace("nons1g_cc_ch_mapping_table_", "") for x in order]
    ccs = CC_RE.findall(strip_comments(read(src, CC_C).split("_country_codes[] = {", 1)[1].split("};", 1)[0]))
    countries = []
    for i, (idx_name, alpha2) in enumerate(ccs):
        if idx_name == "MAX" or i >= len(order):
            continue
        rows = tabs.get(order[i], [])
        if alpha2 == "K2":
            rows = k2_rule(rows)
        if not rows:
            continue                                   # deprecated: no channels
        chans, seen = [], set()
        for r in rows:
            freq = "%.1f@%d" % (r["s1g"] / 10.0, r["bw"])
            if freq in seen:
                continue
            seen.add(freq)
            c = {"ch": r["ch"], "mhz": r["s1g"] / 10.0, "bw": r["bw"], "op": r["op"], "freq": freq}
            if r.get("nons1g"):
                c["csa"] = r["nons1g"]                 # AT+WSIO="CSA",<count>,<csa>: the switch to this channel
            if r["op"] in (35, 36) and alpha2 == "US":
                c["ext"] = True                        # the US extended channels (op class 35 / 36)
            chans.append(c)
        chans.sort(key=lambda c: (c["bw"], c["mhz"]))
        countries.append({"cc": alpha2, "name": NAMES.get(alpha2, alpha2), "table": order[i], "channels": chans})
    return countries


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--src", default=os.path.normpath(os.path.join(here, "..", "..", "..", "..", "..", "..")),
                    help="SDK source tree (default: the repo this directory is in)")
    ap.add_argument("-o", "--out", default=os.path.join(here, "..", "canopy", "data", "s1g_channels.json"))
    a = ap.parse_args()
    src = os.path.abspath(os.path.expanduser(a.src))
    countries = build(src)
    if not countries:
        print("no channel table found under %s" % src, file=sys.stderr)
        return 1
    doc = {"version": 1, "generated": datetime.date.today().isoformat(),
           "source": {"repo": os.path.basename(src), "branch": git(src, "rev-parse", "--abbrev-ref", "HEAD"),
                      "commit": git(src, "rev-parse", "--short", "HEAD"), "files": [CH_C, CC_C, API_C],
                      "generator": "tools/gen_channels.py"},
           "aliases": {"KR": "K2"}, "countries": countries}
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        json.dump(doc, f, ensure_ascii=False, indent=1)
        f.write("\n")
    print("%d countries, %d channels -> %s" % (len(countries), sum(len(c["channels"]) for c in countries),
                                              os.path.relpath(a.out)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
