# wsio-console

A sample that drives an NRC7394 as the **root of a WSIO tree** over AT commands (HSPI) from a
Raspberry Pi terminal, exchanges messages with the tree's nodes and **logs everything it sends and
receives**. (Korean: [README_ko.md](README_ko.md).)

It models a customer system with a dashboard (web or desktop app): an action on the screen such as
"light on" goes to the root as an AT command and out to the node; the node's replies and status
reports come up to the host and are shown on the screen (here, the log).

```
 dashboard / this console       Raspberry Pi                     NRC7394 root           tree node
 "light 2 on"  ──▶  wsio_host_send() ─▶ AT+WSIOSEND ──(SPI)──▶  WSIO frame  ──(HaLow)──▶  light on, ACK
 log / screen  ◀──  rx callback      ◀─ +WSIORXD    ◀─────────  WSIO frame  ◀──────────  ACK, status report
```

The host application drives the nodes with AT commands directly; no broker is involved.

## Parts

| Side | What |
|---|---|
| Target (root) | NRC7394 standalone `ATCMD_HSPI` built with **`ATCMD_WSIO=y`** - commands in [`docs/atcmd_wsio.md`](../../../../../docs/atcmd_wsio.md) |
| Tree nodes | `sample_wsio_tree` (relay / leaf). The node's output stands for a light: GPIO 10, the EVK's green LED, in the default build (`-DMR_WSIO_CTRL_GPIO=10` in its `.config`); a software state with `-DMR_WSIO_CTRL_GPIO=-1`, what the EPD BASE board with `CONFIG_EPAPER = y` needs |
| Host | Raspberry Pi (SPI to the target) + this console |

```
sdk/apps/atcmd/host/
├── raspi-atcmd-cli/        AT command / HSPI layer (built together - keep the two directories side by side)
└── wsio-console/
    ├── src/wsio_host.c/.h  host API: open the link, start the root, send, node table, statistics, callbacks
    ├── src/smartconn.c/.h  sample_wsio_tree node messages (light control, status report parsing)
    ├── src/main.c          terminal commands and the log
    ├── tests/              node message tests (no hardware needed)
    └── tools/deploy.sh     copy the PC tree to the Pi and build it there
```

**To move this into a dashboard application**, take `wsio_host.c/.h` as they are (the application's
backend calls this API) and replace `smartconn.c/.h` with the message format of the real node
application. `main.c` is an example that uses the two.

## 1. Preparation

### 1.1 Target (root) firmware

Build NRC7394 standalone `ATCMD_HSPI` with **`ATCMD_WSIO=y`**:

```bash
# PC, top of the SDK (a shell with the arm-none-eabi toolchain on PATH)
make select target=nrc7394.standalone APP_NAME=ATCMD_HSPI ATCMD_WSIO=y
make clean; make
# -> out/nrc7394/standalone_xip/ATCMD_HSPI/nrc7394_standalone_xip_ATCMD_HSPI_4M.bin
```

Flash the image to the target and boot it in XIP mode. The root's behaviour and AT commands are in
[`docs/atcmd_wsio.md`](../../../../../docs/atcmd_wsio.md).

### 1.2 Tree nodes

Flash `sample_wsio_tree` to the nodes (network settings in its `wifi_user_config.h`):

```bash
make select target=nrc7394.standalone APP_NAME=sample_wsio_tree
make clean; make
# -> out/nrc7394/standalone_xip/sample_wsio_tree/nrc7394_standalone_xip_sample_wsio_tree_4M.bin
```

The root SoftAP's SSID, security and channel and the tree's beacon interval must match the nodes'.
The console's SoftAP defaults are `sample_wsio_tree`'s (`wsio_tree`, WPA3-SAE, `wsio_tree_12345678`,
918.0 MHz @ 4 MHz, US), and the root firmware's default beacon interval, 4000 TU, is the nodes'. If
you change the node settings, set the console options (`-s`, `-k`, `-p`, `-F`, `-C`) to match.

### 1.3 Raspberry Pi

The console talks to the target through the Pi's spidev (user-mode SPI driver). Enable SPI as in
section **"2.1.2 HSPI"** of the AT Command user guide
(`doc/package_docs/nrc7394/release_docs/standalone/UG-7394-006-AT_Command.pdf`):

