# Canopy API

HTTP + JSON, served by `python3 -m canopy` (`nrc-canopy` in the deb) on port **8090** by default, next to the
static UI. No login by default; `[auth] mode = basic` adds users and roles (see [Login and roles](#login-and-roles)),
and every change is written to the [audit log](#audit-log). The code: `canopy/httpd.py` (routing, the role check, the
audit, the site proxy), `canopy/api.py` (the WebUI endpoints below), `canopy/model.py` (state, CTRL, FOTA).

Conventions:

* Request bodies are JSON objects (`Content-Type: application/json`); every write (POST / PUT / DELETE) sends that
  header, an empty one too (`curl -X DELETE -H 'Content-Type: application/json' ...`); see
  [Request rules](#request-rules).
* Every response is JSON with `Cache-Control: no-store`. Errors carry `"error"` (a sentence) or, for a validation
  failure, `"errors": {field: reason}`, and next to it a machine `"code"` (see [Codes](#codes)): the sentence is
  for logs and scripts, the UI words the code in its own language.
* Status codes: `200` done; `400` bad request (validation); `404` unknown path / profile; `409` nothing to send to
  (no root connected, or the UART is busy with a FOTA image load) or another connect / disconnect in progress
  (`BUSY`); `500` an internal error or a data file that could not be written (`WRITE_FAILED`)
  (`{"error": "<Type>: <text>"}`); `501` **the firmware behind the current adapter has no command for this**
  (`{"reason": ...}` - a FW gap, docs/adapters.md); `502` the root was asked and refused / did not answer.
* MACs are lower case `aa:bb:cc:dd:ee:ff` in responses; any case in requests.
* Times are Unix seconds (float) unless a field says `_ms` / `_s`.

## Request rules

Every request passes these before its route (`canopy/httpd.py`), whatever `[auth] mode` is:

1. **Host** names this Canopy (against DNS rebinding): `localhost`, `127.0.0.1`, `::1`, the hostname,
   `<hostname>.local`, the FQDN, the bind address, the names in `[server] hosts` (space / comma separated; `*` turns
   the check off), and with a wildcard bind (`0.0.0.0`, `::`) any IP address. Else 403 `HOST`. A request without Host
   (HTTP/1.0) passes.
2. A **write** (any method but GET) comes from this origin: an `Origin` header, when sent, is this request's
   `scheme://Host` (`null` is refused), and `Sec-Fetch-Site`, when sent, is `same-origin` or `none`. Else 403 `CSRF`
   (in the audit log). curl and scripts send neither and pass.
3. A write carries **`Content-Type: application/json`** - a cross-site HTML form cannot send it without a CORS
   preflight, which this server never answers. Uploads add their own types on their own routes only:
   `POST /api/restore` (application/zip, application/octet-stream, multipart/form-data), `POST /api/fw`
   (multipart/form-data, application/octet-stream), `PUT /api/fw/{name}`
   (application/octet-stream), `PUT /api/floorplans/{name}/image` (image/png, image/jpeg, image/svg+xml,
   application/octet-stream), `POST /api/labels/import` and `/api/floorplans/{name}/import` (text/csv),
   `POST /api/whitelist` (text/csv, multipart/form-data). Else 415 `CONTENT_TYPE`. A request passed to a site
   follows the rules of the path it names there.
4. The **body** is at most 1 MiB, 16 KiB for the requests open before a login (`/api/auth/login`, `/logout`,
   `/setup`), an upload its own (the firmware: 4 MiB + 64 KiB, a restore 64 MiB + 64 KiB, a floor plan image 5 MiB):
   413 `TOO_LARGE` before it is read. A body needs a `Content-Length` (no chunked transfer: 400 `INVALID`).
5. A JSON body is an **object**: an array, a string, a number or what does not parse is 400 `INVALID`.

## Endpoints

| method | path | what | since |
|---|---|---|---|
| GET | `/api/state` | full snapshot: nodes, tree, summary, source (and the console keys kept: below) | console |
| GET | `/api/events?since=N&wait=S` | long-poll of parsed lines and log (wait <= 30 s) | console |
| GET | `/api/node?mac=` | one node with its event history | console |
| GET | `/api/ports` | serial ports (kept; `/api/interfaces` has them too) | console |
| POST | `/api/sim`, `/api/sim/rootreboot` | start the simulator / reset its root (the tree drops and joins again) | console |
| GET/POST | `/api/whitelist` (`?format=csv`) | whitelist | console |
| GET | `/api/sessions` | recordings | console |
| GET | `/api/sessions/<file>`, `/api/log/export` | a recording / the console stream as a file | 11-09 |
| POST | `/api/logport` | one line to the root's debug UART (the log port) and its output | 11-09 |
| **GET** | **`/api/interfaces`** | adapters + capabilities, serial ports, spidev | P1-a |
| **POST** | **`/api/connect`** | connect an adapter (`{port, baud}` alone = cli, as before) | P1-a (extended) |
| **POST** | **`/api/disconnect`** | | console |
| **GET** | **`/api/connection`** | the current adapter, its capabilities and state | P1-a |
| **POST** | **`/api/console`** | one raw line (CLI command or AT command) and its reply | P1-a |
| **POST** | **`/api/root/start`**, **`/api/root/stop`**, **`/api/root/restart`** | root control | P1-a |
| **GET** | **`/api/root/settings`** | the root AP's settings: on the root, saved in Canopy, in the config | 11-05 |
| **POST** | **`/api/root/settings`** | `{changes, dry_run}` / `{forget}`: set / save the root AP's settings | 11-05 |
| **GET** | **`/api/root/channels`** | the S1G channel plan per country (the root firmware's tables) | 11-05 |
| **POST** | **`/api/root/csa`** | `{freq, count, dry_run}`: move the running root SoftAP and its tree to another channel (`AT+WSIO="CSA"`) | 12-16 |
| **POST** | **`/api/root/wsiocfg`** | `{op: save\|load\|reset, dry_run}`: the root's tree settings in its flash (`AT+WSIOCFG="<op>"`) | 12-16 |
| **POST** | **`/api/node/<mac>/stat`** | `{kind: stat\|scinfo}`: a test build node's field diagnostic (CTRL STAT / SCINFO), on request | 12-16 |
| **GET / POST** | **`/api/aprule`** | the relay MAC rule (a relay's SoftAP MAC -> its STA MAC): in force, preview, save | 11-05 |
| **GET** | **`/api/settings/keys`** | the tree settings' key table (the root's keys; a node's is not there) | P1-a |
| **GET** | **`/api/settings`** | current values (from the root through the adapter; defaults without one) | P1-a |
| **POST** | **`/api/settings`** | `{changes, dry_run}`; `{period}` alone as before | P1-a (extended) |
| **GET** | **`/api/profiles`**, **`/api/profiles/{name}`** | saved setting sets | P1-a |
| **POST** | **`/api/profiles/{name}`** | `{action: save|apply|delete}` | P1-a |
| **GET** | **`/api/labels`** | every node label (name, groups, note) | P2 |
| **POST / DELETE** | **`/api/labels/{mac}`** | set `{label, groups, note[, room, row, col]}` / remove one | P2 |
| **GET** | **`/api/labels/export.csv`** | the labels as CSV (`?cols=names`: `mac,name,room,row,col`) | P2 |
| **GET** | **`/api/data/usage`** | data_dir, free space, each data directory's files / bytes, the keep settings | UI |
| **POST** | **`/api/data/retention`** | the keep times and caps `{values: {key: n \| null}}` (admin): saved in data_dir/retention.json, in force at once | UI |
| **POST** | **`/api/labels/import`** | CSV in (merge or replace, dry run) | P2 |
| **GET** | **`/api/groups`** (`?members=1`) | group -> member count (and members) | P2 |
| **GET** | **`/api/fw`**, **`/api/fw/{name}`** | the firmware library: every image / one | P3 |
| **POST** | **`/api/fw`** | upload (multipart, or the raw image with `X-Filename`) | P3 |
| **PUT** | **`/api/fw/{name}`** | upload the raw image (`?overwrite=1&note=`) | P3 |
| **POST / DELETE** | **`/api/fw/{name}`** | `{note}` / remove | P3 |
| **GET / POST** | **`/api/rootfw`** | the AT root's own firmware: state / `{op: start\|abort, fw, force, apply, dry_run, chunk, gap}` (needs `root_fwup`) | ACSW-104 |
| **GET / POST** | **`/api/fota/job`** | the FOTA chain job: state / `{action: start\|abort\|skip_step, ...}` (needs `fota_chain`) | P3 |
| **GET / POST** | **`/api/send`** | a send to nodes: state + actions / `{action, targets, mode, hex, resend, dry_run \| retry_failed}` | P3 |
| **GET / POST** | **`/api/poll`** | the node poll: state / `{interval_s, node_interval_s, node_delay_s, now, dry_run}` | P3 |
| **GET** | **`/api/report`** | the report settings last sent to every node (`POST /api/send {action: "report"}`) and the node poll now | P3 |
| **POST** | **`/api/node/{mac}/ping`** | an AT root's tree echo (`AT+WSIOPING`) to one node `{count}` | 11-05 |
| **POST** | **`/api/node/{mac}/neighbors`** | ask one node for its neighbors now (the node panel's refresh; operator) | 11-10 |
| **POST** | **`/api/node/{mac}/cfg`** | ask one node for its tree settings now (CTRL CFG GET; the node panel's "Read now"; operator; "Send", node tree settings) | 2061 |
| **POST** | **`/api/node/{mac}/parent`** | move a node under another relay `{bssid, mode: once\|pin\|unpin, dry_run}` (needs `set_parent`; an AT root's node: its caps bit 2) | P4 |
| **GET** | **`/api/node/{mac}/diag`** (`?minutes=`) | Diagnose: path to the root, link quality, why it dropped | P4 |
| **GET** | **`/api/health`** (`?window_s=`) | most disconnects, weakest links, most reboots | P4 |
| **GET** | **`/api/events/center`** (`?since&severity&kind&mac&q&unread&limit&format=csv`) | the event center | P4 |
| **POST** | **`/api/events/center/read`** | `{ids}` / `{upto}` / `{all: true}` | P4 |
| **GET** | **`/api/alerts`** | alert rules, SMTP settings (password masked), rule types, action log | P4 |
| **POST / DELETE** | **`/api/alerts/rules`**, **`/api/alerts/rules/{id}`** | create / update / delete a rule | P4 |
| **POST** | **`/api/alerts/smtp`**, **`/api/alerts/test`** | SMTP settings / run a rule's actions now `{id}` | P4 |
| **GET** | **`/api/history`** (`?mac&from&to&kind&limit&cursor`) | link history: the changes, newest first, a page | P5 |
| **GET** | **`/api/history/daily`** (`?days=`) | per day: parent changes (topology), status changes, gone / left, records, bytes | P5 |
| **GET** | **`/api/history/series`** (`?mac&from&to&bucket_s`) | a node's RSSI per bucket and its parent / status changes | P5 |
| **GET** | **`/api/replay/sources`**, **`/api/replay`** (`?source&from&to&frames`) | Replay: the sources, a range as a base state + frames + events | P5 |
| **GET** | **`/api/snapshot`** (`?at=<epoch>\|now&source=`) | the tree at a time, folded from the history (or a session recording) | P5 |
| **GET** | **`/api/snapshot/diff`** (`?a&b&rssi_db&source&format=csv`) | what changed between two states | P5 |
| **GET / POST** | **`/api/snapshots`** | saved snapshots: list / save `{name, note, at, overwrite}` | P5 |
| **GET / DELETE** | **`/api/snapshots/{name}`** | one saved snapshot | P5 |
| **GET** | **`/api/floorplans`** | floor plans and where each node is | P5 |
| **GET / POST / DELETE** | **`/api/floorplans/{name}`** | one floor: get / `{title, order, nodes, replace}` (creates it) / remove | P5 |
| **GET / PUT** | **`/api/floorplans/{name}/image`** | its image (PNG, JPEG, SVG; at most 5 MiB) | P5 |
| **GET / POST** | **`/api/floorplans/{name}/export.csv`**, **`/api/floorplans/{name}/import`** | node positions as CSV | P5 |
| **GET / POST** | **`/api/planner`** | the Planner: inputs, references and measurements / the recovery scenarios, the outputs and recommended settings | P6 |
| **GET** | **`/api/auth`** | the login mode and who is asking | P6 |
| **POST** | **`/api/auth/login`**, **`/logout`**, **`/setup`**, **`/password`** | sessions, the first admin, the own password | P6 |
| **GET / POST / DELETE** | **`/api/users`**, **`/api/users/{name}`** | users, roles, API tokens (admin) | P6 |
| **GET** | **`/api/audit`** (`?from&to&user&action&limit&cursor&format=csv`) | the audit log (admin) | P6 |
| **GET / POST** | **`/api/backup`** (`?mask&images`), **`/api/restore`** (`?dry_run&select`) | backup zip / restore (admin) | P6 |
| **GET** | **`/api/sites`**, **`/api/sites/{name}/summary`** | the sites and their numbers | P6 |
| **POST / DELETE** | **`/api/sites/{name}`** | add / change / remove a site (admin) | P6 |
| any | **`/api/sites/{name}/api/...`** | a request passed to that site's Canopy | P6 |

The console endpoints are as before (README "API") but for the ones removed below; the rest of this page is the
WebUI ones. P4 changed two of them: `GET /api/state` carries `events_center` (`{unread, last_id, top}`, the bell) and
per node `canopy`, `canopy_from`, `canopy_override`, `monitor_only`; the event stream (`/api/events`) has the kinds
`link` (link up / down), `root` (AT ROOT_UP / ROOT_FAIL) and `left` (a station left the root's SoftAP) next to the
others.

**Removed** with the Canopy root of before (its signed CTRL, nonce and root-side FOTA): `POST /api/cmd`,
`POST /api/nonce`, `GET /api/fota` and `POST /api/fota/upload`, `/api/fota/load`, `/api/fota/cmd`, `/api/fota/clear`
answer 404 now (`POST /api/fota/upload` with an `application/octet-stream` body: 415 `CONTENT_TYPE`, the upload
type is no longer taken there). Their successors: `POST /api/send` (node commands: "Send"), `/api/fota/job` (the
tree FOTA: "FOTA chain job"), `/api/rootfw` (the root's own firmware) and `PUT /api/fw/<name>` / `POST /api/fw` (the
image library).

**Removed in stage 6** (kept until then for clients of before; no current root fed them a value of its own):

| removed | where it was | its value on a real root before |
|---|---|---|
| `nonce`, `nonce_seen`, `nonce_sync` | `GET /api/state` | an old `canopy_state.json`'s, else 0; `nonce_sync` `{ts: null, ...}` |
| `commands`, `period_codes`, `psk_set` | `GET /api/state` | `[]`; the old period table (0 30 s .. 15 86400 s); true |
| `canopy_ctrl`, `nonce_sync`, `fota` | capabilities (`/api/interfaces`, `/api/connection`) | false, false; `fota` true on an AT root, false on cli (the Root FOTA view reads `root_fwup`) |
| `psk` | `/api/settings`, `/api/settings/keys`, `--psk`, `[canopy] psk` | `12345678`, never returned (`set`) |
| `mon_on`, `mon_off` | `/api/send` `actions[]` | 501 on every root |
| `sim` | `/api/fota/job` plan and state | false |
| `ota.canopy` | `/api/fw` files | the chunking (988 B) of the Canopy root of before's own FOTA; `ota` has `wsio` only |
| `last_scan` | `/api/node/<mac>` | null |
| `nonce`, `cmd` | `GET /api/audit` `actions` | the audit filter's names of `POST /api/nonce`, `POST /api/cmd` |

An old `canopy_state.json` in `data_dir` is neither read nor removed; an old config's `[canopy] psk`, a saved
profile's `psk` and a `psk` in the old body form `POST /api/settings {period, psk}` are ignored;
`POST /api/settings {"changes": {"psk": ...}}` answers 400 `INVALID` (`errors.psk` "unknown key") like any
unknown key; `--psk` is an unknown option. Old audit records of `nonce`
/ `cmd` are listed as they are (the filter no longer offers them).

**The tree map draws the root's table.** With an AT root (`at_uart` / `at_spi`), each `AT+WSIOTREE?` read (every
`tree_poll_s`) is the set the tree map draws. The root's table lists only the nodes whose own word - a report, an
answer to a query, the tag of an acked frame - reached the root since its boot (firmware 36fddf12b and later: no
rows from station lists, so no fast connect restored station that never came back). `GET /api/state`:

* per node `in_table`: `true` the latest read lists it, `false` it does not (Canopy remembers the node: a report,
  an earlier read, a STA_CONNECT), `null` no read from this source (a CLI root, a replay) or a
  placeholder;
* `tree` holds the nodes with `in_table` not `false` (and the placeholders above them: the root, a relay that
  never reported); an `in_table: false` node is not drawn, its children the table lists hang at the top;
* `nodes` keeps every node (its status, record, `children` unfiltered), `summary.unlisted` lists the `in_table:
  false` MACs and `summary.counts.unlisted` counts them - the map's Unconnected tab (offline: a whitelisted node not
  online, or one not in the table, marked "not in the root table");
* `table`: `{ts, rows, truncated, reset, reset_ts}` of the latest read, null without one. A read the root marked
  `TRUNCATED` (its table shrank while read, a row may have been skipped) adds the rows read and drops none. A root
  restart (`+BOOT` / wsio-console's "target booted", a ROOT_UP, the SoftAP found gone) empties it at once (`rows`
  0, `reset`: `boot` / `up` / `lost`): the map draws each node again as a read lists it, not the table of before
  the restart until the first read that works; `reset_ts` (the last restart) is kept by the reads after it;
* per node, the root's word of it (contract, fixed names - test harnesses read them):
  * `root_age_s`: seconds since the root last heard the node = the age_ms of its row in the latest
    `AT+WSIOTREE?` read / 1000 + (now - that read's time); `null` when the latest read has no row of it (it left
    the table, a root restart since, a TRUNCATED read skipped it) - never an older read's value;
  * `root_row_ts`: that read's time (epoch s); `null` with `root_age_s`;
  * `heard_ts` / `heard_age`: the last word of the node Canopy knows of - its own line or the root's row (the
    last read that had one) - what the status counts from.
* `status` with a table read: from `heard_ts` (online / stale after `STALE_MULT` x `period` / disconnected after
  `DISC_MULT` x `period`), and at best `stale` for a node the latest read does not list. The event center adds
  `quiet` (online -> stale; not for the nodes a root restart took out of the table) and `back` (stale or
  disconnected -> online).

Replay and Compare draw the recorded states as before (no table read there).

## Codes

A `"code"` next to the sentence of every 4xx / 5xx answer of the endpoints on this page (`"reason"` / `"error"` stay
as they were), and `"codes"` next to `"warnings"` (`POST /api/settings`: `codes[i]` = `{"code", "key"}` of
`warnings[i]`, `key` null when the warning is not about one key).

| code | status | when |
|---|---|---|
| `NOT_SUPPORTED_BY_DIALECT` | 501 | the firmware behind the current adapter has no command for it (root control on cli, a setting the dialect cannot write) |
| `NO_SOURCE` | 409 / 501 | nothing connected that could do it (no adapter; for root control: none connected) |
| `BUSY_FOTA` | 409 | a FOTA image load owns the UART, or a FOTA chain job holds the AT root's link (raw lines, settings, root control, sends, polls) |
| `BUSY_JOB` | 409 | a FOTA chain job (or a send) is running already |
| `NO_JOB` | 409 | abort / skip_step without a running job |
| `NO_TARGET` | 400 | the targets resolve to no node (all offline or monitor-only, an empty group) |
| `MONITOR_ONLY` | 409 | the node has no Canopy app (`monitor_only`): no parent move (a send skips it) |
| `CONFIRM_REQUIRED` | 409 | `POST /api/console` / `/api/logport`: a line that resets / reconfigures; again with `confirm: true` (`reason`) |
| `EXISTS` | 409 | `PUT /api/fw/{name}` of a name that is there (add `overwrite=1`); `POST /api/snapshots` with `overwrite: false` |
| `TOO_LARGE` | 413 | an upload over 4 MiB (a floor plan image: over 5 MiB) |
| `ROOT_FAILED` | 502 | the root answered ERROR or did not answer |
| `NODE_JUST_JOINED` | 502 | `POST /api/node/{mac}/parent`: a node that joined moments ago did not answer, also not 10 s later |
| `INVALID` | 400 | a field of the request is wrong (`errors` lists them when there are several) |
| `NOT_FOUND` | 404 | unknown root action, profile, label |
| `NO_PORT`, `NO_PYSERIAL`, `OPEN_FAILED` | 400 / 500 | `POST /api/connect` |
| `BUSY` | 409 | `POST /api/connect`, `/api/disconnect`, `/api/sim` while another of them is still switching the source; try again. Also a diff side folded from a session recording that is still being read (P5) |
| `WRITE_FAILED` | 500 | a file under `data_dir` could not be written (`labels.json`; also when a damaged one could not be set aside, see Labels) |
| `UNAUTHORIZED` | 401 | `[auth] mode = basic` and no user (no cookie, Basic or token), a wrong login, the wrong old password (P6) |
| `FORBIDDEN` | 403 | the user's role may not do this (`need`, `role`) (P6) |
| `CSRF` | 403 | a write from another site's page (`Origin` / `Sec-Fetch-Site`, see [Request rules](#request-rules)) |
| `HOST` | 403 | the request's Host does not name this Canopy (`[server] hosts`) |
| `CONTENT_TYPE` | 415 | a write that is not `application/json` (an upload: not one of its types) |
| `RATE_LIMITED` | 429 | too many failed logins from this address: a minute's wait (P6) |
| `SETUP_TOKEN` | 403 | the first admin set up from another host without the journal's setup token, or a wrong one |
| `LAST_ADMIN` | 409 | the last admin removed or demoted; a restored users.json without an admin (P6) |
| `SITE_DOWN` | 502 | a site's Canopy did not answer (P6; a summary answers it with 200, `ok: false`) |
| `PLAN_*` | warning | the Planner's warnings (P6, see Planner) |
| `NODE_KEY` | 400 | `POST /api/settings` (or a profile) names a node's key (scope `node`): the root cannot set it on the nodes (no remote cfg), so Settings neither shows nor takes one; `node_keys` lists them |
| `NEXT_START` | warning | the key takes effect at the next start |
| `NOT_SAVED` | warning | WSIOCFG keys are set live, not saved on the root: a reset brings back its saved values (`wsio cfg save` / `AT+WSIOCFG="save"` stores them; Canopy does not) |

`GET /api/settings` carries `"code"` next to `"error"` (null when read). A plan entry with no command in this
dialect carries `"code": "NOT_SUPPORTED_BY_DIALECT"` next to its `"error"`.

## Capabilities

`GET /api/interfaces` (per adapter) and `GET /api/connection` (the current one) carry the same object. **The UI
enables a feature only when its capability is true**; the server refuses it otherwise anyway.

| key | what it enables | cli (sample root) | at_uart / at_spi | sim | replay |
|---|---|---|---|---|---|
| `cfg` | the Settings tab (GET/POST `/api/settings`, profiles apply) | yes (`wsio cfg`) | yes | yes | no |
| `root_control` | `/api/root/*` (else 501) | **no** | yes | yes | no |
| `raw_console` | `POST /api/console` | yes | yes | yes | no |
| `tree_query` | the root's node table is read (`unreported` nodes) | yes | yes | yes | no |
| `app_frames` | nodes come from sample_wsio_tree LINKSTAT; `ext` fields | yes | yes | yes | no |
| `fota_chain` | `/api/fota/job` (the Canopy FOTA session over the root's link) | yes | yes | yes | no |
| `send_unicast` | `/api/send` to nodes one by one | yes | yes | yes | no |
| `send_broadcast` | `/api/send` `mode: broadcast` (one reliable broadcast to every node) | **no** | yes (AT+WSIOBC; off once the root answered it a bare ERROR - an older image) | yes | no |
| `poll` | `/api/poll` | yes | yes | yes | no |
| `node_ping` | `/api/node/{mac}/ping` (the tree service's echo) | yes (`wsio ping`) | yes | yes | no |
| `set_parent` | `/api/node/{mac}/parent` mode `once` | **no** (FW gap) | yes (AT+CANOPYPARENT; per node: caps bit 2) | yes | no |
| `set_parent_pin` | `/api/node/{mac}/parent` mode `pin` / `unpin` | **no** (FW gap) | yes (idem) | yes | no |
| `root_fwup` | `/api/rootfw`: the root's own firmware over its link (AT+WSIOFWUP) | **no** | yes (a root with AT+WSIOFWUP; an older one: the session fails at its check) | yes | no |

The simulator (`sim`) is an ATCMD root run in process behind the at_uart adapter's code (README "Simulator"):
its capabilities are at_uart's.

`gaps` (`GET /api/interfaces` per adapter, `GET /api/connection` for the current one): `{key: reason}` for what an
adapter's firmware has no command for - the cli adapter's `root_control`, `root_fwup`, `root_ap`, `fast_connect`,
`set_parent` (docs/adapters.md "cli"); `{}` for the others (their gaps are answered per request: 501 with a
`reason`).

**A root built without the Canopy module** (docs/adapters.md "A root without the Canopy module"): told from the
field count of the node info answers it prints anyway (the tree's 13 fields; 23 with the module), never asked. Until
an answer says so, nothing changes. Once it does, `GET /api/connection` carries `gaps.root_no_canopy` (the reason)
and, on an AT root, `gaps.set_parent`; `set_parent` and `set_parent_pin` turn false; `POST /api/send` refuses
`reboot`, `clean`, `clean_noreboot` and `mcs` when they go as the SDK node control (501
`NOT_SUPPORTED_BY_DIALECT`, `gap: "root_no_canopy"`; `GET /api/send` lists them with that `reason`) - `ping` (the
node info) and the application's own CTRL stay; a move answers `why: "root_no_canopy"`. A root reset or a new link
makes it unknown again. A Canopy root's answers keep every one of these as they were.

## GET /api/interfaces

```json
{
  "adapters": [
    {"name": "cli", "title": "Sample root console (sample_wsio_tree, UART)", "transport": "uart", "dialect": "at",
     "capabilities": {"cfg": true, "root_control": false, "raw_console": true,
                      "tree_query": true, "app_frames": true, "fota_chain": true, "root_fwup": false, "...": "..."},
     "gaps": {"root_control": "a sample root's console has no command that starts, stops or restarts its SoftAP: ...",
              "root_fwup": "...", "root_ap": "...", "fast_connect": "...", "set_parent": "..."},
     "needs": ["port"], "available": true, "options": ["baud", "log_port", "log_baud"]},
    {"name": "at_uart", "title": "ATCMD root over UART (AT+WSIO*)", "transport": "uart", "dialect": "at",
     "capabilities": {"...": "..."}, "needs": ["port"], "available": true, "options": ["baud", "log_port", "log_baud"]},
    {"name": "at_spi", "title": "ATCMD root over the Pi's HSPI (wsio-console)", "transport": "spi", "dialect": "at",
     "capabilities": {"...": "..."}, "needs": [], "console": "/usr/local/bin/wsio-console", "available": true,
     "options": ["console", "console_args", "fifo", "log"]},
    {"name": "sim", "title": "Simulated ATCMD root and tree", "transport": "virtual", "dialect": "at", "...": "..."},
    {"name": "replay", "title": "Replay of a recorded session", "transport": "virtual", "dialect": null,
     "needs": ["file"], "options": ["rate", "loop"], "...": "..."}
  ],
  "serial_ports": [{"device": "/dev/ttyUSB0", "description": "CP2102N USB to UART", "hwid": "USB VID:PID=10C4:EA60"}],
  "pyserial": true,
  "spi": {"devices": ["/dev/spidev0.0", "/dev/spidev0.1"], "present": true, "python_spidev": false,
          "console": "/usr/local/bin/wsio-console"},
  "platform": {"os": "posix"},
  "current": "at_spi"
}
```

`available`: cli / at_uart need pyserial; at_spi needs a `wsio-console` found (config `[interface] console`, PATH,
`/home/pi/atcmd-host/wsio-console/`) **and** a `/dev/spidev*`. at_spi's `options` are config-only (see connect).

## POST /api/connect

```json
{"adapter": "at_uart", "port": "/dev/ttyAMA0", "baud": 115200, "log_port": "/dev/ttyUSB1"}
```

| field | | |
|---|---|---|
| `adapter` | `cli` (default) \| `at_uart` \| `at_spi` \| `sim` \| `replay` | |
| `port` | serial device (cli, at_uart: required); at_spi: the spidev device passed as `-D` (optional) | |
| `baud` | default 115200 | |
| `log_port`, `log_baud` | optional second UART read into the log (the root's debug console) | |
| `tree_poll_s`, `node_poll_s`, `node_poll_delay_s` | AT adapters: the table read (10 s), the node info poll (300 s), its hold-off after the link up / a ROOT_UP (300 s); `data_dir/poll.json` (Control → Node poll) over the config | |
| `sim_nodes`, `period` | `sim`: the nodes (the root one of them; 2..200, default the config's `sim_nodes`, 30), the nodes' report period (s; 15) | |
| `file`, `rate`, `loop` | `replay`: a name from `GET /api/sessions` | |

at_spi's `console`, `console_args`, `fifo`, `log` come **only from the config** (they name a program to run and
files to open); a body value is ignored. The connect replaces the current source (the simulator too) and returns at
once; the link comes up in the background - follow `GET /api/connection` (`connected`, `detail`).

```json
200 {"ok": true, "adapter": "at_uart", "port": "/dev/ttyAMA0", "baud": 115200,
     "connection": { "...": "as GET /api/connection" }}
400 {"ok": false, "code": "NO_PORT", "error": "port required"}
400 {"ok": false, "adapter": "at_spi", "code": "OPEN_FAILED",
     "error": "wsio-console not found (wsio-console; [interface] console = <path>)"}
409 {"ok": false, "code": "BUSY", "error": "a connect / disconnect is in progress"}
```

`POST /api/disconnect` -> `{"ok": true}` (or the same 409 `BUSY`).

One source switch at a time: a connect (old source stopped, new one opened), a disconnect and `POST /api/sim` each run
whole; one that arrives meanwhile is refused with 409 `BUSY`, never queued. Whatever a replaced source still delivers
afterwards (lines, events, a late `ROOT_UP`, its link state) is dropped: only the current source changes the model.

## GET /api/connection

```json
{
  "adapter": "at_uart", "dialect": "at",
  "capabilities": {"cfg": true, "root_control": true,
                   "raw_console": true, "tree_query": true, "app_frames": true},
  "connected": true, "detail": "", "ts": 1793804785.8, "since": 1793804785.8,
  "source": {"type": "serial", "adapter": "at_uart", "connected": true, "detail": "", "port": "/dev/ttyAMA0",
             "baud": 115200, "ts": 1793804785.8, "since": 1793804785.8, "root": {"...": "..."}},
  "config": {"port": "/dev/ttyAMA0", "baud": 115200, "log_baud": "115200", "tree_poll_s": "60"},
  "root": {"state": "up", "mac": "88:57:1d:f1:e1:76", "restored": false, "ts": 1793780886.8,
           "wsio_on": 1, "role": "root", "ap_up": true, "stations": 2},
  "root_conf": {"freq": "918.0@4", "ssid": "canopy_t", "security": "wpa3-sae", "country": "US",
                "adapter": "at_uart", "ts": 1793804789.0}
}
```

* `ts`: the last change of `connected` or `detail` (the source's set-up counts); `since`: when `connected` last
  became true, null while not connected.
* `runtime`: `{now, canopy_started, link_since, root_up, root_up_restored, tree_read, tree_read_ok, tree_rows,
  node_poll, node_poll_progress, node_hold_until}` - Canopy's own start, the root link's, the root's start as Canopy
  saw it (its `ROOT_UP`; null: a root up before Canopy, uptime not known), the last table read and node poll (AT).
* `source.host_stats` (cli only): the console line counters since the link came up - `w_bad_crc` / `w_bad_len`
  (root lines dropped: CRC or length did not check, docs/adapters.md "cli"), `line_retries` (frame lines sent again),
  `relinks` (`wsioh on` again: a reset, the root's idle time-out, `host 0`), `keepalives`.
* `root_conf`: what the last successful `POST /api/root/start` (or `restart {mode: softap}`) set up - `freq`,
  `ssid`, `security`, `country`, the adapter and when; **never the password**. Kept in `data_dir/root_conf.json`, so
  it survives a restart of Canopy; null before any start. It says what was asked, not what the root runs now
  (`root` is that). `user_fields`: the names of the Root AP settings saved in Canopy (`POST /api/root/settings`;
  the same file, its `"user"`, never answered here).
* Only the current source updates these: a source being replaced finishes its thread after the next one has started,
  and what it says then is dropped.

* `adapter`: `cli` | `at_uart` | `at_spi` | `sim` | `replay` | `none`; `dialect`: `at` (at_uart, at_spi, the
  simulator, and cli: a sample root's console is spoken to through its AT twins) | null; `console_dialect`:
  what an operator types on `POST /api/console` (`cli` on a sample root, else the dialect); `gaps`: above.
* `source.type` stays what the current UI knows (`serial` for cli and at_uart, `spi`, `sim`, `replay`, `none`);
  use `adapter` in new code.
* `root` (AT adapters and cli): from `+WSIOEVENT:"ROOT_UP"` and `AT+WSIO?` (cli: the console's role start line and
  `wsioh stat`).
  `detail` holds the last link error (`could not open port ...`, `no answer to AT ...`, `wsio-console exited ...`).

## POST /api/console

One line, in the root's own dialect (a console command on cli - run as typed; the AT commands Canopy itself uses
run as their console twins -, an AT command on the AT adapters and the simulator - or a wsio-console command such
as `tree` on at_spi). For a terminal-like panel and for debugging.

```json
{"line": "AT+WSIO?", "timeout": 3}
200 {"ok": true, "cmd": "AT+WSIO?", "lines": ["+WSIO:1,1,1,0,0,2"], "error": null, "end": "ok", "elapsed": 0.02,
     "adapter": "at_uart", "dialect": "at"}
200 {"ok": false, "cmd": "AT+FOO", "lines": [], "error": "the root answered ERROR", "end": "error", ...}
409 {"ok": false, "adapter": "replay", "code": "NO_SOURCE", "error": "no device to send to (replay)"}
```

`end`: `ok` (OK line), `error`, `quiet` (a CLI command without a closing OK: its lines until 0.5 s of quiet),
`timeout`, `queued` (a FOTA image load owns the UART), `write` (link down). cli ends a console command at its
`OK` / `ERROR: ...` / `Unknown command: ...`.
`timeout`: seconds, default 3; it must be a finite number above 0 (else 400 `INVALID`) and is capped at 60.
`lines` holds only what the root printed on the adapter's own stream: URCs (`+WSIORXD` ...), `@C` lines, the `@C`
lines made from AT events and the log port's lines are never part of it; they go to the event stream. An
`AT+WSOFTAP` password in `cmd` comes back as `"****"`.

Commands are serialised: one command at a time per adapter (the simulator too), and at_uart / cli keep that lock 0.3 s after a `timeout` so a late `OK` /
`ERROR` does not end the next command (cli: its console commands; its `@S` frame lines are matched by their seq).

**Confirmation.** A line that resets or reconfigures the root, or reboots / cleans a node (canopy/console.py
`danger()`: `ATZ`, `AT&F`, `AT+WSOFTAP=`, `AT+WSIO=`, `AT+WDEAUTH=`, the radio / network / UART / flash / FOTA set
commands, `AT+CANOPYNCTRL="<mac>",1|2`; on a sample root's console (cli) `reboot`, `fc clear`, `nvs`,
`wsio cfg set`, `canopy nctrl`,
`canopy fota`, ..., and an AT line typed there, which the cli adapter runs as its console twin) is sent only with `"confirm": true`; without it: `409 {"code": "CONFIRM_REQUIRED", "reason"}`,
nothing sent. The answer then carries `"confirmed": true`.

**URCs.** `"urc_s": <0..10>`: after the reply, the root's other lines of the command's time and that long after
(a node's `+WSIONODE` comes after the OK; events, a ping's replies) in `"urcs": [{ts, line}]` - not the reply
lines, not the poller's `+WSIOTREE:` rows (unless the line was `AT+WSIOTREE?`).

## POST /api/logport

One line to the root's debug UART: the connection's log port (`[interface] log_port`, or `log_port` of
`POST /api/connect`; cli, at_uart and at_spi) - the root's CLI next to its AT link. Its output: the lines until
0.6 s without one, or the timeout; the line's echo left out. Same confirmation rule as `/api/console` (CLI words).
Admin; audited as `logport`.

```json
{"line": "show sysconfig", "timeout": 5}
200 {"ok": true, "cmd": "show sysconfig", "lines": ["..."], "end": "quiet", "error": null, "elapsed": 0.71,
     "port": "/dev/ttyUSB0", "confirmed": false}
409 {"ok": false, "code": "NO_SOURCE", "error": "no debug UART: connect with a log port ([interface] log_port)"}
```

## The log as a file

* `GET /api/log/export[?since=<epoch>][&only=parsed]`: the console stream Canopy keeps in memory (the last 5000
  lines: the root's lines, Canopy's own `[console]` notes, the `@C` events) as text, `<local time> <line>` each,
  as an attachment `canopy-log-<YYYYmmdd-HHMMSS>.txt`.
* `GET /api/sessions/<file>`: one recording of `GET /api/sessions` (`data_dir/sessions/*.jsonl`, every line of a
  session, kept `[record] keep_days`) as a download; a name not in that list: 404.
* `GET /api/sessions/<file>?view=lines[&from=<epoch>][&to=<epoch>][&q=<text>][&after=<byte>][&limit=<n>]`: a
  stretch of that recording read in place (the Log view's past sessions) -> `{"ok", "name", "lines": [[ts, raw], ..],
  "next": <byte offset or null>, "scanned", "first_ts", "last_ts"}`. `from` is found by a bisection over the file,
  lines up to `to` holding `q` (any case) are kept, at most `limit` (1..2000, default 500; 200000 lines read at
  most for one answer); `next` given back as `after` reads on. 400 for a bad number, 404 for a name not listed.

## POST /api/root/{start|stop|restart}

```json
POST /api/root/start    {"freq": "918.0@4", "ssid": "wsio_tree", "security": "wpa3-sae", "password": "...",
                         "country": "US", "dry_run": false}          (every field optional: the Root AP settings
                                                                      saved in Canopy, then config [root])
POST /api/root/stop     {"mode": "softap_only" | "deauth_all", "dry_run": false}
POST /api/root/restart  {"mode": "softap" | "reset", ...start fields}
```

```json
200 {"action": "start", "adapter": "at_uart", "dry_run": false, "ok": true,
     "commands": ["AT+WCOUNTRY=\"US\"", "AT+WSIO=1", "AT+WSOFTAP=918.0@4,\"wsio_tree\",\"wpa3-sae\",\"****\""],
     "conf": {"freq": "918.0@4", "ssid": "wsio_tree", "security": "wpa3-sae", "country": "US"},
     "results": [{"ok": true, "cmd": "AT+WCOUNTRY=\"US\"", "lines": [], "end": "ok", ...}, ...],
     "root": {"state": "up", "mac": "88:57:1d:f1:e1:76", "ap_up": true, ...}}
200 {"action": "stop", "commands": ["AT+WDEAUTH=88:57:1D:F1:E0:F1", "AT+WDEAUTH=88:57:1D:F1:E1:3B"],
     "dry_run": true, "list_as_of": 1793807993.7, "ok": true}
200 {"action": "restart", ..., "stop_failed": true, "ok": true, "results": [{"cmd": "AT+WSOFTAP=0", "ok": false, ...}, ...]}
400 {"ok": false, "adapter": "at_uart", "action": "start", "code": "INVALID",
     "error": "ssid: no \" (double quote), CR, LF or NUL"}
501 {"ok": false, "adapter": "cli", "action": "stop", "code": "NOT_SUPPORTED_BY_DIALECT",
     "reason": "the root console has no command that stops the root SoftAP or deauthenticates every station"}
502 { ... "ok": false, "code": "ROOT_FAILED", "results": [ ... the failed command last ... ] }
502 {"action": "stop", ..., "ok": false, "code": "ROOT_FAILED", "failed": ["88:57:1D:F1:E1:3B"], "results": [ ...every station... ]}
```

* **The password is never in an answer**: `commands`, `results[].cmd` (dry run or not) show the `AT+WSOFTAP`
  password as `"****"`; only the line sent to the root carries it. The root's echo and wsio-console's `[CMD ]` line
  are masked before they reach the log, the event stream and `sessions/*.jsonl`.
* `ssid`, `password`, `country`, `security` with a `"`, CR, LF or NUL are refused (400 `INVALID`), not altered;
  `freq` must be `<MHz>@<bandwidth MHz>` (`918.0@4`).
* `stop {mode: deauth_all}`: the station list is the root's hop-1 rows of the last complete `AT+WSIOTREE?` (it
  replaces the list; a station seen joining since is added) plus `STA_CONNECT`s since; the real request reads the
  table first, a dry run does not. `list_as_of` = when that list was last read or changed (null: never read) - the
  UI says "as of". Every station is tried even after an `ERROR`; `failed` lists the refused ones (then `ok` false).
* `restart {mode: softap}`: a failing `AT+WSOFTAP=0` (SoftAP already down, ...) does not stop the start;
  `stop_failed: true` says so and `ok` is the start's.
* The Root AP settings saved in Canopy (`POST /api/root/settings`) come before the config's `[root]`: a field the
  request leaves out is taken from there, then from `[root]`. The saved run-time settings are sent around
  `AT+WSOFTAP`: `AT+WBSSMAXIDLE` before it (the start applies it), `AT+WMAXSTA`, `AT+WAUTHCTRL`, `AT+WRATECTRL` /
  `AT+WMCS`, `AT+WTXPOWER` after it (the start resets auth control and the MCS to the build's). One the root refuses
  does not stop the start: `settings_failed` lists it, `ok` stays the start's.
* A start / restart (SoftAP) that sends `AT+WSOFTAP=...` holds the node poll (`AT+WSIOTREE="<mac>"`) for
  `node_poll_delay_s` from the start and again from its end (`node_poll_hold_until` in the answer): every node joins
  again (SAE) meanwhile. A `ROOT_UP` or a `+BOOT` holds it too. `AT+WSOFTAP` is given 120 s (the OK comes after
  `ROOT_UP`; 45 s measured with 200 stations, a host gateway's wait).
* **Fast connect** (the root's `AT+WFASTCONN`, off in the firmware until a host turns it on): before a start /
  restart (SoftAP) - also the auto-start's - Canopy makes the root's fast connect equal to its own setting:
  `AT+WFASTCONN?` first, `AT+WFASTCONN=<0|1>` only when it differs (the root arms it inside `AT+WSOFTAP`, so
  it acts from that start). The setting is `fast_connect` of `POST /api/settings` (0 or 1 applied there is kept in
  `data_dir/root_conf.json` `"fast_connect"`; 2 erases the records and changes nothing here); until one is applied
  it is the key table's default, **1**. So the firmware default is off, and a Canopy-managed root has it on unless
  the setting is turned off. A root that does not answer or refuses (`ERROR`, a build without fast connect:
  NOTSUPP) does not stop the start: the answer's `fast_connect` = `{ts, want, was, sent, result}` (`result`: `same`,
  `set`, `refused`, `not_supported`, `unknown`), a console line, and (unless `same`) a `root_settings` event; a
  dry run's `fast_connect` = `{want, query, set, when}`. `GET /api/root/settings` `fast_connect` = `{setting,
  last}`. A root that comes up by itself (reset, power return) is not asked: its next start is.
* One root action at a time (the operator's and the auto-start's never interleave). A successful start / restart
  (SoftAP) records the desired SoftAP state `started`, a successful `stop {mode: softap_only}` records `stopped`
  (see "Root SoftAP auto-start" below).

Mapping (docs/adapters.md "Root control"): start = (`AT+WFASTCONN?` [+ `AT+WFASTCONN=<v>`]), `AT+WCOUNTRY`,
`AT+WSIO=1`, `AT+WSOFTAP=...`; stop softap_only =
`AT+WSOFTAP=0`; stop deauth_all = `AT+WDEAUTH=<mac>` per direct station (the SoftAP stays up: they rejoin);
restart softap = stop + start, restart reset = `ATZ` (no reply; follow `connection.root`). **cli: every action is
501** with the reason (`gaps.root_control`: a sample root's console has no SoftAP start / stop / reboot command - its
root role starts at boot from NVS). `dry_run: true` returns `commands` without sending
(deauth_all then lists the stations known so far without re-reading the table). Confirm destructive actions in the UI.

## Root SoftAP auto-start

`canopy/rootauto.py`: an AT root that comes up without its SoftAP gets it back when the operator last wanted it
running. The field case: `fc clear` on the root (its fast connect records gone, its own SoftAP record with them) and
a power cycle - the root boots with no SoftAP (`AT+WSIO?` role none, ap up 0), and nothing else starts it.

* **Desired state**, in `data_dir/root_conf.json` `"desired"` (`{state, by, ts, conf}`, never a password; survives
  Canopy restarts and root reboots): `started` after a successful `POST /api/root/start` / `restart {mode: softap}`
  (`by` `start` / `restart`, or `auto_start`) and whenever Canopy sees the SoftAP up (`ROOT_UP` + `AT+WSIO?` ap up:
  a fast connect restore, a start by anyone; `by` `seen_up`); `stopped` only after an operator's
  `POST /api/root/stop {mode: softap_only}`. A root_conf.json from before (a start recorded, no `"desired"`):
  `started` (`inferred: true`). Nothing recorded: `null` - nothing is started (a warning event says so).
* **Trigger**: a root reset seen - `+BOOT` (at_uart), or wsio-console's `[EVT ] target booted (reason 0x1)` (at_spi:
  the console prints the target's +BOOT so) -, or the link up (Canopy started, wsio-console back) with `AT+WSIO?`
  showing no SoftAP (or no answer), or the safety net: a table read (`AT+WSIOTREE?`) that fails after one that worked,
  with `AT+WSIO?` showing no SoftAP (a reset whose boot line Canopy did not see; `why` `lost`, armed once until a read
  works again). A reset seen (or the safety net) also holds the node poll `node_poll_delay_s` and sets
  `connection.root` to `{state: "boot", reason}` (no `ap_up`, no `up_ts`: the root's state is unknown) until its
  `ROOT_UP` or the next `AT+WSIO?`; the event stream gets a `root` event `state: "boot"`. After `[root] auto_start_after_s` (default 20 s: a root with a fast
  connect record restores its SoftAP a few s after the boot, and that `ROOT_UP` cancels the check) `AT+WSIO?` is read
  once more; still no SoftAP and `desired.state == "started"`: the start `POST /api/root/start` with an empty body
  runs (the same commands: the saved Root AP settings, else the config's `[root]`; the saved run-time settings
  around `AT+WSOFTAP`).
* **Never**: `[root] auto_start = 0` or the Root AP switch off (`POST /api/root/settings {"auto_start": false}`);
  desired `stopped` / unknown; no usable settings (no `ssid` / `freq`, or a secured SoftAP without a password - a
  `critical` event "root has no SoftAP and no saved settings ..."); a FOTA chain job or image load holding the link
  (put off, checked again later); another root action under way (put off).
* **Back-off**: a failed start is tried again after `auto_start_retry_s` (60 s), doubled each time; at
  `auto_start_tries` (3) failures in a row a `critical` event, then a try every `auto_start_cooldown_s` (1800 s). A
  root reset during the back-off does not make the next try sooner. The count is reset by a start that works (any)
  or the SoftAP seen up.
* **Visibility**: an event of kind `root_auto` for each outcome (`params.result`: `started` (info, the text "root
  SoftAP auto-started: <ssid> on <freq> (<security>) (no SoftAP <n> s after the root came up (a root reset
  +BOOT:POR))"), `failed` (warning; critical at the last try), `no_settings` (critical), `off` / `unknown`
  (warning), `stopped` (info); `why` `boot` | `no_softap`, `conf`, `error`, `tries`, `tries_max`); a console line;
  the audit log `root.auto_start` as user `canopy`. `GET /api/root/settings` `auto_start` and `GET /api/connection`
  `root_auto`:

```json
"auto_start": {"enabled": true, "config": true, "override": null,
               "desired": {"state": "started", "by": "seen_up", "ts": 1793900000.0,
                           "conf": {"freq": "918.0@4", "ssid": "wsio_tree", "security": "wpa3-sae", "country": "US"}},
               "after_s": 20.0, "tries_max": 3, "retry_s": 60.0, "cooldown_s": 1800.0,
               "pending_at": null, "pending_why": null, "failures": 0,
               "last": {"ts": 1793900100.0, "why": "boot", "result": "started", "text": "root SoftAP auto-started: ...",
                        "error": null, "tries": 0}}
```

`pending_at`: when the pending check runs, wall time computed from the monotonic delay left (see "holds run on a
monotonic clock" under Poll); null: none pending.

`override`: the Root AP switch (`POST /api/root/settings {"auto_start": true | false | null}`, null = the config's
again; kept in root_conf.json `"auto_start"`; admin, audit `root.settings`); `enabled` = the override, else
`config` (`[root] auto_start`).

## GET / POST /api/root/settings

The root AP's own settings (Settings -> Network; `canopy/rootap.py`): an AT root (`at_uart`, `at_spi`) only.

| field | read | set | takes effect (`applies`) |
|-------|------|-----|--------------------------|
| `ssid`, `security` (`open` / `wpa2` / `wpa3-sae`), `freq` (`<MHz>@<1\|2\|4>`) | `AT+WSOFTAP?` | `AT+WSOFTAP=...` at Start / Restart | `start` |
| `password` (8..64, write-only) | never | `AT+WSOFTAP=...` at Start / Restart | `start` |
| `country` | `AT+WCOUNTRY?` | `AT+WCOUNTRY="<cc>"` at Start / Restart | `start` |
| `bss_max_idle` `{period, retry}` (0: none) | `AT+WBSSMAXIDLE?` | `AT+WBSSMAXIDLE=<period>[,<retry>]` now, again before each start | `start` (the root applies it at a SoftAP start) |
| `max_num_sta` (1..255) | `AT+WMAXSTA?` | `AT+WMAXSTA=<n>` now (kept in the root's NVS), again after each start | `live` |
| `auth_ctrl` `{enable, slot, ti_min, ti_max, scale}` | `AT+WAUTHCTRL?` | `AT+WAUTHCTRL=<slot>,<ti_min>,<ti_max>,<scale>` / `=0` now, again after each start | `live_reset` |
| `mcs` (0..7, 10, `"rc"`) | `AT+WRATECTRL?` + `AT+WMCS?` | `AT+WRATECTRL=1`, or `AT+WRATECTRL=0` + `AT+WMCS=<n>`, now and after each start | `live_reset` |
| `tx_power` `{type: auto\|fixed\|limit, power: 1..30}` | `AT+WTXPOWER?` | `AT+WTXPOWER=<dBm>,"<type>"` now, again after each start | `live` |
| `group_mcs` (-1, 0..7, 10) | `AT+WBCMCMCS?` | `AT+WBCMCMCS=<n>` now, again after each start / root up | `live_boot` |
| `bcmc` (0 one group frame, 1 a unicast copy per station) | `AT+WSIOBCMC?` | `AT+WSIOBCMC=<0\|1>` now, again after each start | `live_reset` (a root start and a fast connect restore set 0) |
| `presp` `{mode: legacy\|always\|prob, k: 0..255, n: 0..65535}` (k, n for prob) | `AT+WPRESP?` (SoftAP running only) | `AT+WPRESP=<0\|1\|2>[,<k>,<n>]` now, again after each start | `live_reset` (a root start sets the `presp_always` key's) |
| `grp_rekey` (s: 60..4294967295; 0 = 86400) | `AT+WGRPREKEY?` (SoftAP running only) | `AT+WGRPREKEY=<s>` now, again after each start | `live_reset` (a start has 86400) |

`live_reset`: in force at once, and a SoftAP start puts the build's back (docs/atcmd_wsio.md "The root SoftAP"):
Canopy sends the saved one again after each Start / Restart. `presp` / `grp_rekey` are the running SoftAP's: not read
while `softap` is false (`AT+WGRPREKEY?` answers ERROR then); `presp_more` carries the rest of the policy as read
(`growth`, `t_full`, `rate_cap`, `ssid_filter` - kept by a set, never set here; a `mode` `directed` read is shown and
not offered: the AT command sets 0..2). `bcmc`: a FOTA job's broadcast pass sets and restores it (`fota_job.py`
`ROOT_AT_KEYS`), and nothing here writes the root while the job holds the link (409 `BUSY_FOTA`).

### POST /api/root/csa

```json
POST /api/root/csa {"freq": "910.0@4", "count": 20, "dry_run": true}
200 {"ok": true, "dry_run": true, "freq": "910.0@4", "from": "918.0@4", "country": "US", "channel": 162,
     "count": 20, "depth": 4, "command": "AT+WSIO=\"CSA\",20,162", "warnings": []}
200 {"ok": true, ..., "reply": [], "saved": true}           (dry_run false: sent; the frequency saved as the next Start's)
400 INVALID (freq not a channel of the country / no switch number in the plan / the one it runs on; count not 1..255)
409 ROOT_FAILED (the SoftAP does not run) | BUSY_FOTA        501 / 409 as /api/root/settings without an AT root
502 ROOT_FAILED (the root refused it: ERROR, or NOTSUPP)
```

The running root SoftAP announces the switch in its beacons and moves `count` beacons later, its tree with it,
associated (each relay counts down to its own children; a relay with its beacon off does not move - its nodes find the
tree again by rejoining); the bandwidth follows the target channel. `channel` is the non-S1G channel number of the
plan's row (`GET /api/root/channels` `csa`; tools/gen_channels.py, `nrc_wifi_softap_chan_switch_freq()`), `count`
defaults to 3 beacons a hop of the tree, 15 at least (docs/atcmd_wsio.md: "a few beacons per hop, 5 hops: 15"); fewer
than that: a warning. The root writes its fast connect record at the move. Admin (a dry run: operator); audit
`root.csa`; event center `root_settings` (`params.csa`).

### POST /api/root/wsiocfg

```json
POST /api/root/wsiocfg {"op": "save" | "load" | "reset", "dry_run": false}
200 {"ok": true, "op": "save", "command": "AT+WSIOCFG=\"save\"", "keys": 12, "reply": ["+WSIOCFG:\"save\",12"]}
400 INVALID   409 BUSY_FOTA | NO_SOURCE   501 NOT_SUPPORTED_BY_DIALECT   502 ROOT_FAILED (+WSIOCFG:4 NVS, :5 memory)
```

save: every root tree key as in force to the root's flash; load: the saved ones in force now; reset: every saved tree
setting erased - **a node's keys saved earlier on this module too** - and the root's keys back to their defaults now
(atcmd_wsio_cfg.c). Admin (a dry run: operator); the UI asks with that said; event center `root_settings` (warning
for reset).

```json
GET /api/root/settings
200 {"ok": true, "adapter": "at_uart", "dialect": "at", "supported": true, "code": null, "reason": null,
     "error": null, "error_code": null, "softap": true, "ap_up": true, "tx_power_now": 24,
     "read": ["AT+WSOFTAP?", "AT+WCOUNTRY?", "AT+WMAXSTA?", "AT+WAUTHCTRL?", "AT+WRATECTRL?", "AT+WMCS?",
              "AT+WTXPOWER?", "AT+WBSSMAXIDLE?"], "read_errors": {},
     "fields": {"ssid": {"applies": "start", "start_field": true, "device": "wsio_tree", "saved": "tree_b",
                         "config": "wsio_tree", "next": "tree_b"},
                "password": {"applies": "start", "start_field": true, "saved": true, "config": true, "set": true},
                "mcs": {"applies": "live_reset", "start_field": false, "device": 10, "saved": null, "config": null,
                        "next": null}, "...": "..."},
     "saved_ts": 1793900000.0, "auto_start": {"enabled": true, "desired": {"state": "started", "...": "..."},
                                              "...": "..."},
     "writable": true, "limits": {"...": "..."}}
```

* `device`: what the root runs now (null: not read, or the SoftAP is down - `softap: false`); `saved`: set here
  (data_dir/root_conf.json); `config`: the config's `[root]` (SoftAP fields only); `next`: what the next Start
  uses. **The password is never answered**: only whether one is saved / in the config.
* Not an AT root: `supported: false`, `code` `NO_SOURCE` (none) or `NOT_SUPPORTED_BY_DIALECT` (cli: `gaps.root_ap`,
  the console has no SoftAP / Wi-Fi commands; replay) with `reason`, nothing read. A FOTA holding the link: `error_code`
  `BUSY_FOTA`, nothing read.

```json
POST /api/root/settings {"changes": {"ssid": "tree_b", "password": "...", "mcs": 3,
                                     "auth_ctrl": {"enable": true, "slot": 100, "ti_min": 8, "ti_max": 12, "scale": 1}},
                         "dry_run": true}
200 {"ok": true, "dry_run": true, "adapter": "at_uart", "supported": true, "ap_up": true, "restart_needed": true,
     "plan": [{"field": "ssid", "value": "tree_b", "applies": "start", "commands": [], "deferred": false,
               "preview": []},
              {"field": "password", "value": "****", "...": "..."},
              {"field": "auth_ctrl", "...": "...", "commands": ["AT+WAUTHCTRL=100,8,12,1"]},
              {"field": "mcs", "...": "...", "commands": ["AT+WRATECTRL=0", "AT+WMCS=3"]}],
     "commands": ["AT+WAUTHCTRL=100,8,12,1", "AT+WRATECTRL=0", "AT+WMCS=3"],
     "warnings": ["ssid: takes effect at the next SoftAP start (Start / Restart)", "..."],
     "codes": [{"code": "NEXT_START", "key": "ssid"}, {"code": "NEXT_START", "key": "password"}]}
200 {"ok": true, ..., "results": [{"field": "auth_ctrl", "cmd": "AT+WAUTHCTRL=100,8,12,1", "ok": true,
                                   "reply": [], "error": null}, ...],
     "saved": ["ssid", "password", "auth_ctrl", "mcs"]}
400 {"ok": false, "code": "INVALID", "errors": {"freq": "<MHz>@<bandwidth 1|2|4>, e.g. 918.0@4",
                                               "password": "required for wpa2 (none saved, none in the config)"}}
409 {"ok": false, "code": "NO_SOURCE", ...}         501 {"ok": false, "code": "NOT_SUPPORTED_BY_DIALECT", ...}
409 {"ok": false, "code": "BUSY_FOTA", ...}
502 {"ok": false, "code": "ROOT_FAILED", "results": [{"cmd": "AT+WMAXSTA=250", "ok": false, ...}], "saved": [...]}

POST /api/root/settings {"forget": ["ssid", "password"] | "all", "dry_run": false}
200 {"ok": true, "forgot": ["password", "ssid"], "saved_fields": ["mcs"]}

POST /api/root/settings {"auto_start": false}          (true / false / null: the config's [root] auto_start)
200 {"ok": true, "dry_run": false, "auto_start": {"enabled": false, "config": true, "override": false, "...": "..."}}
```

* A SoftAP field (`applies: start`) is saved only; Start / Restart (SoftAP) sends it. A run-time one is set on the
  root now and saved when the root answered OK (a refused one is neither: 502 `ROOT_FAILED`, `saved` the others).
  While the SoftAP is down (`connection.root.ap_up` false) nothing is sent: every field is saved (`deferred`) and
  sent at the next Start. `restart_needed`: something waits for the next SoftAP start (the UI offers Restart).
* Validated as a whole first (400 `INVALID`, `errors` by field; the reasons never carry a value): `ssid` 1..32
  bytes, `password` 8..64 printable ASCII, neither with `"`, CR, LF or NUL; a `security` other than `open` needs a
  password (given, saved or in the config).
* Saved in `data_dir/root_conf.json` `"user"` (file mode 0600: it holds the password), before the config's
  `[root]` (which the service cannot write: `ProtectSystem=full`). `forget` drops saved fields: the config's are
  used again. A masked backup carries the password as `"****"`; restoring it keeps the one here.
* Roles: GET viewer; POST with `changes` and `dry_run` operator; anything else admin. Audit action `root.settings`
  (the password masked).
* `freq` has to be a channel of the country in force (the change's, else the saved one, else the config's): the
  channel plan of `GET /api/root/channels`, else 400 `INVALID` `errors.freq` "... not a channel of US". A country
  change whose plan does not have the frequency in force needs a `freq` with it. A value sent back unchanged (one
  from before, outside the plan) is not checked again; the UI shows it as "custom".

```json
GET /api/root/channels
200 {"version": 1, "generated": "2026-11-05", "aliases": {"KR": "K2"},
     "source": {"repo": "generated from the SDK sources", "generator": "tools/gen_channels.py",
                "files": ["umac/umac_s1g_channel.c", "system/system_common.c", "sdk/apps/atcmd/wifi_api.c"]},
     "countries": [{"cc": "US", "name": "United States", "table": "us",
                    "channels": [{"ch": 1, "mhz": 902.5, "bw": 1, "op": 1, "freq": "902.5@1"}, ...,
                                 {"ch": 132, "mhz": 906.0, "bw": 2, "op": 35, "freq": "906.0@2", "ext": true}, ...]},
                   ...]}
```

`canopy/data/s1g_channels.json` is generated (`python3 tools/gen_channels.py [--src <NRC_MACSW>]`, default: the repo
this directory sits in) from the standalone build's per-country `CHANNEL_MAPPING_TABLE`s
(`umac/umac_s1g_channel.c`, `CONFIG_NEW_CHANNEL_CTX = n`), the countries `AT+WCOUNTRY` takes
(`system/system_common.c _country_codes[]`, the deprecated ones with an empty table left out) and the K2 rule of
`wifi_api_get_supported_channels()`. `ch` is the S1G channel number, `op` the global operating class (`ext`: the
US extended channels, op class 35 / 36), `csa` the non-S1G channel number a channel switch to it takes
(`AT+WSIO="CSA"`; none for the K2 rows the API moves to 2 MHz). Regenerate it after a change of the firmware's tables.

## GET / POST /api/aprule

A relay is one device with two MACs: its STA (the node) and its SoftAP (the parent its children report as their
BSSID). When no report says which SoftAP is whose (an ATCMD root's SDK node info carries no SoftAP MAC), a child's
parent is an unknown placeholder `"? cd:cf:74"` next to the relay `1c:e8:9e:cd:cf:75`. The relay MAC rule
(`canopy/aprule.py`, `data_dir/ap_rule.json`) says how the two relate:

| kind | value | STA from the SoftAP MAC |
|------|-------|-------------------------|
| `offset` | N (-128..127, not 0) | the last octet + N, mod 256 (`+1`: `..:cf:74` -> `..:cf:75`) |
| `xor` | X (1..255) | the last octet ^ X (`0x01`: `..:74` <-> `..:75`) |
| `la` | - | the first octet without bit 0x02 (the SoftAP = the STA with the locally administered bit set) |
| `none` | - | no rule |

Without the file: `offset +1` (as seen on this fleet). Applied wherever a parent is resolved (`model.Canopy.snapshot`:
the tree map, node details, the parent column, the Planner's relay count): a parent SoftAP MAC no report owns is
the known node (a report or a root table row) the rule names - its `macs.ap` is then that SoftAP, `ap_from: "rule"`
- and its children hang under it. An unknown mapped MAC leaves the placeholder (its `rule_sta` says what the rule
named); the root's own SoftAP and a hop-1 node's parent are never mapped, a node is never its own parent, and a
SoftAP MAC a report gives wins over the rule.

```json
GET /api/aprule -> {"rule": {"kind": "offset", "value": 1}, "text": "STA = SoftAP +1 (last octet)", "saved": false,
                    "default": {...}, "kinds": ["offset", "xor", "la", "none"], "root_bssid": "1c:e8:9e:cd:4e:67",
                    "merged": [{"ap": "1c:e8:9e:cd:cf:74", "sta": "1c:e8:9e:cd:cf:75", "label": "cd:cf:75",
                                "children": 3}],
                    "unknown": [{"ap": "1c:e8:9e:cd:d3:6c", "sta": "1c:e8:9e:cd:d3:6d", "label": "? cd:d3:6c",
                                 "children": 1}]}
POST /api/aprule {"rule": {"kind": "xor", "value": "0x01"}, "dry_run": true}   -> the same lists for that rule
POST /api/aprule {"rule": {"kind": "xor", "value": "0x01"}}                    -> saved, in force at once
POST /api/aprule {"reset": true}                                               -> back to the default (file removed)
400 {"ok": false, "code": "INVALID", "errors": {"rule": "value: -128..127, not 0"}}
```

Roles: GET viewer, a dry run operator, a save / reset admin (audit `aprule.set`). The file is in a backup
(`ap_rule`).
* **The root up by itself** (a reset, a power return, a fast connect restore - `ROOT_UP`, then about 2 s and an
  `AT+WSIO?` that says the SoftAP runs; or Canopy connecting to a root whose SoftAP runs already, e.g. after a Pi
  reboot): the saved run-time settings go to it again - `AT+WBSSMAXIDLE`, `AT+WMAXSTA`, `AT+WAUTHCTRL`,
  `AT+WRATECTRL` / `AT+WMCS`, `AT+WTXPOWER`, only the ones saved, to an AT root, once per root up (not after
  Canopy's own Start / Restart, which sends them itself; not while a FOTA holds the link: `skipped`). The ROOT_UP
  comes after the root's own setup (atcmd_wsio.c `_atcmd_wsio_root_setup()`, its build rate on the restore path
  too), so these land over it. The SoftAP fields are never applied there: a running SoftAP whose `ssid`,
  `security`, `freq` or `country` differ from the saved ones is reported - GET's `start_mismatch`
  (`[{field, saved, running}]`, also whenever the root is read) and the event - and only a SoftAP restart brings
  them (Canopy does not restart it by itself). Each one: a console line and an event center record (kind
  `root_settings`, info; warning when refused / mismatched / skipped; `params` `why` (`root_up` | `link`),
  `restored`, `sent`, `failed`, `mismatch`, `skipped`), the last one in GET's `last_reapply`. Never a password.

## GET /api/settings/keys

`canopy/data/wsio_cfg_keys.json` (generated by `tools/gen_cfg_keys.py` from the SDK sources) without the nodes' keys,
plus `node_keys` (those, for reference only: the Planner's units) and `current`:

```json
{
  "version": 1, "generated": "2026-11-04",
  "source": {"repo": "generated from the SDK sources (sdk/api/wsio/api_wsio_tree_cfg.c)",
             "files": ["sdk/api/wsio/api_wsio_tree_cfg.c", "sdk/api/api_wsio_tree.h", "sdk/api/api_wsio.h",
                       "docs/wsio.md"]},
  "commands": {"cli": {"read": "wsio cfg", "write": "wsio cfg {key} {value}"},
               "at": {"read": "AT+WSIOCFG?", "write": "AT+WSIOCFG=\"{key}\",{value}"}},
  "groups": {"network": "링크/SoftAP/탐색", "sc": "Smart Connection", "fc": "Fast connect",
             "tree": "트리 보고/브로드캐스트", "canopy": "Console 자체 설정"},
  "keys": [
    {"key": "heartbeat_s", "type": "u16", "range": [0, 65535], "default": 600, "live": true, "applies": "live",
     "scope": "both", "group": "tree", "unit": "s", "source": "wsio_cfg", "dialects": ["cli", "at"], "...": "..."},
    {"key": "presp_always", "type": "bool", "default": true, "live": false, "applies": "next start",
     "scope": "root", "group": "network", "...": "..."},
    {"key": "oui", "type": "oui", "range": null, "default": "00:00:00", "...": "..."},
    {"key": "fast_connect", "type": "u8", "range": [0, 2], "default": 1, "scope": "root", "group": "fc",
     "source": "at", "dialects": ["at"], "saved": true,
     "read": {"at": {"cmd": "AT+WFASTCONN?", "re": "^\\+WFASTCONN:(\\d+)"}}, "write": {"at": "AT+WFASTCONN={value}"},
     "...": "..."},
    {"key": "period", "type": "u32", "range": [1, 86400], "scope": "console", "group": "canopy", "source": "console",
     "dialects": [], "...": "..."}
  ],
  "node_keys": [{"key": "tree_lost_s", "scope": "node", "group": "sc", "unit": "s", "...": "..."}, "..."],
  "current": {"adapter": "at_uart", "dialect": "at", "cfg": true}
}
```

* `type`: `u8` `u16` `u32` `i8` `bool` `oui` (`xx:xx:xx`) `str`. `range` [min, max] inclusive (null: none).
  `enum` [[value, label]] when the values have names.
* `live` true: takes effect at once; false (`applies: "next start"`): at the next `AT+WSOFTAP` / role start / reset.
* `scope`: `root` (the root's own behaviour), `both` (has to match tree-wide), `console` (Canopy itself). A
  `node` key (a node's own: Smart Connection's, the uplink's, the relay's) is **not in Settings**: the root has no
  remote cfg to the nodes (the firmware's `AT+WSIOCFG` refuses one with `+WSIOCFG:3`); `POST /api/settings` answers
  400 `NODE_KEY`. A group with no key left (Smart Connection) is not shown.
* `source`: `wsio_cfg` (the 30 keys of `wsio cfg` / `AT+WSIOCFG`), `at` (its own AT command), `console`.
  `dialects`: where the key can be set; a key outside the current dialect is shown but not settable (`available`
  false in GET /api/settings).
* `saved`: the WSIOCFG keys Canopy writes are **not saved** on the root (a reset brings back its saved values,
  the defaults if none were saved); fast_connect is.
* `fast_connect` `default` 1 is Canopy's, not the firmware's (off): a Start / Restart makes the root's equal to the
  value applied here, 1 until one is ("POST /api/root/{start|stop|restart}" above).

## GET /api/settings

```json
{
  "adapter": "at_uart", "dialect": "at", "source": "device", "error": null,
  "read": ["AT+WSIOCFG?", "AT+WFASTCONN?"],
  "values": {
    "heartbeat_s": {"value": 900, "default": 600, "differs": true, "from": "device", "live": true, "available": true},
    "fast_connect": {"value": 0, "default": 1, "differs": true, "from": "device", "live": true, "available": true},
    "period": {"value": 300.0, "default": 300, "differs": false, "from": "console", "live": true, "available": true}
  },
  "unknown_device_keys": {},
  "missing_on_device": []
}
```

* `source`: `device` (read from the root now) or `defaults` (no root, or a root without `cfg`; `values` are the
  key table's defaults with `from: "default"`). On the simulator the values start at the defaults and follow what was
  set.
* `from`: `device` | `default` | `console`.
* `unknown_device_keys`: keys the root lists that the table does not know (a newer firmware: regenerate the table);
  `missing_on_device`: table keys the root did not list (an older firmware).
* A read takes one round trip per read command (~0.1-1 s); 409-like conditions come back as `error` with
  `source: "defaults"` (e.g. `UART busy: FOTA image load in progress`).
* `GET /api/settings?keys=rbc,period`: those keys only, the root read for what answers them - the table
  (`AT+WSIOCFG?` / `wsio cfg`) when one of them is the table's, a key's own read command when it is asked for, no
  command at all for Canopy's own key (`period`: `read: []`). What the key cards of Control use (one key a
  card), so that opening a tab does not read the whole of the root's settings. A root key that was not read
  (`from: "default"` with an `error`: the link held by a FOTA) is not the root's value: the UI says "not read".

## POST /api/settings

```json
{"changes": {"heartbeat_s": 900, "presp_always": "off", "oui": "12:34:56", "period": 60}, "dry_run": true}
```

Values may be numbers or strings (`"0x10"`, `"on"`/`"off"`, `true`/`false` for a bool). Every key is validated
before anything is sent; then the commands go one by one.

```json
200 {"ok": true, "dry_run": true, "adapter": "cli", "dialect": "at",
     "plan": [{"key": "heartbeat_s", "value": 900, "target": "root", "cmd": "wsio cfg heartbeat_s 900"},
              {"key": "presp_always", "value": false, "target": "root", "cmd": "wsio cfg presp_always 0"},
              {"key": "oui", "value": "12:34:56", "target": "root", "cmd": "wsio cfg oui 12:34:56"},
              {"key": "period", "value": 60, "target": "console", "cmd": null}],
     "commands": ["wsio cfg heartbeat_s 900", "wsio cfg presp_always 0", "wsio cfg oui 12:34:56"],
     "warnings": ["oui: takes effect at the next start (AT+WSOFTAP / role restart / reset)",
                  "presp_always: takes effect at the next start (AT+WSOFTAP / role restart / reset)",
                  "tree settings are not saved: a reset of the root brings back its saved values (`wsio cfg save` / AT+WSIOCFG=\"save\" stores the live ones)"],
     "codes": [{"code": "NEXT_START", "key": "oui"}, {"code": "NEXT_START", "key": "presp_always"},
               {"code": "NOT_SAVED", "key": null}]}
200 {"ok": true, "plan": [...], "commands": [...], "warnings": [...], "codes": [...],
     "results": [{"key": "heartbeat_s", "value": 900, "cmd": "wsio cfg heartbeat_s 900", "ok": true,
                  "reply": ["[WSIO-TREE] cfg heartbeat_s 900"], "error": null}, ...]}
400 {"ok": false, "code": "INVALID",
     "errors": {"heartbeat_s": "0..65535", "nope": "unknown key", "presp_always": "0/1, on/off or true/false"}}
400 {"ok": false, "code": "NODE_KEY", "node_keys": ["rp", "tree_lost_s"],
     "errors": {"rp": "a node's setting: the root cannot set it on the nodes (no remote cfg); set it on each node",
                "tree_lost_s": "..."}, "error": "rp, tree_lost_s: a node's setting: ..."}
409 {"ok": false, "code": "NO_SOURCE", "error": "no root to send to (none)", "plan": [...]}
409 {"ok": false, "code": "BUSY_FOTA", "error": "UART busy: FOTA image load in progress", "plan": [...]}
501 {"ok": false, "code": "NOT_SUPPORTED_BY_DIALECT", "error": "no cli command for fast_connect on this root (FW gap)",
     "plan": [...]}
502 {"ok": false, "code": "ROOT_FAILED", "results": [... {"ok": false, "error": "the root answered ERROR"} ...]}
```

* AT form: `AT+WSIOCFG="heartbeat_s",900`, the OUI quoted (`AT+WSIOCFG="oui","12:34:56"`), bools as 1/0.
* With no root connected, `dry_run` adds `"preview": {"cli": [...], "at": [...]}` (the commands in both dialects).
* `console` keys (`period`) are applied in Canopy itself, no command.
* A body without `changes` is the console's old form `{period}` -> `{"ok": true, "period": 300.0}` (a `psk`
  in it is ignored).

## Profiles

Saved sets of values, `data_dir/profiles/<name>.json`. Name: 1-64 of `A-Z a-z 0-9 _ . -`, not starting with a dot.

```
GET  /api/profiles            -> {"profiles": [{"name": "field-a", "saved_at": "2026-11-04T00:32:48-0800",
                                                "note": "snapshot", "keys": 4}], "dir": "/var/lib/nrc-canopy/profiles"}
GET  /api/profiles/field-a    -> {"name": "field-a", "saved_at": "...", "note": "...", "from": "device",
                                  "values": {"heartbeat_s": 900, "presp_always": false, "oui": "12:34:57",
                                             "period": 120.0}}
POST /api/profiles/field-a  {"action": "save", "note": "snapshot"}            what differs from the defaults now
POST /api/profiles/manual   {"action": "save", "values": {"heartbeat_s": 900}}  the values given (validated)
POST /api/profiles/manual   {"action": "apply", "dry_run": true}               = POST /api/settings with its values
POST /api/profiles/manual   {"action": "delete"}
```

`save` (the default action) answers `{"ok": true, "profile": {...}}` and overwrites; `apply` answers exactly as
`POST /api/settings` plus `"profile"`; a `psk` in an old profile is skipped. A profile saved before the nodes' keys left
Settings: `apply` skips them (`skipped_node_keys`) and applies the rest (only node keys: 400 `NODE_KEY`).

## Labels and groups

A user name (`label`), groups (tags, several) and a `note` per node, kept in `data_dir/labels.json`
(`{mac: {label, groups, note, updated}}`). A node is keyed by its STA MAC, the root by its SoftAP MAC. Groups are what
the group control (P3) acts on.

* `label`: one line, <= 64 characters. `groups`: <= 16 names of 1-32 characters without `,` `;` or a line break
  (a list, or one `"a;b"` string; duplicates dropped). `note`: <= 500 characters. A record left with no label, group
  or note is removed.
* A damaged `labels.json` (not JSON, not an object) found at start is moved to `labels.json.corrupt-<YYYYmmdd-HHMMSS>`
  with a warning on stderr (the journal), and the labels start empty; the next save writes a fresh file and leaves the
  kept one alone. Records that fail the checks are left out, with a copy of the file kept the same way. When the file
  cannot be moved aside, every change answers 500 `WRITE_FAILED` instead of writing over it. `root_conf.json` is
  loaded the same way.

```
GET    /api/labels                 -> {"labels": {"02:ca:10:00:00:01": {"label": "pump room", "groups": ["east", "relay"],
                                        "note": "2F", "updated": 1793805062.8}}, "count": 1, "file": "..."}
POST   /api/labels/02:ca:10:00:00:01  {"label": "pump room", "groups": ["east", "relay"], "note": "2F"}
       -> 200 {"ok": true, "mac": "02:ca:10:00:00:01", "result": "added|updated|unchanged|removed", "label": {...}}
       -> 400 {"ok": false, "code": "INVALID", "error": "groups: 'a,b' - 1..32 characters, no , ; or line break"}
DELETE /api/labels/02:ca:10:00:00:01  -> 200 {"ok": true, "result": "removed"} | 404 {"code": "NOT_FOUND", ...}
GET    /api/groups                 -> {"groups": {"east": 2, "north": 1, "relay": 1}}
GET    /api/groups?members=1       -> {"groups": {...}, "members": {"east": ["02:ca:10:00:00:01", ...]},
                                       "online": {"east": 2, ...}}
```

A record also keeps `canopy_override` (P4, see "Canopy flag"): `POST /api/labels/{mac}` `{"canopy_override": false}`
marks the node monitor-only, `null` clears it, a body without the key leaves it as it is (`true` / `false` / `null`, or
`"yes"` / `"no"`; anything else 400 `INVALID`). A record with only an override is kept.

**CSV** (`GET /api/labels/export.csv`, UTF-8 with a BOM so that a spreadsheet reads Korean right):

```
mac,label,groups,note,canopy
02:ca:10:00:00:01,pump room,east;relay,2F,
02:ca:10:00:00:07,meter,,,no
```

`canopy`: `no` / `yes` / empty (no override). Importing a row without that column (the 4-column CSV of P2) keeps the
override the MAC has.

**Place** (optional): `room` (at most 32 characters), `row`, `col` (8 each), one line each, in the record only when set.
`POST /api/labels/{mac}` without them keeps the stored ones; `""` clears one. `GET /api/state` nodes carry `room`,
`row`, `col` (`""` when unset). The names CSV (`export.csv?cols=names`) is `mac,name,room,row,col`; an import whose
header names any of `name` / `room` / `row` / `col` sets only the columns it has (groups, note and override kept,
always a merge).

`POST /api/labels/import` takes the CSV as the body (`Content-Type: text/csv`, `?mode=merge|replace&dry_run=1`) or
JSON `{"csv": "...", "mode": "merge", "dry_run": false}`. A header row and `#` lines are skipped; the MAC in any case,
`-` or no separator. **merge** (default) sets each row (a row with the MAC alone removes that record); **replace**
makes the file the whole set. Every row is checked first: one bad row (or a MAC twice) and nothing is written.

```
200 {"ok": true, "applied": true, "mode": "merge", "dry_run": false, "rows": 3, "added": 1, "updated": 1,
     "unchanged": 0, "removed": 1, "errors": [], "count": 12}
400 {"ok": false, "applied": false, "code": "INVALID", "rows": 1, "added": 0, ...,
     "errors": [{"line": 3, "mac": "zz:zz", "error": "mac: aa:bb:cc:dd:ee:ff"}]}
```

In **`GET /api/state`** every node carries `user_label` (`""` without one), `groups` (`[]`) and `note` (`""`); a
`user_label` also becomes the node's `label` (it wins over the whitelist's label and the short MAC), with
`labeled: true`. The whitelist's `group` / `location` are unchanged.

## Firmware library

Node images for the FOTA chain, `data_dir/fw/` (`index.json` keeps the note, the upload time, md5, CRC-32 and the
identity; a `.bin` put there by hand is indexed on the next listing). Name: 1-128 of `A-Z a-z 0-9 _ . + -`, ending in
`.bin`, not starting with a dot (refused, not altered). At most 4 MiB.

```
GET    /api/fw              -> {"files": [{"name": "node.bin", "size": 945112, "md5": "...", "crc32": "1a2b3c4d",
                                "fwid": "4999153-mh200s1", "uploaded": 1793809283.2, "note": "", "mtime": ...,
                                "ota": {"wsio": {"chunk": 1024, "chunks": 923, "fits": true}}}],
                                "dir": "/var/lib/nrc-canopy/fw", "max_bytes": 4194304}
PUT    /api/fw/node.bin?note=..&overwrite=1     the raw image as the body        -> {"ok": true, "file": {...}}
POST   /api/fw              multipart (field "file", optional "note", "overwrite") or raw with X-Filename: node.bin
POST   /api/fw/node.bin     {"note": "field 11-04"}                               -> {"ok": true, "file": {...}}
DELETE /api/fw/node.bin                                                          -> {"ok": true, "deleted": "node.bin"}
409 {"ok": false, "code": "EXISTS", "error": "node.bin exists (overwrite=1 replaces it)"}
413 {"ok": false, "code": "TOO_LARGE", "error": "4194305 bytes: at most 4194304"}
```

`fwid`: what the image carries after `\x01CANOPY-FWID:` (sample_wsio_tree; read as the firmware's loader reads it:
every occurrence, printable ASCII, at most 23 characters; the FOTA job's image reader the same; only then the library
tries `CANOPY-FWID:` without its `\x01`; an image built with the earlier marker `WSIO-FWID:` has no identity here), the
identity the nodes report in LINKSTAT field 21 and in their REBOOT event - the census compares it. `ota` has one
key, `wsio` (the name of the link the FOTA chain runs over, kept as the key): `ota.wsio.fits`, the image fits the
Canopy FOTA of the chain (2048 x 1024 B).

## Targets

What a FOTA job or a send goes to (`targets` in the body):

```
"all"                                                     every node in the tree (the default)
["02:ca:10:00:00:01", ...]                                these MACs
{"kind": "groups", "groups": ["east", "relay"]}           the members of any of these label groups
{"kind": "macs", "macs": [...], "include_offline": true}  also nodes disconnected / never seen
{"kind": "all", "include_monitor_only": true}             also nodes without the Canopy app (monitor-only)
```

Reachable = `online`, `stale` or `unreported` (the root's table lists it); others are left out unless
`include_offline` (and counted in `offline`). A monitor-only node (`canopy` false, see "Canopy flag") is left out
unless `include_monitor_only` and listed in `skipped: [{"mac", "reason": "monitor_only"}]` - a send shows it as a row
with `status: "skipped"`, `detail: "monitor_only"`, a FOTA job logs it. A MAC Canopy does not know is kept (an AT root
that has not reported it yet) and listed in `unknown`. The list is sorted deepest hop first; `hops` =
`{"1": 6, "2": 17, "?": 1}`.

## FOTA chain job

`POST /api/fota/job` `{"action": "start", "image": "<name in the library>", "targets": ..., "options": {...},
"dry_run": false}`; `{"action": "abort"}`; `{"action": "skip_step"}`. One job at a time (409 `BUSY_JOB`); 501
without `fota_chain`.

**Backends** (`GET /api/fota/job` `backend`):

* `wsio` (at_uart, at_spi, cli and the simulator; the only one; the value names the root's link and is kept): the
  Canopy FOTA session (`canopy/fota_at.py`, this host as the sender of protocol 0x0002) over the adapter's link. Steps: `targets` (the list, then the root's table for hops and
  topology), `prepare` (the root's AT+WSIOBCMC / AT+WBCMCMCS / AT+WBCMCBUF read; relay or level slots; the root's
  group MCS and DTIM buffering for the broadcast part), `bcast` (INFO x3, the erase wait, N full passes with an END
  round and per-hop medians after each, then the union rounds; slots cleared), `repair` (unicast sweeps: END to each
  incomplete node, its chunks), `apply` (APPLY to each complete target, deepest first, ACKed; delay + spread + hop
  steps kept <= 600 s; the REBOOT events watched for the image's FWID), `restore` (the console's per-session
  settings off, the values read at `prepare` put back), `census` (a report request to every node: who runs the
  FWID, who runs something else, who did not answer).

The `canopy` backend of before (the old simulator's root-side FOTA: `canopy fota load / start / apply`) is gone:
`options.backend` is ignored, and the plan's / state's `sim` key is kept, always false.

**Options** (`wsio`; the tool's option in brackets, defaults in brackets):

| option | default | |
|---|---|---|
| `slots` | `relay` | `relay` (`--relay-slots auto`), `level` (`--level-slots <level_w>`), `none` |
| `level_w`, `level_dup` | 50, 2 | level slots: W ms, the root's copies |
| `relay_group` | true | `--relay-group` |
| `bcast_passes`, `bcast_until_med` | 2, 0 | `--bcast-passes`, `--bcast-until-med` |
| `pace`, `slot_ms`, `copy_ms`, `slot_ttl`, `erase_wait` | auto | as the tool |
| `group_mcs`, `ch_bw`, `group_frames`, `legacy_airtime`, `mode`, `force`, `session` | tool | as the tool |
| `repair_sweeps`, `repair_queries` | 3, 12 | the tool's REPAIR_SWEEPS / REPAIR_QUERIES |
| `apply`, `apply_delay_s`, `apply_spread_s`, `apply_hop_step_s`, `apply_wait_s`, `apply_all` | true, 5, 595, 0, 1200, false | `apply --delay --spread --hop-step --wait --all` |
| `census`, `census_spread_ms` | true, 0 (auto) | `missing --spread` |
| `node_info` | true | the APPLY's reboot watch and the census by the SDK node info (`at AT+WSIOTREE="<node>"`, the node's `fw`); false: REBOOT events and the report request only (the tool's) |
| `restore` | true | put the root's AT values back |
| `abort_after_apply` | false | an abort once an APPLY went out still sends ABORT x3 (off: none, see below) |

An option the backend does not use comes back in `warnings`.

```
200 (dry run) {"ok": true, "dry_run": true, "backend": "wsio", "adapter": "at_spi", "steps": [...],
               "image": {...}, "targets": {"count": 199, "hops": {...}, "offline": [...], ...}, "options": {...},
               "commands": ["proto 2", "txres on", "hex on", "tree", "sendhex <relay> 0517...", "at AT+WBCMCBUF=0",
                            "sendp 2 all 2004d2...", ...],
               "commands_at": ["AT+WSIOPROTO=2", ...]                            (at_uart: the same in raw AT)
               "estimate": {"pace_ms": 897, "slots_n": 37, "slot_ms": 20, "pass_s": 176.0, "bcast_s": 380.0, ...},
               "warnings": [...]}
200 (start)   {"ok": true, "job": 3, "backend": "wsio", "plan": {...}}
```

`GET /api/fota/job`:

```json
{"id": 3, "state": "running", "running": true, "backend": "wsio", "adapter": "at_spi", "session": 4242,
 "image": {"name": "node.bin", "size": 945112, "md5": "...", "crc32": "...", "fwid": "..."},
 "targets": {"kind": "groups", "groups": ["east"], "count": 41, "hops": {"1": 6, "2": 30, "3": 5}, "in_table": 41,
             "macs": ["..."], "offline": [], "unknown": []},
 "steps": [{"name": "targets", "status": "done", "t0": 1793810001.2, "t1": 1793810003.0}, ...,
           {"name": "bcast", "status": "running", "t0": ...}],
 "step": "bcast", "pass": {"full": 1, "passes": 2, "union": null}, "pass_label": "full 1/2",
 "chunk": {"pos": 412, "size": 923}, "pace_ms": 897, "round": 0, "eta_s": 1112.0,
 "wait": {"kind": "erase_wait", "seconds": 50, "since": 1793810010.0, "total_s": 50.0, "left_s": 12.3},
 "hops": {"1": {"targets": 6, "answered": 6, "complete": 2, "med": 98.0, "p25": 95.1, "p75": 100.0}, ...},
 "counters": {"tx_chunks": 412, "tx_err": 0, "nacks": 0}, "complete": 0, "incomplete": [],
 "nodes": {"02:ca:..": {"hop": 2, "done": false, "pct": 97, "silent": false, "erasing": false, "st": "receiving"}},
 "apply": {"sent": 40, "accepted": 39, "refused": ["..."], "rebooted": ["..."]},
 "census": {"ident": "...", "running": 38, "other": {"mac": "fwid"}, "silent": ["..."], "targets": 41,
            "versions": {"...": 38}},
 "restore": {"found": {"WSIOBCMC": 0, "WBCMCMCS": -1, "WBCMCBUF": 0}, "result": {...}},
 "log": [{"ts": ..., "text": "relay slots: pace = ..."}], "error": null, "started": ..., "finished": null}
```

* `state`: `idle` `running` `done` `failed` `aborted`; a step: `pending` `running` `done` `skipped` `failed`
  `aborted`. `hops` per hop: targets, answered (the latest END round), median / p25 / p75 of the chunks held
  (cumulative; complete = 100 %), complete. `eta_s`: the running step's rest (broadcast: the pass and the passes after
  it at the pace; repair: nodes left; waits: what is left).
* `abort`: ABORT x3 to the nodes, the slots cleared, the root's values put back (`restore` marked "after the abort").
  **Once an APPLY went out** no ABORT is sent (`abort_after_apply` false, the default): a node that accepted the APPLY reboots
  into the new image on its own timer, and what an ABORT does to it then is not known on the field firmware - the
  log says "abort after the APPLY went out: no ABORT to the nodes"; the slots are still cleared and the root's values
  put back. **HW check pending**: a node's answer to
  ABORT between its APPLY ACK and its reboot (with `abort_after_apply: true`).
* `skip_step` (bcast, repair, apply's reboot watch, census): the step ends now and the chain goes on (a skipped
  broadcast still clears its slots). The APPLY loop itself is not cut: every complete target gets its APPLY (a skip
  or abort asked meanwhile waits for the REBOOT watch; half the targets on the new image is the one result that
  cannot be undone); the skip then ends the watch (`apply` skipped, note "the REBOOT watch"), and with no watch
  (`apply_wait_s` 0) it is dropped - it never ends the census instead.
* While a `wsio` job runs on an AT adapter it owns the link from its start answer on (before its thread runs): the
  node-table poller pauses; raw lines, settings, root control, sends and polls answer 409 `BUSY_FOTA`, and a command
  any other thread hands the adapter is refused unsent (`run_line_command`, the job's thread is the owner).
* `GET /api/fota/job` answers a copy the job's thread takes of the session's numbers (`nodes`, `hops`, `counters`,
  `complete`; at most every 0.5 s and at every step): the session's own tables are never walked by the HTTP thread.
* Every log line goes to the event stream (`[fota] ...`, recorded in the session file) and progress as events of kind
  `job` (`data`: `{t: "job", job, kind: start|step|pass|chunk|round_done|...|end, step, state, ...}`, at most one a
  second except step changes).
* The job is in memory: a restart of Canopy forgets it (the nodes' sessions end on their own idle close).

## Root firmware (AT root)

The AT root's own firmware from the firmware library over its AT link (canopy/rootfw.py; the root's side
`AT+WSIOFWUP`, NRC_MACSW docs/atcmd_wsio.md "Root firmware update"). Needs `root_fwup`.

`POST /api/rootfw` `{"op": "start", "fw": "<name in the library>", "force": false, "apply": true, "dry_run": false}`:

* the image first: 64 KiB at least, an XIP vector table, `HSPI_OPEN:` (an ATCMD HSPI root; a node or UART image would
  cut the root off the host: 400 unless `force`); no `AT+WSIOFWUP=` in it: a warning (its next update needs USB).
  `dry_run`: the plan (`image`, `check`, `chunks`, `warnings`, `problems`), nothing sent.
* 409 while a FOTA chain job, an image load or another root update runs; 501 on an adapter without `root_fwup`.
* the session (a thread) owns the link from the start answer to the apply as a `wsio` job does (409 `BUSY_FOTA`
  elsewhere): `check` (`AT+WSIOFWUP?`: the FOTA area's size, the running image's CRC; `AT+VER?`), `begin`, `transfer`
  (1 KiB chunks as `sendp 65534 all <offset BE32 + data>`, each until its send done; a refusal or no answer: the root's
  `<written>` says where to go on - a root that does not answer (its AT task starved by a join storm's SAE) is asked
  again after 5, 10, 20 and 30 s, and the session gives up only on an answer that says it ended, or after 70 s in all,
  under the root's own 120 s idle end), `verify` (the root's CRC-32 over the FOTA area and image check), `apply` (the
  root's OK, its reboot 0.5 s later), then the link back to the adapter and `confirm`: `AT+WSIOFWUP?` every 5 s until
  the root answers from its new boot, `installed` when its running CRC is the image's.
* `apply: false`: staged and verified only (`result: verified`).
* the pace (`pace` in the state): a root with `<paced>` 1 rests between the pieces of a chunk by itself (`root`: 1 KiB
  chunks back to back). An older root writes a whole chunk with its IRQs off - on a slow flash (the 200-node field
  root: 0.57 s a KiB) back to back its watchdog resets it (11-11) - so two chunks in a row over 0.2 s switch it to
  128 B chunks and twice their round trip of quiet after each (`slow flash`; ~0.5 kB/s on that flash). `chunk`
  (16..1024 bytes) and `gap` (0..10, times a chunk's round trip) in the start request set the pace instead
  (`operator`).

`POST /api/rootfw` `{"op": "abort"}`: before the apply the session stops and the root drops what it staged
(`AT+WSIOFWUP="ABORT"`); 409 once applying.

`GET /api/rootfw`: `{id, phase: idle|check|begin|transfer|verify|apply|confirm|done|failed|aborted, running, result:
installed|not installed|unconfirmed|verified|failed|no answer, error, image, check, warnings, size, written, pct,
rate_bps, eta_s, retries, chunk, gap, pace, root (the root's last +WSIOFWUP), ver_before, ver_after, running_before, running_after,
installed, log: [{ts, text}]}`. Log lines also go to the event stream as `[rootfw] ...`. In memory only.

## Send

`POST /api/send` `{"action": "...", "targets": ..., "mode": "unicast"|"broadcast", "hex": "...",
"resend": 0, "dry_run": false}` or `{"action": "...", "retry_failed": true}` (the last send's failed nodes, unicast,
offline or not). One send at a time (409 `BUSY_JOB`); a background job: `GET /api/send` has it.

| action | group | at_uart / at_spi / cli / sim (SDK node info / control; app CTRL) |
|---|---|---|
| `ping` | sdk | SDK node info `AT+WSIOTREE="<MAC>"`: the node's `+WSIONODE` is the ACK |
| `reboot` | sdk | SDK node control `AT+CANOPYNCTRL="<MAC>",1` (the node reboots 1..3 s after its answer) |
| `clean` | sdk | `AT+CANOPYNCTRL="<MAC>",2` (the tree's saved state and the fast-connect records - STA, SoftAP, IP - erased, also with fast connect off, then a reboot; a relay's or a root's SoftAP starts fresh and its nodes join again) |
| `clean_noreboot` | sdk | `AT+CANOPYNCTRL="<MAC>",2,1` |
| `mcs` | sdk | `AT+CANOPYNCTRL="<MAC>",3,<mcs>`: `"mcs"` 0..7 / 10 = a fixed MCS (the node's uplink rate control off, its relay SoftAP's downlink on the same MCS), `"rc"` (or 255) = rate control on; a sample_wsio_tree node keeps it in NVS (the SDK's default handling does not keep it over a reboot). Unicast only, `gap_s` 1 s by default (below) |
| `light_on` / `light_off` | app | CTRL SET `05 01 <seq> 01` / `00` (broadcast: `05 01 <seq> 01 02`, its NOACK flags byte); 501 unless `[app] controls` has `light` |
| `raw` | app | `hex` = the frame (<= 40 B); a CTRL `05 op seq ..` is matched by seq |
| `report` | app | CTRL RCFG `05 19 <seq> <mode> 00 <period s, 2 B BE>`: `"report_mode"` `poll` (1) / `periodic` (0) / `query` (ff, nothing changes), `"report_period_s"` 30..3600 (none: the node keeps its own); saved in the node's NVS, the ACK the settings in force (below) |
| `cfg` | app | CTRL CFG `05 1b <seq> <1 GET \| 2 SET> <flags> <jitter s> <items>`: a node's tree settings by id (below, "Node tree settings") |

"sdk" actions use what the SDK gives every node whatever its application (a node of another application too: README "SDK node info
vs app features"); "app" actions are sample_wsio_tree's application features, offered only when the config says the
nodes run it:

```
[app]
controls = light          # light_on / light_off (sample_wsio_tree's CTRL SET); the deb's config and the default
                          # + ctrl: ping / reboot on an AT root as the app CTRL GET / REBOOT 0x10 (as before the
                          #   SDK node info); none (or empty): no app feature
linkstat_poll = 0         # 1: the AT poller sends one LINKSTAT report request instead of each node's node info
```

`GET /api/send` `actions[]` carries `group` ("sdk" | "app"); a disabled action has `unicast: false` and a `reason`
(an app feature turned off says so). A plan (dry run) also has `group` and `how` (`sdk`, `app`). A root
found built without the Canopy module ("Capabilities"): the SDK node controls (`reboot`, `clean`, `clean_noreboot`,
`mcs`) answer 501 `NOT_SUPPORTED_BY_DIALECT` with `"gap": "root_no_canopy"`; `ping` (the node info) and an app CTRL
`ping` / `reboot` (`[app] controls` has `ctrl`) still go.

`mode`: `broadcast` = one reliable broadcast to every node from an ATCMD root (below); groups / lists always go
unicast (400). Unicast frames
go one by one with the field chain's gaps (50 ms, 100 ms from hop 2): `AT+WSIOSEND="<mac>",5,"<hex>"` (at_uart) / `sendhex <mac> <hex>` (at_spi) / an `@S`
line (cli; an SDK node info / control there: `wsio info` / `canopy nctrl`). Then the
ACKs are collected for 10 s (+ 50 ms a node). An SDK node info / control (`ping`, `reboot`, `clean*` on AT; `clean*`
on a CLI root) waits for each node's answer (up to 3 s) before the next node: its row is `ok` with the answer
(`hop`, `up`, `fw`) or the control taken, `refused` when the node refused the control (busy, its application's
hook, or the control did not come from the root the node knows - a node takes controls from its tree's root only,
and refuses them while it knows no root yet, e.g. the first beacon after its boot: ask again) or answered without one (an SDK before the node control), `no_ack` without an answer; at_spi sends it as
`at AT+WSIOTREE=...`.

The node MCS (`mcs`): `{"action": "mcs", "mcs": 3 | "rc", "targets": ..., "gap_s": 1.5}`. Its answer's `<tx_mcs>` is
the setting the node took (0..7, 10, 255 = rate control): the row is `ok` ("MCS 3 taken" / "rate control taken", `mcs`
= what it took), `refused` when the node refused it (ctrl result 1), answered for another control (a node without op
3) or took another setting than asked, `no_ack` without an answer. The node's report then has `ext.mcs_cfg` (the
setting; a plain node info answer's `<tx_mcs>` stays `ext.mcs`, its last TX MCS, 255 = none -> left out). A whole
tree goes one node at a time: each node's answer (or its 3 s timeout), then `gap_s` (0..10 s; `mcs` 1 s by default,
the other SDK actions their 50 / 100 ms gaps) - never a group frame, whose ~200 answers at once would congest the
root. A plan of an SDK action has `gap_s` and `eta_max_s` (every node timing out), the job `mcs`, `gap_s`,
`eta_max_s`. `POST /api/send {"cancel": true}` (operator, audited as `send cancel`) stops a running send between two
nodes: the rest `skipped` ("cancelled"), the job state `aborted`; 409 `NOT_RUNNING` when none runs. The WebUI has the
control in a node's detail and, for every node, in Settings -> Node MCS; the root's own downlink MCS (`AT+WMCS` /
`AT+WRATECTRL` on the root's SoftAP) is not set from Canopy.

The report settings (`report`, sample_wsio_tree's CTRL RCFG over `AT+WSIOSEND`, no root change):
`{"action": "report", "report_mode": "periodic", "report_period_s": 60, "targets": ..., "node_poll_s": 3600}`. The node
applies them at once and keeps them (NVS `sc_rmode`, the tree setting `report_period_s`); its ACK
(`81 <seq> <state> 19 <res> <mode> <period>`) makes the row `ok` ("periodic 60 s taken"; res 2: "in force, not
saved"; a `query`, which changes nothing: "now: poll 60 s", `report_query` true), `refused` (res 1: out of the node's range) or `no_ack` (a node of older firmware counts the op unknown and does
not answer); the row gets `report_mode` / `report_period` / `report_res` (the ACK's res) and the node's report
`report_mode` / `report_period` (`ext`, also from the LINKSTAT's fields
28 / 29). Sent to every node (`targets` "all"; not a `query`, not `"node_poll": false`) the AT node poll follows:
`periodic` sets it to `node_poll_s` (default 3600, 0 off; the poll mode's period kept in data_dir/report.json), `poll`
puts the kept period back (300 when none) - saved as `POST /api/poll` saves it; the plan has `node_poll_s`, the job
`node_poll` `{node_poll_s, was}`. `GET /api/report` -> `{"tree": {mode, period_s, ts, node_poll_s, node_poll_s_before}
| null, "node_poll_s", "available", "period_range": [30, 3600], "node_poll_s_periodic": 3600}`.

**Broadcast** (`"mode": "broadcast"`, `"targets": "all"`, optional `"copies"` 1..4 - none: the root's default, 2):
one `AT+WSIOBC=256,"<hex>"[,<copies>]` (at_spi: `at AT+WSIOBC=...`; the firmware's atcmd_wsio_tx.c
`_atcmd_wsio_bc_set()`): the app CTRL under protocol 0x0100 (NRC_WSIO_PROTO_APP, what AT+WSIOSEND sends under) in the
reliable broadcast envelope - every relay forwards it in its level slot as many times, a node takes it once. The root
answers `+WSIOBC:<id>` `OK`, then `+WSIOEVENT:"BC_DONE",<id>,<status>` (2 its last copy went, 3 a copy did not; one
copy: it may come before the OK). No node answers a broadcast, so only frames no node answers go: `report`
(`poll` / `periodic`: RCFG with MR_CTRL_F_NOACK, `05 19 <seq> <mode> 02 <period>`; a `query` is answered: 400),
`light_on` / `light_off` (SET with its trailing flags byte MR_CTRL_F_NOACK, `05 01 <seq> <state> 02`: applied without
an ACK; a node whose firmware predates that byte ignores it and ACKs - each such node answers; the plan's
`broadcast.note` says so), `cfg` SET (NOACK, below; a `cfg` GET is answered: 400) and
`raw` in a no-ACK CTRL form (GET with NOACK and not REPORT|NOW, RMODE / RCFG / ROOTJOIN with NOACK, SCINFO / STAT
with NOACK and a jitter not 0; not SIGMIN, which a node does not take from a broadcast). Everything else (ping, reboot, clean*, mcs, a raw SET or ACKed frame) answers
400 `NOT_BROADCAST` (`actions[].broadcast_not` says why); a tree with monitor-only nodes answers 400 `MONITOR_ONLY`
unless `include_monitor_only` (a group frame reaches them too). A root without the command: 501
`NOT_SUPPORTED_BY_DIALECT` `"gap": "AT+WSIOBC"` (the cli adapter always; an AT root once it answered a bare ERROR,
until the next link up). The plan has `"broadcast": {proto, copies, command, bc_done}` (`bc_done` false on at_spi until its
wsio-console passed one on - an older console never does; the first broadcast waits 2 s for it all the same); the job has `broadcast` `{proto, copies, command, id, bc_done, done_ts,
error, seq, result: sent | partial | unknown | failed}`. Rows: `bcast` (BC_DONE 2), `bcast_partial` (BC_DONE 3),
`bcast_unknown` (no BC_DONE in 5 s, or at_spi), `send_failed` (the root refused it: `+WSIOBC:<code>` ERROR or a bare
ERROR) - never `ok`; the reports show which nodes took it. Never sent again by itself; `retry_failed` sends only
`send_failed` rows, unicast. The WebUI: Control > Send's Broadcast mode (light on / off, a raw no-ACK CTRL, admin)
and Settings > Node values' "One broadcast" (the report setting, a tree settings write).

**Node tree settings** (`cfg`: sample_wsio_tree's CTRL CFG, op 0x1b, docs/sample_smart_conn_l2.md "CFG, op 0x1b";
ids, ranges, live / next-start and scopes from canopy/data/wsio_cfg_keys.json, tools/gen_cfg_keys.py):

```
{"action": "cfg", "cfg_op": "get", "keys": ["sig_min", "beacon_loss_min_ms", "st.bmt", "0x81"], "targets": ...}
{"action": "cfg", "cfg_op": "get", "targets": ...}                       # no keys: every key and status value
{"action": "cfg", "cfg_op": "set", "values": {"sig_dead": 5, "keep_alive_max_s": 120}, "targets": ...,
 "mode": "unicast" | "broadcast"}
```

A key by its name, its id (`24`, `"0x80"`) or, for the node's status values, `st.<name>` (`st.bmt` 0x80 beacon-loss
detection in beacons as this start set it, `st.parent_bi` 0x81 the parent's beacon interval TU, `st.relay_bi` 0x82 its
own relay's, `st.bcn_max_ms` 0x83 the longest beacon gap the node sizes its waits from (computed from the beacon intervals, not measured), `st.bi_ofs_max` 0x84 the relay offset span TU,
`st.fast_connect` 0x85 (this boot's), `st.bss_max_idle` 0x86 its own relay's BSS max idle s, `st.parent_idle` 0x87 the
BSS max idle its parent gave (1000 TU), `st.parent_bcn_ms` 0x88 the ms since its parent's last beacon; a leaf / an
unconnected node answers them `na`). Two of them are the node's own saved settings (`nv` in the
key table's `status_ids`, multi_role_wsio_app.h `MR_CFG_NV_*`): `st.nv_fast_connect` 0x89 (0 / 1) and
`st.nv_max_num_sta` 0x8a (its relay's children at most, 1..255, the node's build caps it) - a GET answers the saved
one with result `next` (-1: none saved, the build's); a SET of `st.nv_fast_connect` saves it for the node's next boot
(`next`), -1 erases it; `st.nv_max_num_sta` is read only (`remote_ro`).
A GET without ids answers 0x80..0x8a (`MR_CFG_ST_N` 11). Before anything goes on air every key and value is checked:
an unknown key, a root's own key (scope root), a read-only status id or one of the keys a node does not take remotely (`oui`, `acked_uplink`, `disc_mode`,
`bi_ofs_min_tu`, `bi_ofs_max_tu`, `st.nv_max_num_sta`: `remote_ro` in the key table, multi_role_ctrl.c `s_cfg_ro[]`),
`beacon_loss_min_ms` 0 (`remote_min` 1: detection off is not written remotely), in a broadcast one of the keys that go
to one node at a time (`tree_lost_s`, `sig_min`, `sig_margin`, `st.nv_fast_connect`: `remote_unicast`, multi_role_ctrl.c
`s_cfg_unicast[]`), a value out of the
key's range -> 400 `CFG_INVALID` with `"errors": {key: reason}`, nothing sent. The node checks the same again (result
`ro`): what is never written remotely (`remote_ro`, `remote_min`) on every SET, the broadcast limit
(`remote_unicast`) on a frame with the NOACK flag or one that came to every node - group addressed or in a reliable
broadcast (`nrc_wsio_rx_is_broadcast()`), so a raw `AT+WSIOBC` without the flag is a broadcast to the node too: not
answered, those keys not written. Canopy always sets NOACK on a broadcast. The op is not authenticated (the node takes it from the SA it
knows as its root, nothing more; a SET stays in the node's NVS) - docs/sample_smart_conn_l2.md "CFG, op 0x1b". A frame carries at most 32 GET ids /
6 SET items (`AT+WSIOSEND`'s 40 inline bytes; the node's MR_CFG_ITEMS_MAX 32): more go as several frames, each with
its own seq. Frames of the doc's examples (the seq picked when it goes):

```
GET  sig_min, beacon_loss_min_ms, 0x80, 0x81   05 1b <seq> 01 00 00 18 0c 80 81
SET  sig_dead=5, keep_alive_max_s=120         05 1b <seq> 02 00 00 1a 00 00 00 05 0b 00 00 00 78
SET  broadcast heartbeat_s=300, acked_dead_n=5 05 1b <seq> 02 02 00 03 00 00 01 2c 1f 00 00 00 05   (NOACK)
```

Unicast (the default) goes one node at a time and one frame at a time: the node keeps one request pending (a newer
one replaces it), so each frame's answer - its ACK `81 <seq> <state> 1b <req> <n>` (req 0 taken, 1 too many items,
2 malformed: refused whole) and its EVENT CFG `06 08 <seq> <sub> <n>` + n x `<id> <res> <i32 BE value in force>` - is
waited for (`ack_wait_s`, 5 s by default for `cfg`) before the next. Row `ok`: every item `live` (applied / in
force), `next` (saved, in force after the node's next start; the value is the one saved) or `na`; `refused`: the
request refused whole, or an item `range` / `key` / `nvs` / `ro` / `nomem` (the detail names them); `no_ack`: no
EVENT CFG in the wait (a node of older firmware has no op 0x1b). The row has `cfg` `{key: {res, v}}`. A SET is
idempotent: the resend rounds send a `no_ack` row's frames again. Every EVENT CFG also lands on the node: `GET
/api/node?mac=` has `cfg` `{key: {v, res, ts, sub}}` and `cfg_ts` (an item the node answered `key` / `nomem` is not
kept) - in memory and in the session recording (`@C {"t": "cfg", ...}` lines, rebuilt on a replay) as the reports
are; no other file. The plan has `cfg` `{op, all, items, keys, values, frames}` and `eta_max_s`.

To every node a SET may go as broadcasts (`"mode": "broadcast"`): one `AT+WSIOBC` per frame (6 values), flags NOACK,
jitter 0 - the node applies it and answers nothing (the `remote_unicast` keys are refused before, 400); rows `bcast*` as above, never sent again; the plan's
`cfg.verify` is the unicast GET of the same keys to send after it (the WebUI's "Read back"). A tree-wide GET is
unicast only (`NOT_BROADCAST`): a node refuses a NOACK GET without ids, and answers one of given ids after a jitter (0 -> MR_DIAG_JITTER_S 20 s), and ~200
EVENT CFG of up to ~245 B in a 20 s spread would crowd the root's UART / AT path; a broadcast GET would only be
offered with a jitter that grows with the node count (about 0.1 s a node: 204 nodes -> >= 20 s), and Canopy does not
build one. A `cfg` SET (not its dry run) needs the admin role, as the root's settings do; a GET the operator.

`POST /api/node/{mac}/cfg` `{"keys": [...]}` (operator; none: every key and status value) is the node panel's "Read
now": one CTRL CFG GET to the node (ACKed, jitter 0), fire and return -> `{ok, sent, adapter, seq, frame, cfg_ts}`
(the `cfg_ts` before; the answer lands in `GET /api/node`). More keys than one frame: 400 (use the send).

```
200 (dry run) {"ok": true, "dry_run": true, "action": "light_on", "mode": "unicast", "adapter": "at_uart",
               "targets": {...}, "commands": ["AT+WSIOSEND=\"02:CA:10:00:00:1E\",5,\"0501<seq>01\"", ...]}
GET /api/send -> {"job": {"id": 2, "state": "done", "action": "ping", "mode": "unicast", "counts": {"ok": 26, "no_ack": 3},
                          "rows": [{"mac": "..", "hop": 2, "status": "ok", "detail": "hop 2, up 3605 s, fw ..."}, ...]},
                  "adapter": "sim", "dialect": "at",
                  "actions": [{"name": "light_on", "unicast": false, "broadcast": false, "reason": "...",
                               "broadcast_not": "..."}, ...]}
```

Row `status`: `ok` (ACKed), `no_ack`, `refused` (the node refused the control), `send_failed`, `queued` (cli: a FOTA image load owns the UART), `skipped` (monitor-only, never sent; not
retried), `sent` / `pending` while it runs; a broadcast's `bcast` / `bcast_partial` / `bcast_unknown` (above). An ACKed row carries `rtt_ms` (the frame written -> its ACK in, the root's
console / AT round trip included). `ack_wait_s` (1..30, default 10) sets how long the ACKs are waited for after the
last frame (the Diagnose ping uses 3).

**Resend** (`"resend"`: 0..5, else 400; none given: `[app] send_resend` of the config, empty or out of range ->
`RESEND_DEFAULT` 0 in canopy/control.py; 0 = one try per node, the send as before; `GET /api/send` has
`resend_default` and `resend_range` [0, 5]). After the ACK wait the unicast rows still `no_ack` or `send_failed` are
sent again, up to `resend` more rounds, each followed by the same wait for its own rows (`ack_wait_s` + 50 ms a row of
that round; an SDK action: each node's answer, up to 3 s, as in the first round); the job ends early when no row is
left. An ACK of any try counts for its row: AT (at_uart / at_spi / a sample root) each try has a new seq and every
seq sent to the row is still waited for (`(mac, seq)`); an SDK node info / control is the node's answer during the try
(by MAC and op), a reboot / clean's node info check compares against the first try (boots, uptime). A row resent
before an earlier try's ACK arrived is not sent again once it has. Rows: `tries` (frames sent to it; 0 skipped),
`ack_try` (the try the ACK answered, when the row took more than one; its `rtt_ms` is that try's), `seq` the
last try's. The statuses keep their meaning. The plan has `resend`, `rounds` (1 + the resends that apply) and
`resend_not` (why this action / mode is sent once, else null), the job `resend`, `resend_not`, `round` (the one
running) and `rounds`; `eta_max_s` of an SDK plan counts every round. `{"cancel": true}` also stops a send before its
next round (the rows left as they are, "cancelled: not sent again"; state `aborted`). `retry_failed` (the Resend
failed button) is unchanged and takes `resend` too. `actions[]` has `resend_not` per action.

| action | resent by itself | why |
|---|---|---|
| ping (SDK node info, app CTRL GET) | yes | a question: a second one changes nothing |
| light_on / light_off, report, mcs, cfg (GET / SET) | yes | a setting: the same value twice is the same state |
| reboot / clean (SDK, ATCMD root or sample root on AT) | only rows whose node info check said "no reboot", or whose root said ERROR (nothing went out) | the existing verify (`VERIFY_TRIES`) tells "not done"; with no node info at all it is not known, so not resent ("not sent again: nothing tells whether it ran") |
| clean_noreboot | no | no node info check shows whether it ran |
| reboot (app CTRL REBOOT) | no | a lost ACK would reboot the node twice; nothing checks it |
| raw | no | a hand-made frame of unknown content (it may be a reboot or a FOTA command); the Resend failed button sends it again |
| any action, mode broadcast | no | every node would take it again |

## Poll

```
GET  /api/poll -> {"adapter": "at_spi", "dialect": "at", "available": true, "interval_s": 10.0,
                   "node_interval_s": 300.0, "node_delay_s": 300.0, "node_hold_until": 1793931322.4,
                   "command": "AT+WSIOTREE?", "node_command": "AT+WSIOTREE=\"<mac>\" (each listed node, ...)",
                   "last": {"ts": ..., "ok": true, "rows": 204, "truncated": false},
                   "by": "adapter", "node_poll": "sdk_info", "node_progress": {"ts": .., "asked": 37, "answered": 36,
                   "of": 204, "period_s": 300.0},
                   "last_nodes": {"ts": ..., "how": "sdk_info", "asked": 204, "answered": 201, "of": 204, "elapsed": 299.4},
                   "saved": {"tree_poll_s": 10, "node_poll_s": 300}}
POST /api/poll {"interval_s": 10, "node_interval_s": 300, "node_delay_s": 300}
                                        table 0 = off or 5..86400, node info 0 = off or 30..86400, hold-off 0..3600
                                        (cli and the simulator as AT)
POST /api/poll {"now": true}            read the table now (and every node, one after another)
POST /api/poll {"interval_s": 120, "dry_run": true}  -> the commands, nothing changed
```

AT: two polls of the adapter's own (`canopy/adapters/at_common.py`), kept in `data_dir/poll.json` (over the config's
`[interface]` at the next connect):

* **the table read** every `interval_s` (`tree_poll_s`, default 10 s): `AT+WSIOTREE?`, the root's node table in its
  memory - no air time. The UI refreshes the tree as soon as a new table is in (`runtime.tree_read` in
  `GET /api/connection` changed).
* **the node info poll** every `node_interval_s` (`node_poll_s`, default 300 s): each node of the last table asked for
  its SDK node info (`AT+WSIOTREE="<mac>"`, one air round trip; its answer updates the node's `hop`, parent, `rssi`,
  `up`, `kids` and ext `heap_free`, `fw`, `boots`, `rst`, `mcs`, `path`, `fota`), the queries spread evenly over the
  period - or with `[app] linkstat_poll = 1` one LINKSTAT report request to every node (sample_wsio_tree). Not before
  `node_delay_s` (`node_poll_delay_s`, default 300 s) after the link comes up or the root restarts (`ROOT_UP`): a power
  return gets no burst of queries while the tree re-joins (`node_hold_until`).
* **holds run on a monotonic clock.** The node poll's hold, the root SoftAP auto-start's grace delay and back-off,
  the CTRL ACK waits, the AT reply waits and the FOTA job's waits count `time.monotonic()`: a Pi that boots with a
  stale clock (fake-hwclock) and is stepped by NTP later neither ends a hold early nor stretches it (field 11-05: a
  hold of 300 s armed 25 min "in the past" was over at once, and the node poll asked 200 re-joining nodes 38 s after
  power-on). The times the API answers (`node_hold_until`, `node_poll_hold_until`, `auto_start.pending_at`) are
  still wall time (epoch s): the hold's remaining seconds added to the clock as it is when answered, so they move
  with a clock step and always say how much is left. Event and record timestamps (`ts`) stay wall time.
* **one tree request at a time** (the adapter's own rule): a table read waits for a node query or a ping that is out
  (at most 30 s) and goes before the node poll's next query. The root does not ask for it: the table read
  (`AT+WSIOTREE?`) reads the root's memory and never answers busy, and a node query (`AT+WSIOTREE="<mac>"`) is sent
  at once, without the tree task's one request slot (that slot is the all-node query `AT+WSIOTREE`'s, `:2` while it
  is taken); `:2` to a node query is a send that failed (no route, no TX buffer, no memory for its state).

* **the root stat poll** (a thread of its own, root-local, no air time): `AT+WSIOSTAT?` every `root_stat_s`
  (`root_stat_poll_s`, default 60 s, 0 off, at least 10) - the root's heap now / at the least and its counters
  (`GET /api/connection` `root.stat` = `{at, txres, l2, sys: {stations, heap_free, heap_min}, ts, ok}`, bytes) - and
  `AT+WSTAINFO` every `sta_info_s` (`sta_info_poll_s`, default 300 s, 0 off, at least 60; SoftAP running only) - the
  root's RSSI / SNR / TX and RX MCS of each of its own stations, one line each (a 204-node tree: its hop-1 nodes only),
  on the node as `root_link` (`/api/state` nodes, `GET /api/node`). `GET /api/poll` adds `root_stat_s`,
  `sta_info_s`, `stat_command`, `sta_command`, `last_root_stat`, `last_sta_info`; `POST /api/poll` takes
  `root_stat_s` / `sta_info_s` (kept in poll.json as the others).

A dry run lists both commands. A new period from here restarts the table read at once (no new hold-off, the root's
state and the root ready hooks not run again). cli: the same two polls, the table read as `wsio tree` and the node
info as `wsio info <mac>`. sim: as AT, by default the table every 10 s and the node info every 120 s after 20 s
(a real root's 300 s / 300 s would leave the demo without node info for minutes).

## Node ping (AT root)

```
POST /api/node/88:57:1d:f1:e0:f1/ping {"count": 3}        count 1..10 (3)
200 {"mac": "88:57:1d:f1:e0:f1", "count": 3, "ok": true, "sent": 3, "received": 3, "avg_ms": 15, "max_ms": 16,
     "rtts": [14, 15, 16], "done": true, "error": null, "ts": ..., "adapter": "at_spi"}
200 {... "ok": false, "received": 0, "error": "no reply", "code": "ROOT_FAILED"}
501 {"ok": false, "code": "NOT_SUPPORTED_BY_DIALECT", "reason": "replay: no tree echo (...)"}
```

The tree service's echo through an AT root: `AT+WSIOPING="<MAC>",<count>` (1 s apart), the replies
`+WSIOPING:"<mac>",<seq>,<rtt ms>` (at_spi: wsio-console's `ping <mac> seq <n>: <ms> ms`) and the end
`+WSIOEVENT:"PING_DONE","<mac>",<sent>,<received>,<avg>,<max>` (`ping <mac> done: ...`). The SDK answers it, whatever
the node's application (cli: `wsio ping <mac> <count>` and its `[WSIO-TREE] echo ...` line, no per-reply lines).
Under the tree request lock (a table read waits for it). An event center record (kind `ping`,
info / warning) and a console line; operator; audit `node.ping`. The capability is `node_ping` (every adapter, the
simulator too); the node panel's Ping uses it. The panel's Reset is the node's reboot (`POST /api/send` `reboot`); the
Scan, Search and Monitor buttons of before (Canopy CTRL) are gone. A control a root or a node does not have (a root
without the Canopy module, a node without the parent control) stays off and says why on hover.

## Neighbors

The strongest parents a node heard in Smart Connection's last listen (at most its tree setting `nbr_n`, 0..5,
default 5), per node in `GET /api/state` - absent until one came:

```
"neighbors": [{"bssid": "1c:e8:9e:cd:cf:74", "node": "1c:e8:9e:cd:cf:75", "rssi": -60, "hop": 1, "score": -78}],
"neighbors_ts": 1762823000.4,          the epoch s Canopy got them
"neighbors_via": "sdk"                 sdk (the node poll's +WSIONBR), app (CTRL NBR's EVENT NBR), else the adapter
                                       of the report (a periodic LINKSTAT's field 30, a full one's candidates)
```

`node`: the node key of the relay / root whose SoftAP the BSSID is (its `macs.ap`, the root's SoftAP, the relay MAC
rule naming a node shown), null when not known; `hop` null: none advertised; `score` null: not carried (the
LINKSTAT's) or none. They come with the node poll (`AT+WSIOTREE="<mac>"`: a root and a node with them, the
`+WSIONBR` line, docs/atcmd_wsio.md) and, in the periodic report mode, with each periodic LINKSTAT; selecting a node
asks nothing.

```
POST /api/node/88:57:1d:f1:e0:f1/neighbors {}
200 {"ok": true, "sent": true, "via": "info", "neighbors_ts": ..., "adapter": "at_spi"}     the node info carried them
200 {"ok": true, "sent": true, "via": "app", "neighbors_ts": <the previous>, ...}   none in it: CTRL NBR (0x1a, no
                                       ACK) went, its EVENT NBR lands in the state later; an older node: never
502 {"ok": false, "sent": false, "code": "ROOT_FAILED", ...}
501 {"ok": false, "sent": false, "code": "NOT_SUPPORTED_BY_DIALECT", ...}    not an AT root
```

`POST /api/send {action: "report", ..., "nbr_n": 0..5}` sets how many a node reports (CTRL RCFG byte 7, saved in the
node; its ACK's `nbr_n` the value in force).

## Canopy flag (monitor-only nodes)

Whether a node runs the Canopy app, per node in `GET /api/state`:

| field | |
|---|---|
| `canopy` | `true`, `false` or `null` (unknown) |
| `canopy_from` | `fw` (the firmware's flag), `override` (labels.json), `report` (the node sent `@C` lines), `null` |
| `canopy_override` | the operator's `true` / `false`, `null` when not set |
| `monitor_only` | `canopy === false` |

Decided in this order: (1) the **firmware's flag** - a REPORT / LINKSTAT key `canopy` (kept as `ext.canopy`) or a
node-table row (`{"t": "tree", ..., "canopy": 0}` from an adapter); the SDK node info carries it: the node's
capabilities (`+WSIONODE` `<caps>`, the CLI root's `wsio info` line `| canopy 0|1`; NRC_MACSW api_canopy.h
`NRC_CANOPY_NODE_CAP_*`) - bit 0 the firmware has the Canopy module (its node control and FOTA receiver: a firmware
built with `make CONFIG_CANOPY=n` answers 0 and refuses the controls), bit 1 its FOTA receiver runs (`ext.fota_rx`:
false greys out FOTA… only); a node older than the capabilities answers none, so its flag stays unset; it wins; (2) the
operator's **override** (label editor "No Canopy", labels.json `canopy_override`); (3) the **evidence**: a node that
sent any `@C` REPORT / EVENT / ACK line or an application report (LINKSTAT) is `true` - the SDK node info alone is not
evidence (every firmware answers it); (4) else `null` - a node only the root's node table lists (`wsio tree`,
`AT+WSIOTREE?`), one only an older firmware's node info was heard from, and the whitelist's never-seen
nodes. The root's placeholder is always `null`.

A **monitor-only** node: the map draws it dashed and grey; the node panel's Ping / Reset, Send… and
FOTA… are disabled with "No Canopy" as the reason; `POST /api/node/{mac}/parent` answers 409 `MONITOR_ONLY`; the targets leave it out unless `include_monitor_only`
(Targets); a drag of it is refused. `summary.counts.monitor_only` counts them. `null` is not monitor-only (sendable as
before: an `unreported` node may still run Canopy).

The simulator has a few nodes of another application (in the root's table, answering the node info, never a
report) and one built without the Canopy module (its node info's caps bit 0 clear: monitor-only from `fw`, its node
controls refused).

## Move a node (parent)

`POST /api/node/{mac}/parent` `{"bssid": "<new parent>", "mode": "once" | "pin" | "unpin", "dry_run": true}`. `bssid`
names the new parent by its SoftAP MAC, its STA MAC, its placeholder key (`ph:...`) or the root's SoftAP MAC; `unpin`
names none (the node's pin dropped).

```
200 (dry run) {"ok": true, "adapter": "sim", "dry_run": true, "supported": true,
               "plan": {"mac": "02:ca:10:00:00:05", "label": "N05", "mode": "once",
                        "from": {"key": "02:ca:10:00:00:03", "bssid": "02:ca:20:00:00:03", "label": "N03"},
                        "to": {"key": "02:ca:10:00:00:01", "bssid": "02:ca:20:00:00:01", "label": "N01", "is_root": false},
                        "hop_before": 2, "hop_after": 2, "hop_change": 0, "children": 0,
                        "command": "parent set 02:ca:10:00:00:05 -> 02:ca:20:00:00:01 (once)"}}
200 (dry run, no FW) {..., "supported": false, "code": "NOT_SUPPORTED_BY_DIALECT", "why": "root" | "node" |
                      "node_unknown" | "root_no_canopy", "reason": "..."}
501 {"ok": false, "code": "NOT_SUPPORTED_BY_DIALECT", "why": ..., "reason": "...", "plan": {...}}    (cli; at: a node without)
400 INVALID   the new parent is a leaf (no SoftAP), is below the node, is its parent already (once); bad mode / MAC
404 NOT_FOUND the node is not in the tree
409 MONITOR_ONLY / BUSY_FOTA
502 ROOT_FAILED  the root has no AT+CANOPYPARENT or could not send it, the node did not answer, or it refused the
              parent (or answered unknown parent: only a node without the directed probe):
              "result": {"ok": false, "sent": true, "res": "refused" | "unknown", "error": "...", "pin": {...}}
502 NODE_JUST_JOINED  no answer from a node that joined moments ago (its first line or its last join / roam under
              15 s ago, or no node info of it before the request) - the move was sent again after 10 s and that
              went unanswered too: "fresh": "joined" | "no_info", "retried": true, "first_result" / "result"
              the two answers. A second try that is taken: 200 with "retried": true, "first_result".
200 {"ok": true, "plan": {...}, "result": {"ok": true, "sent": true, "res": "ok", "pin": {"pinned": true,
                                            "once": false, "bssid": "02:ca:20:00:00:01"}}}
```

* The new parent by a relay's SoftAP MAC: an ATCMD root's node info carries none, so Canopy takes it from a child the
  AID path places under it (its BSSID, `ap_from: "child"`), else - a relay with stations on its SoftAP, or a move that
  names its STA / SoftAP MAC - from the relay MAC rule (Settings -> Relay MAC, `ap_from: "rule"`); a node whose report
  said its SoftAP MAC (zero: a leaf) is never given one. A wrong one costs little: the node takes it, its directed
probe gets no answer and it drops the request (`pin.refused`; a node without the probe answers unknown parent).
* No node info of the node yet (an AT root polls each node 300 s after the link comes up): the request asks the node
  first (`AT+WSIOTREE="<mac>"`, up to 3 s) and decides on its answer.
* `hop_max` of the deep-move warning: the WSIO tree's 4 (`NRC_WSIO_TREE_HOP_MAX`), `[app] hop_max` in the config over it.
* A dry run always answers the plan (the UI's confirm dialog); `supported` says whether it can be sent: the source's
  capabilities (`set_parent` for `once`, `set_parent_pin` for `pin` / `unpin`) and, on an AT root, the node's own
  (`ext.parent_ctl`, its node info's caps bit 2: `why` `node` = its firmware has no parent control, `node_unknown` = no
  node info yet). The CLI root has no command (FW gap #16, `why` `root`). An AT root found built without the Canopy
  module (its node info's 13 fields, "Capabilities"): `why` `root_no_canopy`, nothing sent.
* A bare `ERROR` to `AT+CANOPYPARENT` / `AT+CANOPYNCTRL` (no `+CANOPY...:<code>` line before it: the root's AT parser
  does not know the command) from a root not known to have the module: the error reads "AT+CANOPYPARENT: the root
  does not know this command: built without Canopy, or older firmware" (a node control on a sample root: only after
  the console's own `Unknown command: canopy`).
* **ATCMD root**: `AT+CANOPYPARENT="<mac>","<bssid>",<0 once | 1 pin | 2 unpin>` (the firmware's docs/atcmd_wsio.md);
  the node answers at once with `+WSIONODE` ctrl op 4 - res 0 taken, 1 refused (its own subtree, past hop_max, no path,
  another root's, a once while pinned to another parent), 2 unknown parent (only from a node built without the directed probe; a node with it takes a parent it did not hear,
  probes it first and, with no answer, drops the request: `refused` below) - and its pin
  fields, which Canopy keeps as `ext.pin` `{pinned, once, refused, bssid}` (the node panel's "Pinned to", the Nodes
  table's pin mark; `refused`: a request the node took on its listen before and its path rules refused at the roam, or whose directed
  probe got no answer). The move itself shows in the tree a scan cycle or a few later; a failed roam returns the node to its old
  parent.
* The node's rules (firmware docs/wsio.md "Node identity and control", "Parent"): `once` - one roam without the
  improvement gates (dwell, confirm, dead-band), then Smart Connection's usual rules; dropped if not done within 4 scan
  cycles. `pin` - kept in the node's NVS (`sc_parent`; the clean procedure erases it), no improvement / weak-link roam
  while that parent has a path and its link is not weak; lost (or weak), the usual rules keep the node attached and it
  goes back once it hears that parent with a path at sig_min + dead-band; a pinned relay's subtree stays with it. `unpin` - the pin dropped (the node panel's Unpin; no confirmation: it moves nothing).
* The simulator moves the node itself (its root answers `AT+CANOPYPARENT` as the firmware does; the node roams under
  the new SoftAP 1.5..4 s later, as a real move would; a parent it does not hear - no such relay, or out of reach -
  does not answer the probe and the request is dropped, `pin` bit 2; `pin` also keeps it from roaming away, `unpin`
  lets it roam again). Its nodes all have the directed probe; the fake root (`canopy/sources/atroot.py` `Root.no_probe`,
  `tools/fake_atroot.py --no-probe <sta>`) answers result 2 for the nodes named there.
* **Intended difference from the host of before**: result 2 reads "unknown parent (a node firmware without the directed
  probe)" (`at_common.set_parent`); the host of before said the node does not hear that parent. A current node firmware
  never answers 2 (it probes a parent it has not heard), so the text names the only node that does: an older one.
  `tools/test_parent.py` `test_unknown_parent_answer` checks the text.
* `children` = the nodes below it (they move with it); `hop_change` = hops after - before for the node and each of
  them; `height` = the subtree's height; `pinned` = the node's pinned parent now (null: none / not known);
  `warnings: ["too_deep"]` (`depth_after`, `hop_max`) when the deepest node it moves
  would be past hop_max - the node refuses a parent past it itself, a node below it would be cut off (R4).
* The UI: drag a node on the map onto a relay or the root (valid targets highlighted, the rest faded; a leaf, its own
  subtree and its current parent are not targets; Esc cancels), confirm (node, parent before -> after, hop change,
  nodes that move along, the pin now, mode - `pin` preselected for a pinned node -, the command), then it watches the
  state for 20 s for the node to appear under the new parent; a refusal or an unknown parent is told by the node's
  answer. The move plan window is the confirmation (not in the console's confirm list).

## Diagnose and Health

`GET /api/node/{mac}/diag?minutes=60` (1..60):

```json
{"mac": "02:ca:10:00:00:02", "now": 1793814341.4,
 "node": {"label": "N02", "status": "online", "hop": 2, "parent": "02:ca:10:00:00:03", "rssi": -71, "canopy": true, "...": "..."},
 "path": [{"mac": "02:ca:10:00:00:02", "label": "N02", "hop": 2, "status": "online", "rssi": -71, "snr": 21, "age": 1.4,
           "last_seen": 1793814339.9, "placeholder": false, "is_root": false, "monitor_only": false, "last_ack": null},
          {"mac": "02:ca:10:00:00:03", "...": "..."}, {"mac": "ph:02:ca:20:00:00:00", "label": "ROOT", "is_root": true, "...": "..."}],
 "link": {"minutes": 60, "samples": [[1793814300.1, -70, 22], ...], "rssi": {"min": -80, "max": -68, "avg": -72.5,
          "median": -72, "last": -71, "n": 14}, "snr": {...}, "parents": ["02:ca:20:00:00:03"]},
 "why": [{"id": 41, "ts": ..., "kind": "join", "severity": "warning", "text": "joined (deauth)", "params": {"reason": 3},
          "parent": "02:ca:20:00:00:01", "parent_label": "N01", "rssi": -80}]}
```

* `path`: the node, then each parent to the root; `rssi` is a hop's link to its own parent, `age` how long ago it was
  last heard (`last_ack`: its last CTRL ACK).
* `link.samples`: `[ts, rssi, snr]` of every REPORT / EVENT in the window (kept in memory per node, 60 min, at most
  720); the UI draws them as a sparkline.
* `why`: the event center's records of the last 24 h for the node - `left`, `gone`, `back`, `alert`, `reboot`, `join`
  after a beacon loss / deauth, derived roams - newest first, with the parent and RSSI **at that time**.
* The ping is the UI's: N x `POST /api/send {action: ping, targets: {kind: macs, macs: [mac], include_offline: true},
  mode: unicast, ack_wait_s: 3}` one after the other, each row's `status` and `rtt_ms` -> loss, RTT min / median / avg /
  max and a histogram (`<100 <250 <500 <1000 >=1000` ms). A send running already answers 409 `BUSY_JOB`.

`GET /api/health?window_s=86400`: `disconnects` (most `gone` + `left` + `alert` records), `reboots` (most `reboot`
records) - top 10 each with `count`, `status`, `last_ts`; `weak_links` - the 10 online nodes with the lowest RSSI now
(`rssi`, `snr`, `parent_label`); `since` = the oldest record kept (the event center starts empty at every start of
Canopy, so the window is at most that).

## Event center

Every event that matters to an operator, one kind and one severity each (`canopy/evcenter.py`), in memory (the last
5000; a restart of Canopy starts empty), next to the raw stream of `/api/events` (which stays as it was):

| kind | severity | from |
|---|---|---|
| `join` | info, warning (reason 2 beacon loss / 3 deauth) | EVENT join |
| `left` | warning | AT `+WEVENT:"STA_DISCONNECT"` / wsio-console `[LEFT]` (a direct station left the root) |
| `gone` / `back` | warning / info | a node's status became `disconnected` / reports again (checked every 5 s) |
| `alert` | warning | EVENT alert (code 1 parent lost, `val` outage s) |
| `roam` | info | EVENT roam, or a parent change between two reports (`params.derived`) |
| `reboot` | warning | EVENT reboot (`reason`, `pup`) |
| `fota` | info / warning / error | a FOTA chain job's end (done / aborted / failed; `params.scope: "job"`) |
| `root_up` / `root_down` | info / critical | AT `ROOT_UP` / `ROOT_FAIL` (the old Canopy root's `[CANOPY] started as root` banner, in an old recording: only logged) |
| `root_settings` | info / warning | the saved Root AP settings sent again after the root came up by itself (warning: refused, a SoftAP restart needed, or skipped; GET /api/root/settings); a channel switch (`params.csa`); the root's tree settings saved / loaded / reset (`params.wsiocfg`; reset: warning) |
| `root_wsio` | warning | the root's `+WSIOEVENT:"RX_DROP",<total>` (its RX queue dropped frames; `params.total`) and `"TREE_FAIL"` (a tree query could not be sent). Its `TX_RESULT`s (`AT+WSIOTXRES=1`) go to the `/api/events` stream (`{"t": "wsio", "ev": "tx_result", mac, id, status, result}`) and a send job's row (`tx`: acked / no_ack / unconfirmed / dropped, matched by the `+WSIOSEND:<id>`) only |
| `root_auto` | info / warning / critical | the root up without its SoftAP: auto-started (info), left stopped (info), auto-start off / nothing recorded / a failed try (warning), no usable settings or the last of `auto_start_tries` failed (critical); "Root SoftAP auto-start" |
| `link_up` / `link_down` | info / error | the adapter's link (`detail`), a source replaced |
| `rule` | the rule's | an alert rule fired (Alert rules) |

```
GET /api/events/center?since=0&severity=warning,error&kind=gone,left&mac=..&q=text&unread=1&limit=500
 -> {"events": [{"id": 52, "ts": ..., "kind": "gone", "severity": "warning", "mac": "02:ca:10:00:00:1e", "label": "N30",
                 "text": "gone: no report for 91 s", "params": {"age_s": 91, "last_seen": ...}, "parent": "02:ca:20:00:00:16",
                 "rssi": -60, "notify": [], "read": false, "src": 1834}, ...],          newest first
     "next": 52, "unread": 33, "total": 52, "counts": {"info": 30, "warning": 20, "error": 1, "critical": 1},
     "kinds": [...], "severities": ["info", "warning", "error", "critical"]}
GET /api/events/center?format=csv&...      the same filters as CSV (UTF-8 with a BOM): id,time,kind,severity,mac,label,parent,rssi,text,read
POST /api/events/center/read {"ids": [52]} | {"upto": 52} | {"all": true}   -> {"ok": true, "unread": 0}
```

`severity` / `kind` take comma lists, `min_severity` a floor; `q` searches the text, label, MAC, kind and parent.
`parent` / `rssi`: the node's at the time of the event. `text` is English; the UI words the event from `kind` and
`params`. `GET /api/state` `events_center` = `{unread, last_id, top}` (top = the highest severity among the unread):
the navigation's bell badge, and the UI fetches what is new since `last_id` for the rules' notifications.

## Alert rules

`data_dir/alerts.json` (`canopy/alerts.py`): rules and the SMTP settings. Without the file, three rules are on: Root down
(critical, toast + browser), Node gone 10 min (warning, toast), FOTA failed (error, toast + browser) - nothing is written
until a change.

| type | params (default) | fires |
|---|---|---|
| `node_gone` | `minutes` (10) | a node `disconnected` longer than that (per node) |
| `online_below` | `count` (1) | fewer nodes online than that, while a root is connected |
| `root_down` | - | the link to the root down > 10 s (a source set), or the root failed to start |
| `fota_failed` | - | a FOTA job ended failed / aborted |
| `reboot_burst` | `count` (5), `minutes` (10) | that many `reboot` records in the window, tree-wide |
| `rssi_below` | `dbm` (-85) | an online node's RSSI below that (per node; cleared 3 dB above it) |

A rule fires once per subject (node, or the tree) while the condition holds, again after it cleared, and never twice
within `cooldown_s` (0..86400, default 300). It adds an event-center record (kind `rule`, the rule's `severity`,
`params: {rule_id, rule, type, subject, detail}`, `notify`: the UI actions) and runs its actions:

* `toast`, `browser`: the UI (any open page) shows a toast / a browser notification (Notification API: needs HTTPS or
  localhost and the permission, asked in Settings -> Alerts).
* `webhook`: `POST <url>` JSON `{"source": "canopy", "host", "rule": {id, name, type}, "event": {id, ts, kind, severity,
  mac, text, params}}`, timeout 5 s, 3 retries after 2 / 4 / 8 s (any non-2xx or error).
* `email`: up to 10 addresses, through the SMTP settings (skipped while none are set).

Every webhook / e-mail attempt goes to the action log (`GET /api/alerts` `log`, the last 50 of 200 kept in memory).

Storms (a root reboot that takes 200 nodes away at once):

* The subjects a rule finds new in **one tick** make **one** event and one delivery: `subject` null, `subjects` (all),
  `count`, `details` (the first 50), `shown` (the first 10 named in the text, "N subjects - a, b, ..."); one subject
  stays as before (`subject`, `detail`, the node's `mac`).
* A rule fires at most **`rate_per_min`** times a minute (1..60, default 6; a rule field): a fire past it is not an
  event and not delivered, it is counted (the action log: `action: "suppressed"`) and the next fire carries
  `params.suppressed` and "(+N suppressed)" in its text.
* Webhooks and e-mails go through **one worker** in order (a queue of 200; a full queue drops the delivery, logged
  `action: "dropped"`), not a thread each; `GET /api/alerts` `queue` = how many wait.
* `POST /api/alerts/test`: at most 3 a rule a minute (429 `RATE_LIMITED`).
* `data_dir/alerts.json` is `0600` (the SMTP password; a webhook URL may carry a key). Below admin, `GET /api/alerts`
  shows a webhook URL as `scheme://host/****` (the rule and the action log).

```
GET    /api/alerts      -> {"rules": [...], "smtp": {"host", "port", "user", "password": "****", "from", "starttls", "ssl"},
                            "smtp_ready": true, "types": {type: {"params": {name: {type, range, default}}}},
                            "severities": [...], "log": [{"ts", "rule", "action", "target", "attempt", "ok", "status", "error"}]}
POST   /api/alerts/rules        {"type": "rssi_below", "name": "Weak link", "params": {"dbm": -80}, "severity": "warning",
                                 "cooldown_s": 300, "rate_per_min": 6, "enabled": true,
                                 "actions": {"toast": true, "browser": false, "webhook": "http://10.0.0.5/hook",
                                             "email": ["ops@example.com"]}}          -> {"ok": true, "rule": {"id": "rssi-below-1", ...}}
POST   /api/alerts/rules/{id}   the fields to change (merged)                         -> {"ok": true, "rule": {...}}
DELETE /api/alerts/rules/{id}                                                          -> {"ok": true, "deleted": id}
POST   /api/alerts/smtp         {host, port, user, password, from, starttls, ssl}     ("****" keeps the stored password)
POST   /api/alerts/test         {"id": "node-gone"}   the rule's actions now, with a test event (params.test)
400 INVALID (the field in the sentence) | 404 NOT_FOUND | 429 RATE_LIMITED (test) | 500 WRITE_FAILED
```

The rules are evaluated by the event center's thread (every 5 s, started by `python3 -m canopy`); separate from the
session recording.

## Link history

`canopy/history.py`. The event center's tick (every 5 s) compares every node's status, parent, hop and RSSI with what
was written last and appends **only the changes** to `data_dir/history/YYYYMMDD.jsonl` (the local day), one JSON
object a line:

| `k` | record |
|---|---|
| `c` | a change: `ts`, `mac`, the fields that changed (`st`, `par`, `hop`, `rssi`) and `prev` (their values before; `{}` for a node seen the first time, then every field is there) |
| `key` | a keyframe: `ts`, `why` (`start` / `day` / `hour`), `nodes` {mac: [st, par, hop, rssi, rssi_min, rssi_avg, rssi_max, n]} - the whole state, and the RSSI of the reports since the keyframe before. First in every file and every hour: a fold never reads a file before the day it starts in |
| `e` | an event-center record that is not a status or parent change: `kind` (join, reboot, alert, fota, root_up, root_down, link_up, link_down, rule), `sev`, `mac`, `text`, `p` (its small params) |

* `st`: `online`, `stale`, `gone` (= disconnected), `left` (the root's SoftAP lost it - AT `STA_DISCONNECT` / `[LEFT]`;
  held until the node reports again), `unreported` (only the root's node table lists it). `par`: the parent's STA MAC,
  or `ph:<bssid>` (the root, or a relay that never reported) - as `parent` in `GET /api/state`.
* `rssi` is written when it moved `rssi_step_db` (3) or more from the value last written, or with another change.
* While the link to the root is down, a node going `stale` / `gone` is not written (the monitor is blind, not the
  node). A source of type `replay` (a recording played as the live source) is not written. A restart of Canopy
  continues from the files (no "new node" records again).
* Config `[history]`: `enabled` (yes), `days` (14: older files are removed), `max_mb` (200: then the oldest days go
  until the directory is under it; today's file alone over it pauses the recording until the next day -
  `store.suspended`, `store.dropped`), `rssi_step_db` (3). One append per tick, no fsync.

```
GET /api/history?mac=02:ca:10:00:00:05&from=1793700000&to=1793800000&kind=parent,status&limit=200&cursor=
 -> {"records": [{"ts": .., "kinds": ["parent", "hop"], "mac": "..", "label": "N05", "new": false,
                  "par": "02:ca:10:00:00:01", "par_label": "N01", "prev_par": "ph:02:ca:20:00:00:00", "prev_par_label": "ROOT",
                  "hop": 2, "prev_hop": 1},
                 {"ts": .., "kinds": ["event"], "kind": "reboot", "severity": "warning", "text": "..", "params": {..}}],
     "next_cursor": "20261104:1142", "from": .., "to": .., "kinds": [..], "limit": 200,
     "store": {"enabled": true, "dir": "..", "files": 3, "bytes": 2914400, "max_bytes": 209715200, "days": 14,
               "rssi_step_db": 3, "oldest": "20261102", "newest": "20261104", "suspended": false, "dropped": 0}}
```

`kind`: `parent`, `status`, `hop`, `rssi`, `event` (comma list; a record matches when it changed any of them). `from` /
`to` default to the last 7 days; `limit` 1..2000 (200). `next_cursor` = `<day>:<line>` of the next record (the files
only grow at their end, so it stays valid); pass it as `cursor` for the next page, null at the end.

```
GET /api/history/daily?days=14 -> {"days": [{"day": "20261104", "date": "2026-11-04", "parent": 87, "status": 6, "gone": 3,
                                    "left": 0, "rssi": 812, "hop": 40, "events": 41, "records": 1149, "keyframes": 12,
                                    "nodes": 39, "bytes": 119522}], "store": {..}}
GET /api/history/series?mac=..&from=..&to=..&bucket_s=3600
 -> {"mac": "..", "label": "N05", "bucket_s": 3600, "rssi_cols": ["ts", "min", "avg", "max", "n"], "rssi": [[ts, -78, -72.4, -66, 12], ..],
     "marks": [{"ts": .., "kind": "parent", "from": "..", "to": "..", "from_label": "..", "to_label": "..", "new": false},
               {"ts": .., "kind": "status", "from": "online", "to": "gone"}]}
```

`parent` per day = the topology changes (a node under another parent). The series' buckets come from the keyframes'
report statistics, and after the last keyframe from the in-memory reports (P4's 60 min, `NodeRec.hist`): memory is
the recent part, the files the long one. `bucket_s` default: 1 h up to 8 days, else 6 h. `from` / `to` at most 366
days apart and at most 10 000 buckets: `bucket_s` is at least 60 and at least span / 10 000 (a 366-day window: 3163 s);
outside that, or `from` not before `to`: 400 `INVALID` (the default grows to that least value when it is more).

Disk use, 200 nodes (`tools/fake_history.py`): a report every 300 s, few roams ~1.3 MB a day (14 days ~18 MB); the
simulator's rates (3 % roams, 1 % drops, +-3 dB) ~2.7 MB a day (14 days ~37 MB, a 30-day month ~80 MB); every 60 s at
those rates ~11.5 MB a day (14 days ~160 MB: near the 200 MB cap - raise `rssi_step_db` there).

## Replay and the tree at a time

```
GET /api/replay/sources -> {"history": {"from": .., "to": .., "store": {..}},
                            "sessions": [{"name": "20261104-075952.jsonl", "bytes": 5447744, "from": .., "to": .., "current": false,
                                          "state": "ready" | "building" | null}], "frames_max": 3000}
GET /api/replay?source=history&from=..&to=..&frames=720
 -> {"from": .., "to": .., "step": 5.0, "base": {mac: [st, par, hop, rssi]},
     "frames": [{"ts": .., "set": {mac: [st, par, hop, rssi]}, "del": [mac]}, ..],
     "series_cols": ["ts", "online", "stale", "gone", "left", "unreported", "parent_changes"], "series": [[..], ..],
     "events": [{"ts", "kind": "parent", "mac", "from", "to", "from_label", "to_label"},
                {"ts", "kind": "status", "mac", "from", "to"}, {"ts", "kind": "reboot", "sev", "mac", "text", "p"}],
     "events_truncated": false, "labels": {mac: label}, "roots": ["ph:.."], "keyframe": .., "span": [first, last]}
GET /api/snapshot?at=1793810000&source=history
 -> {"at": .., "nodes": {mac: {mac, status, parent, hop, rssi, label, parent_label, placeholder, is_root}},
     "tree": {"mac": "__root__", "virtual": true, "children": [..]}, "counts": {online, stale, gone, left, unreported, total},
     "kpi": {"worst": {mac, label, rssi}, "max_hop": 4, "avg_rssi": -66.2},
     "coverage": {"first": .., "last": .., "keyframe": .., "partial": false, "after_last": false}, "source": "history"}
GET /api/snapshot?at=now   the live tree in the same shape ("source": "live")
```

* `source`: `history` (default) or `session:<name>` - a `sessions/*.jsonl` recording, run once through a private model
  (no files written, the live state untouched) with the event center ticked on the recording's own clock (5 s, or
  coarser so that a recording takes at most 1500 ticks); the result kept in memory (the last 2). While it is read,
  `/api/replay` answers **202** `{"building": true, "progress": 0.4, "lines": ..}`: ask again. A plain text capture
  (no timestamps) answers 422. One recording is read at a time: another asked meanwhile answers 409 `BUSY` (ask
  again); the 2 kept include the one being read. A recording is read again when its size / time changed - the one
  being recorded now at most once a minute (its key is the minute, not its growing size).
* Frames: `frames` (default 600, at most 3000) over [from, to]; a frame carries the nodes that changed since the frame
  before, at their state at the frame's end - a node that flapped inside one frame shows only its end state. Applying
  the frames in order on `base` gives the fold at each frame's `ts`. Events: the newest 5000 of the range.
* The Replay view never touches the live source.

## Snapshots and diff

```
POST   /api/snapshots {"name": "before-move", "note": "..", "at": null, "overwrite": true}
       -> {"ok": true, "snapshot": {"name", "ts", "saved_at", "note", "source": "live" | "history", "counts"}, "count": 39}
GET    /api/snapshots       -> {"snapshots": [{"name", "ts", "saved_at", "note", "source", "count", "counts"}], "dir", "max": 200}
GET    /api/snapshots/{name} -> {"name", "ts", "note", "nodes": {mac: [st, par, hop, rssi]}, "labels": {mac: label}, "counts"}
DELETE /api/snapshots/{name}
GET    /api/snapshot/diff?a=snap:before-move&b=now&rssi_db=10
 -> {"a": {"ref", "kind": "snapshot" | "history" | "live", "ts", "partial", "count"}, "b": {..}, "rssi_db": 10,
     "added": [{mac, label, status, parent, parent_label, hop, rssi}], "removed": [..],
     "parent": [{mac, label, from, to, from_label, to_label}], "hop": [{mac, label, from, to, delta}],
     "status": [{mac, label, from, to}], "rssi": [{mac, label, from, to, delta}],
     "counts": {"added": 1, ...}, "states": {"a": {..}, "b": {..}}, "labels": {..}, "roots": [..]}
GET    /api/snapshot/diff?...&format=csv     change,mac,label,before,after,delta (UTF-8 with a BOM)
```

* A side (`a`, default `ago:60`; `b`, default `now`): `now`, `ago:<minutes>`, `t:<epoch>` or a bare epoch (both
  folded from the history, `source=` as above; `partial: true` = before the history starts: what the history does not
  have counts as absent), `snap:<name>`.
* `name`: 1-64 of `A-Z a-z 0-9 _ . -`, not starting with a dot; `at` saves the tree folded at that time instead of now.
  At most 200 files (`data_dir/snapshots/`, ~15 KB for 200 nodes).
* `rssi`: |B - A| >= `rssi_db` (1..60, default 10), largest first. The labels are today's (a saved snapshot's own for
  MACs the live tree does not have).

## Floor plans

`canopy/floorplan.py`, `data_dir/floorplan/<name>.json` + `<name>.png|jpg|svg`. Name: as a snapshot's. At most 32
floors.

```
GET    /api/floorplans -> {"plans": [{"name", "title", "image", "type", "w", "h", "bytes", "order", "count", "updated",
                           "image_updated"}], "placed": {mac: floor}, "dir", "max_bytes": 5242880, "max_plans": 32}
GET    /api/floorplans/1F -> {"name", "title", "image": "1F.png", "type": "png", "w": 1600, "h": 900, "nodes": {mac: [x, y]}, ...}
POST   /api/floorplans/1F {"title": "1F", "order": 0, "nodes": {"02:ca:..": [0.25, 0.6], "02:ca:..": null}, "replace": false}
       -> {"ok": true, "result": "added" | "updated", "plan": {..}, "moved_from": {mac: "2F"}}
PUT    /api/floorplans/1F/image     the image as the body (creates the floor when it is not there)
GET    /api/floorplans/1F/image     Content-Security-Policy: default-src 'none'; ...; sandbox  +  nosniff
DELETE /api/floorplans/1F           the image and the positions
GET    /api/floorplans/1F/export.csv   mac,label,x,y,x_px,y_px
POST   /api/floorplans/1F/import?mode=merge|replace&dry_run=1   text/csv (or JSON {csv, mode, dry_run})
       -> {"ok": true, "applied": false, "rows": 3, "set": 2, "removed": 1, "errors": []}
```

* x / y: fractions of the image (0..1, 5 decimals), so another image size keeps the positions. A node is on one floor:
  placing it takes it off the others (`moved_from`). The root (a placeholder) is placed by its SoftAP MAC.
* Images: PNG (IHDR), JPEG (SOF) or SVG (`viewBox`, else `width` / `height`), at most 5 MiB (413 `TOO_LARGE`). An SVG
  with `<script`, an `on...=` attribute, `javascript:` or `<foreignObject` is refused (400 `INVALID`); every image is
  served with the CSP above, so even an SVG opened on its own runs nothing.
* Import: a header row names the columns (`mac`, `x`, `y`, `x_px`, `y_px`), else `mac,x,y`; pixels need the image's
  size. merge sets each row (a MAC without coordinates takes it off), replace makes the file the whole set. One bad row
  (or a MAC twice) and nothing is written.
* The deb: the service creates `history/`, `snapshots/` and `floorplan/` in `/var/lib/nrc-canopy` (its own
  directory, 750, the unit's `ReadWritePaths`); the package itself installs nothing there.

## Planner

`canopy/planner.py` (pure functions; `tools/test_planner.py` pins every model to its numbers). The UI's Planner view
(`#/calc`) draws it; **Settings preview** hands `recommend` to the Settings view as pending changes, which it previews
with `POST /api/settings {changes, dry_run: true}` as for typed ones (applied from there, by an admin).

```
GET /api/planner -> {"inputs": [{"key": "nodes", "min": 1, "max": 2000, "default": 200, "unit": null}, ..],
                     "defaults": {..}, "references": {..}, "constants": {..}}
POST /api/planner {"inputs": {"nodes": 200, "max_hop": 3, "relays": 30, "beacon_tu": 4096, "report_s": 60,
                              "slot_ms": 50, "image_bytes": 1221632, "chunk_bytes": 1031, "passes": 2}}
 -> {"ok": true, "inputs": {..}, "warnings": [],
     "outputs": {"report_latency_ms": 150, "report_slots": {"slot_total_ms": 10000, "occupancy_pct": 16.67, "spread_ms": 10000},
                 "keepalive_s": 60, "bss_max_idle_s": 180, "beacon_ms": 4194.3, "beacon_loss_ms": 96000, "tree_lost_s": 300,
                 "chunks": 1193, "chunk_payload": 1024, "rekey_s": 10.0, "fota_best": "level",
                 "fota": {"level": {"ms_per_chunk": 230.0, "pass_s": 274.4, "total_s": 548.8},
                          "relay": {"ms_per_chunk": 851.0, "pass_s": 1015.2, "total_s": 2030.5}}},
     "recommend": {"report_period_s": 60, "period": 60, "report_spread_ms": 10000, "bss_max_idle_root_s": 180,
                   "bss_max_idle_relay_s": 180, "relay_beacon_interval_tu": 4096, "beacon_loss_min_ms": 96000,
                   "tree_lost_s": 300, "lslot_w_ms": 50},
     "references": {"level": {"where": "bench", "chunks": 1193, "pass_s": 211.0, "depth": 2, "slot_ms": 50, "ms_per_chunk": 176.9},
                    "relay": {"where": "field", "relays": 106, "ms_per_chunk": 2599.0}}}
```

| output | model | basis |
|---|---|---|
| tree report latency | `max_hop x W` | a report climbs one level slot W per hop |
| report slot occupancy | `nodes x W / report period` (warning over 50 %) | every report takes one slot W in a period |
| report spread | `nodes x W`, at most 60 s (`report_spread_ms`'s range; warning when capped) | the root hears one report a slot |
| BSS max idle | `3 x min(keep-alive 90 s, report period)`, at least 120 s | three missed keep-alives before a parent drops a child (rule of thumb) |
| beacon loss | `max(96 s, 20 x beacon interval)` | `beacon_loss_min_ms`'s default, 20 beacons (rule of thumb) |
| tree lost | `2 x beacon loss + max_hop x 30 s`, at least 300 s | the parent's own loss and rejoin, then a rejoin a hop (rule of thumb) |
| FOTA, level slots | `(max_hop + 1) x W x 1.15` a chunk | `fota_job.py`'s pace; bench 211 s / 1193 chunks = 176.9 ms (model at depth 2, W 50: 172.5 ms) |
| FOTA, relay slots | `(relays + 7) x 20 ms x 1.15` a chunk | the 20 ms slot grid; field 2599 ms a chunk with 106 relays (the model: 2599.0) |
| chunks | `ceil(image / (chunk - 7))` | the CHUNK frame: 7 B header + 1024 B of image = 1031 B |
| rekey | `nodes x 50 ms` | |

One pass and `passes x` one pass; repair, apply and the census are not in it. Warnings (codes, worded by the UI):
`PLAN_OCCUPANCY` (`pct`, `period_s` = the period for 50 %), `PLAN_SPREAD_CAP` (`need_ms`, `max_ms`),
`PLAN_TOO_MANY_CHUNKS` (`chunks`, `max` 2048), `PLAN_RELAYS` (more relays than nodes), `PLAN_NO_RELAYS` (hop > 1 without
relays). An input out of range: 400 `INVALID`, `errors` {input: reason}.

### The recovery scenarios

The Planner is built around recovery time: `POST /api/planner` answers `scenarios`, five cases each a list of steps
(`canopy/planner.py scenarios()`), and `basis` (the numbers they share: beacon loss, the longest beacon period's dwell
and listen, one search of every channel, the auth control wait, the report spread, the parents' idle expiry):

| scenario | steps |
|---|---|
| `join` (first join of N nodes) | `root_boot`, `find` (every channel once: `find_channels` x dwell), `dac_wait`, `sae` (the longer of the root's queue, `root_kids` x `sae_s`, and the deepest relay chain, (hop - 1 + `relay_kids_max`) x `sae_s`: each relay takes its children through its own queue alongside), `report` |
| `power` (power back, fast connect) | `root_boot`, `route_refresh`, `fc_hops` (`rejoin_s` + 3 s a further hop - a relay's SoftAP comes back from its own FC record at its boot, its children reattach while it reconnects; no scan, no SAE), `report` |
| `root` (the root alone restarted) | back before the beacon loss (`cond` `kept`): `root_boot`, `link_check`, `report`; later (`detached`): `root_off`, `root_boot`, `beacon_loss` (alongside), `dac_wait`, `rejoin_hops`, `report` |
| `relay` (relays alone restarted, off `relay_outage_s`) | `kept`: `relay_off`, `relay_boot`, `route_refresh`, `report`; `detached`: `relay_off`, `relay_boot`, `beacon_loss` (alongside), `relay_rejoin` or `relay_sae` (off past the parent's idle expiry), `dac_wait`, `child_hops`, `report` |
| `lost` (tree lost) | `beacon_loss`, `tree_lost_wait`, `round_wait` (every 4th listen), `find`, `dac_wait`, `sae_one`, `report`; `tree_lost_s` 0: `cond` `off` |

```
"scenarios": [{"key": "power", "steps": [{"key": "root_boot", "start": 0.0, "dur": 5.0, "end": 5.0,
                                          "drivers": ["root_boot_s"], "est": true}, ...],
               "total_s": 45.1, "tree_s": 32.6, "lo_s": 45.1, "hi_s": 45.1, "dominant": "fc_hops",
               "dominant_pct": 53.0, "dominant_drivers": ["max_hop", "rejoin_s"],
               "measured": ["power_field", "fc_tree_back", "fc_power", "reboot_all"],
               "off_s": 0, "after_back_s": 45.1, "note": "fc_fail"}, ...],
"measured": {"fc_power": {"lo": 73, "hi": 76, "unit": "s", "nodes": 204, "src": "soak X 11-10"}, ...}
```

A step: `drivers` the inputs that set its time, `est` an estimate, `lo` / `hi` a random wait's range (the auth control
window), `side` a step alongside the others (not on the critical path), `cause` the time off itself (no setting; not
a `dominant`), `params` its numbers. `total_s` from the event, `after_back_s` from the power coming back; `lo_s` /
`hi_s` with every random wait at its shortest / longest; `tree_s` the tree back (the steps before the reports),
`total_s` every node reported. The inputs: `root_kids` (160) and `relay_kids_max` (10) - the SAE queues, the UI's
"Fill from the tree" takes the hop-1 count and the largest child count -, `sae_s` (estimate, 3 s: one join through
one SoftAP's queue, the next after it; field 11-12: 200 nodes, 158 the root's, in ~10 min), `dac` (0 / 1) and `dac_window_s` (33 s: the ATCMD root's auth control window),
`find_channels` (estimate, 6), `relay_outage_s` (120 s); `outage_s` now defaults to 0 (a reset). `MEASURED` in
planner.py holds the field / bench / soak values, each with its source, and `MEASURED_FOR` the scenario each
calibrates; the UI shows them under the scenario. The models above (report slots, FOTA, rekey) stay as the "other"
figures.

### The timing inputs and the timeline

Every timing parameter can be entered, root and node ones alike (`canopy/plantime.py`): the inputs carry `group`
(`tree`, `root`, `node`, `scenario`, `fota`), `scope` (`root` / `both` / `node`: a node's is its build / NVS value -
the root cannot set it, the Planner only computes with it), `setting` (the settings key, whose table default is the
input's default) and `estimate` (a time the firmware does not fix). The timing inputs: `root_idle_s` /
`root_idle_retry` (AT+WBSSMAXIDLE, 300 x 3), `heartbeat_s`, `bi_ofs_max_tu`, `report_spread_ms`, `keep_alive_max_s`,
`beacon_loss_min_ms`, `relay_beacon_interval_tu`, `bss_max_idle_relay_s` / `relay_idle_retry`, `tree_lost_s`,
`dead_copies` (the acked uplink's n, 3), and the case's: `outage_s` (the root off), `root_boot_s` and `rejoin_s`
(estimates). `POST /api/planner` answers `timing`:

```
"timing": {"events": [{"key": "root_off", "t": 0.0, "lane": "restart", "est": false},
                      {"key": "resends", "t": 10.0, "lane": "restart", "est": false, "times": [10.0, 30.0, 70.0]},
                      {"key": "dead", "t": 70.0, "lane": "restart", "est": false, "cond": "associated", "lo": 60.0, "hi": 84.0},
                      {"key": "rejoin", "t": 323.0, "lane": "restart", "est": true, "hop": 1}, ...],
           "derived": {"beacon_loss": {"beacons": 23, "ms": 96485, "bi_ms": 4195, "period_max_ms": 8388},
                       "beacon_loss_s": 96.5, "keepalive_root_s": 90.0, "keepalive_relay_s": 90.0,
                       "expire_root_s": 905, "expire_relay_s": 365, "table_age_s": 1800, "dead_s": [70.0, 60.0, 84.0],
                       "report_after_s": 12.5, "root_up_s": 305, "nodes_kept": false, "worst_report_s": 371.5,
                       "end_s": 1800}}
```

Lanes: `restart` (the root off for `outage_s`, up `root_boot_s` later; back before the beacon-loss verdict the nodes
stay associated - fast connect - and only the route refresh and the boot query follow, otherwise they rejoin a hop
at a time and report), `loss` (a parent gone for good: beacon loss, another parent, tree lost), `silent` (a node gone
silent: its relay and the root drop it, the root table forgets it). `cond`: an event only under a condition
(`no_parent`, `associated`, `candidate`). The formulas, each from the firmware:

| derived | formula | source |
|---|---|---|
| beacon loss | `n = max(ceil(max(beacon_loss_min_ms, 3 s) / BI), ceil(4 x longest period / BI), 6)` beacons, `n x BI`; longest period = `max(relay BI, BI) + stretch` (65535: BI - 1) | `api_wsio_tree_node.c nrc_wsio_tree_bmt_beacons()`, `api_wsio_tree_node.c nrc_wsio_tree_bcn_period_max_ms()` |
| keep-alive | `min(idle x 1.024 s - 1.5 s, keep_alive_max_s)` | `driver_nrc.c nrc_start_keep_alive()` |
| a silent station dropped | `idle x retry + 5 s` | `driver_nrc.c SOFTAP_BSS_MAX_IDLE_MARGIN`, `timeout_retry` |
| root table age | `max(2 x root idle x retry, 2.1 x heartbeat_s)` | `docs/atcmd_wsio.md` "The root SoftAP" |
| last report | the last hop's rejoin + `report_spread_ms` + 2.5 s | `api_wsio_tree_i.h REPORT_SPREAD_GRACE_MS` |
| acked resends | 10 s, then doubled to 600 s apart, +-20 % | `api_wsio_acked_rule.h wsio_acked_gap_next()` |
| uplink dead | 60 s without an ACK and `dead_copies` copies sent again (nominal, earliest, latest) | `WSIO_ACKED_DEAD_MIN_MS`, `wsio_acked_dead()` |
| tree lost | beacon loss + `tree_lost_s` | `docs/wsio.md` 1d |
| boot query, route refresh | root up + 5 s; + ~3.6 s after a fast connect restore | `api_wsio_tree_i.h BOOT_QUERY_*`, `REFRESH_*` |

The UI draws the lanes as an SVG timeline (a log time axis; `~` and dashed: an estimate) under the result cards.

## Login and roles

`canopy/auth.py`. Config `[auth] mode`:

* `none` (the default): no login, every request is treated as an admin (`GET /api/auth` says `role: admin`, `user:
  null`) - the LAN behaviour of before; use `bind = 127.0.0.1` on an untrusted network.
* `basic`: every `/api/...` request needs a user (the static UI files do not). Users in `data_dir/users.json`
  (`0600`): name, role, PBKDF2-SHA256 (100 000 rounds, a 16-byte salt a user), API tokens as SHA-256. Until the first
  user exists only `POST /api/auth/setup` works (the UI's first-run form); `python3 -m canopy --add-user NAME [--role
  viewer|operator|admin]` does it from a shell (the password asked for, or the first line of stdin). The setup is
  open from the Pi itself (a loopback address); from another host it needs the one-time **setup token** the service
  prints at start (`sudo journalctl -u nrc-canopy | grep "setup token"`; the UI's first-run form asks for it when
  `GET /api/auth` says `setup_token: true`): otherwise 403 `SETUP_TOKEN` (a wrong token counts as a failed login).
  The check that no user exists and the admin's creation are one step under the users' lock: of two setups at once
  one wins, the other gets 409 `EXISTS`. Behind a reverse proxy on the Pi every request looks local: keep the proxy
  off until the admin exists, or use `--add-user`.

Ways to be a user: the session cookie of `POST /api/auth/login` (`canopy_session`, HttpOnly, SameSite=Lax, Path=/,
`[auth] session_hours` 12; in memory: a restart logs everyone out), HTTP Basic on every request (a verified header is
not hashed again for 5 min), or `Authorization: Bearer <token>` (an API token, e.g. for another Canopy's site entry).
A write from another site's page is refused whatever the login (403 `CSRF`, [Request rules](#request-rules)). 10 failed logins from an address in
5 min hold that address for a minute (429 `RATE_LIMITED`).

| role | may |
|---|---|
| viewer | every GET (but `/api/backup`, `/api/users`, `/api/audit`), the Planner, its own password |
| operator | + `/api/send` (ping, reboot, clean, light, mcs, report; raw: admin), `/api/poll`, the settings previews (`POST /api/settings` and `POST /api/root/settings` with `changes` and `dry_run`), a profile's apply preview, the parent-move preview, labels one by one, snapshots, floor plans, read marks, an alert rule's test |
| admin | + settings and Root AP settings applied, profiles saved / deleted, FOTA (chain job, Root FOTA, the firmware library), root control, connect / disconnect / simulator, raw console lines, label import, whitelist, alert rules and SMTP, backup / restore, users, sites |

401 `UNAUTHORIZED` (no user; `WWW-Authenticate: Basic` unless the request carries `X-Canopy-UI` or is a browser
`fetch`), 403 `FORBIDDEN` (`need`: the role it needs, `role`: the user's). The rule is `auth.need(method, path, body)`;
the UI marks the controls a role may not use (`data-need`) and refuses them with the reason, the server refuses them
anyway.

```
GET  /api/auth -> {"mode": "basic", "user": "oli", "role": "operator", "via": "cookie", "expires": .., "setup": false,
                   "setup_token": false, "roles": ["viewer", "operator", "admin"], "session_hours": 12.0,
                   "password_min": 8}
POST /api/auth/login {"user", "password"}  -> /api/auth's answer + Set-Cookie; 401 UNAUTHORIZED, 429 RATE_LIMITED
POST /api/auth/logout                      -> {"ok": true} + the cookie cleared
POST /api/auth/setup {"password", "user"?, "token"?} -> the first admin ("admin" by default) and its session;
                                           from another host "token" = the journal's setup token (403 SETUP_TOKEN);
                                           409 EXISTS after that
POST /api/auth/password {"old", "new"}     -> the own password (8 characters at least); the user's other sessions end
GET  /api/users -> {"users": [{"name", "role", "created", "updated", "tokens": [{"id", "created", "note", "last_used"}]}],
                    "mode", "roles", "file", "password_min"}                                            (admin)
POST /api/users/{name} {"role", "password"}      create (both needed) / change; a role change follows into its sessions
POST /api/users/{name} {"token": "new", "note"}  -> {"token": "cnp_..."} - shown once, only its hash is kept
POST /api/users/{name} {"revoke": "<token id>"}
DELETE /api/users/{name}                         not yourself (400 INVALID), not the last admin (409 LAST_ADMIN)
```

## Audit log

`canopy/audit.py`. Every request that changes something - and every refused one (401 / 403 / 415, a refused read too:
action `read`, target its path) - is one line of
`data_dir/audit/YYYYMM.jsonl` (the local month): `ts`, `user` (null with `[auth] mode = none`; a string without
control characters, at most 64 characters: a failed login's user is whatever was typed), `ip`, `action`,
`target`, `summary` (the request body as short JSON, at most 400 characters, with every password / passphrase / PSK /
secret / token value `****`; an upload: its size and name; a raw console line through the adapters' masking), `status`
(the HTTP answer) and `code`. Allowed reads, dry runs (`dry_run` in the body or the query) and the Planner are not
written. `[audit] keep_months` (12: older months are removed) and `max_mb` (50: then the oldest months go; the current
month never).

Caps against a flood: refusals (401 / 403 / 415) at most 10 an address a minute - the rest are counted and the next one
written says "(+N refusals from this address not recorded)"; the current month's file at most 20 MB (or `max_mb`
when less): past it nothing more is written that month and `GET /api/audit` `error` says how many records were not.

Every CSV export (audit, events, the diff, a floor plan's positions, labels, the whitelist) writes a text cell that
starts with `=` `+` `-` `@` (or a tab / CR) with a `'` in front, so a spreadsheet does not run it as a formula; a number
(`-72`) stays as it is. The labels / floor plan / whitelist imports take that `'` off again (`canopy/csvutil.py`).

Actions (`audit.action_of`): `auth.login|logout|setup|password`, `user.set|delete`, `root.start|stop|restart`,
`connect`, `disconnect`, `sim.start|root_reboot`, `console`, `send`, `poll`, `settings.apply`,
`profile.save|apply|delete`, `node.parent`, `fota.job.start|abort|skip_step`,
`fw.upload|note|delete`, `label.set|delete|import`, `whitelist.upload`, `floor.set|image|import|delete`,
`snapshot.save|delete`, `alert.rule.set|delete`, `alert.smtp`, `alert.test`, `events.read`, `backup.download`,
`backup.restore`, `site.set|delete`, `read` (a refused GET), and `site:<name>:<action>` for a request passed to a
site.

```
GET /api/audit?from=<epoch>&to=<epoch>&user=oli&action=settings&limit=200&cursor=0           (admin)
 -> {"records": [{"ts": .., "user": "oli", "ip": "192.168.1.20", "action": "settings.apply", "target": "period",
                  "summary": "{\"changes\":{\"period\":120}}", "status": 403, "code": "FORBIDDEN"}, ..],
     "next": 200, "files": 3, "bytes": 81234, "error": null, "keep_months": 12, "max_mb": 50.0, "actions": [..]}
GET /api/audit?...&format=csv -> time,user,ip,action,target,status,code,summary (UTF-8 with BOM, up to 100 000 rows)
```

Newest first; `action` matches a prefix; `next` is the `cursor` of the next page (null at the end). `from` / `to`
are Unix seconds 0..2^31-1 (else 400 `INVALID`).

## Backup and restore

`canopy/backup.py`, admin only, 64 MiB at most either way.

```
GET /api/backup?mask=1&images=1 -> application/zip, canopy-backup-<host>-<time>.zip:
    manifest.json             {"format": "canopy-backup", "version": 1, "created", "canopy", "host", "items", "masked", "images"}
    config/nrc-canopy.conf    the config in use (mask: password / psk / token / secret values ****, and in
                              [sites] the token after each URL and a user:password@ in the URL)
    data/labels.json alerts.json users.json sites.json root_conf.json whitelist.csv
    data/profiles/*.json  data/snapshots/*.json  data/floorplan/*.json [+ *.png|jpg|svg with images=1]
POST /api/restore?dry_run=1                    the zip as the body (application/zip) or a multipart form's file
 -> {"ok": true, "dry_run": true, "manifest": {..}, "skipped": [entries outside the layout],
     "items": [{"item": "labels", "files": 1, "bytes": 812, "new": 0, "differs": 1, "same": 0, "errors": [],
                "restorable": true, "state": "differs"}, {"item": "config", .., "restorable": false, "state": "read_only"}]}
POST /api/restore?select=labels,profiles      (no select: every restorable item; &skip_auto_backup=1: no automatic backup)
 -> {"ok": true, "restored": ["labels", "profiles"], "files": 4, "auto_backup": "auto-20261104-101500.zip",
     "auto_backup_note": null, "warnings": [], "skipped": []}
```

* Masked (the default): the SMTP password (alerts.json) and the site tokens (sites.json) are `****` in the zip; a
  restore of a masked backup keeps the ones here. users.json carries hashes only, masked or not.
* A restore merges by file: a profile, snapshot or floor plan of the same name is replaced, the others stay; a floor's
  image of another type replaces the old one. The config is listed (`read_only`) and never written: edit
  `/etc/nrc-canopy.conf` by hand.
* Before writing, the current state goes to `data_dir/backups/auto-<time>.zip` (unmasked, `0600`, written to a
  `.tmp` name and renamed; the last 5 kept). A current state over 64 MiB does not stop the restore: the automatic
  backup leaves the floor plan images out (`auto_backup_note: "images"`), or there is none (`"too_large"`), with a
  sentence in `warnings`; `skip_auto_backup=1` asks for none (`"skipped"`).
* One restore at a time: another while one writes is 409 `BUSY` (dry runs are not held back).
* With login on, a users.json without an admin is refused (409 `LAST_ADMIN`). After a restore, labels, alert rules,
  users (their sessions follow), the whitelist, the last root start and the sites are read again - every item a file
  of which was written, also when a later write failed (500 `WRITE_FAILED` with `restored`: the items touched).
* Refused: not a zip / no Canopy manifest / an entry that does not unpack (CRC, a damaged deflate stream, an
  encrypted or unknown compression: 400 `INVALID`), over 64 MiB packed or unpacked or over 5000 entries (413
  `TOO_LARGE`), `select` naming an item the zip cannot restore (400 `INVALID`). Unreadable JSON files make their item
  not restorable.

## Sites

`canopy/sites.py`. A site is another root's Canopy (each root's Pi runs its own); this one lists them and passes
requests on. Two adapters on one Pi (two roots in one Canopy) are out of scope: run a Canopy per root.

* Config `[sites]`: `name = URL [token]` (names are lower-cased by the ini reader; read-only in the UI); or added by an
  admin (`data_dir/sites.json`, `0600`). `token`: an API token of a user there (sent as `Authorization: Bearer`), or
  `user:password` (HTTP Basic); empty when that Canopy's login is off. A token is never answered back (`token_set`).
* `/api/sites/{name}/api/<path>` (any method): the request to `<url>/api/<path>` with the site's token, its answer back
  (status, body, Content-Type / -Disposition) under this Canopy's own headers: always `X-Content-Type-Options:
  nosniff` and this Canopy's CSP (the site's own is dropped: `default-src 'none'; sandbox`, an image the floor plan
  image's), and a type other than JSON, CSV, zip, PNG, JPEG, SVG only as `Content-Disposition: attachment`. A site's
  redirect is not followed (502 `SITE_DOWN`: the token would go with it), an answer over 16 MiB is 502 `TOO_LARGE`. This Canopy checks its own role against `/api/<path>` (`need`);
  the site's login decides again there. Not passed on: `/api/auth*` and `/api/sites*` (400 `INVALID`: no loops, no
  login of the site through this one). A site that does not answer: 502 `SITE_DOWN`. Timeout 40 s (the event
  long-poll waits up to 30 s), bodies up to the cap of the path named (Request rules). Both audit logs record a write: here `site:<name>:<action>` with
  this Canopy's user, there the action with the token's user.
* The UI: the site picker in the navigation and the Sites view. With a site picked (kept in the browser), every view's
  request goes through `apiUrl()` to `/api/sites/<site>/api/...` - except what is this Canopy's own: `/api/auth`,
  `/api/users`, `/api/audit`, `/api/backup`, `/api/restore`, `/api/sites`, `/api/planner`.

```
GET /api/sites -> {"sites": [{"name": "local", "url": null, "from": "local", "token_set": false, "note": ""},
                             {"name": "east", "url": "http://192.168.1.51:8090", "from": "config", "token_set": true, "note": ""}],
                   "bad_config": [], "ttl_s": 30.0}
GET /api/sites/{name}/summary[?refresh=1]
 -> {"name": "east", "url": "..", "ok": true, "connected": true, "adapter": "at_spi", "total": 200, "online": 196, "stale": 2,
     "gone": 2, "unreported": 0, "max_hop": 4, "unread": 3, "top": "warning", "root_bssid": "..",
     "fota": {"state": "idle", "step": null, "id": 0, "complete": 0, "running": false},
     "ts": .., "ms": 41, "cached": false, "age_s": 0.0}
    (a dead site: {"ok": false, "error": "..", "code": "SITE_DOWN", ..} with 200; "local": this Canopy, no HTTP)
POST /api/sites/{name} {"url", "token", "note"}   (admin) create / change; "token": "****" or left out keeps it
DELETE /api/sites/{name}                          (admin) a UI site; a config one: 400 INVALID
```

The summary is the site's `/api/state` (and `/api/fota/job`) folded to those numbers, kept 30 s, each asked with a 3 s
timeout.

## Session recordings

Every console line is appended to `data_dir/sessions/<time>.jsonl` while `[canopy] record = yes` (the default;
`--no-record` turns it off). `canopy/recorder.py` keeps them bounded: at start and hourly the files older than
`[record] keep_days` (7) are removed, then the oldest until the directory is under `max_mb` (100); the current file is
never removed and is split into a new one once it alone is over half of `max_mb`. Every minute the free space of
`data_dir` is checked: under `min_free_mb` (200) the recording stops and the event center gets a `storage` warning;
with 50 MB more free it starts again in a new file (`storage`, info).

```
GET /api/sessions -> {"sessions": ["20261104-101500.jsonl", ..], "current": "20261104-101500.jsonl",
                      "record": {"enabled": true, "recording": true, "current": "..", "keep_days": 7.0, "max_mb": 100.0,
                                 "min_free_mb": 200.0, "files": 12, "bytes": 31457280, "free_mb": 5123.4, "stopped": null,
                                 "last_cleanup": {"ts": .., "removed": 2, "freed_bytes": 1048576}}}
```

```
GET /api/data/usage -> {"data_dir": "/var/lib/nrc-canopy", "free_mb": 5123.4,
                        "dirs": {"sessions": {"path": "..", "exists": true, "files": 12, "bytes": 31457280}, "history": {..},
                                 "audit": {..}, "snapshots": {..}, "fw": {..}, "floorplan": {..}},
                        "record": {<as GET /api/sessions "record">}, "history": {"enabled": true, "days": 14,
                        "max_bytes": 209715200}, "audit": {"keep_months": 12, "max_mb": 50.0},
                        "retention": {"file": "/var/lib/nrc-canopy/retention.json",
                                      "fields": [{"key": "record.keep_days", "min": 0, "max": 3650, "unit": "d",
                                                  "conf": 7, "saved": 3, "value": 3}, ...]}}
```

The keep times and caps are set from Settings > Data and logs (`canopy/retention.py`): `POST /api/data/retention
{"values": {"record.keep_days": 3, "history.max_mb": null}}` (admin; `dry_run` previews). The keys and ranges:
`record.keep_days` 0..3650 (0: no age limit), `record.max_mb` 10..100000, `record.min_free_mb` 0..100000,
`history.days` 1..3650, `history.max_mb` 10..100000, `audit.keep_months` 1..120, `audit.max_mb` 1..10000; whole
numbers. A value is kept in data_dir/retention.json - the config file is never written - and wins over [record] /
[history] / [audit] at every start; `null` drops it (the config's value again). Each change applies at once: the
session keeper, the history and the audit log take the new limits and run a clean-up pass. 400 `INVALID` with
`errors` {key: reason}; 500 `NOT_SAVED` when the file cannot be written. Audited as `data.retention` (target the
values asked).

## Events and nodes from the AT adapters

The AT adapters feed the same model: nodes appear in `/api/state` and the `/api/events` stream as on a CLI root.
Their events are ingested as `@C` lines with `"via": "at_uart" | "at_spi"`; the raw AT / wsio-console line comes
just before as a plain log event. What is missing on that path (no `seq`, `snr`, `ch`, `path`, `macs`, roam / alert
events, Canopy CTRL - the FOTA chain job does the tree FOTA) is in docs/adapters.md "FW
gaps". Each node of `/api/state` has
`ext` - the LINKSTAT extras: `light`, `boots`, `rst`, `board`, `fw`, `rseq`, `roam_t`, `rc`, `rc_t`, `rmode`,
`fota_app`, `heap_free`, `cand` ([[bssid, rssi, hop]]) - and the SDK node info's: `boots`, `rst`, `fw`, `heap_free`
(KB), `mcs`, `path`, `fota` (`{st, pct, sess, res, reason}`: st 0 idle 1 receiving 2 complete 3 applied 4 failed 5
same; res 0 none 1 complete 2 failed; reason 1 crc 2 erase 3 write 4 timeout 5 abort 6 memory 7 install), `ctrl`
(`{op, res}` of the last control answered), `src` ("sdk") - empty on a CLI root unless `wsio info` answered. A
node's `ver` and `heap` are a Canopy REPORT's / a LINKSTAT's, else the SDK node info's `fw` and `heap_free` (an ATCMD
root's nodes report only that one), `ver_from` says which ("report" | "info" | null); `summary.versions` counts the versions known, `summary.versions_unknown` the
nodes whose version is not read yet. A node
info answer is ingested as `{"t": "rep", "via": "sdk", ...}`, a control's also as `{"t": "ack", "cmd": "sdk_ctrl",
"op", "res"}`.

### Field diagnostics (test build), on request

```json
POST /api/node/02:ca:10:00:00:1e/stat {"kind": "stat" | "scinfo"}
200 {"ok": true, "sent": true, "adapter": "at_uart", "kind": "stat", "seq": 4711, "frame": "05161267000000", "ts": null}
400 INVALID   409 BUSY_FOTA   501 (no app frames to the node)   502 ROOT_FAILED (not sent)
```

sample_wsio_tree's test build (`WSIO_TEST_CMDS`) answers CTRL STAT (0x16) with EVENT STAT and CTRL SCINFO (0x14)
with EVENT SCINFO (docs/sample_smart_conn_l2.md); the request goes ACKed with no jitter, the answer lands on the node:
`GET /api/node?mac=` `nstat` = `{"stat": {up, heap_free_b, heap_min_b, boots, rst, hop, rssi, roam, rc, loss, silent,
last_reason, last_loss_s, fslot?, ts}, "scinfo": {flags, hop, rssi, parent, parent_pq, own_pq, score, sig_min,
sig_margin, hyst, hop_cost, neighbors, decision_age_s, cand: [{bssid, rssi, pq, hop, score}], ts}}` (`ts` the
answer's; the caller polls it against the `ts` answered). Never polled: a node of another build does not know the
op. Operator.

## Notes for the UI

* Gate by `capabilities`; refresh `GET /api/connection` after connect / disconnect and on a timer (the link comes
  up asynchronously; `detail` says why not).
* Treat 501 as "not supported by this root's firmware" (word `code`, keep `reason` as the detail), not as an error
  to retry.
* Word warnings and errors by `code` / `codes`; the sentences are English only.
* Always offer the settings preview (`dry_run`) and show `warnings` (next start, not saved).
* `values[k].available` false: show read-only (the key exists, this dialect cannot set it).
* Root actions are destructive for the whole tree: confirm; `restart {mode: reset}` drops the link for ~2 s.
* Strings in `desc_ko` / `desc_en` / `groups` are the labels; `unit` is for display.
* With `[auth] mode = basic`: send `X-Canopy-UI: 1` (no browser login box on a 401), log in on 401 `UNAUTHORIZED`,
  word 403 `FORBIDDEN` with its `need`; never retry either.
* A site picked: build every API URL with `apiUrl()` (core.js), downloads and images included.
