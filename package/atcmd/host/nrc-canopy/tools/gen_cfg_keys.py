#!/usr/bin/env python3
"""Generate canopy/data/wsio_cfg_keys.json from the firmware tree.

    python3 tools/gen_cfg_keys.py --src <SDK source tree> [-o canopy/data/wsio_cfg_keys.json]

The keys, their ids, types, ranges, live flags and scopes come from the one key table behind `wsio cfg`, AT+WSIOCFG
and a node's CTRL CFG (sdk/api/wsio/api_wsio_tree_cfg.c s_keys[], the limits from sdk/api/api_wsio_tree.h /
api_wsio.h / api_smart_conn.h); defaults and the English line from docs/wsio.md "Settings". What the firmware does
not say - group, the Korean line, enum labels, units - is the table below (its scope column is checked against the
firmware's: a difference is a warning, the firmware's wins); a key the firmware adds later gets group "tree" and a
warning, until it is added here. Keys that are not WSIOCFG ones (fast connect over AT, the console's own) are
EXTRA_KEYS.

The id is the key's number for good (NVS "wcfg<id>", CTRL CFG op 0x1b's item id). Two more tables of the node's
CTRL CFG are copied from sample_wsio_tree by hand and written next to the keys - keep them in sync with it:
REMOTE_RO (multi_role_ctrl.c s_cfg_ro[]: the keys a remote SET does not write, result 5 RO) and STATUS_IDS
(multi_role_wsio_app.h MR_CFG_ST_*: GET-only values of the node's start; MR_CFG_NV_*: the node's own saved
settings outside the key table, GET and SET - "nv": the value -1 none saved / erase it, the build's). Each key gets "remote_ro" true / false; a
REMOTE_RO name the key table does not have is a warning.
"""
import argparse
import datetime
import json
import os
import re
import sys

CFG_C = "sdk/api/wsio/api_wsio_tree_cfg.c"
# the limits: the tree settings' (api_wsio_tree.h) and the L2 transport's they use (api_wsio.h)
API_H = ("sdk/api/api_wsio_tree.h", "sdk/api/api_wsio.h", "sdk/api/api_smart_conn.h")
DOC = "docs/wsio.md"
SCOPES = {"S_ROOT": "root", "S_NODE": "node", "S_BOTH": "both"}
# sample_wsio_tree's CTRL CFG (docs/sample_smart_conn_l2.md "CFG, op 0x1b"), by hand - keep in sync:
# multi_role_ctrl.c s_cfg_ro[] (a remote SET answers 5 RO; the node's console still writes them)
REMOTE_RO = ("oui", "acked_uplink", "disc_mode", "bi_ofs_min_tu", "bi_ofs_max_tu")
# multi_role_ctrl.c s_cfg_unicast[] (a broadcast SET does not write them: one node at a time, each answering)
REMOTE_UNICAST = ("tree_lost_s", "sig_min", "sig_margin")
# the lowest value a remote SET writes (multi_role_ctrl.c CFG_KEY_BEACON_LOSS: 0, detection off, is not written)
REMOTE_MIN = {"beacon_loss_min_ms": 1}
# multi_role_wsio_app.h MR_CFG_ST_* (GET only; result 7 NA: no value now): id -> (name, unit, en, ko)
STATUS_IDS = [
    [0x80, "bmt", "beacons", "uplink beacon-loss detection, beacons, as this start set it (0: off)",
     "업링크 비콘 손실 감지(비콘 개수, 이번 시작 기준; 0=꺼짐)"],
    [0x81, "parent_bi", "TU", "the parent's beacon interval (not connected: none)",
     "부모의 비콘 간격 (연결 안 됨: 없음)"],
    [0x82, "relay_bi", "TU", "own relay SoftAP's beacon interval (a leaf: none)",
     "자기 relay SoftAP의 비콘 간격 (leaf: 없음)"],
    [0x83, "bcn_max_ms", "ms", "the longest beacon gap the node sizes its waits from",
     "노드가 대기 시간을 정하는 가장 긴 비콘 간격"],
    [0x84, "bi_ofs_max", "TU", "the relay beacon offset span", "relay 비콘 오프셋 범위"],
    [0x85, "fast_connect", None, "fast connect on the joins (0 / 1)", "연결 시 fast connect (0/1)"],
    [0x86, "bss_max_idle", "s", "own relay SoftAP's BSS max idle as this start set it (a leaf: none)",
     "자기 relay SoftAP의 BSS max idle, 이번 시작 기준 (leaf: 없음)"],
    [0x87, "parent_idle", "1000 TU", "the BSS max idle the parent gave (none heard, not connected: none)",
     "부모가 준 BSS max idle (1000 TU 단위; 받지 못함·연결 안 됨: 없음)"],
    [0x88, "parent_bcn_ms", "ms", "since the parent's last beacon with the tree's IE (none since this association: none)",
     "부모 비콘(트리 IE)을 마지막으로 들은 뒤 경과 시간 (이번 연결 뒤 없음: 없음)"],
    # MR_CFG_NV_*: GET the saved one (result NEXT; -1 none saved: the build's), SET saves it for the next boot (NEXT),
    # -1 erases it (wsio_node.c s_nv[]: fast connect 0..1, max_num_sta 1..MAX_STA, 255 at most)
    [0x89, "nv_fast_connect", None, "fast connect saved for the next boot (-1: none saved, the build's); st.fast_connect "
     "is this boot's", "다음 부팅의 fast connect 저장값 (-1: 저장 없음, 빌드 값); 이번 부팅 값은 st.fast_connect",
     {"nv": True, "range": [0, 1], "remote_unicast": True}],
    [0x8a, "nv_max_num_sta", None, "the relay SoftAP's children at most, saved for the next boot (-1: none saved, the "
     "build's); read only remotely", "relay SoftAP 최대 자식 수, 다음 부팅의 저장값 (-1: 저장 없음, 빌드 값); 원격으로는 읽기만",
     {"nv": True, "range": [1, 255], "remote_ro": True}],
]