1. In `sudo raspi-config`, enable the SPI interface (Interface Options -> SPI -> Yes).
2. If `spidev0.0` and `spidev0.1` do not appear in `/dev`, check `/boot/config.txt`:
   - `dtparam=spi=on` must be present and not commented out.
   - Comment out `dtoverlay=newracom`: that overlay claims SPI for the host-mode driver (nrc.ko) and
     cannot be used with ATCMD (HSPI).

   ```
   dtparam=spi=on
   ...
   #dtoverlay=newracom
   ```
3. Reboot the Pi and check `ls /dev/spidev0.*` shows `spidev0.0` and `spidev0.1`.

No other component (such as an MQTT broker) is needed. Only one program can use the SPI device: do
not run another host program (`raspi-atcmd-cli` etc.) on the same target at the same time.

## 2. Build

```bash
# on the Pi (raspi-atcmd-cli and wsio-console side by side)
cd wsio-console
make
make test                       # node message build/parse tests (no hardware needed)
```

```bash
# from the PC: copy both directories to /home/pi/atcmd-host on the Pi and build there
sdk/apps/atcmd/host/wsio-console/tools/deploy.sh pi@<Pi address> [remote directory]
```

Only gcc is needed; no external libraries.

## 3. Run

```bash
sudo ./wsio-console                     # start the root SoftAP (kept if already up) and take commands
sudo ./wsio-console -n                  # leave the SoftAP as it is
sudo ./wsio-console -o /tmp/wsio.log    # also write the log to a file
sudo ./wsio-console -n < /dev/null      # no commands, keep logging what arrives (Ctrl-C to quit)
sudo ./wsio-console -n < script.txt     # run the commands of a file in order (wait <s> between)
```

| Option | Description |
|---|---|
| `-D <device>` | SPI device (default `/dev/spidev0.0`); the UART device with `-U` |
| `-c <hz>` | SPI clock (default 20000000) |
| `-E <0..3>` | SPI EIRQ: 0 low, 1 high, 2 falling, 3 rising (default: polling) |
| `-U`, `-b <baud>`, `-f` | UART instead of SPI (`-D /dev/ttyAMA0`, default 115200), `-f` RTS/CTS |
| `-n` | do not start the SoftAP, use the target as it is |
| `-C <cc>` `-F <freq[@bw]>` `-s <ssid>` `-k <security>` `-p <password>` | root SoftAP; defaults are `sample_wsio_tree`'s: `US`, `918.0@4`, `wsio_tree`, `wpa3-sae`, `wsio_tree_12345678` |
| `-m <n>` | maximum associations (default: the firmware's `MAX_STA`) |
| `-r <0\|1>` | fast connect off / on (default 1); sent (`AT+WFASTCONN`) before the console's own SoftAP start, not with `-n` (the firmware default is off; under Canopy, Canopy's Start sets it) |
| `-o <file>` | also append the log to a file |
| `-x` | log the bytes of every frame too |
| `-v` | print every AT line sent and received (debug) |

`sudo` is needed for `/dev/spidev0.0` and the EIRQ GPIO.

## 4. Commands

`<node>` is `all` (every node), a MAC (`88:57:1d:f1:e0:f1` or `88571df1e0f1`), or a number shown by `list`.

| Command | Action |
|---|---|
| `light <node> on\|off` | turn the node's light on / off (CTRL SET); the node returns the state in an ACK |
| `get <node>` | ask the light state (CTRL GET); answered by an ACK |
| `report <node>` | ask for a full status report (LINKSTAT) now; with `all` the nodes answer spread over 3 s |
| `send <node> <text>` | send the text as it is |
| `sendhex <node> <hex>` | send bytes (`05 02 00 01 00` or `0502000100`) |
| `list` | nodes this console has heard and their last state (hop, RSSI, light, frames, last heard) |
| `tree` | the root's node table (`AT+WSIOTREE?`), including nodes behind relays |
| `query` | ask every node for a report for the root's node table (`AT+WSIOTREE`) |
| `ping <node> [count]` | tree echo (default 5) |
| `status` / `stats` | root state (`AT+WSIO?`) / firmware counters and heap (`AT+WSIOSTAT?`) |
| `txres on\|off` | per-frame TX result (next-hop ACK) events |
| `hex on\|off` | log the bytes of every frame too |
| `at <AT command>` | send an AT command as it is (replies logged as `[AT]`) |
| `wait <s>` | wait (for scripts) |
| `help`, `quit` | |

