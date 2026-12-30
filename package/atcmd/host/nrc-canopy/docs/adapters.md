# Interface adapters

How Canopy reaches the root, and what each path does and does not carry. Code: `canopy/adapters/`.
The API on top of it: [api.md](api.md).

| adapter | root firmware | link | how |
|---|---|---|---|
| `cli` | a `sample_wsio_tree` root (the sample image with NVS `system_role softap`) | its console UART (115200 8N1) | at_uart's code with a translator: Canopy's AT commands run as their console twins (`wsioh ...`, `@S` send lines, `wsio tree / info / ping / cfg`, `canopy nctrl`), the console's lines come back as the ATCMD root's URCs ([cli](#cli)) |
| `at_uart` | an ATCMD WSIO root (`make ... APP_NAME=ATCMD_UART ATCMD_WSIO=y`) | the AT UART | raw AT: `AT+...` CR LF out, replies / URCs in (NRC_MACSW `docs/atcmd_wsio.md`) |
| `at_spi` | an ATCMD WSIO root (`ATCMD_HSPI ATCMD_WSIO=y`) | the Raspberry Pi's HSPI | through `wsio-console` (NRC_MACSW `sdk/apps/atcmd/host/wsio-console`) |

`sim` and `replay` are sources, not adapters, and are reported the same way (`GET /api/connection`).

## The contract (`adapters/base.py`)

```
Adapter(canopy, cfg)
  name, title, transport ("uart" | "spi"), dialect ("cli" | "at": what Canopy's layers speak to it)
  cfg_dialect, console_dialect                                              optional: the settings' / an operator's
                                                                            dialect when not `dialect` (cli: "cli")
  GAPS {capability or feature: reason}                                      optional: why a missing one is missing
                                                                            (GET /api/interfaces, /api/connection)
  capabilities() -> {cfg, root_control, raw_console, tree_query, app_frames, fota_chain, send_unicast,
                     send_broadcast, poll, set_parent, set_parent_pin, ...}  (base.CAP_KEYS; canopy_ctrl, fota,
                     nonce_sync of before: removed)
  set_parent(sta, bssid, mode) -> {ok, error?, res?, pin?}                  a source with set_parent (AT: AT+CANOPYPARENT; the sim)
  open(cfg) / close()
  send(cmd, timeout) -> Result {ok, cmd, lines, error, end, elapsed}       one command, its reply lines
  root_control(action, opts) -> dict, or raises NotSupported(reason)        HTTP 501
  events(ev, raw, src=self)                                                 Canopy.ingest_event by default
  start() / stop() / write(bytes)                                           Canopy source compatibility
```

Every line an adapter (or a source, or a log port) hands to `Canopy.ingest(line, src=...)` and every event to
`ingest_event(ev, raw, src=...)` names where it came from: once that source is no longer the current one (a connect
replaced it, its reader is finishing), what it still delivers is dropped - root state, nodes, table rows and log
alike. Source switches themselves run one at a time (`Canopy.switching()`; the API answers 409 `BUSY`).

The Canopy root of before's console text - `canopy fota` status / refusal / sender lines, `FOTA LOAD ...` flow
control, `[CANOPY] ctrl cmd ...` and the nonce lines of `canopy stats` / `canopy nonce` - is no longer read from any
source: such a line (a cli console's, an AT root's log port's, an old recording's) goes to the log and the event
stream only. The `wsio tree` rows are read from every source, a replay included.

**Internal event schema = the `@C` schema** of the Canopy root of before's console (README "Data source"):
`rep`, `ev`, `ack`, `nbr` (`model.EVENT_KINDS`; the old root's `scan`, `nack` and `fota` are only logged). No root
prints `@C` lines today: the adapters (and the simulator, through the at_uart adapter's parsing) build the same dicts;
`Canopy.ingest_event()` turns them into the line the root would have printed (`@C {...}`), so they are parsed,
recorded in the session file and replayed alike. These kinds feed side tables (and the event center) only:

| `t` | fields | effect |
|---|---|---|
| `tree` | `mac`, `hop`, `bssid` (parent BSSID) or `parent` (`"root"` / a STA MAC), `rssi`, `kids`, `path`, `ap`, `canopy` (the proposed FW flag, 0/1) | the root's node table: a node not yet reported is placed as `unreported` (as `wsio tree` rows) |
| `left` | `mac` | a station left the root's SoftAP: the event center's `left` (P4) |
| `root` | `state` (`up` / `fail`), `mac`, `restored` | the root's SoftAP MAC (tree placement), `source.root` |
| `macs` | `mac`, `ap` | a node's SoftAP MAC learnt on the side (relay placement) |

Events from the AT adapters carry `"via": "at_uart" | "at_spi"`. Fields beyond the `@C` report keys are kept in the
node's report and shown in the snapshot as `ext` (`protocol.REPORT_KEYS_EXT`).

`send()` replies are gathered through a Canopy line tap owned by the adapter: only the lines of its own stream
(`ingest(line, src=adapter)`, except Canopy's own `[console]` notes) are offered to the waiting command until its
end: the CLI's bare `OK` (else 0.5 s quiet), the AT `OK` / `ERROR`, wsio-console's `[AT  ] OK` / `ERROR`. Lines that
are not the root's answer are ingested with `tap=False` and never reach a reply: the log port's lines and the `@C`
lines `ingest_event()` makes from events (at_uart / at_spi LINKSTAT, ...).

Serialisation: the adapters (cli, at_uart, at_spi, and the simulator, an at_uart adapter) have one
command at a time per adapter; at_uart and cli keep the lock 0.3 s after a timeout (their replies carry no command
tag: a late `OK` / `ERROR` lands in that drain, not in the next command).

## cli

A `sample_wsio_tree` root on its console UART. The root's console has the console twins of the generic WSIO primitives
an ATCMD root gives Canopy (the sample's `wsio/multi_role_wsio_host.c`, the `wsioh` command) next to its own
`wsio tree / info / ping / cfg`, `canopy nctrl`; Canopy builds every frame - the application's CTRL, the Node FOTA's INFO /
CHUNK / END / APPLY, the reliable broadcast envelope - as it does for an ATCMD root. The adapter is `AtUartAdapter`
with a translator in place of the AT parser, so the poller, the node info and controls, the send actions, the
application frames and the FOTA chain (`AtUartLink`) are the AT adapters' code, unchanged.

| Canopy sends (AT) | the console runs | the console prints -> Canopy reads it as |
|---|---|---|
| `AT` (probe), `AT+WSIO?` | `wsioh stat` | `@W stat <on>,<role>,<ap up>,0,<restored>,<stations> host ...` -> `+WSIO:...` |
| `AT+WSIORXMODE=1` (link up, ROOT_UP, a root reset, `host 0` in `wsioh stat`, the root's own `@W off`) | `wsioh on` | `@W on <ver> <line max>`: the host interface on (below); version 2 or later, else the link fails "update the root's image" |
| `AT+WSIOTREE?` | `wsio tree` | its rows -> `+WSIOTREE:<mac>,<hop>,<parent>,<seen s x 1000>,<rssi>,<children>`; `<parent>` the parent's STA MAC as the console prints it (the root's MAC for hop 1), `(dup)` rows left out |
| `AT+WSIOTREE="<mac>"`, `AT+CANOPYNCTRL="<mac>",1\|2\|3[,<arg>]` | `wsio info <mac>` / `canopy nctrl <mac> reboot [s]\|clean [noreboot]\|mcs <0..7\|10\|rc>` | `[WSIO-TREE] info <mac>: ...` -> `+WSIONODE:...` (`<caps>`: the Canopy bit only; no `<pin>`); a refusal line (`[WSIO-TREE] busy`, `info tx failed`, ..., `[CANOPY] nctrl ...`) -> ERROR |
| `AT+WSIOPING="<mac>",<n>` | `wsio ping <mac> <n>` | `[WSIO-TREE] echo <mac>: N sent, M received, ..., rtt avg A ms max X ms` -> `+WSIOEVENT:"PING_DONE",...` (no per-reply lines) |
| `AT+WSIOSEND` / `AT+WSIOSENDP` (inline or data mode) | `@S <seq> <proto> <mac\|all> <crc32> <base64>` | `@W ok <seq> <id>` -> `+WSIOSEND[P]:<id>` (inline) / `SEND_DONE` (data mode); `@W err <seq> <why>` -> ERROR / `SEND_ERROR` |
| `AT+WSIOPROTO`, `AT+WSIOTXRES`, `AT+WSIOBCMC`, `AT+WBCMCMCS`, `AT+WBCMCBUF` (`=` and `?`) | `wsioh proto / txres / bcmc / bcmcmcs / bcbuf [<v>]` | `@W <knob> <v>` -> `+<CMD>:<v>` |
| - | - | `@W rx <proto> <mac> <len> <hex>` -> `+WSIORXD` (0x0100, the application's) / `+WSIORXP` (`wsioh proto`'s); `@W txres <mac> <id> <st>` -> `+WSIOEVENT:"TX_RESULT"` |
| - | - | `[MR] WSIO L2: starting as ...` -> a root reset (the host interface is off again: `wsioh on` follows); `[MR] softap up` -> `ROOT_UP` |
| any other `AT...` | - | ERROR "no console twin on a sample root" |
| a line that is not AT (`POST /api/console`) | as typed | its lines up to `OK` / `ERROR: ...` |

Settings are the console's `wsio cfg` (`cfg_dialect` "cli": the key table's `cli` reads and writes). `log_port`: an
optional second UART read into the log.

**The host interface** (`wsioh on` .. `wsioh off` or a reboot; off by default, so a root no host is attached to prints
and takes what it did before). The console's own input path cannot carry a frame: util_cmd refuses a line of 200
characters or more, and the CLI echoes every character from the UART interrupt with two line buffers. While a host is
attached the sample takes the console UART's RX callback itself (hal_uart's `g_cli_callback`, as the SDK's FOTA loader
`canopy fota load` and lib/tcp_cli swap it): no echo, two line slots of 2176 characters, every line run on its own task;
an `@S` line is one frame, any other line a console command as typed. A line that finds both slots busy is dropped
whole (its tail is skipped up to the line end, not run as a command). Canopy sends a line only after the last one's
answer (stop and wait, 3 s at most). The console UART has no flow control and loses characters now and then
(bench 11-23: 1.3-2.0 % of the 1.4 KB chunk lines): the root answers such a line `@W err - format|decode|crc` and the
adapter sends it again (twice at most; nothing of it went on air). A line it does not answer in 3 s counts as a frame
not sent, which the FOTA session's NACK rounds and repair bring again like a frame lost on air. The host's lines and
the root's `@W` lines have a fixed prefix; the root's other output (its log) goes on as before.

*Checked lines (host interface version 2).* Every line carries a CRC-32 (zlib's) and is dropped when it does not
check, on both sides:

* `@S <seq> <proto> <mac|all> <crc32> <base64>`: the CRC covers `"<seq> <proto> <mac|all> "` and the frame, so a
  character lost in the protocol or the MAC is `@W err - crc`, never a frame to another protocol or node. The root
  checks the CRC before it reads seq, protocol and MAC.
* `@W <text> *<crc32>`: the CRC covers `<text>`. Canopy drops a `@W` line whose CRC does not check, and an `@W rx`
  whose hex is not twice its length field. The console's print buffer is shared by every task and its UART TX is
  not locked, so a line printed while another task prints can come out mixed (the firmware's own log lines mix the
  same way); such a line is dropped and counted, never read as another frame. A dropped `@W ok` / `err` is the 3 s
  wait above; a dropped `@W rx` is a frame lost, as on air.
* Fewer mixed lines at the source: every `@W` line is printed by one task (the host interface's; the application's
  frames are copied to its queue, 32 frames / 12 KB, from the WSIO receive path, which never waits for the console:
  a full queue drops the frame and counts it in `wsioh stat`'s `drop`), and while a host is attached the collector's
  per-event lines and the per-report summary line are off (Canopy shows those reports itself).
* Counters: `host_stats` in `GET /api/connection` `source_info`: `w_bad_crc`, `w_bad_len` (lines dropped),
  `line_retries` (`@S` lines sent again), `relinks` (`wsioh on` again), `keepalives`.

*Idle time-out.* A root gives a host up when no complete line came for 120 s: it does what `wsioh off` does and
prints one human line (`[MR] host: no line from the host for 120 s: off ...`, then `@W off`). The console echoes again,
so a person can type at it after Canopy went away without a reset. Canopy sends a line at least every 30 s (its
`wsioh stat` keep-alive when the tree read is off; the tree read every 10 s otherwise), so an attached Canopy is
never timed out; it attaches again by itself on the root's `@W off`, on `host 0` in `wsioh stat` and on the
console's "Command too long" / "Unknown command: @S" (a reset it did not see).

*Root RAM*: the host interface allocates its buffers (~6.9 KB: two line slots of 2,180 B, the 1,495 B decode buffer,
the 1,008 B `@W rx` line) and a 4 KB task (+ ~0.3 KB TCB and queue): ~11.2 KB of heap at the first `wsioh on`, kept
until a reset, plus the copies of frames waiting in the queue (12 KB at most); a root no host attaches to takes
nothing.

**Transport**: the console UART is 115200 8N1 without flow control (11,520 characters/s). A Node FOTA chunk (1,024 B of
the image + 7 B header) is 1,375 base64 characters on one `@S` line (~0.12 s on the wire). Measured on the bench
(11-23, PC USB-UART to the root): 0.169 s from a line to its `@W ok` (300 lines), 0.19-0.20 s a chunk in a FOTA
pass with the session's 20 ms pace, so a full pass of a 1.2 MB image (1,236 chunks) takes ~4 min, and a whole job to 4
nodes (erase wait, two passes, END rounds, apply, census) 11 min. For comparison: ~1.9 min a pass for an ATCMD root on a
115200 AT UART in data mode (1,031 B binary, estimated), the firmware sender's 81 s first pass (same bench, same day).
Hex instead of base64 would be 2,062 characters (~0.18 s on the wire alone). Frames to the host (NACKs up to 266 B, LINKSTATs, APPLY_ACKs) come as
hex, at most 480 B a line (`@W rxlong` for a longer one, not carried).

**Not on a sample root** (capabilities false, `GAPS` names the reason in `GET /api/interfaces` / `/api/connection`):
root start / stop / restart (`POST /api/root/*` 501), Root FOTA (`/api/rootfw` 501), the Root AP settings (read-only:
nothing to read), the fast connect setting, the parent control (`set_parent`). No saved Root AP settings are re-sent
and no SoftAP auto-start is armed for it. No tree-wide broadcast either (`send_broadcast` false: the ATCMD root's
`AT+WSIOBC` has no console command here).

**Protocol 0x0002 and the console's own sender**: a sample root runs the SDK's firmware-side FOTA sender
(`canopy fota load / start / apply`), which registers protocol 0x0002 at the root's start. `wsioh proto 2` takes the
protocol over (refused while that sender runs a session, a load or an install); released (`wsioh proto 0` at the end
of a job, `wsioh off`) it goes back to that sender at once (`nrc_canopy_fota_tx_start()`, which every `canopy fota`
command also calls), so a console `canopy fota` session works after a Canopy job without a reset. While Canopy holds
the protocol the console's sender gets no answers: do not run both at the same time.

## at_uart

* At open: `AT` (3 tries) -> `AT+WSIORXMODE=1` (received frames in hex: every line stays a line) -> `AT+WSIO?` ->
  `AT+WSIOTREE?`; then `AT+WSIOTREE?` every `tree_poll_s` (default 10 s, at least 5; 0 never: the root's own table,
  no air time) and, on its own period `node_poll_s` (300 s, spread over it; not before `node_poll_delay_s` after the
  link up or a ROOT_UP), `AT+WSIOTREE="<mac>"` to each node (one air round trip each); one tree request at a time
  (docs/api.md "Poll"). Beside them, a thread of its own reads the root's counters (`AT+WSIOSTAT?` every
  `root_stat_poll_s`, 60 s) and its side of each direct station's link (`AT+WSTAINFO` every `sta_info_poll_s`, 300 s,
  SoftAP running only) - the root's memory, no air time, not while the link is held. One poller per adapter: a link that comes up again (the
  port reopened, wsio-console respawned) stops and joins the previous poller before starting its own.
* A binary `+WSIORXD:<len>,"<mac>"` (the root was reset: the mode is not saved) is skipped by its length and hex
  mode set again; `ROOT_UP` also sets it again.
* The root's echo of a command is dropped; URCs (`+WSIORXD`, `+WSIORXP`, `+WSIOEVENT`, `+WEVENT`, `+WSIOPING`,
  `+WSIONODE`) never count as reply lines.
* After each table read the poller asks every listed node for its SDK node info (`AT+WSIOTREE="<mac>"`, one at a time,
  50 ms / 100 ms from hop 2 between nodes, each answer awaited up to 3 s); `[app] linkstat_poll = 1`: one LINKSTAT
  report request to every node instead (`AT+WSIOSEND="FF:FF:FF:FF:FF:FF",7,"0502<seq>03<spread>"`, sample_wsio_tree
  only). LINKSTATs that still come are decoded as before. An `AT+WSOFTAP` password in any received line (an echo that differs from what was sent) is
  replaced by `"****"` before the line is ingested; at_spi does the same for wsio-console's `[CMD ] at AT+WSOFTAP=...`.

## at_spi: why through wsio-console

The Canopy FOTA session does not talk to spidev: it drives **wsio-console** - commands on its stdin
(`sendp ...`, `at AT+...`), one tagged log line per event on its stdout (`[RXP ]`, `[RX  ]`, `[EVT ]`, `[TREE]`,
`[AT  ]`) - either by spawning it (`--spawn "sudo ./wsio-console -n ..."`) or through a running console's FIFO and log
file (`--fifo/--log`, the bench). at_spi does the same, in both ways:

* `spawn` (default): `wsio-console -n -x [-D <port>]` from `[interface] console` / `console_args` (`-n` keeps the
  root SoftAP as it is, `-x` logs every frame's bytes); restarted 5 s after it exits.
* `fifo` + `log` (config): a console already running.

The reason: the HSPI host side is raspi-atcmd-cli's C code (spidev transfers, the EIRQ GPIO or polling, the ATCMD
host framing, `ATZ` re-open), which wsio-console already links and which is the tested path on the bench. A Python
port of it would be a second, untested HSPI driver; spidev stays an optional import (only probed by
`GET /api/interfaces`). The console's path and options come only from the config, never from an HTTP request.

Line handling: `[RX  ] <mac> <len> B  <text>` is followed (with `-x`) by `[RX  ] <mac>       <hex>`; the hex line is
decoded (full LINKSTAT), the text line only when no complete hex line follows within 0.3 s (truncated ` ...`, or no
`-x`). `at <AT command>` replies come as `[AT  ] <line>` and end with `[AT  ] OK` / `ERROR`.

## SDK node info vs app frames

What a node reports and what it obeys comes from two places:

* **SDK node info / control** - the WSIO tree service of the SDK (`nrc_wsio_tree_info_ex()` /
  `nrc_canopy_node_ctrl()`), in every node whatever its application. The root asks one node
  (`AT+WSIOTREE="<mac>"`, `AT+CANOPYNCTRL="<mac>",<op>[,<arg>]`, `wsio info <mac>` / `canopy nctrl <mac> reboot|clean [noreboot]|mcs ...` on a
  sample root's console) and the node answers with its link (hop, parent, RSSI, children, uptime, free heap, TX MCS, AID path) and
  its identity block (firmware id, boot count, PMC boot reason, FOTA state / last result) - and, for a control, its
  acknowledgement (REBOOT op 1 with a delay, CLEAN op 2 with or without the reboot, MCS op 3 - not the simulator:
  arg 0..7 / 10 a fixed MCS, 255 rate control, saved in the node's NVS; its answer's `<tx_mcs>` is the setting taken,
  kept as `ext.mcs_cfg`, not the TX MCS). Canopy's poll, `ping` / `reboot` / `clean` / `clean_noreboot` / `mcs`
  (POST /api/send), the FOTA reboot watch and the census use it.
* **App frames** - sample_wsio_tree's application (LINKSTAT, CTRL, EVENT, protocol NRC_WSIO_PROTO_APP): `light_on` /
  `light_off`, the raw send, and with `[app] linkstat_poll = 1` the LINKSTAT poll. On only where the config says the
  nodes run that application (`[app] controls`, docs/api.md); a LINKSTAT / EVENT that arrives is decoded either way.
  The report settings (CTRL RCFG) and a node's tree settings (CTRL CFG op 0x1b: GET / SET by key id, the ACK
  `81 seq state 1b req n`, then EVENT CFG 0x08 with each item's result and value -> the `cfg` event, kept on the node
  as `cfg`; adapters/wsio_app.py decode_cfg_event) go whatever `[app] controls` says: a node of another application
  just does not answer them.

The node application contract: a node application calls `nrc_wsio_tree_set_identity(fw_id, boots)` once (and optionally
`nrc_canopy_set_nctrl_hook()` and the SDK FOTA receiver's hooks); then Canopy shows its fw, boots, boot reason,
uptime and heap, reboots / cleans it and runs a FOTA to it. Light etc. are the sample application's alone.

### A root without the Canopy module

The node info is the tree's (`AT+WSIOTREE="<mac>"`, `wsio info`); the node controls and the parent control
(`AT+CANOPYNCTRL`, `AT+CANOPYPARENT`, `canopy nctrl`) are the Canopy module's, and a root built without it
(`INCLUDE_CANOPY` off) has none of them. Canopy tells which build it talks to from what it already reads, never by a
command of its own (the wire is the same as before): every +WSIONODE a root with the module prints has its 10 fields
after the tree's 13 (23; an older Canopy root 18..22), one without it ends at `"<fw>"` (13). On a sample root's console
(cli) the `[WSIO-TREE] info` line's URC says the same (ending at `fw <id>`: 13; an older node's line, 10 fields, tells
nothing). `AtAdapterBase.root_canopy`: None until the first such answer - taken as "with the module", as before -,
True from a line of 18 fields or more (kept until the root resets or the link comes up again: a later line cut short
does not undo it), False from a 13-field line while nothing said True; a link up and a root reset (`+BOOT`, a
ROOT_UP, the table found lost) make it None again. Known False:

* `capabilities()`: `set_parent` and `set_parent_pin` false; `live_gaps()` (GET /api/connection `gaps`):
  `root_no_canopy` (and `set_parent` on an AT root) with the reason - a console note says it once;
* `POST /api/send`: `reboot`, `clean`, `clean_noreboot`, `mcs` as the SDK node control refused (501, `gap`
  `root_no_canopy`); the node info (`ping`) and the app CTRL stay;
* a move on an AT root: `why` `root_no_canopy`, nothing sent (a sample root never has a parent command: `why` stays
  `root`); the UI's MCS, Unpin (AT root), the node panel's Reset when the reboot would go as the SDK node control
  (`GET /api/send` `actions` `reboot` not `unicast`; an app CTRL reboot stays) and the move dialog say it (i18n
  `root.no_canopy`), and so does the error of a control the server refuses with that gap; a node's "Canopy ?" mark
  says the root cannot tell (`canopy.root_none_tip`).

A bare `ERROR` to `AT+CANOPYNCTRL` / `AT+CANOPYPARENT` - no `+CANOPY...:<code>` line before it (the firmware's AT
parser answers an unknown command so; a known one that fails prints its code) - from a root not known to have the
module reads "<command>: the root does not know this command: built without Canopy, or older firmware". A sample
root's console prints no such code: there the sentence comes only after the console's own answer for `canopy`
(`Unknown command: canopy`, or `<sub> is not a sub-command of canopy`), never for another failure of `canopy nctrl`.
The FOTA chain is the tree's and the SDK's, not the module's: unchanged.

## AT URC -> internal event

| from the root | via | internal event |
|---|---|---|
| `+WSIONODE:"<mac>",<hop>,"<parent>",<rssi>,<children>,<uptime_s>,<free_heap>,<tx_mcs>,"<path>",<ext>,<boots>,<rst>,"<fw>"[,<fota_st>,<fota_pct>,<fota_sess>,<fota_res>,<fota_reason>,<ctrl_op>,<ctrl_res>,<caps>,<pin>,"<pin bssid>"]` (answer to `AT+WSIOTREE="<mac>"`, `AT+CANOPYNCTRL="<mac>",<op>[,<arg>]`, `AT+CANOPYPARENT`): the tree's 13 fields, then the Canopy module's 10 on a root built with it (23); an older root: 20 (through `<ctrl_res>`) or 21 (through `<caps>`) | at_uart; at_spi `[AT  ] +WSIONODE:...` or untagged | `{"t":"rep","mac","via":"sdk","src":"sdk","hop","bssid"=parent,"rssi","kids","up","heap_free"=free_heap/1024,"mcs" (not 255),"path" (not "-"),"ext"}` + with ext 1 `boots`, `rst`, `fw`, `fota` `{st,pct,sess,res,reason}`; a control's answer also `ctrl` `{op,res}` and `{"t":"ack","mac","cmd":"sdk_ctrl","op","res"}`; with ext 1 `<caps>` -> `canopy`, `fota_rx`, `parent_ctl` and `<pin>` -> `pin` (None when absent or 255). 13 fields, ending at `"<fw>"`: a root without the Canopy module (an ATCMD root's own line, or the cli's line from a sample root) - `boots`, `rst`, `fw` only when that last field is a whole quoted string (a line cut inside `"<fw>`, e.g. an older root's 128 B buffer, or run into the next one: no identity, `canopy` unknown); 14..17 fields: no identity either |
| `[WSIO-TREE] info <mac>: hop H path P parent B rssi R mcs M children C up Us heap N[ (root)][ \| boots .. rst 0x.. fw ..[ fota <state> <pct>% sess S res <none\|complete\|failed <reason>>][ \| ctrl <reboot\|clean> <ok\|refused> <n>]]` (`wsio info` / `canopy nctrl`; a root without the Canopy module ends at `fw ..`) | cli (a sample root: made into the `+WSIONODE` line above with its string fields quoted, `<caps>` from `canopy 0\|1`; a line ending at `fw ..`: the 13-field form) | the same `rep` (+ `ack`) |
| `+WSIORXD:<len>,"<mac>","<hex>"`, type 0x03 LINKSTAT | at_uart; at_spi `[RX] <mac> <hex>` | `{"t":"rep","mac","hop","bssid"=parent_mac,"rssi","ver"="a.b.c","up"=f19,"heap"=f22,"roam"=f24}` + ext `light` f15, `fota_app` f16, `boots` f17, `rst` f18, `board` f20, `fw` f21, `rseq` f23, `roam_t` f25, `rc` f26, `rc_t` f27, `rmode` f28 (+ `report_mode` "periodic" / "poll"), `report_period` f29, `cand` [[bssid,rssi,hop]] |
| same, wsio-console text `LINKSTAT hop H rssi R parent P light L ver V candidates N` (no `-x`) | at_spi | `rep` with `hop`, `rssi`, `bssid`, `ver`, ext `light` |
| type 0x05 CTRL op 0x81 ACK `seq`, `state` | both | `{"t":"ack","mac","cmd":"app_ctrl","aseq","res"}` (matched to a send by `aseq`) |
| type 0x06 EVENT REBOOT `boots`, `reason` [, fw id] | both | `{"t":"ev","ev":"reboot","mac","boots","reason"[,"fw"]}` |
| type 0x06 EVENT FOTA_COMPLETE / FOTA_FAILED (test build) | both | `{"t":"ev","ev":"app_fota","result","sess","pct","fail","fota_app"}` |
| type 0x06 EVENT STAT (test build, answer to CTRL STAT) | both | `rep` with `up`, `heap` (min), ext `heap_free`, `boots`, `rst`, `hop`, `rssi`, `roam`, `rc` |
| `+WSIOTREE:"<sta>",<hop>,"<parent bssid>",<age ms>,<rssi>,<children>` | both (`AT+WSIOTREE?`) | `{"t":"tree","mac","hop","bssid","rssi","kids","age_ms"}` |
| `+WSIOEVENT:"ROOT_UP","<mac>",<restored>,1` / `"ROOT_FAIL"`; `[EVT ] root up on <mac>` | both | `{"t":"root","state":"up","mac","restored"}` / `{"state":"fail"}` |
| `+WEVENT:"STA_CONNECT","<mac>"`; `[JOIN] <mac> associated to the root` | both | `tree` row hop 1 under the root; the station kept for `deauth_all` |
| `+WEVENT:"STA_DISCONNECT"`; `[LEFT]` | both | dropped from the station set (log only) |
| `+WSIO:<on>,<role>,<ap up>,<sta up>,<restored>,<stations>` (`AT+WSIO?`) | both | `source.root` = `{wsio_on, role, ap_up, restored, stations}` |
| `SEND_*`, `TX_RESULT`, `RX_DROP`, `PING_DONE`, `TREE_FAIL`, `+WSIOPING` | both | log only |

## FW gaps (AT path) - input for the firmware side

What a Canopy (CLI) root gives and the AT path does not, by impact on the UI. A "proposed" column is a suggestion,
not a decision.

| # | gap | impact | proposed |
|---|---|---|---|
| 1 | **No node SoftAP MAC** (`macs`): LINKSTAT has the parent's BSSID only, and `AT+WSIOTREE?` prints `parent_bssid` but not the node's own `ap_mac` (`nrc_wsio_tree_node_t` has it) | a relay cannot be matched to the BSSID its children report: children hang under a `? xx:xx` placeholder, not under the relay; the tree is wrong past hop 1 | add `ap_mac` to `AT+WSIOTREE?` rows (cheapest), or a LinkStatus field (e.g. 29, bytes 6) |
| 2 | `AT+WSIOTREE?` leaves out `path` (AID path) and `uptime_s` | no path column / path-based placement, no uptime for unreported nodes | **closed by the SDK node info** (path, uptime per node, polled after each table read); the table itself still lacks them |
| 3 | No per-frame `seq` | seq-loss KPI empty (LINKSTAT f23 is a per-report count since boot, kept as `ext.rseq`) | a sender frame counter in LinkStatus, or Canopy REPORT over AT |
| 4 | No `snr`, `ch` (uplink channel), `ip`; `kids` only from table rows | columns empty | LinkStatus fields |
| 5 | `heap` = minimum-ever free KB (f22), not current free | "heap" means something else than on a CLI root | **closed by the SDK node info**: `heap_free` = the current free heap (KB), from any node application |
| 6 | Events: no JOIN with reason (only the root's own STA_CONNECT), no ROAM (`pbssid`, `prssi`), no ALERT (parent lost), REBOOT without `pup` (previous uptime) | timeline poorer; roams are derived from a parent change between two reports | EVENT kinds in sample_wsio_tree, or Canopy EVENT over AT. **Reboots / boot count closed by the SDK node info**: `boots`, `rst` (boot reason) and `up` come with every poll, so a reboot shows as a lower uptime / higher boot count without the REBOOT event |
| 7 | No Canopy CTRL (PING / RESET_ONE / RESET_ALL / MON_CFG / SCAN_REQ / SEARCH, HMAC + nonce); the app CTRL (SET / GET / REBOOT 0x10 / RMODE / STAT ...) is unauthenticated | `POST /api/cmd` is gone (404). `POST /api/send` maps ping -> SDK node info, reboot -> SDK node control REBOOT, clean / clean_noreboot -> SDK CLEAN (`AT+CANOPYNCTRL="<mac>",<op>,<arg>`), light -> app CTRL SET (`[app] controls`), unicast only; no MON_CFG | **reboot / clean closed by the SDK node control** (any node application); still unauthenticated like the app CTRL; Canopy CTRL over AT undecided |
| 8 | No SCAN_RESP, no FOTA_NACK / `@C fota` session lines | no Scan button, no tab for the root-side FOTA (both went with the Canopy root of before); the tree FOTA runs as the FOTA chain job (`canopy/fota_at.py`, below) | - |
| 14 | **Closed on an ATCMD root with `AT+WSIOBC`** (`AT+WSIOBC=<proto>,"<hex>"[,<copies>]` -> `+WSIOBC:<id>` `OK`, then `+WSIOEVENT:"BC_DONE",<id>,<status>`: the reliable broadcast envelope, relays forward it, nodes de-dup). Canopy sends only frames no node answers (report RCFG with NOACK, light SET with its NOACK flags byte `05 01 seq state 02`, CTRL CFG SET with NOACK, raw no-ACK CTRL forms; docs/api.md "Broadcast"); its rows are the root's BC_DONE, never "ok". Still open: a tree-wide REBOOT (no no-ACK form; a node of before the light SET's flags byte ignores it and ACKs), a tree-wide CFG GET (each node answers: unicast only), and at_spi: raspi-atcmd-cli's WSIO event table (nrc-atcmd.c) knows BC_DONE now (`ATCMD_WSIOEVENT_BC_DONE`), but wsio-console's event callback (src/wsio_host.c `_event_cb`) passes on only the events it has a case for, so it still never shows it (rows `bcast_unknown`); the adapter turns the wait on by itself at the first BC_DONE it sees (`[AT] +WSIOEVENT:"BC_DONE",...`) | a root image without the command answers a bare ERROR: Canopy turns `send_broadcast` off until the next link up; a sample root's console has none (`send_broadcast` false) | (SET's NOACK: done in sample_wsio_tree) a NOACK flag for REBOOT; a BC_DONE case in wsio-console's `_event_cb` (printed as `[AT] +WSIOEVENT:"BC_DONE",<id>,<status>`) |
| 9 | Settings Canopy writes are live only (a reset brings back the root's saved values; `AT+WSIOCFG="save"` / `wsio cfg save` stores them, Canopy does not send it) and only reach the root itself. **The nodes' keys: closed with sample_wsio_tree's CTRL CFG (op 0x1b)** - Settings > Nodes > Node values reads / writes them per node (saved in the node's NVS; start keys after its next start), except the five a node refuses remotely (oui, acked_uplink, disc_mode, bi_ofs_min/max_tu) | node-scope keys in Settings (the root's page) still change nothing on the nodes (API warns, points to Node values); a node of another application or older firmware does not answer CTRL CFG | a save option in Settings |
| 10 | AT root's BSS max idle is `AT+WBSSMAXIDLE`, not `bss_max_idle_root_s` | that key does not act on an ATCMD root | key table note (done) |
| 11 | No broadcast deauthenticate: `AT+WDEAUTH` refuses a group address | `stop {mode: deauth_all}` sends one `AT+WDEAUTH` per direct station (hop-1 rows + STA_CONNECT seen); the SoftAP stays up, so they come back | `AT+WDEAUTH=FF:FF:FF:FF:FF:FF` or an `AT+WSOFTAP` kick-all |
| 12 | `AT+WSIORXMODE` is not saved | adapter sets hex mode at every link up / ROOT_UP / binary frame | save it, or a reset-safe default for hosts |
| 13 | wsio-console without `-x` prints a summary of LINKSTAT only (hop, rssi, parent, light, ver, candidate count) | at_spi decodes from the bytes with `-x` (default `console_args`) | the LINKSTAT dependency is **closed by the SDK node info** (fw, boots, rst, up, heap come from it, `-x` or not) |
| 15 | **Closed for the SDK node info** (`+WSIONODE` `<caps>`, bit 0 the Canopy module, bit 1 its FOTA receiver; `wsio info` `| canopy 0|1`; parsed into `canopy` / `fota_rx`, the SDK node info alone no longer counts as `@C` evidence). Before it: **no "runs the Canopy app" flag** (WebUI plan FW change #3), on any root: a node without the app is told apart only by the operator (labels `canopy_override`) - a node the root lists but that never sent an `@C` line is "unknown", not "monitor-only" | monitor-only nodes (no CTRL / send / FOTA) need the manual switch; on the AT path every LINKSTAT counts as `@C` evidence, so a sample_wsio_tree node is "has Canopy" whatever runs on it | a `canopy` key (0/1) in REPORT / LINKSTAT, or a column in `wsio tree` / `AT+WSIOTREE?` rows; Canopy already reads `canopy` from a report (`ext.canopy`) and from a node-table event (`{"t": "tree", "canopy": 0}`) and lets it win (docs/api.md "Canopy flag") |
| 16 | **Closed on the AT path** (`AT+CANOPYPARENT="<mac>","<bssid>",<0 once\|1 pin\|2 unpin>`, the node's answer `+WSIONODE` ctrl op 4 res 0 / 1 / 2 unknown parent, `<caps>` bit 2 and the `<pin>`, `"<pin bssid>"` fields: `parent_ctl`, `pin`). Still open on a sample root's console: no command that sets a node's parent | the cli adapter's drag-to-move plans the move and answers 501 (`set_parent` false); an AT root's node without caps bit 2 too | a CLI command over `nrc_canopy_node_parent()` (the SDK's) |

The AT adapters also hand a station that left the root's SoftAP (`+WEVENT:"STA_DISCONNECT"`, wsio-console `[LEFT]`) to
Canopy as `{"t": "left", "mac"}` (P4): the event center's `left`.

ROOT_UP's MAC is the SoftAP vif's (`nrc_wsio_get_mac(vif_id)` in atcmd_wsio.c), i.e. the BSSID its hop-1 nodes report
as parent: Canopy takes it as the root's MAC.

## Root control

| action | cli (sample root console) | at_uart / at_spi |
|---|---|---|
| `start` | 501: no command that starts the root SoftAP (the root role starts at boot from NVS) | `AT+WCOUNTRY="<cc>"`, `AT+WSIO=1`, `AT+WSOFTAP=<freq@bw>,"<ssid>"[,"<security>","<password>"]` (body or `[root]` config; open security: no password args) |
| `stop {mode: softap_only}` | 501: no SoftAP stop command | `AT+WSOFTAP=0` (the root's services keep running; a new `AT+WSOFTAP` brings the BSS back) |
| `stop {mode: deauth_all}` | 501: no deauthenticate-all command | `AT+WDEAUTH=<mac>` per direct station (gap #11); every station is tried even after an `ERROR`, the refused ones come back in `failed` |
| `restart {mode: softap}` (default) | 501: no SoftAP restart command | `AT+WSOFTAP=0` then the `start` commands (also when the stop answers `ERROR`: `stop_failed`) |
| `restart {mode: reset}` | 501 | `ATZ` (module reset; with fast connect on, the SoftAP is restored ~2 s later and `ROOT_UP ...,1,1` follows; with it off, `start` is needed). Not tried over HSPI: raspi-atcmd-cli re-opens the link on `ATZ` |

FW gap for a sample root (all three): a console command to stop / start the root SoftAP and to reboot (e.g.
`wsio softap stop|start`, `sys reboot`); the sample's root role starts at boot from its NVS.

The direct stations (`deauth_all`) are kept per adapter from `+WEVENT:"STA_CONNECT"` / `"STA_DISCONNECT"` and the
hop-1 rows of `AT+WSIOTREE?`; a complete table (`OK`, no `TRUNCATED` row) replaces the set, so a station that left
without a disconnect event seen is not deauthenticated forever. String arguments are quoted, never altered: a `"`,
CR, LF or NUL in `ssid` / `password` / `country` / `security` is a 400; `freq` must be `<MHz>@<bw>`. Answers show the
password as `"****"`.

## FOTA chain (AT root)

The Canopy FOTA from the host of an ATCMD root (the host as the sender) is `canopy/fota_at.py`: the session (`Fota`: frames, NACK handling, relay slots / level slots,
the air time model, `plan_slots`, full passes, union rounds, unicast repair, APPLY, the report census) is unchanged;
the I/O is a link with the tool's two calls (`cmd(line)` in wsio-console's dialect, `line(timeout)` -> `(tag, text)`),
argparse is `Options` (same names and defaults), print is a log callback, `sys.exit` is `FotaError`, the clock is
`now()` (a compressed one for the simulator), and `run()` is split into prepare / broadcast / repair so the job
(`canopy/fota_job.py`) can show and skip steps. Keep it in step with the tool. Two departures from the tool's
Ctrl-C: the APPLY loop runs with the control off (a skip / abort waits for the REBOOT watch), and the job sends no
ABORT once an APPLY went out unless `abort_after_apply` (docs/api.md "FOTA chain job"; a node's answer to an ABORT
after its APPLY ACK is a HW check still to do).

| adapter | link (`canopy/fota_link.py`) |
|---|---|
| at_spi | `ConsoleLink`: wsio-console itself - the session's commands (`sendp`, `sendhex`, `at`, `tree`, `proto`, `txres`, `hex`) on its stdin / FIFO, its log lines back through a line tap on the adapter: exactly what the tool drives with `--spawn` / `--fifo --log` |
| at_uart | `AtUartLink`: the same dialect in raw AT. `sendp P <mac\|all> <hex>` -> `AT+WSIOSENDP=P,"<mac>",<len>,"<hex>"` up to 40 B, else `AT+WSIOSENDP=P,"<mac>",<len>` + the bytes after its OK (data mode, `AtUartAdapter.send_data()` keeps the command lock across both); `sendhex` -> `AT+WSIOSEND`; `proto` -> `AT+WSIOPROTO`, `txres` -> `AT+WSIOTXRES`, `tree` -> `AT+WSIOTREE?`; `at <cmd>` -> the command and its lines as `[AT]`. Back: `+WSIORXP` -> `[RXP]`, `+WSIORXD` -> `[RX]` hex, `SEND_DONE` / `TX_RESULT` / `SEND_ERROR` -> `[EVT]` as wsio-console prints them; an inline send's `+WSIOSENDP:<id>` becomes its send done. A binary `+WSIORXP` is skipped by its length like `+WSIORXD` |
| cli | `AtUartLink` over the cli adapter: every AT command it sends runs as its console twin (above), a frame of any length as one `@S` line (inline or data mode alike); the console's `@W rx` / `@W txres` / info lines come back as the URCs |
| sim | `AtUartLink`, as at_uart, to the simulator's in-process ATCMD root; behind it `FakeWsioNet` (`canopy/sources/sim_wsio.py`) answers the session with the nodes' frame formats, in real time |

What a field script may do around the tool and the job does not: the preflight on the Pi (services,
the root's log, disk), stopping / starting other SPI owners and wsio-console, the GPIO reset of a root that
hung (WDT without HSPI_OPEN), the fast-connect ghost deauth through root_tools, the 20-minute rejoin watch, the
second (older, unicast) tool for the top-up (the job's repair sweeps take its place) and the summary files. The census is the SDK node info per target (`at AT+WSIOTREE="<mac>"`, its `fw`
compared with the image's FWID); job option `node_info: false` = the tool's report request (LINKSTAT, sample_wsio_tree
only), not the gateway's node list + MQTT linkstat. The APPLY's reboot watch asks each accepted target for its node
info once its reboot is due (the APPLY_ACK's delay + 2 s), every 5 s, until its `fw` is the image's; a REBOOT event
(the sample application's) still counts when one comes. The links have `info(mac)` for it: `ConsoleLink` /
`AtUartLink` send `at AT+WSIOTREE="<MAC>"` (at_uart: the `+WSIONODE` URC comes back as an `[AT]` line), the
simulator's `FakeWsioNet` answers it (and `reboot_event=False` makes its nodes reboot silently, like a node without
the sample application).
`restore` puts back the values the root had at the start (f1.sh sets fixed ones: WSIOBCMC 0, WBCMCMCS -1, WBCMCBUF 0).

Not verified on hardware: everything of the AT path in this section (it ran against `tools/fake_atroot.py --fota`
only): data-mode framing and timing on a UART root (OK then the bytes, the CR LF before them, the root's echo, a short
write's `SEND_IDLE`), `+WSIOSENDP:<id>` on an inline send, `+WSIORXP` hex form under `AT+WSIORXMODE=1`, the session's
pace over 115200 baud (a 1031-byte chunk is ~90 ms of UART), the relay slot plan from `AT+WSIOTREE?`'s parent BSSIDs
(gap #1: a relay's children name its SoftAP MAC, the table its STA MAC - the tool has the same limit).

## Trying it without hardware

`tools/fake_atroot.py` fakes an ATCMD root's formats (not its timing):

```
python3 tools/fake_atroot.py --pty [--fota] [--no-canopy]   # prints /dev/pts/N; --fota: the nodes answer a FOTA job,
python3 -m canopy --adapter at_uart --serial /dev/pts/N --port 8091   # app CTRLs (send) in real time
# --no-canopy: a root built without the Canopy module (+WSIONODE 13 fields, a bare ERROR to AT+CANOPY*); by default
# 23 fields (node caps 7: the module, its FOTA receiver, the parent control) and AT+CANOPYPARENT; a known command
# that fails answers +<CMD>:<code> then ERROR (1 an argument, 2 - here also while another tree request is out, which
# the firmware does not check: there a node request's 2 is "could not be sent", no route / flood budget / TX buffer /
# memory, and busy only for AT+WSIOTREE and AT+WSIOPING -, 3 the root not running), as the firmware

# at_spi: in a config
[interface]
adapter = at_spi
console = /path/to/canopy_console/tools/fake_atroot.py
console_args = --console -x [--fota]
```

(`console` must be executable: `chmod +x tools/fake_atroot.py`, or a two-line wrapper `exec python3 .../fake_atroot.py "$@"`.)

`tools/fake_sampleroot.py` fakes a sample root's console the same way (the console's lines and the `wsioh` / `@S` /
`@W` lines; fake_atroot's nodes, `--fota` the FOTA receivers):

```
python3 tools/fake_sampleroot.py --pty [--fota] [--no-canopy]   # prints /dev/pts/N (--no-canopy: no `canopy`
                                                                # command, `wsio info` lines end at the fw id)
python3 -m canopy --adapter cli --serial /dev/pts/N --port 8091
```

`tools/test_sample_root.py` runs the cli adapter against it end to end (poll, node info, ping, controls, a send
action, settings, the gaps, a root reset, a whole Node FOTA job).

Verified on hardware (11-23, L-2 phase 2: sample root + 4 nodes, Canopy on a PC): link up, poll, node info, ping,
controls, application sends, settings, two complete Node FOTA jobs with census, a root restart while attached, and the
console's own `canopy fota` after a Canopy job without a reset. Not run: a multi-hop tree (relay slots) through a sample
root, and a side-by-side run against an ATCMD root.

Not verified on hardware (no bench in P1-a): at_uart and at_spi against a real ATCMD root, `ATZ` over HSPI,
wsio-console's exact `[AT]` output for every command.