BUILTIN = {"UINT8_MAX": 255, "UINT16_MAX": 65535, "INT8_MAX": 127, "INT16_MAX": 32767, "INT32_MAX": 2147483647,
           "UINT32_MAX": 4294967295}
TYPES = {"K_U8": "u8", "K_U16": "u16", "K_U32": "u32", "K_I8": "i8", "K_BOOL": "bool", "K_OUI": "oui"}

# key: (scope, group, unit, desc_ko[, enum])
CURATED = {
    "tree_lost_s": ("node", "sc", "s", "업링크 노드가 트리를 잃었다고 판단하는 시간, 0=끔 (Smart Connection tree lost)"),
    "report_spread_ms": ("node", "tree", "ms", "보고 분산: 노드가 보고 요청 뒤 0..이 값 사이 임의 지연으로 응답"),
    "heartbeat_s": ("both", "tree", "s", "poll 모드 노드의 heartbeat 보고 주기, root 노드 표 aging의 하한"),
    "report_period_s": ("node", "tree", "s", "노드 주기 보고(LINKSTAT) 주기"),
    "acked_uplink": ("both", "tree", None, "ACK 업링크(envelope): root가 probe에 ACK하면 협상으로 켜짐"),
    "relay_beacon_interval_tu": ("node", "network", "TU", "relay SoftAP 비콘 간격, 0=트리 비콘 간격"),
    "bi_ofs_min_tu": ("both", "network", "TU", "relay 비콘 stretch 하한"),
    "bi_ofs_max_tu": ("both", "network", "TU", "relay 비콘 stretch 상한 (65535=BI-1, 0=없음), 모든 노드 동일해야 함"),
    "bss_max_idle_root_s": ("root", "network", "s",
                            "샘플 root SoftAP의 BSS max idle, 0=만료 없음 (ATCMD root는 AT+WBSSMAXIDLE)"),
    "bss_max_idle_relay_s": ("node", "network", "s", "relay SoftAP의 BSS max idle"),
    "keep_alive_max_s": ("node", "network", "s", "업링크 keep-alive 최대 간격, 0=BSS max idle 기준"),
    "beacon_loss_min_ms": ("node", "network", "ms", "업링크 비콘 손실 판정 최소 시간, 0=감지 끔 (다음 시작부터; ATCMD root는 업링크 없음)"),
    "presp_always": ("root", "network", None, "root SoftAP가 모든 probe에 응답 (ALWAYS, 20/s, SSID 필터)"),
    "active_dwell_ms": ("node", "network", "ms", "4 MHz active scan dwell, 0=UMAC 기본값"),
    "disc_mode": ("node", "network", None, "노드 탐색 방식 (NVS wsio_disc가 우선)",
                  [[0, "none"], [1, "passive"], [2, "active"], [3, "active_dyn"]]),
    "rp": ("node", "sc", None, "Rescue Probe (NVS sc_rp가 우선)"),
    "detached_fast": ("node", "sc", None, "Smart Connection detached fast"),
    "uplink_pending": ("node", "sc", None, "Smart Connection uplink pending 광고"),
    "dac_adapt": ("both", "network", None, "SoftAP auth control 적응; 켜면 연결 중 roam이 부모의 지연을 기다림"),
    "rbc": ("both", "tree", None, "reliable broadcast 기본 상태 (level slot 세션 밖)"),
    "lslot_w_ms": ("node", "tree", "ms", "level slot 창 W (0=50, 최대 500): relay가 forward를 늦추는 창"),
    "lslot_fanout": ("node", "tree", None,
                     "relay의 forward fan-out: n개 이하 스테이션은 유니캐스트 복사, 초과는 그룹 프레임 "
                     "(-1 설정값, 127 항상 복사)"),
    "oui": ("both", "network", None, "트리 OUI (00:00:00=기본 12:34:56), 모든 노드 동일해야 함"),
    "sig_min": ("node", "sc", "dBm", "Smart Connection sig_min: 부모 후보의 최소 신호"),
    "sig_margin": ("node", "sc", "dB", "sig_margin: 부모 변경 히스테리시스"),
    "sig_dead": ("node", "sc", "dB", "sig_min dead-band, -1=기본값"),
    "roam_conn_timeout_ms": ("node", "sc", "ms", "roam 연결 타임아웃, 0=시작 파라미터 (보안 방식별)"),
    "sae_auth_timeout_s": ("node", "sc", "s", "STA SAE 인증 타임아웃, 0=빌드 기본 8초"),
    "roam_dac_skip": ("node", "sc", None, "연결 중 roam이 auth control 지연을 건너뜀 (노드는 !dac_adapt로 설정)"),
    "parent_select": ("node", "sc", None, "부모 선택 방식 (샘플은 시작 시 1)", [[0, "tiers"], [1, "path score"]]),
    "acked_dead_n": ("node", "tree", None, "acked uplink: root가 ACK하지 않은 acked 프레임 n개 후 uplink dead, 0=안 함"),
    "sc_scan_interval_s": ("node", "sc", "s", "Smart Connection 스캔 주기 하한 (listen이 sc_listen_duty_pct 이내가 되도록 늘어남)"),
    "sc_scan_duration_s": ("node", "sc", "s", "Smart Connection listen 창 하한 (최장 부모 비콘 주기 x2 + 0.5초까지 늘어남)"),
    "sc_listen_duty_pct": ("node", "sc", "%", "스캔 주기 중 listen이 차지하는 최대 비율"),
    "nbr_n": ("node", "sc", None, "노드가 보고하는 이웃(마지막 listen의 가장 강한 부모 후보) 개수, 0=안 보냄"),
    "bcn_mcs_root": ("root", "network", None, "root SoftAP 비콘 MCS (1 MHz primary), 0..7 또는 10 (8·9 거부); "
                     "root 시작마다 적용, 실행 중 변경은 즉시",
                     [[0, "MCS 0"], [1, "MCS 1"], [2, "MCS 2"], [3, "MCS 3"], [4, "MCS 4"], [5, "MCS 5"], [6, "MCS 6"],
                      [7, "MCS 7"], [10, "MCS 10"]]),
    "fc_reap_root_s": ("root", "fc", "s", "fast connect 복원 뒤 소식 없는 스테이션을 지우는 시간: 0 끔, 1..65534초, "
                       "65535 빌드 값(기본 240초); 바로 적용"),
}
# values with a meaning of their own, shown by name (the key's range still holds them)
SPECIAL = {"fc_reap_root_s": [[0, "off"], [65535, "build default (240 s)"]]}

