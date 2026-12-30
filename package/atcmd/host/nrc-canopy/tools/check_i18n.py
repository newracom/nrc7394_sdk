#!/usr/bin/env python3
"""Check static/i18n/{ko,en}.json against the keys the UI uses.

Static keys: every 'area.name' string literal in static/js/*.js (t('x.y'), tOr('x.y', ..), t(c ? 'a.b' : 'a.c'), a
key in a table handed to t() later) and the data-i18n* attributes in static/index.html (data-i18n, -title,
-placeholder, -aria, -tip). A literal followed by "+" is the prefix of a dynamic key: those (a prefix + a value the
JS or the server supplies) are listed in DYNAMIC below, each with where it is built, and must match what the JS builds.
The cfgkey.* keys come from canopy/data/wsio_cfg_keys.json (settings.js / planner.js: 'cfgkey.' + key).
Exit status 1 when a key is missing from either file, the two files differ, a key is used by nothing, or a DYNAMIC
prefix is built nowhere any more. tools/test_i18n_keys.py runs the same checks in the unit suite.
"""
import json
import os
import re
import sys

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
STATIC = os.path.join(TOP, "static")

# prefix -> the values the JS adds to it ("@" in a prefix: the value goes there). Each is built in static/js/<file>
# (function): a prefix built nowhere any more fails the check, and a key of a family the list does not name is unused.
DYNAMIC = {
    # map.js stLabel, targets.js targetPicker: a node's status
    "status.": ["online", "stale", "disconnected", "unseen", "unreported", "placeholder"],
    # iface.js renderCards / renderStatus / connect, main.js renderNav: the adapter names
    "iface.": ["cli", "at_uart", "at_spi", "sim", "replay", "none"],
    # iface.js renderCards: an adapter card's subtitle ('iface.' + name + '_sub')
    "iface.@_sub": ["cli", "at_uart", "at_spi"],
    # main.js renderNav: the connection chip
    "iface.short.": ["cli", "at_uart", "at_spi", "sim", "replay"],
    # log.js showHelp: HELP's commands
    "log.h.": ["wsio", "tree", "node", "cfg", "softap", "idle", "maxsta", "mcs", "txpower", "tree_cli", "cfg_cli",
               "node_cli", "rbc", "acked"],
    # send.js loadActions: a reboot kind
    "send.rk.": ["reboot", "clean", "clean_noreboot"],
    # nodecfg.js renderNodeCfgPane / renderJob: a node setting job's action
    "nc.a.": ["mcs", "report", "cfg"],
    # nodecfg.js keyField / loadKeys: the tree settings editor (its groups, the warnings of a 0 value)
    "nc.cfg_grp.": ["keep", "roam", "nv"],
    "nc.cfg_grp_help.": ["keep", "roam", "nv"],
    # nodecfg.js keyField: the node's own saved settings (status ids with "nv", 0x89 / 0x8a)
    "ncfg.nvk.": ["nv_fast_connect", "nv_max_num_sta"],
    "nc.cfg_warn.": ["beacon_loss_min_ms", "acked_dead_n"],
    # nodeset.js renderNodeSettings / cfgValText / cfgResText, send.js rowDetail: a node's tree settings block, a
    # CTRL CFG item's result (canopy/protocol.py APP_CFG_RES; "missing": control.py, an item the answer lacked)
    "ncfg.row.": ["bl", "bmt", "bcn_gap", "bss_idle", "bss_idle_cfg", "bi_parent", "bi_own", "bi_own_cfg", "sig_min",
                  "sig_margin", "sig_dead", "parent_select", "acked_dead_n", "keep_alive", "tree_lost", "fast_connect",
                  "parent_idle", "parent_bcn", "fc_saved", "maxsta_saved"],
    "ncfg.res.": ["next", "range", "key", "nvs", "ro", "nomem", "na", "missing"],
    "ncfg.res_tip.": ["next", "range", "key", "nvs", "ro", "nomem", "na", "missing"],
    "ncfg.ps.": ["0", "1"],
    # iface.js renderRoot, main.js renderNav: the root's state (server: canopy/rootctl.py)
    "root.st_": ["running", "stopped", "fail", "unknown"],
    # rootctl.js modeLabel: a stop / restart mode
    "root.stop_": ["softap_only", "deauth_all"],
    "root.restart_": ["softap", "reset"],
    # rootctl.js rootAction: the confirm text, and (text) the button of each root action
    "root.confirm_": ["start", "stop", "restart"],
    "root.": ["start", "stop", "restart"],
    # main.js route / boot, mobile.js title, palette.js viewItems: a view's name
    "nav.": ["map", "nodes", "iface", "settings", "control", "fw", "calc", "events", "replay", "log", "sites"],
    # sites.js card: where a site came from
    "site.from.": ["local", "config", "ui"],
    # fw.js otaChips: the OTA fit chips (server: canopy/fwlib.py OTA_LIMITS)
    "fw.ota_": ["wsio"],
    # chain.js renderJob / act: a node FOTA job's step (server: canopy/fota_job.py STEPS)
    "chain.step.": ["targets", "prepare", "bcast", "repair", "apply", "restore", "census"],
    # chain.js / send.js / nodecfg.js renderJob, events.js evText, sites.js card: a job's state
    "chain.state.": ["idle", "running", "done", "failed", "aborted"],
    # send.js actLabel / actHelp: the send actions (server: canopy/control.py ACTIONS)
    "send.a.": ["ping", "reboot", "clean", "clean_noreboot", "mcs", "light_on", "light_off", "raw", "report", "cfg"],
    "send.ah.": ["ping", "reboot", "clean", "clean_noreboot", "mcs", "light_on", "light_off", "raw", "report", "cfg"],
    # map.js renderNode, nodecfg.js renderNodeCfgPane / what: a report mode
    "send.rpt_mode.": ["poll", "periodic", "query"],
    # send.js rptText: a report send's answer
    "send.rpt_short.": ["poll", "periodic"],
    # send.js preview / renderJob: unicast or broadcast
    "send.mode.": ["unicast", "broadcast"],
    # settings.js keyTip: a setting's help and its scope
    "cfg.h.": ["heartbeat_s", "acked_uplink", "bi_ofs_min_tu", "bi_ofs_max_tu", "bss_max_idle_root_s", "presp_always",
               "dac_adapt", "oui", "rbc", "lslot_w_ms", "lslot_fanout", "nbr_n", "fast_connect", "period",
               "bcn_mcs_root", "fc_reap_root_s"],
    # settings.js fmtVal / keyTip: a key's values with a meaning of their own (wsio_cfg_keys.json "special")
    "cfg.special.": ["fc_reap_root_s.0", "fc_reap_root_s.65535"],
    "cfg.scope.": ["root", "node", "both", "console"],
    # send.js / nodecfg.js renderJob, map.js readInfo / rebootSdk, mcs.js setNodeMcs, diag.js renderPing: a row's status
    "send.st.": ["ok", "no_ack", "verifying", "refused", "send_failed", "queued", "sent", "pending", "skipped",
                 "bcast", "bcast_partial", "bcast_unknown"],
    # send.js renderJob: a broadcast's result (the job's broadcast.result, control.py _run_bc)
    "send.bc.": ["sent", "partial", "unknown", "failed"],
    # main.js setCtab, settings.js renderOther (where): a Control tab (main.js CTABS)
    "ctab.": ["chain", "send", "canopy", "poll"],
    # events.js evText, map.js renderNode: a join reason (map.js JOIN_REASON_KEYS)
    "join.": ["unknown", "boot", "beacon_loss", "deauth", "roam"],
    # map.js renderNode: L('<name>'), a node detail row's label
    "field.": ["status", "hop", "path", "parent", "chan", "kids", "roam", "roams_1h", "uptime", "heap", "version",
               "group", "first_seen", "last_seen", "in_tree", "root_heard", "frames", "seq_missed", "last_ack", "mcs",
               "boots", "root_link"],
    # settings.js groupLabel (ENTRIES), intro, nodeTabs
    "cfg.group.": ["root", "nodecfg", "alerts", "data", "admin", "advanced"],
    "cfg.intro.": ["data"],
    "cfg.node.": ["values", "names", "relaymac"],
    # settings.js renderDataPane / retentionHtml / wireRetention: the data folders and their retention settings
    "data.dir.": ["sessions", "history", "audit", "snapshots", "fw", "floorplan"],
    "data.ret.": ["record.keep_days", "record.max_mb", "record.min_free_mb", "history.days", "history.max_mb",
                  "audit.keep_months", "audit.max_mb"],
    "data.unit.": ["d", "mo", "MB"],
    # auth.js renderUserChip / userMenu / roleSel: a role; initAuth / lock: the role a button needs (data-need)
    "auth.role.": ["viewer", "operator", "admin"],
    "auth.need_": ["operator", "admin"],
    # backup.js renderPlan / restore: an item's state, an item, a note on the auto backup (server: canopy/backup.py)
    "bk.st.": ["new", "differs", "same", "read_only"],
    "bk.note.": ["images", "too_large", "skipped"],
    "bk.i.": ["labels", "profiles", "alerts", "floorplans", "snapshots", "users", "sites", "whitelist", "root_conf",
             "ap_rule", "config"],
    # map.js canopyText: where a node's Canopy flag came from
    "canopy.from_": ["fw", "override", "report"],
    # events.js render / renderSev / notify, alerts.js render / editRule: a severity
    "evc.sev.": ["info", "warning", "error", "critical"],
    # events.js render, history.js recText, replay.js feedText, diag.js paint: an event kind (canopy/evcenter.py)
    "evc.k.": ["join", "left", "gone", "quiet", "back", "alert", "roam", "reboot", "fota", "root_up", "root_down", "link_up",
               "link_down", "rule", "storage", "root_settings", "ping", "root_auto", "root_wsio"],
    # rootap.js show / inputHtml / cfgOp, events.js evText: the Root AP fields' values, the flash operations
    "root.ap.bcmc.": ["0", "1"],
    "root.ap.presp.": ["legacy", "always", "prob", "directed"],
    "root.ap.nvs.": ["save", "load", "reset"],
    "root.ap.nvs_tip.": ["save", "load", "reset"],
    # nodeset.js diagHtml: the field diagnostics' buttons
    "nstat.read.": ["stat", "scinfo"],
    "nstat.read_tip.": ["stat", "scinfo"],
    # send.js rowDetail: the root's TX_RESULT of a row's frame (adapters/wsio_app.py TX_STATUSES)
    "send.tx.": ["acked", "no_ack", "unconfirmed", "dropped"],
    # rootap.js last: the last auto start's result (canopy/rootauto.py)
    "root.ap.auto_r.": ["started", "failed", "no_settings", "off", "stopped", "unknown", "deferred"],
    # events.js evText (root_auto): the same as an event's text
    "evc.t.root_auto_": ["started", "failed", "failed_last", "no_settings", "off", "stopped", "unknown"],
    # alerts.js typeLabel / tipType / paramFields, events.js evText (rule): an alert rule's type and parameters
    "alert.type.": ["node_gone", "online_below", "root_down", "fota_failed", "reboot_burst", "rssi_below"],
    "alert.th.": ["node_gone", "online_below", "root_down", "fota_failed", "reboot_burst", "rssi_below"],
    "alert.d.": ["node_gone", "online_below", "root_down", "fota_failed", "reboot_burst", "rssi_below"],
    "alert.param.": ["minutes", "count", "dbm"],
    # history.js stText: a link history state
    "hist.st.": ["online", "stale", "gone", "left", "unreported"],
    # diff.js initDiff / sideHtml / marks / paint, treeview.js mk: the snapshot diff
    "diff.k_": ["now", "ago", "t", "snap"],
    "diff.kind.": ["added", "removed", "parent", "hop", "status", "rssi"],
    "diff.mark.": ["add", "gone", "parent", "hop", "status", "rssi"],
    # planner.js: renderInputs (plan.g.), scCard / scDetail (sc, scd, m, scc), notes (scc, note), stepName (st),
    # sub (sd), inputRow / lbl / setName / compute (in), help (inh), card (c), fotaRow (slots), render (why)
    "plan.g.": ["tree", "recovery", "scenario", "root", "node", "fota"],
    "plan.sc.": ["join", "power", "root", "relay", "lost"],
    "plan.scd.": ["join", "power", "root", "relay", "lost"],
    "plan.st.": ["root_boot", "find", "dac_wait", "sae", "report", "route_refresh", "fc_hops", "root_off", "link_check",
                 "beacon_loss", "rejoin_hops", "relay_off", "relay_boot", "relay_sae", "relay_rejoin", "child_hops",
                 "tree_lost_wait", "round_wait", "sae_one"],
    "plan.sd.": ["root_boot", "find", "dac_wait", "sae", "report", "route_refresh", "fc_hops", "root_off", "link_check",
                 "beacon_loss", "rejoin_hops", "relay_off", "relay_boot", "relay_sae", "relay_rejoin", "child_hops",
                 "tree_lost_wait", "round_wait", "sae_one"],
    "plan.m.": ["join_field", "power_field", "fc_power", "fc_tree_back", "reboot_all", "root_reset", "relay_rejoin",
                "sector_2min"],
    "plan.scc.": ["root.kept", "root.detached", "relay.kept", "relay.detached", "lost.off"],
    "plan.note.": ["fc_fail"],
    "plan.in.": ["root_idle_s", "root_idle_retry", "heartbeat_s", "bi_ofs_max_tu", "report_spread_ms", "keep_alive_max_s",
                 "beacon_loss_min_ms", "relay_beacon_interval_tu", "bss_max_idle_relay_s", "relay_idle_retry",
                 "tree_lost_s", "dead_copies", "outage_s", "root_boot_s", "rejoin_s",
                 "nodes", "max_hop", "beacon_tu", "report_s", "relays", "image_bytes", "chunk_bytes", "slot_ms", "passes",
                 "sae_s", "dac", "dac_window_s", "find_channels", "relay_outage_s", "root_kids", "relay_kids_max"],
    "plan.inh.": ["root_idle_s", "root_idle_retry", "heartbeat_s", "bi_ofs_max_tu", "report_spread_ms",
                  "keep_alive_max_s", "beacon_loss_min_ms", "relay_beacon_interval_tu", "bss_max_idle_relay_s",
                  "relay_idle_retry", "tree_lost_s", "dead_copies", "outage_s", "root_boot_s", "rejoin_s",
                  "nodes", "max_hop", "beacon_tu", "report_s", "relays", "image_bytes", "chunk_bytes", "slot_ms",
                  "passes", "sae_s", "dac", "dac_window_s", "find_channels", "relay_outage_s", "root_kids",
                  "relay_kids_max"],
    "plan.c.": ["latency", "occupancy", "idle", "rekey"],
    "plan.slots.": ["level", "relay"],
    "plan.why.": ["report_period_s", "period", "report_spread_ms", "bss_max_idle_root_s", "bss_max_idle_relay_s",
                  "relay_beacon_interval_tu", "beacon_loss_min_ms", "tree_lost_s", "lslot_w_ms"],
    # tour.js go: a tour step's title and body
    "tour.@.title": ["iface", "connect", "map", "node", "settings", "control"],
    "tour.@.body": ["iface", "connect", "map", "node", "settings", "control"],
    # i18n.js codeText / errText, fw.js upload: the server's machine codes (canopy/api.py, docs/api.md "Codes")
    "code.": ["NOT_SUPPORTED_BY_DIALECT", "NO_SOURCE", "BUSY_FOTA", "ROOT_FAILED", "INVALID", "NOT_FOUND", "NO_PORT",
              "NO_PYSERIAL", "OPEN_FAILED", "WRITE_FAILED", "BUSY", "NODE_KEY", "NEXT_START", "NOT_SAVED", "EXISTS",
              "TOO_LARGE", "BUSY_JOB", "NOT_RUNNING", "NO_JOB", "NO_TARGET", "MONITOR_ONLY", "CONFIRM_REQUIRED",
              "UNAUTHORIZED", "FORBIDDEN", "LAST_ADMIN", "RATE_LIMITED", "SITE_DOWN", "CSRF", "HOST", "CONTENT_TYPE",
              "SETUP_TOKEN",
              "PLAN_OCCUPANCY", "PLAN_SPREAD_CAP", "PLAN_TOO_MANY_CHUNKS", "PLAN_RELAYS", "PLAN_NO_RELAYS",
              "NODE_JUST_JOINED"],
}