## 5. Log

One line per item, with a timestamp and a kind. With `-o` the same lines go to the file.

| Kind | What |
|---|---|
| `SYS` / `ERR` | the console's own state and errors |
| `CMD` | a command typed |
| `TX` | a frame sent to a node (decoded if it is a node message) |
| `RX` | a frame from a node (the sending node's MAC, however many relays it crossed) |
| `JOIN` / `LEFT` | a node associated with / left the root directly |
| `EVT` | firmware events: root started, send done / failed, TX result, ping, RX queue overflow |
| `STAT` / `TREE` / `LIST` / `AT` / `HELP` | command replies |

## 6. Node messages (`sample_wsio_tree`)

Every frame is a 1-byte type + body (`sdk/apps/sample_wsio_tree/wsio/multi_role_wsio_app.h`).

| Type | Direction | Body |
|---|---|---|
| `0x03` LINKSTAT | node -> root | `smartconn.LinkStatus` protobuf (MAC, parent, hop, RSSI, version, candidates) + field 15 = light state. Right after joining, on a parent / hop change and on request, and one heartbeat after 600 s without any (poll mode, the default); every 60 s in periodic mode |
| `0x05` CTRL | root -> node | `01 <seq 2B> <0/1>` SET, `02 <seq 2B> <flags>` GET (flags 1 = report too, 2 = no ACK) |
| `0x05` CTRL | node -> root | `81 <seq 2B> <state>` ACK |
| `0x06` EVENT | node -> root | `01 <boot count 4B> <reset cause>` REBOOT |

For another node application, change `smartconn.c` to its format. `send` / `sendhex` send bytes as
they are, whatever the format.

## 7. Host API (`wsio_host.h`)

```c
wsio_host_hif_t hif = { WSIO_HOST_HIF_SPI, "/dev/spidev0.0", 20000000, -1, false, false };
wsio_host_softap_t ap = { "US", "918.0@4", "wsio_tree", "wpa3-sae", "wsio_tree_12345678", 0, 1 };
wsio_host_cb_t cb = { on_rx, on_station, on_event, app_ctx };

wsio_host_open(&hif, &cb);          /* the link and the RX thread */
wsio_host_wait_ready(15000);        /* wait for AT replies */
wsio_host_root_start(&ap, NULL);    /* root SoftAP (kept if already up) */

wsio_host_send(mac, data, len);     /* to one node; mac == NULL: to all */
wsio_host_nodes(table, max);        /* the root's node table */
```

- The callbacks (`rx`, `station`, `event`) run on the RX thread. Do not block there, and do not call
  `wsio_host_*` functions that send AT commands from them - queue the work to another thread.
- The send functions are serialized by an internal lock, so no other command gets between
  `AT+WSIOSEND` and its data.
- `wsio_host_send()` returning 0 means "the target took it". The actual TX result comes as a
  `SEND_DONE` / `SEND_ERROR` event and, for the next-hop ACK, as a `TX_RESULT` event after
  `wsio_host_tx_result(true)`.
- Confirm delivery to the node by the node's reply (such as the CTRL ACK above).

## 8. Known limits

- The console must keep draining the firmware's RX queue (16 frames / 8 KB). Frames that arrive while
  the host does not read pile up and are dropped on overflow (`dropped` in `stats`); on the next
  connection the queued ones come out at once.
- `list` knows only the nodes heard since the console started. Use `tree` for the whole tree and
  `report all` for the current state.
- If the target resets within about 1 s after a node associated, fast connect can restore the record
  from before that association and the keys with that node can disagree (both sides think they are
  connected, so it does not recover by itself - the node does not answer `get` / `ping`). Clear the
  record with `at AT+WFASTCONN=2`, then `at AT+WSOFTAP=0` and run the console again to bring up a new
  SoftAP.