EXTRA_KEYS = [
    # default 1 is Canopy's (as wsio-console -r); the firmware's is 0: Canopy's Start makes
    # the root's this one
    {"key": "fast_connect", "type": "u8", "range": [0, 2], "default": 1, "live": True, "scope": "root",
     "group": "fc", "unit": None, "source": "at", "dialects": ["at"],
     "enum": [[0, "off (records erased)"], [1, "on"], [2, "erase the records"]],
     "read": {"at": {"cmd": "AT+WFASTCONN?", "re": r"^\+WFASTCONN:(\d+)"}},
     "write": {"at": "AT+WFASTCONN={value}"},
     "saved": True,
     "desc_ko": "fast connect: SoftAP와 스테이션을 flash에 보관해 리셋 후 재결합 없이 복원 (0 끔+기록 삭제, 1 켬, "
                "2 기록 삭제); NVS에 저장됨. 펌웨어 기본은 꺼짐, Canopy가 관리하는 root는 "
                "이 설정을 끄지 않는 한 켜짐 (Start / Restart 때 SoftAP 전에 맞춤)",
     "desc_en": "Fast connect: the SoftAP and its stations kept in flash, back without a join after a reset "
                "(0 off and records erased, 1 on, 2 erase the records); saved (NVS "
                "fast_connect). The firmware default is off; a Canopy-managed root has it on "
                "unless this setting is turned off (set before the SoftAP at each Start / "
                "Restart)"},
    {"key": "period", "type": "u32", "range": [1, 86400], "default": 300, "live": True, "scope": "console",
     "group": "canopy", "unit": "s", "source": "console", "dialects": [],
     "desc_ko": "Console이 쓰는 노드 보고 주기: online/stale/disconnected 판정 기준 (노드 설정이 아님)",
     "desc_en": "The report period the console assumes for online / stale / disconnected (not a node setting)"},
]