LITERAL_RE = re.compile(r"""(['"`])([A-Za-z][A-Za-z0-9_]*\.[A-Za-z0-9_.]+)\1(\s*\+)?""")
ATTR_RE = re.compile(r'data-i18n(?:-[a-z]+)*="([A-Za-z0-9_.]+)"')


def _read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def js_sources():
    d = os.path.join(STATIC, "js")
    return {fn: _read(os.path.join(d, fn)) for fn in sorted(os.listdir(d)) if fn.endswith(".js")}


def load(lang):
    with open(os.path.join(STATIC, "i18n", lang + ".json"), encoding="utf-8") as f:
        return json.load(f)


def dynamic_keys():
    out = set()
    for pre, vals in DYNAMIC.items():
        for v in vals:
            out.add(pre.replace("@", v) if "@" in pre else pre + v)
    return out


def unbuilt_prefixes(js=None):
    """The DYNAMIC prefixes no static/js file builds a key from ('<prefix>' + .. or `<prefix>${..}`)."""
    src = "\n".join((js or js_sources()).values())
    out = []
    for pre in DYNAMIC:
        p = pre.split("@")[0]
        if not re.search(r"""['"`]%s['"]?\s*\+|`%s\$\{""" % (re.escape(p), re.escape(p)), src):
            out.append(pre)
    return out


