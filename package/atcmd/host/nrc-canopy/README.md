# Canopy Console

PC-side monitor for a Wi-Fi HaLow relay tree (WSIO). It reaches the tree's root - an ATCMD root (AT over a UART or
the Raspberry Pi's HSPI) or a `sample_wsio_tree` root (its console UART) -, keeps a live model of every node (parent,
hop, RSSI, version, uptime, events), draws the tree, controls nodes and runs the Node FOTA. Canopy builds every
frame itself and the root only carries them, so both kinds of root give the same features apart from the root's own
management (docs/adapters.md). Its internal event schema is still the `@C {json}` line of the Canopy root of before
("Data source" below): the adapters build those records from the root's AT answers and the nodes' frames.

Canopy (this console and the SDK's Canopy module, `api_canopy.h`) is a reference implementation: it shows that the
nodes of a tree can be monitored, controlled and updated over the tree, and it is an example to evaluate and test
with. It is not a finished product function - the node control and the Node FOTA are not authenticated
cryptographically, and the frames can change between SDK releases. Whether to use it is the product maker's decision;
a product is expected to implement its own management function on the WSIO and tree APIs.

Backend: pure Python stdlib + pyserial. UI: one static HTML page with vanilla ES modules (`static/js/*.js`,
`<script type="module">`), d3 v7.9.0 shipped in `static/vendor/` (no CDN at run time), Inter / JetBrains Mono from
Google Fonts with system fallbacks (offline: the fallbacks). No build step, no framework, no compiled dependencies.
Should the map fail to start (d3 missing), the map view says so and the other views work.

![200-node simulation, dark](docs/screenshots/canopy-dark-200.png)
![4-node bench case, dark](docs/screenshots/canopy-dark-4.png)

## UI

* **Left navigation** (208 px; icons only below 1200 px): KOR | ENG (default: the browser's language, `ko*` ->
  Korean, else English; remembered), Local | KST for every time shown (events, log, FOTA log), the
  light / dark theme, the bell (the event center's unread events, coloured by the worst one; click = Events), the
  interface chip (adapter · port, green = connected, its tooltip how long; click =
  Interface), the site picker (when there are sites, P6), the six main tabs (Tree map, Nodes, Control, Events · log,
  Replay, Settings; the other views are sub pages: Log under Events · log, Interface, Sites and Planner under Settings,
  the firmware files in Control > Node FOTA; the URL hash keeps the view: `#/map`, `#/nodes`, `#/control`, `#/events`,
  `#/log`, `#/replay`, `#/settings`, `#/iface`, `#/sites`, `#/calc`, and `#/fw` opens Control > Node FOTA), the ROOT
  block (state + Start / Stop / Restart),
  **? Tour** and, with a login, the user chip (role, password, log out).
* **Link history** (P5, docs/api.md "Link history"): every node's status (online / stale / gone / left), parent, hop and
  RSSI, written only when they change to `data_dir/history/YYYYMMDD.jsonl` (keyframes hourly; 14 days and 200 MB at most,
  `[history]` in the config). The node panel's **History** tab: 1 / 7 / 14 days of the status band, the parent changes
  and the RSSI (min–max, average) per hour, and the change list (kind filter, Load more).
* **Replay** (P5, `#/replay`): the topology changes per day (a click replays that day), a source (the history or a
  `sessions/*.jsonl` recording), from / to (1 h, 24 h, all), then play / pause / step, 1× / 10× / 60× and a time slider
  (Space, ← / →) over the tree, the KPIs and the events at that time - read only, the live source keeps running. Its
  **Compare** tab: A → B (now, N minutes ago, a time, a saved snapshot), the RSSI threshold, Compare: new / gone nodes,
  parent / hop / status changes and RSSI moves as counts, a table, tree B with the changes marked, Export CSV, and **Show
  on map** (B = now) marks them on the live tree map; **Saved snapshots**: save the tree now under a name, use it as A or
  B, delete (confirmed).
* **Floor plan** (P5): the tree map's **Topology | Floor plan** switch. A floor = an uploaded image (PNG, JPEG or SVG, at
  most 5 MB; an SVG with a script is refused) with the nodes pinned on it (live status, the topology's RSSI pip and
  Label / MAC text - a crowded node's label on hover -, the line to the parent on the same floor; a click opens the node
  and draws its lines up to the root and to its children bold, as the topology does, with the same overlay: a focus
  ring, the node's name card and its parent candidates placed on this floor with their RSSI; the topology's search,
  group highlight, **Hide hop-1 lines**, **RSSI line colours**, **Fit selection**, the focus set (Ctrl / ⌘ / Shift +
  click out of edit mode; entering edit mode drops the picks it made) and the hover preview act on the plan too; room names: a
  drawn room's on its top edge, the nodes of a room not drawn here in a dashed box with the name); several floors; **Edit
  positions** = drag from the list of nodes not on this floor, drag to move, a drag on the empty plan boxes several in
  (shift / ctrl adds; out of edit mode shift-drag), Space or middle-button drag pans, back onto the list (or Delete) to
  take off, **Ctrl+Z / Ctrl+Y** (↶ ↷) undo / redo node moves, room edits and the auto-placement (this browser tab's
  last 50 per floor, saved through the same POST as the edit); positions as CSV (Export / Import under ⋯). The node
  table under the map lists the selected node and the plan's picked ones first; its **Room** column (room row/col,
  sortable) replaces Location.
* **Monitor-only nodes** (P4, docs/api.md "Canopy flag"): a node known to have no Canopy app (the firmware's flag when
  one comes, the label editor's **No Canopy** switch) is drawn dashed and grey on the map; its CTRL buttons, Send… and
  FOTA… are disabled with that reason, a drag of it is refused, and the target picker leaves it out unless **include
  monitor-only** is ticked (a send lists it as `skipped`). A node only the root's table lists is "Canopy ?" (unknown),
  not monitor-only. The Nodes view has a Canopy column, the labels CSV a `canopy` column.
* **Events** (P4): the event center - join, left, gone / back, alert, roam, reboot, FOTA results, root up / down, link
  up / down and the alert rules' events, normalised to a kind and a severity - with severity chips, kind, search, a MAC
  filter (`#/events?mac=..`), unread only, **Mark all read** and **Export CSV**; a row = read + the node on the map. A
  rule event that asks for it pops up as a toast and / or a browser notification on every open page.
* **Capabilities**: every control follows `GET /api/connection` `capabilities` (docs/api.md). A control the current
  adapter cannot do is shown disabled (`aria-disabled`, still focusable) with the reason as its tooltip; a 501 from
  the server is shown as "not supported by this root's firmware" (worded from its `code`, the server's `reason` as
  the tooltip), never retried.
* **Interface**: the three adapters as cards (Sample root, ATCMD · UART, ATCMD · SPI; `GET /api/interfaces`, an
  adapter the server cannot run is marked) plus Simulation / Replay; port (any path, the server's serial ports are
  suggested), baud, log port (AT UART), SPI device, Connect / Disconnect; the status line follows
  `GET /api/connection` (every 1 s for 15 s after a connect, else 3 s), how long the link has been up (`since`),
  and `detail` while the link is down.
  ROOT AP: running / stopped from `connection.root`, the SSID / frequency / security / country of the last start
  (`connection.root_conf`, kept across restarts; before any start, from a dry run of `/api/root/start`), Start /
  Stop / Restart with the Stop mode (SoftAP only / deauth all) and Restart mode (SoftAP /
  module reset); every action is a dry run first and a confirm dialog listing the exact commands. Install: the deb
  commands.
  Fast connect: the firmware default is off; a Canopy-managed root has it on unless the setting is turned off.
  Before each Start / Restart (SoftAP) and the auto-start, Canopy makes the root's fast connect equal to Settings'
  **Fast connect** (default 1; 0 applied there is kept in `data_dir/root_conf.json`): `AT+WFASTCONN?`, then
  `AT+WFASTCONN=<0|1>` only when the root differs, logged and (when it changed or failed) an event. A root that
  refuses or does not answer (an older firmware) does not stop the start.
* **Settings** are the root's: **Root AP** (the first tab, an AT root: `GET / POST /api/root/settings`) reads the
  root SoftAP and radio with the ATCMD queries - SSID, security, password (write-only, never read back), country,
  frequency@bandwidth, max stations, auth control, TX power, root MCS (fixed or rate control), BSS max idle - and
  sets them with the ATCMD commands; the SoftAP fields are saved for the next Start / Restart (offered after the
  apply), the run-time ones go to the root at once and are sent again around each start. What is saved here is kept
  in `data_dir/root_conf.json` and comes before the config's `[root]`. A sample root (cli): read-only, with the
  reason (its SoftAP is its build's and NVS). Also there: the group frame form to the root's children
  (`AT+WSIOBCMC`), the probe response policy (`AT+WPRESP`) and the group key rekey period (`AT+WGRPREKEY`) - not saved
  by the root, sent again after each start; with the SoftAP running and another channel of the plan picked, **Switch
  channel now (CSA)** moves the root and its tree, associated (`AT+WSIO="CSA",<count>,<ch>`, admin, confirmed with the
  beacon count) instead of a restart; and **Tree settings in the root's flash**: Save / Load saved / Reset all
  (`AT+WSIOCFG="save|load|reset"`; reset also erases a node's keys saved on the module - asked with that said). The
  tree keys `bcn_mcs_root` (beacon MCS 0..7, 10) and `fc_reap_root_s` (fast connect restore expiry; 65535 the build's
  240 s) are rows of the same page. The root's heap / least heap (`AT+WSIOSTAT?`, Interface's root line) and its side
  of each hop-1 node's link (`AT+WSTAINFO`: the nodes table's **Root side** column, the node panel) are polled every
  60 s / 300 s (Control -> Node poll; root-local, no air time). A test build node's **Field diagnostics** (uplink
  losses and the last one's reason, least heap; the parent choice's scores: CTRL STAT / SCINFO) are read in its panel
  on request only. The root's RX_DROP / TREE_FAIL events go to the event center, its TX_RESULTs onto a send's rows.
  A node's key (scope `node`) is not shown and not taken here (400 `NODE_KEY`): the root's `AT+WSIOCFG` does not
  reach the nodes. The nodes' own values go over sample_wsio_tree's CTRL CFG (op 0x1b): a node's panel has a
  **Settings** block - beacon-loss detection, BSS max idle, the beacon intervals (parent / own relay), Smart
  Connection's sig_min / sig_margin / sig_dead / parent choice, acked_dead_n, keep_alive_max_s, tree_lost_s, fast
  connect, the BSS max idle the parent gave, the time since the parent's last beacon, and the node's own saved fast
  connect / relay max children for its next boot (CFG status 0x87..0x8a; the saved fast connect also written under "The
  node's own saved settings", one node at a time, -1 erasing it; the relay max children read only) - each with when it was read, **Read now** to ask the node, a value saved for the node's next start shown
  "after next start"; **Settings -> Nodes -> Node values -> Tree settings** writes them (plain-language groups
  "Keeping the connection" / "Roaming", the whole list under **Advanced**; one node / a group / every node; the exact
  frames in the preview; to every node one node at a time with a result per key, or as broadcasts that no node
  answers and **Read back** afterwards; a read is always one node at a time). Values out of range and the keys a node
  does not take remotely (oui, acked_uplink, disc_mode, bi_ofs_min/max_tu) are refused before anything is sent; a
  warning stays next to beacon_loss_min_ms = 0 (beacon-loss detection off, from the node's next start) and
  acked_dead_n = 0 (the uplink-dead rule off, at once) - with both off a node stays on a dead parent until that
  parent's BSS max idle drops it or the node reboots. The values are kept in memory and in the session recording.
  The tree settings: `GET /api/settings/keys` by group (Network, Fast Connect, Tree, Canopy; Advanced
  = the adapter, read / write forms, keys the root lists that the table does not know and table keys the root did
  not list). A row is a label, the value (number with range, switch, enum select, OUI) and the key name; the key's description, range, default, when it acts and its scope are in the
  `?` tooltip. A changed value gets an amber border and `old → new`; the header counts the changes, **Revert**
  drops them and **Apply** runs `POST /api/settings {changes, dry_run: true}` and shows the commands and the
  server's warnings before sending. The bar at the bottom shows those commands while you type (invalid values are
  marked on their row). A key with `available: false` is read-only. Profiles: save the current non-default values
  under a name, load one into the pending changes (then Apply as usual), delete.
  **Alerts** (the last tab, P4): the alert rules (node gone > N min, online nodes < X, root down, FOTA failed, reboot
  burst, RSSI < Y) with their switch, condition, severity and actions (toast, browser notification, webhook, e-mail),
  **Add rule** / edit / **Test** / delete (confirmed), the browser's notification permission, the SMTP settings and the
  webhook / e-mail log (docs/api.md "Alert rules").
* **Nodes**: every node (and every labelled MAC) with its label, groups, note, status, hop and when the label was
  changed; search (MAC, label, group, note), sort by any column, a group chip filters the table. A row opens its
  label dialog (label, groups as chips with the known groups suggested, note; Delete, Show on map, Save). **Import
  CSV** (`mac,label,groups,note`, groups `;`-separated) previews the result per mode (merge / replace all) and the
  bad lines before anything is written; **Export CSV** downloads `GET /api/labels/export.csv`.
* **Control**, three tabs (the last one picked is remembered):
  * **FOTA chain** (`/api/fota/job`, docs/api.md): an image from the Firmware library, the targets (every node,
    label groups, or nodes found by label / MAC / group / note, with the count and the hop split; offline nodes only
    when asked), the slots (Relay / Level / —), passes, reboot spread, and under Advanced the rest of the FOTA tool's
    options; one backend (the Canopy FOTA session, this host as its sender over the root's AT link; the backend's
    value `wsio` names that link and is kept) on every root, the simulator included.
    **Preview** shows the plan, the estimate and the commands; **Start** shows them again in a
    confirm dialog. Running: the step stepper (targets, prepare, broadcast, repair, apply, restore, census), a
    progress bar that follows the step (chunks of the pass,
    nodes in repair / apply, then the waits), complete / ETA / pace / tx err / NACK / round, the per-hop table
    (targets, answered, median / p25 / p75 of the chunks held, complete), **Skip step** and **Abort** (both
    confirmed), the job log, and when it ends the apply / census results with the nodes that did not update, which
    **→ targets** puts back into the picker for another run.
  * **Send** (`/api/send`): the same target picker, an action (ping, reboot, clean, MCS, light on / off, report, raw
    hex; one this root's firmware lacks is disabled with the reason), unicast or broadcast (an ATCMD root with
    `AT+WSIOBC`: one reliable broadcast to every node, All only, only frames no node answers - light on / off (SET
    with its no-ACK flags byte: a node of older firmware ignores it and ACKs), a raw no-ACK CTRL here, the report
    setting and a tree settings write from Settings > Node values; rows `bcast` / `bcast_partial` / `bcast_unknown`
    from the root's BC_DONE, never "ok", never resent; a sample root or an older ATCMD image: disabled with the reason),
    **Preview** (the exact commands), **Send** (confirmed for reboot, raw or more than 20 nodes), a result per node (ok / no ACK / refused / send failed, and its **Tries**) and **Resend
    failed**. **Resend** (0..5, the default from `[app] send_resend`, 0 when unset): after the ACK wait the nodes
    still without an ACK (or whose send failed) get the command again, up to that many more rounds, each with the
    same ACK wait for its nodes; the send ends early when none is left, an ACK of any try counts, Cancel stops it
    before the next round, the state shows the round. Unicast only, and only where a second command is harmless or
    checked: ping / node info, light, report, MCS; the SDK reboot / clean (ATCMD root) only to a node whose
    node info then says it did not reboot. Never a broadcast, a raw frame, the app reboot or a clean
    without reboot ("once", with the reason). Next to it the **Node poll**: interval (0 = off), Set, Poll now, the
    command and the last poll.
  * **Root FOTA**: an ATCMD root's own firmware over its link (`/api/rootfw`, `AT+WSIOFWUP`; the simulator's root
    takes it too); not on a sample root (cli: its reason shown): re-flash it by cable.
* **Firmware**: the image library (`/api/fw`): name, size, FWID, md5 (CRC-32 in the tooltip), whether it fits the
  Canopy FOTA of the chain (2048 chunks of 1024 B; its chip reads `Canopy FOTA`), upload time and a note (click to edit); upload by the button or by dropping `.bin` files (at most
  4 MiB; an existing name asks before replacing), delete with a confirm.
* **Planner** (P6, `#/calc`, docs/api.md "Planner"): nodes, max hop, relays, beacon interval, report period, slot width
  W, FOTA image and chunk (1031 B on the air), passes - as slider + number - and cards with the tree report latency
  (hop x W), the report slot occupancy and spread, BSS max idle, tree lost (with the beacon loss), the FOTA broadcast by
  level slots and by relay slots (a chunk, one pass, all passes; the faster one marked; the bench and field references
  they were checked against) and the rekey time; each card's `?` gives its formula. **Fill from the tree** takes nodes,
  relays, the deepest hop and the period from the tree shown; **Settings preview** loads the recommended settings into
  Settings as pending changes (previewed there with `dry_run`, applied from there). The models are
  `canopy/planner.py`, pinned by `tools/test_planner.py`.
* **Login and roles** (P6, docs/api.md "Login and roles"): `[auth] mode = none` (default) as before; `basic` asks for a
  login first (the first visit: the admin password; or `python3 -m canopy --add-user NAME`). Viewer reads, operator
  also sends / polls / previews settings / edits labels, snapshots and floor plans, admin does the rest; a control the
  role may not use is dimmed and says which role it needs. Settings -> **Users** (admin): users, roles, passwords, API
  tokens (shown once).
* **Audit** (P6, Settings -> Audit, admin): every change and every refused request - time, user, address, action,
  target, a masked summary, the answer - with date / user / action filters, Load more and Export CSV
  (`data_dir/audit/YYYYMM.jsonl`, 12 months, 50 MB).
* **Backup** (P6, Settings -> Backup, admin): download a zip (labels, profiles, alert rules, floor plans with or without
  images, snapshots, users, sites, whitelist, the config; passwords masked or not); restore: pick a zip, see each item
  against what is here (new / differs / same), tick the ones to write, confirm - the current state is saved to
  `data_dir/backups/` first.
* **Sites** (P6, `#/sites`, docs/api.md "Sites"): other roots' Canopy (`[sites]` in the config or **Add site**), a card
  each (reachable, root link, online / stale / gone, FOTA, unread events), **Open** = every view talks to that site
  (through this Canopy, with the site's token) until another is picked in the navigation; this Canopy's login, users,
  audit, backup and the Planner stay its own.
* **Phones** (P6, up to 768 px): a top bar (view, search, bell, more), the views as a bottom tab bar, the rest of the
  navigation in a sheet behind "more", one column, the map's side panel as a bottom sheet, tables as cards, the
  palette and dialogs full screen, 44 px touch targets; pinch / drag on the map (drag to a new parent is mouse only).
* **Log**: the console stream (only `@C`, pause, clear) and one raw line to the root (`POST /api/console`, the
  root's own dialect; ↑ / ↓ recall).
* **Search palette** (Ctrl+K / Cmd+K, `/` outside a text field, or Search in the navigation): nodes by MAC, label,
  group, parent, note or IP (terms ANDed; `hop:2`, `g:east`, `p:N03`, `m:<mac>` ask one field), groups (highlight on
  the map), views and commands (root start / stop / restart, settings preview, language, theme, time zone, fit /
  reset view, labels CSV, tour); ↑ / ↓ / Enter / Esc, the last picks first while the field is empty.
* **Guided tour**: six steps (interface, connect, tree map, node panel, settings, control) shown once per browser,
  again from **? Tour**; Esc skips, ← / → move.
* **Tree map** = the console of before:
* **KPI strip**: online / stale / disconnected / unseen, worst link, roamers (1 h), reports/min, seq loss;
  sparklines from the server's 15-s history; the worst-link and roamer tiles jump to that node.
* **Map** (primary surface, ~70 vh, drag the splitter below it): radial (the default; the layout picked last is
  remembered) or tidy tree layout, either one grouped by room while the nodes have rooms. Node glyphs
  are sized in screen pixels (a leaf is always ≥ 14 px, a relay 16–28 px ∝ √descendants, hop-1 relays a
  little larger) with a ≥ 28 px invisible hit target and a hover ring, whatever the zoom; small trees get
  bigger glyphs. Above 60 nodes the resting view shows relays only, each with a badge counting its hidden
  leaves; clicking a relay opens its leaves and fits them, the badge or a double-click collapses a whole
  subtree, **Expand all** / **Reset view** / **Collapse to hop N** set the state globally, and **Focus**
  (Node panel) shows one relay's subtree alone. Hop-1/hop-2 nodes are always labelled, deeper relays from
  medium zoom, leaves when zoomed in. Layout spacing is in pixels so nodes never overlap; a tree wider than
  the view is anchored on the root and panned (**Fit**, **Fit selection**, zoom slider). Edges are coloured
  by RSSI band, width by child count, dashed when the child is stale / disconnected; hover tooltip; search
  highlights and fades the rest. A node shows its label or its MAC (**Label | MAC** in the toolbar, remembered) and a
  dot in its first group's colour; the group chips under the toolbar highlight a group (several: any of them,
  together with the search) or hide it (its nodes fade out, its table rows go). **Hop bands** in every layout: a band
  per hop between dashed boundaries, each node wholly inside its hop's band (radial: equal-width rings, a node's
  radius inside its band by its RSSI to its parent, weaker = farther out; a corridor at 9 o'clock kept free of nodes),
  "hop N" inside the band where no node is (the radial corridor, the tree's left gutter; hidden when the band is
  thinner than the label on screen or the spot is taken; part of **Fit**). A click focuses a node (a thin ring, a name
  card, its parent candidates with their RSSI, the rest slightly dimmed); **Ctrl / ⌘ / Shift + click** adds or removes
  nodes of a focus set (the panel follows the latest; **Fit selection** takes the set; Esc or an empty click clears;
  a focused node gone from the state drops out, the latest survivor taking the panel); a node hovered 150 ms shows its
  parent candidates lighter (no request: the state's neighbors). Auto-fits on load and after a topology change (unless
  you zoomed in the last 30 s). Rendering is keyed d3 joins; a change of scale re-places the node glyphs, the hop
  labels and the focus overlay once per frame, a pan only moves the view.
* **Side panel** (collapsible): Summary (runtime, worst links, roamers, longest path, versions), Node and Health.
  Node has its tabs: **Overview** (groups and note under the
  name, the Canopy pill, **Label · groups · note** editor with the **No Canopy** switch, Ping / Read info / Reset /
  Focus, **Send…** / **FOTA…** = Control with this node as the target, Unpin, the node's MCS, all fields, the AT
  path's `ext` fields, neighbor parents, event timeline), **History** and **Diagnose** (ping N times: loss, RTT min / median / avg / max, a histogram; the path to
  the root with each hop's link RSSI and when it was last heard; RSSI / SNR sparkline of the last 15 / 30 / 60 min;
  "why did it drop": the last 24 h's left / gone / parent lost / reboot / beacon-loss joins with the parent and RSSI at
  the time). **Health**: the nodes with the most disconnects, the weakest links and the most reboots. The map toolbar
  has the search (Enter centres the map on the first match).
* **Drag to a new parent** (P4): drag a node onto a relay or the root (valid targets highlighted, others faded; Esc
  cancels), confirm (parent before → after, hop change, the nodes that move with it, once / pin), sent as
  `POST /api/node/<mac>/parent`, on an ATCMD root `AT+CANOPYPARENT` to a node whose firmware takes it (its node info's
  caps bit 2; otherwise the dialog says why and Move is disabled); the node answers taken (a parent it did not hear: probed first, dropped if it does not answer) / refused /
  unknown parent (a firmware without the directed probe only).
  A pinned node shows its pin in the node panel (**Unpin** there) and in the Nodes table; the simulator moves the node
  too (docs/api.md "Move a node").
* **Simulator** (`--sim`, Interface -> Simulation or `POST /api/sim`, `[interface] adapter = sim`,
  `nrc-canopy-install.sh --sim`): an ATCMD root run in process (`canopy/sources/atroot.py`) behind the at_uart
  adapter's parsing and request code (`canopy/sources/atsim.py`), over a simulated multi-hop tree. The link itself is
  the simulator's: it replaces the adapter's `open`, `close`, `relink`, `_write_line`, `send_data` (its own raw path,
  no `AT_DRAIN_S` wait) and `_link_up`, so the serial reader's binary-skip path and the data-mode write
  (`AT+WSIOSEND` then the bytes) are not exercised, and its tree answers in hex always - after a root reset too,
  where a real root comes back in binary RX mode until the host sets `AT+WSIORXMODE=1` again. `--sim-nodes N` sets the nodes
  (default 30, 2..200, the root one of them; `[canopy] sim_nodes`); each node sends a LINKSTAT report every period
  (`--period`, 15 s on `--sim`), the tree goes up to hop 4, nodes roam now and then and reboot, a few go stale, a few
  run another application and one is built without the Canopy module. It speaks only the current AT dialect, so the
  polls, the node info and controls, the parent control (a parent the node has not heard is taken, probed and
  dropped later when it does not answer), Send, the settings, root start / stop / restart, the FOTA chain (through
  the AT link, against simulated nodes) and the Root FOTA (`AT+WSIOFWUP`) work on it as on a real root.
  `POST /api/sim/rootreboot` (or `ATZ`, or a root firmware update) resets its root: the tree drops and joins again
  hop by hop. What it simplifies (no radio model, no alerts, ...) is listed in its docstring.
* **Bottom panel** tabs (tree map): Nodes (sortable table, STA/AP/BR MAC toggle, CSV export), Unconnected
  (whitelist entries not online, whitelist upload/download).
* One token set (cool neutral scale, one accent, semantic status colours shared by pills, chips and map
  edges), dark by default with a light theme, visible focus rings, `prefers-reduced-motion` respected; real
  `<button>` / `<label>` controls, modal dialogs on `<dialog>`; laid out for 1280 px, usable down to 1024 px, and a
  phone layout up to 768 px.
* **Strings**: `static/i18n/ko.json` and `en.json` (flat `area.name` keys, `{var}` placeholders; markup uses
  `data-i18n`, `data-i18n-title`, `data-i18n-placeholder`, `data-i18n-aria`). Data (log lines, commands, MACs,
  versions) is shown as it comes; the server's errors and settings warnings are worded from their `code` / `codes`
  (`code.*`), the English sentence kept as the tooltip. `python3 tools/check_i18n.py` (and
  `tools/test_i18n_keys.py` in the unit suite) checks that both files have the same keys, every key the UI uses and
  no key it does not use (the keys built from a prefix are listed there, each with where it is built).

## Run

Python 3.7 or later, stdlib + pyserial (`python3-spidev` is optional and only probed).

```
python3 -m pip install -r requirements.txt                # pyserial only
python3 -m canopy --sim                                   # demo: a simulated ATCMD root and a 30-node tree
python3 -m canopy --serial /dev/ttyUSB0                   # a sample_wsio_tree root's console (cli adapter), 115200
python3 -m canopy --adapter at_uart --serial /dev/ttyAMA0 # an ATCMD WSIO root on a UART
python3 -m canopy --config canopy.conf                    # adapter, ports, data dir from an ini (below)
python3 -m canopy --replay sessions/20260924-101500.jsonl
python3 -m canopy --config canopy.conf --add-user admin   # a login ([auth] mode = basic), then exit
```

Then open <http://127.0.0.1:8090/>. `python3 -m canopy` options: `--port 8090` (the HTTP port; `--http` too),
`--serial DEV`, `--adapter cli|at_uart|at_spi`, `--log-port DEV` (a second UART read into the log), `--baud N`
(default 115200), `--config FILE` (default `/etc/nrc-canopy.conf` when it exists), `--data-dir DIR` (sessions,
counters, whitelist, profiles; default this checkout), `--period <s>` (report period; default 300, sim 15),
`--sim-nodes N` (2..200, default 30), `--sim-seed N`, `--replay-rate`, `--replay-loop`,
`--no-record`, `--bind 0.0.0.0` (to reach it from another machine), `--theme light|dark` (initial theme; default
dark). A command-line option wins over the config file. The navigation's theme toggle is remembered per browser
(localStorage) and overrides `--theme`. If **Connect** fails with "could not open port", something else (a capture
script, a terminal) still holds the port -- close it first.

`canopy_server.py` still runs with the options of before (`--port COM12` = the root's UART, `--http N` = the HTTP
port), e.g. on the Windows bench PC: `py -3 canopy_server.py --port COM12`. Its default HTTP port is now 8090.

The config file (`packaging/nrc-canopy.conf` is the annotated template): `[server] port bind hosts theme`,
`[interface] adapter port baud log_port` (+ at_spi's `console console_args fifo log`, `tree_poll_s`),
`[canopy] period record sim_nodes` (a `psk` key of before is ignored), `[record] keep_days max_mb min_free_mb` (the session recordings' caps),
`[paths] data_dir`, `[history] enabled days max_mb rssi_step_db` (the link history), `[root]` the SoftAP an AT root
starts with (+ `auto_start auto_start_after_s auto_start_tries auto_start_retry_s auto_start_cooldown_s`: the SoftAP
started again when the root comes up without it and was last wanted running - docs/api.md "Root SoftAP auto-start"), `[auth] mode session_hours` (login), `[audit] keep_months max_mb`, `[sites] name = URL [token]`.

**Interface adapters** (docs/adapters.md): `cli` = a `sample_wsio_tree` root on its console UART (the sample image
with NVS `system_role softap`; its `wsioh` host interface, turned on by Canopy at connect); `at_uart` = an ATCMD root
built with `ATCMD_WSIO=y` on its AT UART; `at_spi` = the same root on a Raspberry Pi's HSPI, through `wsio-console`.
On every adapter the nodes come from the SDK node info, sample_wsio_tree's LINKSTAT frames and the root's node table;
the Node FOTA runs as the FOTA chain job (docs/adapters.md "FOTA chain") and sends use the SDK node control and the
app CTRL. A sample root has no root start / stop / restart, Root FOTA, Root AP settings, fast connect setting or
parent control (each shown unavailable with its reason), nor the tree-wide broadcast (an ATCMD root's `AT+WSIOBC`).
`tools/fake_atroot.py` fakes an ATCMD root and `tools/fake_sampleroot.py` a sample root's console for work without
hardware (`--fota`: their nodes answer a FOTA job).

### Raspberry Pi (deb)

```
packaging/build_deb.sh                         # -> dist/nrc-canopy_<version>_all.deb (needs dpkg-deb)
sudo apt install ./nrc-canopy_<version>_all.deb   # Depends: python3 (>= 3.7), python3-serial
sudo nano /etc/nrc-canopy.conf && sudo systemctl restart nrc-canopy
```

It installs `/usr/lib/nrc-canopy` (package + UI), `/usr/bin/nrc-canopy`, the service `nrc-canopy` (system user
`nrc-canopy` in `dialout` / `spi` / `gpio`), data in `/var/lib/nrc-canopy`, and listens on `0.0.0.0:8090` (8080 is left to
other host programs). By default the API has no login (`[auth] mode = none`): on an untrusted network set
`[auth] mode = basic` (first visit: the admin password - from another computer with the one-time setup token of
`sudo journalctl -u nrc-canopy | grep "setup token"`; or `sudo -u nrc-canopy nrc-canopy --add-user admin`) or
`bind = 127.0.0.1`. Whatever the login, a write must come from this Canopy's own page or a script (another site's
page is refused: Origin / Sec-Fetch-Site), be `application/json` (uploads: their file type) and name this Pi in its
Host (a DNS name of it goes into `[server] hosts`): docs/api.md "Request rules". Scripts: `curl -H 'Content-Type:
application/json' -d '{...}'`, also for a DELETE.
`/etc/nrc-canopy.conf` holds the root AP's password (`[root] password`) and is installed `0640 root:nrc-canopy`;
the API never answers with it (`"****"`).

You can also pick the adapter, port and baud in the **Interface** view and press **Connect** (this replaces the
current source, including a running simulation). The form follows the live source's port and baud.

Received lines are normalised once before any matcher: ANSI colour codes and a leading CLI prompt
(`[4] 187386279 nrc7394_standalone_xip>\x1b[0m`, which the root glues in front of the next plain line) are
removed, as are loader `.` marks glued in front of it; the session file records the normalised line.

Linux/WSL works the same with `python3` and `/dev/ttyUSBn`.

## Data source

Canopy keeps what it hears as `@C {json}` lines, the console format of the Canopy root of before
(`docs/canopy_protocol.md` of the SDK): the adapters build them from the root's AT answers and URCs (`+WSIONODE`,
the nodes' LINKSTAT frames, app CTRL ACKs; docs/adapters.md), one per report / event / ACK, with only the fields
the frame carried, and a recording holds them:

```
@C {"t":"rep","seq":12,"mac":"..:01","hop":1,"bssid":"..:00","rssi":-60,"snr":20,"ch":3,"kids":2,"roam":0,"up":1234,"heap":210,"ver":"1.2.3.0","macs":"sta|ap|br","ip":"10.0.0.5"}
@C {"t":"ev","seq":13,"mac":"..",<report fields>,"ev":"roam","pbssid":"..","prssi":-78}
@C {"t":"ack","mac":"..","cmd":"app_ctrl","aseq":14,"res":0}
```

* `mac` = node STA MAC (the key). `macs` = `sta|ap|bridge`; the AP MAC is all-zero on a leaf, and it is
  what children report as `bssid`. The root never reports itself, so it appears as a placeholder keyed by
  its AP MAC (give it a whitelist row with that MAC to label it).
* Tree: every REPORT/EVENT carries `"path":"3.1.7"`, the
  AID path from the root's child down to the node's own AID (≤ 8 elements; omitted while not known or
  without Smart Connection). The parent is the node whose path is this one minus the last element; a
  length-1 path hangs off the root (empty path). When `path` is present it is authoritative; otherwise (older
  firmware, or the path's parent has not reported yet) the parent is inferred from `bssid` → a node's AP MAC.
  The table's Path column and the node card show the path; the drawer says which rule placed the node.
* `ch` = uplink S1G channel (omitted while not known, never 0), `kids` = STAs on the node's SoftAP (absent
  on a leaf), `heap` in KiB, `up` wraps after 49.7 days, `hop` -1 = detached (also without Smart
  Connection). `br == sta` when the node has no lwIP bridge. `seq` is the sender's frame counter on every
  line; gaps are counted as missed frames.
* `ev`: join (`reason` 0 unknown [no Smart Connection evidence], 1 boot, 2 beacon loss, 3 deauth, 4 roam),
  roam (`pbssid`, `prssi`), reboot (`reason` = reset cause, `pup` = previous uptime), alert (`code` 1 =
  parent lost, `val` = outage s). After a boot the order is JOIN (reason 1) then REBOOT right after
  it; together they stand in for the first REPORT. An EVENT line also carries the REPORT fields, so it
  refreshes the node like a report does.
* `ack` answers an app CTRL (`aseq` its seq, `res`) or an SDK node control (`op`, `res`); Send matches it to the
  row it sent. A recording of the Canopy root of before has lines no root sends now: its `scan` lines (SCAN_RESP),
  FOTA session lines (`fota`, `nack`) and a node's FOTA `ev` (`fst`) are only logged.

Lines without `@C {` are plain log (a prefix before `@C ` is tolerated) and only shown in the log pane.

Every console line is appended to `sessions/<timestamp>.jsonl` (`{"ts","raw","t"}`); those files (or a
plain text capture) can be replayed with `--replay`. They are kept 7 days and 100 MB at most, and the recording stops
(an event-center warning) while `data_dir` has less than 200 MB free (`[record]`, docs/api.md "Session recordings").
A replay reads a recording's `@C` lines and `wsio tree` rows as the live run did; the Canopy root of before's
own text in an old recording (`canopy stats`, nonce lines, the `[CANOPY] started as root` banner,
`[CANOPY] fota: ...`, `FOTA LOAD ...`) is only logged.

## SDK node info vs app features

What Canopy reads from a node and what it can make it do comes from two layers:

* **SDK** (every node, whatever its application): the WSIO tree service's node info and control. Canopy's poll asks
  each node (`AT+WSIOTREE="<mac>"` on an ATCMD root, `wsio info <mac>` on a sample root's console) and shows its fw,
  boot count, boot reason, uptime, free heap, TX MCS, AID path and FOTA state; `ping`, `reboot`, `clean`,
  `clean_noreboot` (Send) and the FOTA chain's reboot watch and census use the same service. On an ATCMD root the
  node's MCS too (`AT+CANOPYNCTRL="<mac>",3,<mcs>`: a fixed MCS 0..7 / 10, or RC = rate control; saved in the node's
  NVS): a node's detail sets one node, Settings -> Nodes every node, one node at a time with a gap (never a group
  frame); the node table's MCS column is the last TX MCS (the small number: the setting the node last took).
* **App features** (sample_wsio_tree's own application frames only): `light_on` / `light_off`, the raw app frame, and
  the LINKSTAT poll. Offered only when the config says the nodes run that application:
  `[app] controls = light` (the deb's config, also what a config without the key means: the nodes run sample_wsio_tree's light; `none` for another node application), `[app] linkstat_poll = 1` to poll by
  LINKSTAT instead of the node info. `[app] send_resend = N` (0..5; empty: 0) is the Send card's Resend default.

**The node application contract** (any node application): call `nrc_wsio_tree_set_identity(fw_id, boots)` once at start (and,
optionally, `nrc_canopy_set_nctrl_hook()` to run reboot / clean itself, and the SDK FOTA receiver's hooks). That is
all Canopy needs to show the node's fw, boots, boot reason, uptime and heap and to reboot, clean and FOTA it. Light
and the other app features are the sample application's and stay off for such a node (docs/adapters.md "SDK node info
vs app frames", docs/api.md "Send").

**A root built without the Canopy module**: the node controls (reboot / clean / MCS: `AT+CANOPYNCTRL`, `canopy
nctrl`) and the parent control (`AT+CANOPYPARENT`) are the module's, so such a root has none of them. Canopy tells it
from the node info answers the root prints anyway - 23 fields with the module (an older Canopy root 18..22), the tree's
13 without - and sends no command of its own to ask. Until an answer says so it takes the root to have the module, as
before; once known without, those controls are off with one reason (`root_no_canopy`: the Send actions, the node
panel's MCS, Unpin and Reset - unless the reboot goes as the app CTRL -, the move dialog), while the node info
(`ping`), the app CTRL and the FOTA chain work as before. A root reset or a new link makes it unknown again. A bare
`ERROR` to an `AT+CANOPY*` command (a sample root: the console's own `Unknown command: canopy`) reads "the root does
not know this command: built without Canopy, or older firmware" (docs/adapters.md "A root without the Canopy
module").

## State model

* Node status: `online` if a report arrived within 3 x period, `stale` after 3 x, `disconnected` after 6 x,
  `unseen` for whitelist entries that never reported, `unreported` for a node the root lists (`AT+WSIOTREE?`,
  `wsio tree` rows) that has sent no report here yet: placed in the tree from those rows (AID path, parent STA or
  BSSID, hop, rssi). The period is `--period` / `[canopy] period` (`POST /api/settings {period}`, 1..86400 s).
* Tree: parent = node whose AP MAC equals this node's `bssid`; unknown parents become a dashed placeholder
  node. Placement is cycle-safe.
* Whitelist: CSV `mac,label,location,group` uploaded from the Unconnected panel (or `POST /api/whitelist`);
  persisted in `whitelist.csv`. In `--sim` the simulated nodes' names (the root and every node, not saved) are
  loaded while there is no whitelist.

## Node commands (the Canopy CTRL of before)

The signed Canopy CTRL of before (`canopy ctrl <hex>`: an HMAC tag and a nonce; PING / RESET / MON_CFG / SCAN_REQ /
SEARCH), its nonce sync (`canopy stats`, `canopy nonce`, **Sync nonce**, `--nonce`, `POST /api/nonce`) and
`POST /api/cmd` went with the Canopy root of before. Nodes are controlled by the SDK node control
(`AT+CANOPYNCTRL`, `canopy nctrl` on a sample root), the parent control (`AT+CANOPYPARENT`) and sample_wsio_tree's
app CTRL (`[app] controls`), all through `POST /api/send` and the node panel (docs/api.md "Send").

Removed with it (stage 6), not kept for the clients of before: `GET /api/state` `nonce`, `nonce_seen`,
`nonce_sync`, `commands`, `period_codes`, `psk_set`; the capabilities `canopy_ctrl`, `nonce_sync`, `fota`; the
settings key `psk` (`[canopy] psk` and the old `{period, psk}` body: ignored; `changes.psk`: 400 unknown key;
`--psk`: unknown option); the Send actions `mon_on` /
`mon_off`; the FOTA job's `sim` key; `/api/fw` `ota.canopy`; a node's `last_scan`; the audit actions `nonce`, `cmd`.
An old `canopy_state.json` in `data_dir` is neither read nor removed; an old config with `psk =` starts as before.

## API

`GET /api/state` full snapshot (nodes, tree, summary, source) -- `GET /api/events?since=N&wait=20`
long-poll of parsed lines and log -- `GET /api/node?mac=` per-node detail with event history --
`GET /api/ports` -- `POST /api/send` (docs/api.md "Send") -- `POST /api/connect {port, baud}` --
`POST /api/disconnect` -- `POST /api/sim` -- `POST /api/sim/rootreboot` -- `POST /api/settings {period}` --
`GET|POST /api/whitelist` (`?format=csv` to download) -- `GET /api/sessions`. Removed (404 now, docs/api.md
"Endpoints"): `POST /api/cmd`, `POST /api/nonce`, `GET /api/fota`, `POST /api/fota/upload|load|cmd|clear`.

The WebUI endpoints (interfaces, connection with adapters, raw console lines, root control, tree settings and
profiles, labels and groups, the firmware library, the FOTA chain job, sends and polls, targets, the Canopy flag, the
parent move, Diagnose / Health, the event center, the alert rules, P5's link history, replay, snapshots / diff and floor
plans, P6's Planner, login and roles, audit log, backup / restore, sites and session recordings, the error codes)
and the contract of every one of them: [docs/api.md](docs/api.md).

## Files

```
canopy/                    backend package (python3 -m canopy)
  main.py config.py paths.py    command line, ini config, data / static dirs
  model.py protocol.py          state model (ingest, snapshot), wire formats
  labels.py                     node labels / groups / notes (data_dir/labels.json, CSV)
  httpd.py api.py               HTTP routing, the WebUI endpoints and their codes (docs/api.md)
  cfgkeys.py data/              the tree settings' key table (wsio_cfg_keys.json)
  rootap.py                     Settings -> Network: the root SoftAP's fields, their AT commands
  fwlib.py                      the firmware library (data_dir/fw, md5 / CRC-32 / CANOPY-FWID)
  fota_at.py fota_link.py       the Canopy FOTA session as a library, its links (wsio-console, raw AT)
  fota_job.py targets.py        the FOTA chain job (the Canopy FOTA session), target selection
  control.py                    sends (CTRL to nodes, ACKs per node) and the node poll
  evcenter.py alerts.py         the event center (normalised events, read marks, CSV) and the alert rules (alerts.json)
  diag.py                       Diagnose (path, link history, why it dropped) and Health
  history.py snapshots.py       P5: the link history (recorder, fold, frames, pages, daily, series, session replays),
                                saved snapshots and the diff's CSV
  floorplan.py                  P5: floor plans (data_dir/floorplan: images, node positions, CSV)
  planner.py                    P6: the Planner's models (report latency / slots, idle, tree lost, FOTA pass, rekey)
  auth.py audit.py              P6: login and roles (users.json, sessions, need()), the audit log (audit/YYYYMM.jsonl)
  backup.py sites.py            P6: backup zip / restore, other roots' Canopy (summary, the proxy)
  recorder.py                   P6: the session recordings' caps and the free-space floor
  adapters/                     cli, at_uart, at_spi (docs/adapters.md)
  sources/                      serial reader, replay, the simulator (atsim.py: the ATCMD root of atroot.py
                                in process + the tree), the simulated Canopy FOTA net (sim_wsio.py)
canopy_server.py           compatibility entry point (the options of before)
static/                    the UI: index.html, style.css, i18n/{ko,en}.json and js/ (ES modules):
  js/main.js                    boot, navigation, hash router, state / connection / event loops
  js/core.js i18n.js dialog.js  helpers and shared state, t() / errText() (server codes), the confirm dialog
  js/map.js log.js fota.js      tree map (KPIs, d3 map, side panel, tables), log + raw console, Root FOTA (Control)
  js/labels.js palette.js       labels / groups (map filter, node editor, Nodes view), search palette (Ctrl+K)
  js/iface.js rootctl.js        Interface view, root start / stop / restart
  js/settings.js tour.js        Settings view, guided tour
  js/rootap.js                  Settings -> Network (the root SoftAP's form)
  js/fw.js chain.js send.js     Firmware view, Control: FOTA chain, Send + node poll
  js/targets.js                 the target picker (every node, label groups, nodes by search)
  js/diag.js events.js alerts.js  node Diagnose + Health, the event center + bell + notifications, Settings -> Alerts
  js/history.js replay.js       P5: the node History tab and the daily chart, the Replay view
  js/diff.js treeview.js        P5: Compare + saved snapshots, the read-only d3 tree both draw
  js/floor.js                   P5: the tree map's Floor plan mode
  js/overlay.js                 the focused nodes' overlay (ring, name card, parent candidates + RSSI; Ctrl / Shift +
                                click focuses several; a hovered node's candidates lighter) both maps draw
  js/planner.js js/auth.js      P6: the Planner, login / roles / user chip / Settings -> Users
  js/audit.js js/backup.js      P6: Settings -> Audit, Settings -> Backup
  js/sites.js js/mobile.js      P6: the site picker and Sites view, the phone layout
  vendor/d3.v7.min.js           d3 7.9.0 (served locally; source and sha256 in vendor/README.md)
docs/                      api.md, adapters.md, screenshots
packaging/                 build_deb.sh, nrc-canopy.conf, nrc-canopy.service
tools/                     gen_cfg_keys.py (key table from NRC_MACSW), fake_atroot.py (an ATCMD root without HW),
                           check_i18n.py (both string files: the same keys, every key the UI uses, none unused;
                           test_i18n_keys.py runs it in the suite),
                           test_*.py (python3 -m unittest discover tools: source switch, labels, API codes,
                           AT adapters: masking, root control, replies, poller; firmware library over HTTP; FOTA
                           chain job on the simulated net: done / abort / skip / busy, targets, AT link
                           translation, sends and polls; P4: Canopy flag and monitor-only targets, parent move 501 /
                           sim, Diagnose / Health, event center filters, alert rules and their actions; P5: history
                           records / left / link down / restart / retention and cap, fold, pages, daily, series, frames,
                           a session as a source; floor plans: images, refused SVGs, one floor per node, CSV, HTTP + CSP;
                           snapshots and the diff; P6: the Planner's models, roles / sessions / tokens / the audit
                           over HTTP, backup and restore, sites and the proxy between two servers, the recordings'
                           caps), fake_history.py (synthetic days of history, the disk use per day)
sample_whitelist.csv       example whitelist
sessions/                  recordings (created at runtime, git-ignored; so are whitelist.csv,
                           profiles/, labels.json, root_conf.json, fw/, alerts.json, history/, snapshots/, floorplan/,
                           users.json, sites.json, audit/, backups/ - the deb keeps them in /var/lib/nrc-canopy)
```