def read(src, rel):
    with open(os.path.join(src, rel), "r", encoding="utf-8", errors="replace") as f:
        return f.read()


def defines(text):
    out = {}
    for m in re.finditer(r"^#define\s+(\w+)\s+\(?\s*(-?(?:0x[0-9A-Fa-f]+|\d+))\s*\)?", text, re.M):
        out[m.group(1)] = int(m.group(2), 0)
    return out


def num(tok, consts):
    tok = tok.strip().strip("()").strip()
    if re.match(r"^-?(0x[0-9A-Fa-f]+|\d+)$", tok):
        return int(tok, 0)
    if tok in BUILTIN:
        return BUILTIN[tok]
    if tok in consts:
        return consts[tok]
    raise ValueError("unknown constant %s" % tok)


def parse_keys(cfg_c, consts):
    body = cfg_c[cfg_c.index("s_keys[] = {"):]
    body = body[:body.index("\n};")]
    keys = []
    # { id, "name", "help", KT|KS(field), flags, scope, min, max }: the help has no '"' and no ','
    for m in re.finditer(r'\{\s*(\d+),\s*"(\w+)",\s*"[^"]*",\s*(KT|KS)\((\w+)\),\s*([\w\s|()]+?),\s*(\w+),'
                         r'\s*([^,]+?),\s*([^}]+?)\s*\}', body, re.S):
        flags = [f.strip() for f in m.group(5).split("|")]
        typ = [TYPES[f] for f in flags if f in TYPES][0]
        k = {"id": int(m.group(1)), "key": m.group(2), "type": typ, "live": "K_LIVE" in flags,
             "sc": m.group(3) == "KS", "fw_scope": SCOPES.get(m.group(6))}
        if typ != "oui":
            lo, hi = num(m.group(7), consts), num(m.group(8), consts)
            k["range"] = [lo, hi]
        else:
            k["range"] = None
        keys.append(k)
    return keys


def parse_doc(doc):
    sec = doc[doc.index("\n## Settings\n"):]
    sec = sec[:sec.index("\n## Build knobs")]
    rows = {}
    # | key | default | scope | NVS | when | what (setter) | knob of before |, a '|' in a cell escaped
    for line in sec.split("\n"):
        m = re.match(r"^\| `(\w+)` \|", line)
        if not m:
            continue
        cells = [c.strip().replace("\\|", "|") for c in re.split(r"(?<!\\)\|", line)[1:-1]]
        if len(cells) < 6:
            continue
        what = re.sub(r"\s*\(`[^`]*\(\)`\)", "", cells[5]).replace("`", "").strip()
        rows[m.group(1)] = {"default": cells[1], "when": cells[4], "what": what}
    return rows