def used_keys(areas):
    """The keys the UI uses: the static ones of the given areas (the part before the first dot), the DYNAMIC ones,
    the cfgkey.* ones."""
    keys = set()
    for src in js_sources().values():
        for m in LITERAL_RE.finditer(src):
            if not m.group(3) and m.group(2).split(".")[0] in areas:
                keys.add(m.group(2))
    keys.update(ATTR_RE.findall(_read(os.path.join(STATIC, "index.html"))))
    keys = {k for k in keys if not k.endswith((".", "_"))}
    keys |= dynamic_keys()
    with open(os.path.join(TOP, "canopy", "data", "wsio_cfg_keys.json"), encoding="utf-8") as f:
        keys.update("cfgkey." + k["key"] for k in json.load(f)["keys"])
    return keys


def check():
    """-> {"missing": {lang: [keys]}, "ko_only", "en_only", "unused", "unbuilt": [...], "used": n, "en": n, "ko": n}"""
    dicts = {lang: load(lang) for lang in ("ko", "en")}
    areas = {k.split(".")[0] for d in dicts.values() for k in d}
    keys = used_keys(areas)
    ko, en = set(dicts["ko"]), set(dicts["en"])
    return {"missing": {lang: sorted(keys - set(d)) for lang, d in dicts.items()},
            "ko_only": sorted(ko - en), "en_only": sorted(en - ko),
            "unused": sorted((en | ko) - keys), "unbuilt": unbuilt_prefixes(),
            "used": len(keys), "en": len(en), "ko": len(ko)}


def main():
    r = check()
    bad = 0
    for lang in ("ko", "en"):
        if r["missing"][lang]:
            bad = 1
            print("%s: missing %d: %s" % (lang, len(r["missing"][lang]), ", ".join(r["missing"][lang])))
    if r["ko_only"] or r["en_only"]:
        bad = 1
        print("ko only:", r["ko_only"])
        print("en only:", r["en_only"])
    if r["unused"]:
        bad = 1
        print("unused %d: %s" % (len(r["unused"]), ", ".join(r["unused"])))
    if r["unbuilt"]:
        bad = 1
        print("DYNAMIC prefixes built nowhere:", ", ".join(r["unbuilt"]))
    print("keys: %d used, %d in en.json, %d in ko.json" % (r["used"], r["en"], r["ko"]))
    return bad


if __name__ == "__main__":
    sys.exit(main())