def parse_default(text, typ):
    text = text.replace("`", "")
    if typ == "oui":
        m = re.match(r"^([0-9a-fA-F]{2}:[0-9a-fA-F]{2}:[0-9a-fA-F]{2})", text)
        return m.group(1).lower() if m else "00:00:00"
    m = re.match(r"^(-?\d+)", text)
    if not m:
        return None
    v = int(m.group(1))
    return bool(v) if typ == "bool" else v


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--src", required=True, help="SDK source tree")
    ap.add_argument("-o", "--out", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "canopy",
                                                         "data", "wsio_cfg_keys.json"))
    a = ap.parse_args()
    src = os.path.abspath(os.path.expanduser(a.src))
    consts = {}
    for h in API_H:
        consts.update(defines(read(src, h)))
    keys = parse_keys(read(src, CFG_C), consts)
    doc = parse_doc(read(src, DOC))
    out = []
    warn = []
    for k in keys:
        name = k["key"]
        cur = CURATED.get(name)
        if cur is None:
            warn.append("%s: not curated (group/desc_ko defaulted)" % name)
            cur = (k["fw_scope"] or "both", "tree", None, "")
        scope = k["fw_scope"] or cur[0]
        if scope != cur[0]:
            warn.append("%s: scope %s in the firmware, %s here (the firmware's taken)" % (name, scope, cur[0]))
        d = doc.get(name, {})
        if not d:
            warn.append("%s: not in %s Settings" % (name, DOC))
        rec = {"key": name, "id": k["id"], "type": k["type"], "range": k["range"],
               "default": parse_default(d.get("default", ""), k["type"]), "live": k["live"],
               "applies": "live" if k["live"] else "next start", "when": d.get("when"),
               "scope": scope, "group": cur[1], "unit": cur[2], "source": "wsio_cfg", "dialects": ["cli", "at"],
               "sc": k["sc"], "saved": False, "remote_ro": name in REMOTE_RO, "desc_ko": cur[3],
               "desc_en": d.get("what", "")}
        if name in REMOTE_UNICAST:
            rec["remote_unicast"] = True
        if name in REMOTE_MIN:
            rec["remote_min"] = REMOTE_MIN[name]
        if len(cur) > 4:
            rec["enum"] = cur[4]
        if name in SPECIAL:
            rec["special"] = SPECIAL[name]
        out.append(rec)
    for e in EXTRA_KEYS:
        rec = dict(e)
        rec.setdefault("applies", "live")
        out.append(rec)
    meta = {
        "version": 1,
        "generated": datetime.date.today().isoformat(),
        "source": {"repo": "generated from the SDK sources (%s)" % CFG_C, "files": [CFG_C, *API_H, DOC],
                   "generator": "tools/gen_cfg_keys.py"},
        "commands": {"cli": {"read": "wsio cfg", "write": "wsio cfg {key} {value}"},
                     "at": {"read": "AT+WSIOCFG?", "write": "AT+WSIOCFG=\"{key}\",{value}"}},
        "groups": {"network": "링크/SoftAP/탐색", "sc": "Smart Connection", "fc": "Fast connect",
                   "tree": "트리 보고/브로드캐스트", "canopy": "Console 자체 설정"},
        "keys": out,
        # the node's CTRL CFG (op 0x1b): GET-only status ids, by hand from multi_role_wsio_app.h (above)
        "status_ids": [dict({"id": s[0], "name": s[1], "unit": s[2], "desc_en": s[3], "desc_ko": s[4]},
                            **(s[5] if len(s) > 5 else {})) for s in STATUS_IDS],
    }
    names = {k["key"] for k in keys}
    for r in REMOTE_RO + REMOTE_UNICAST + tuple(REMOTE_MIN):
        if r not in names:
            warn.append("REMOTE_RO / REMOTE_UNICAST / REMOTE_MIN %s: no such key in %s" % (r, CFG_C))
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        json.dump(meta, f, ensure_ascii=False, indent=1)
        f.write("\n")
    n_cfg = sum(1 for r in out if r["source"] == "wsio_cfg")
    print("%d keys (%d WSIOCFG + %d extra) -> %s" % (len(out), n_cfg, len(out) - n_cfg, os.path.relpath(a.out)))
    for w in warn:
        print("warning: " + w, file=sys.stderr)


if __name__ == "__main__":
    main()
