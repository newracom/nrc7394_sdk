# WSIO Tree Network Deployment Guide (NRC7394 SDK)

This guide takes a field or business team from an NRC7394 SDK package to a running WSIO tree network:
building the images, flashing the boards, installing the Canopy WebUI on a Raspberry Pi, updating the
nodes over the air and keeping the network running.

Contents

1. [Overview](#1-overview)
2. [Prerequisites](#2-prerequisites)
3. [Building from the SDK package](#3-building-from-the-sdk-package)
4. [Flashing](#4-flashing)
5. [Canopy WebUI](#5-canopy-webui)
6. [Node FOTA through Canopy](#6-node-fota-through-canopy)
7. [Operation and troubleshooting](#7-operation-and-troubleshooting)
8. [Appendix: AT commands Canopy uses](#appendix-at-commands-canopy-uses)

The navigation of Canopy has six tabs: Tree map, Nodes, Control, Events · log, Replay and Settings.
A path such as **Settings -> Network** names the tab, then the page in it.

---

## 1. Overview

A WSIO tree is a Wi-Fi HaLow (802.11ah) network with one **root** and many **nodes**. Nodes join the root
directly or through other nodes acting as **relays**, so the network grows as a tree. The tree carries
layer-2 frames: there is no IP stack on the nodes, and the host of the root addresses every node by its
MAC address, however many hops away it is.

| Role | Hardware | Firmware | What it does |
|---|---|---|---|
| Root | NRC7394 EVK mounted on a Raspberry Pi (HSPI link) | ATCMD, HSPI host interface, built with `ATCMD_WSIO=y` | Runs the tree's root SoftAP. Keeps the table of nodes. Passes frames between the Raspberry Pi and the tree over AT commands. |
| Root host | Raspberry Pi | `wsio-console` + Canopy WebUI (`nrc-canopy` package) | Drives the root over SPI. Serves the WebUI: tree map, node list, control, settings, FOTA. |
| Relay / leaf node | NRC7394 board (EVK or EPD BASE) | `sample_wsio_tree` | Joins the tree. With other nodes behind it, it also runs a SoftAP and forwards their frames (relay). Without, it is a leaf. One image serves both roles. |

```
  Operator's browser
        |  http://<pi-address>:8090/
        v
 +--------------------------------+
 | Raspberry Pi (root host)       |
 |   nrc-canopy (WebUI, port 8090)|
 |      |  starts                 |
 |   wsio-console                 |
 +------|-------------------------+
        |  HSPI (/dev/spidev0.0), AT commands
 +------v-------------------------+
 | Root: NRC7394, ATCMD_HSPI      |
 |       firmware, WSIO root      |
 +------|-------------------------+
        |  Wi-Fi HaLow (one SSID, channel, security)
        +------------------+------------------+
        |                  |                  |
   [relay node]       [leaf node]        [relay node]
     |      |                                 |
 [leaf]  [relay]                           [leaf]
            |
         [leaf]          every node: sample_wsio_tree firmware
```

What travels where:

- **Up (node to root):** each node reports itself when it joins, moves or reboots, and answers the
  root's queries. The root keeps one row per node in its table. Canopy reads that table every few
  seconds and asks each node for its details (firmware id, boot count, uptime, heap, MCS) at a slower
  pace.
- **Down (root to node):** control requests from Canopy (ping, reboot, clean, MCS, the sample
  application's light on / off) and firmware updates (FOTA).

**Canopy module.** Node control (reboot, clean, MCS) and the FOTA receiver are the SDK's Canopy module.
It is in the SDK library, and the node and root images of this guide start it; there is no build
option for it. A node without it (an older image) is still shown in Canopy (monitor-only), but its
control and FOTA buttons are disabled.

**The root is updated separately.** Canopy's node FOTA updates the nodes only. The root is updated by
re-flashing it (section 4.2).

**Fast connect.** With fast connect on, a board that reboots or loses
power restores its association from flash without a new join, so a tree comes back within seconds. The
node image has it on by default (`#define NRC_WIFI_FAST_CONNECT 1` in `wifi_user_config.h`, section 3.3).
The root firmware keeps it off until its host turns it on - Canopy turns it on at each start of the root
AP unless its **Fast connect** setting is turned off (section 5.6). With it off, every node joins again after a power loss (scan,
authentication, spread by the root's auth control), which takes several minutes for a large tree.

**Smart Connection.** The nodes find and change their parents with the SDK's Smart Connection. In this
SDK (4 MB flash) it is a new one, not v1.3's: a node that runs a v1.3 image with Smart Connection and a
node of this SDK do not work in one network. Update every node of a tree (section 6).

**Limits.** A tree is at most 4 hops deep (`NRC_WSIO_TREE_HOP_MAX`, fixed at build time; Canopy's move plan
warns of a move past it). Every SoftAP - the root and each relay - takes up to 210 stations (`MAX_STA`); a
full station table drops the next station's Authentication. The images are sized for a tree of 200 nodes.
A SoftAP expires a silent station after its BSS max idle: a relay 120 s x 3, the ATCMD root 300 s x 3, a
sample root never (0).

---

## 2. Prerequisites

### Build PC

| Item | Requirement |
|---|---|
| OS | Linux (Ubuntu), or Windows with WSL (Ubuntu) |
| Toolchain | Arm GNU Toolchain (`arm-none-eabi-gcc`) on `PATH`. The reference builds use 15.2.Rel1; 10.3-2021.10, 13.3.Rel1 and 14.3.Rel1 also build. |
| Tools | `make`, `bash`, `python3`, `dpkg-deb` (in `dpkg`, for the Canopy package in 5.3) |
| Flash tool PC | Windows, for the SDK's flash tool (`tools/FirmwareUploader/UnifiedFirmwareFlashTool.exe`) and the USB-UART driver of the board |

### Raspberry Pi (root host)

| Item | Requirement |
|---|---|
| Board | Raspberry Pi 4 Model B with the 40-pin header (the NRC7394 EVK mounts on it; see the AT command user guide `UG-7394-006-AT_Command.pdf`, section 2) |
| OS | Raspberry Pi OS (Debian based, with `systemd`). Verified: Raspberry Pi OS (Raspbian) buster, 32-bit, with Python 3.7. Newer releases should work; check that the packages below install. |
| Packages | `python3` (3.7 or later), `python3-serial`, `gcc`, `make`, `dpkg-deb` (in `dpkg`); optional `python3-spidev` |
| Network | The operator's browser reaches the Pi on TCP port 8090 |

### Hardware

- Boards with 4 MB flash. The WSIO tree, Canopy and fast connect are not in 2 MB images: a 2 MB build
  target (`+2m`) stops the build with a one-line message.
- One NRC7394 EVK as the root, mounted on the Raspberry Pi (HSPI), with its antenna.
- One NRC7394 board per node (EVK, or the EPD BASE board with the 2.66" e-paper). The default build
  leaves the e-paper out (`CONFIG_EPAPER = n` in `sdk/apps/sample_wsio_tree/.config`); for EPD BASE
  boards, set `CONFIG_EPAPER = y` before building. The default image's light output (the CTRL state)
  is GPIO 10 (`-DMR_WSIO_CTRL_GPIO=10` in the same `.config`), the green LED of the EVK and of the
  customer board; the pin becomes an output at the first light on / off (before that it stays SWD IO on
  the EVK). For EPD BASE boards change both lines: `CONFIG_EPAPER = y` and `-DMR_WSIO_CTRL_GPIO=-1`
  (GPIO 10 is the e-paper's SDA there; the build does not check this, so with 10 the first light command
  takes the pin from the e-paper). With `-1` the light state is kept in software only.
- A USB cable (mini-B on the EVK) per board for flashing and its console.
- The EVK's mode switch jumper: position **1-2 = XIP** (normal boot), **2-3 = Host** (firmware download).

---

## 3. Building from the SDK package

### 3.1 Unpack the package

```sh
tar xzf nrc7394_sdk_<version>.tar.gz     # if you received a compressed package
cd nrc7394_sdk_<version>
export PATH=<toolchain>/bin:$PATH        # arm-none-eabi-gcc
```

The parts this guide uses:

| Path in the package | What |
|---|---|
| `sdk/apps/sample_wsio_tree/` | The node application (this guide: `docs/`) |
| `sdk/apps/atcmd/` | The ATCMD firmware (the root) |
| `atcmd/host/nrc-canopy/` | The Canopy WebUI (Raspberry Pi) |
| `atcmd/host/wsio-console/`, `atcmd/host/raspi-atcmd-cli/` | The Pi's HSPI link to the root (Canopy runs `wsio-console`) |
| `tools/FirmwareUploader/` | The flash tool (Windows) and the XIP boot loader |
| `doc/` | The NRC7394 user guides (SDK, AT commands, memory map, FOTA) |

In the SDK source tree the host programs are under `sdk/apps/atcmd/host/` instead of `atcmd/host/`.

### 3.2 Decide the network parameters

The root and every node must use the **same** SSID, security, passphrase, country and channel. Write them
down first:

| Parameter | Node (`sdk/apps/sample_wsio_tree/wifi_user_config.h`) | Root (Canopy `[root]` / Settings -> Network) | Sample default |
|---|---|---|---|
| SSID | `STR_SSID` | `ssid` | `wsio_tree` |
| Security | `NRC_WIFI_SECURE` (`WIFI_SEC_OPEN`, `WIFI_SEC_WPA2`, `WIFI_SEC_WPA3_SAE`) | `security` (`open`, `wpa2`, `wpa3-sae`) | WPA3-SAE |
| Passphrase | `NRC_WIFI_PASSWORD` | `password` | `wsio_tree_12345678` |
| Country | `COUNTRY_CODE` | `country` | `US` |
| Channel | `NRC_WIFI_CHANNEL`, in 100 kHz units (see below the table) | `freq`, `<MHz>@<bandwidth>` | `9180` = 918.0 MHz |
| Bandwidth | `NRC_AP_SET_CHANNEL_BW` (MHz; 0: the frequency's default bandwidth) | the `@<bw>` of `freq` | `4` -> `918.0@4` |
| Beacon interval | `NRC_WIFI_BCN_INTERVAL` (TU) | the root firmware's default, 4000 TU | 4000 TU |

Change the sample passphrase for any real deployment.

Set the bandwidth explicitly: in the S1G channel plans a 2 MHz and a 4 MHz channel can share a center
frequency (in the US 918.0 MHz is both `918.0@2` and `918.0@4`), so the frequency alone does not fix it.

The channel means different things for the root and the nodes. Root: the SoftAP's channel. Nodes: a node
with no saved state scans every channel of the country for the tree and then stays on the channel it
joined; a node restarting with its fast connect record restores without a scan.

### 3.3 Configure the node application

Edit `sdk/apps/sample_wsio_tree/wifi_user_config.h`:

```c
#define STR_SSID              "wsio_tree"            /* the root's SSID */
#define COUNTRY_CODE          "US"
#define NRC_WIFI_SECURE       WIFI_SEC_WPA3_SAE
#define NRC_WIFI_PASSWORD     "wsio_tree_12345678"
#define NRC_WIFI_CHANNEL      9180                   /* 918.0 MHz */
#define NRC_AP_SET_CHANNEL_BW 4                      /* MHz */
/* #define NRC_WIFI_RELAY_SSID "wsio_tree_r" */      /* not defined: relays run the root's SSID */
#define NRC_WIFI_FAST_CONNECT 1                      /* fast connect on (0: off) */
```

| Setting | Default | Meaning |
|---|---|---|
| `NRC_WIFI_RELAY_SSID` | not defined | **Not defined = multi-hop tree:** relays run the root's SSID, so nodes can join through a relay. Defined: relays use that SSID and every node joins the root directly. |
| `WSIO_NODE_SCAN_PIN` (a build setting) | not defined | Defined to 1: a node with no saved state also scans only `NRC_WIFI_CHANNEL` (one-channel tests). At run time, per node: console `wsioscan all\|pin\|default` (NVS `wsio_scanpin`), from the next boot. |
| `NRC_WIFI_FAST_CONNECT` | 1 (on) | Fast connect in the node image: after a reboot or a power loss the node restores its uplink (and, as a relay, its SoftAP with its children) from flash instead of joining again. Recommended for a deployed tree. Define it to 0 to build an image with fast connect off. |

**Fast connect on the nodes.** Set it with the define above, not with the NVS key `fast_connect`:
every node erases its NVS at the first boot of a new image and at a clean (section 4.4), so a key set on the
console is lost then, while the define stays in the image. A FOTA or a re-flash with a new firmware id keeps
only the role, the board number, the uplink counters, the boot count, the roam thresholds and the root's FOTA
summary; the first boot on a board that never ran a `sample_wsio_tree` image (or after a flash with **Clear NVS
sector**) keeps nothing, not even the role, and the board comes up as a relay. Everything else is erased, for
example the saved tree settings (`wsio cfg save`), the report spread (`sc_rspread`), the scan and discovery
settings (`wsio_scanpin`, `wsio_disc`, `wsio_dboot`), Canopy's MCS control (`wifi_mcs`, `wifi_rc`),
`bss_max_idle` / `max_num_sta` and a pinned parent (`sc_parent`): only the build's values
(`wifi_user_config.h`) are durable per-node settings. The first boot of a new image also erases the fast connect record: that boot always
joins with a scan; the reboots after it restore. With fast connect on, the node keeps its records in the
flash's user-data area (`SF_USER_DATA`), which then belongs to fast connect.

Leave the other values as they are unless you have a reason. The tree's behaviour (beacon loss, keep-alive,
report timing, discovery) is not set in this file: those are run-time settings of the SDK, which Canopy
shows under Settings.

### 3.4 Build the node image

From the package directory:

```sh
make select target=nrc7394.sdk.release APP_NAME=sample_wsio_tree
make clean; make
```

No make variables are needed: the network settings are in `wifi_user_config.h` (section 3.3).
The node's firmware id is `<SDK version>-<build>`, for example `1.3.7-rc1.c72-1a2b3c4`, taken from the
SDK package (`system/build_ver.h`).

Output: `out/nrc7394/standalone_xip/sample_wsio_tree/nrc7394_standalone_xip_sample_wsio_tree_4M.bin`.
Confirm it is there:

```sh
ls -l out/nrc7394/standalone_xip/sample_wsio_tree/*_4M.bin
```

No make variable is needed: the Canopy module (node control, FOTA receiver) is always in the node
image. The node is built on the SDK's 210-station library (`libModemManySTA.a`: no IP stack, fast connect
built in) because the application's `.config` has `CONFIG_AP_MANY_STA = y`; keep that line.

Some lines are the library's, not the application's. If the build stops with a one-line message, do
what it says (it names the line to remove). The ones you may meet:

| Message starts with | Cause |
|---|---|
| `CONFIG_CANOPY is the library's` / `CONFIG_FAST_CONNECT is the library's` (package) / `CONFIG_FAST_CONNECT is the base's` (source tree) | `CONFIG_CANOPY` or `CONFIG_FAST_CONNECT` set on the make command line or in the application's `.config`. Remove it: Canopy is always in, and fast connect is turned on in `wifi_user_config.h` (section 3.3). |
| `... 2 MB flash images have v1.3's feature set` / `CONFIG_AP_MANY_STA = y: the 210-station base is built for 4 MB flash only` | A 2 MB target (`+2m`). Build for a 4 MB board. |
| `MAX_STA is set by the base` | A `MAX_STA` line. Remove it (the 210-station library has 210). |
| `CONFIG_AP_MANY_STA = y runs on the 210-station base, which has no lwIP` | `CONFIG_LWIP = y`. Remove it. |

The tree's behaviour (discovery, reports, keep-alive) is not a build option: it is a set
of run-time settings whose defaults are the SDK's. Keep the defaults unless you have a reason; change
them on the root with `AT+WSIOCFG` (Canopy: **Settings**) or on a node's console with `wsio cfg`.

### 3.5 Build the root image (ATCMD over HSPI)

```sh
make select target=nrc7394.sdk.release APP_NAME=ATCMD_HSPI ATCMD_WSIO=y
make clean; make
```

Output: `out/nrc7394/standalone_xip/ATCMD_HSPI/nrc7394_standalone_xip_ATCMD_HSPI_4M.bin`.
Confirm it is there:

```sh
ls -l out/nrc7394/standalone_xip/ATCMD_HSPI/*_4M.bin
```

| make variable | Meaning |
|---|---|
| `ATCMD_WSIO=y` | Required. Makes the ATCMD firmware a WSIO tree root (station table of 210, no IP stack). |

The root's SSID, security, channel and country are **not** in the root image: Canopy sends them to the
root when it starts the root's SoftAP (section 5.6). The root's beacon interval is the firmware's
default, 4000 TU, the same as the sample nodes' `NRC_WIFI_BCN_INTERVAL`.

Fast connect is not set in the root image either: the firmware keeps it off until the host turns it on
with `AT+WFASTCONN=1`, which the root keeps in its NVS. Canopy does that before each start of the root AP
(section 5.6).

---

## 4. Flashing

All boards are flashed the same way with the SDK's flash tool over the board's USB-UART. The procedure
below follows `doc/UG-7394-004-Standalone SDK.pdf`, section 3.

### 4.1 Flash procedure (any board)

1. Connect the board's USB mini-B port to the Windows PC. Note its COM port in Device Manager.
2. Set the mode switch jumper to **2-3 (Host / download mode)** and press the board's reset switch.
3. Start `UnifiedFirmwareFlashTool.exe` from the SDK package's `tools/FirmwareUploader/` directory
   (it is part of the package, not of the SDK source tree). Select the COM port.
   The boot loader and the XIP boot image (`tools/FirmwareUploader/firmware/`) are filled in for you.
4. Select the firmware file (`.bin` from section 3).
5. Leave **Clear NVS sector** off unless you want to erase the board's saved settings (section 4.4).
6. Press **START** and wait for it to finish.
7. Set the jumper back to **1-2 (XIP)** and press reset (or tick **Auto-reset** before START).
8. Optional: open the COM port at 115200 baud to see the boot log.
9. After a cable re-flash over an image older than this SDK's (v1.3.7-rc1.c72 or earlier), power-cycle
   the board (unplug it, plug it in) before you judge its first boot: a reset alone can keep the old
   image's retention memory, which this SDK lays out differently (a "FOTA case" line on a boot that
   followed no FOTA is this).

The user guide describes an older downloader, so button and option names can differ slightly in the
flash tool shipped with this package; `tools/FirmwareUploader/history.txt` lists the changes of that
version.

### 4.2 Root

The root EVK sits on the Raspberry Pi. To flash it (first install, or a root update):

1. Stop Canopy so it does not drive the root while it is being flashed:
   `sudo systemctl stop nrc-canopy`
2. Flash the root image (`..._ATCMD_HSPI_4M.bin`) with the procedure in 4.1: jumper to 2-3, flash,
   jumper back to 1-2 (XIP), reset.
3. Start Canopy: `sudo systemctl start nrc-canopy`. Within a few seconds the WebUI's interface chip
   shows the SPI link connected.
4. Check the ROOT block in the WebUI navigation:
   - **running**: the root restored its SoftAP from its fast connect record (only when its fast connect
     was on, section 5.6). The nodes stay associated.
     To bring it up with another SSID, channel or security, see [Reusing a root](#reusing-a-root).
   - **stopped**: start it with **Start** (section 5.6). With Root AP auto-start on (the default) Canopy
     starts it by itself about 20 s after the root came up, provided the root was last running.
     A **Stop** made by the operator in Canopy is remembered: auto-start does not undo it.

Canopy's node FOTA never updates the root: re-flash it this way. A root updated from
v1.3.7-rc1.c72: see section 6.5.

### 4.3 Nodes (first flash)

Flash every node with the node image (`..._sample_wsio_tree_4M.bin`) using 4.1. A node needs no
per-board configuration: it starts as a relay-capable node, scans every channel of the country for the
SSID (about 15 s per scan in the US) and joins.

On its console (115200 baud) the first boot of the image on a new board shows:

1. `[MR] new firmware <id> (NVS fw_ver missing): clean boot`, the clean boot line, then
   `[MR] new firmware <id>: clean boot done, rebooting` and a reboot;
2. `[MR] WSIO L2: starting as relay (build default ...)`;
3. `!!!!!! Device Ready : <role> !!!!!!`, then the node's parent and hop lines once it has joined.

On the root, `AT+WSIOTREE?` (Canopy: Tree map) then lists the node.

**Role.** One image serves every role; the role is the NVS key `system_role`. Relay is the default
(the key unset or not a role); a relay without children works as a leaf. To make a node a pure leaf
(a `station`, which never runs a SoftAP), set on its console, after the first boot above (that boot
erases the key):

```
nvs set system_role station
reboot
```

`softap` / `root` / `0`, `station` / `leaf` / `sta` / `1` and `relay` / `2` are accepted. Check the role on
the boot line `[MR] WSIO L2: starting as <role>`. A FOTA keeps the role; a first install or a flash with
**Clear NVS sector** erases it (section 3.3).

After the first flash, update nodes over the air (section 6). Re-flash a node by cable only when it
cannot be reached through the tree.

### 4.4 Saved state on the boards

- Nodes and root keep their settings in NVS. With fast connect on (sections 3.3 and 5.6) they also keep
  a **fast connect** record in flash: after a reboot or a power loss they restore their association
  without scanning, so a tree comes back within seconds. With fast connect off they join
  again after every reboot. A node whose restored keys its parent no longer holds (a power cut within a
  few seconds after it joined again, before the parent had saved its new keys) gets no acknowledgement
  from the root and joins again by itself 5-6 minutes after the restore (`fast connect restore: the
  root that acked before acks nothing of ours` on its console), once it has been acknowledged by that
  root before. After a restore each node prints when the root's first acknowledgement came (`fast
  connect restore: first ACK from the root N s after power-on`).
- If you change the network parameters (section 3.2) of boards that were already in a network, clear
  their saved state so they do not restore the old network. A node whose new SSID or security differs
  from its record's does not restore it (the record is erased at boot and the node joins the network it
  is configured for: `fast connect: STA record of another network: ...` on its console); a
  change of the password or the channel alone is not noticed, so the clear is still the procedure.
- A fast connect record belongs to the role that wrote it, not to the image now on the board: after
  flashing a different application on a board (a test sample, say), erase the record once - `set fc off`
  or `fc clear` on the board's console, `AT+WFASTCONN=2` on an ATCMD image - or the old record is
  restored at the next boot. These erases, and the clean (`smartconn clean`, Canopy's clean of any node,
  the clean boot of a new firmware), remove the records from flash also when fast connect is built in but
  turned off; the clean says `fast connect NOT cleared (an erase failed or not checked)` (Canopy's
  clean of the root: `fast connect records NOT erased`) when it could not, and the line names what it
  kept: the node's do-not-restore mark where a STA record may be left, and its acked root (a root has
  none).
- Canopy's clean of the **root** erases the root's SoftAP record too: after its reboot the root starts a
  fresh SoftAP and every node of the tree joins again (minutes for a large tree).

A node still in the tree:

1. In Canopy, **Control -> Send**, select the node and send **Reboot · tree memory dropped** (the node
   clean). The node forgets the tree and its fast connect record, then reboots.
2. It scans every channel and joins with the network parameters of its image.

A node on the bench (not reachable through the tree):

1. Flash it (section 4.1) with **Clear NVS sector** on. Its first boot finds no firmware id in NVS and
   runs the first-install clean boot: it erases its NVS (the role too) and its fast connect record,
   reboots once, then joins the network of its image. No clean from Canopy is needed.
2. Set its role again if it is not a relay (section 4.3).

The root: see [Reusing a root](#reusing-a-root).

---

## 5. Canopy WebUI

Canopy runs on the Raspberry Pi as the service `nrc-canopy`. With an ATCMD root on HSPI it uses the
`at_spi` interface, which starts `wsio-console` and talks to the root through it. Install
`wsio-console` first.

### 5.1 Enable SPI on the Raspberry Pi

1. `sudo raspi-config` -> Interface Options -> SPI -> Yes.
2. In `/boot/config.txt` (newer releases: `/boot/firmware/config.txt`) make sure `dtparam=spi=on` is
   present and **comment out** `dtoverlay=newracom` if it is there (that overlay is for the host-mode
   driver and takes the SPI bus):
   ```
   dtparam=spi=on
   #dtoverlay=newracom
   ```
3. Reboot, then check: `ls /dev/spidev0.*` shows `spidev0.0` and `spidev0.1`.

If `dtparam=spi=on` is already present (and `dtoverlay=newracom` is not active) and `/dev/spidev0.0`
exists, nothing needs to change and no reboot is needed.

Only one program may use the SPI link. Do not run any other root host program (such as
`raspi-atcmd-cli`, or `wsio-console` started by hand) while Canopy is connected.

### 5.2 Build and install wsio-console

Copy `atcmd/host/raspi-atcmd-cli` and `atcmd/host/wsio-console` from the package to the Pi, **side by
side** in one directory, and build on the Pi:

```sh
# on the Pi
cd ~/atcmd-host/wsio-console          # next to ~/atcmd-host/raspi-atcmd-cli
make
sudo install -m 755 wsio-console /usr/local/bin/
```

Or from the build PC, which copies both directories to `/home/pi/atcmd-host` and builds there:

```sh
atcmd/host/wsio-console/tools/deploy.sh pi@<pi-address>
```

`deploy.sh` uses `ssh` and `rsync` and needs key-based ssh login to the Pi; without it, it stops at a
password prompt. Set it up once with `ssh-copy-id pi@<pi-address>` (the Pi needs `rsync` as well).

Without ssh keys, copy the directories by hand. On the build PC, from the package directory (the
archive takes `nrc-canopy` along for section 5.3):

```sh
tar czf atcmd-host.tgz -C atcmd/host raspi-atcmd-cli wsio-console nrc-canopy
scp atcmd-host.tgz pi@<pi-address>:
```

On the Pi:

```sh
mkdir -p ~/atcmd-host && tar xzf ~/atcmd-host.tgz -C ~/atcmd-host   # side by side
cd ~/atcmd-host/wsio-console
make
sudo install -m 755 wsio-console /usr/local/bin/
```

Canopy finds `wsio-console` in `PATH`, `/usr/local/bin`, or `/home/pi/atcmd-host/wsio-console/`. Another
location: set `[interface] console = <path>` in `/etc/nrc-canopy.conf`.

### 5.3 Build and install the Canopy package

The Canopy package is built from the package's `atcmd/host/nrc-canopy` directory with
`packaging/build_deb.sh`, which needs `dpkg-deb` (Raspberry Pi OS and Ubuntu have it). Build it in one
of two places; A is the shorter one.

**A. On the build PC** (recommended), then copy only the `.deb` to the Pi:

```sh
# on the build PC, from the package directory
sh atcmd/host/nrc-canopy/packaging/build_deb.sh   # -> atcmd/host/nrc-canopy/dist/nrc-canopy_<version>_all.deb
scp atcmd/host/nrc-canopy/dist/nrc-canopy_*_all.deb pi@<pi-address>:
# on the Pi
sudo apt install ./nrc-canopy_*_all.deb
```

**B. On the Pi.** Copy `atcmd/host/nrc-canopy` to the Pi first. It is in `atcmd-host.tgz` above; after
`deploy.sh`, copy it on its own from the build PC:

```sh
# on the build PC, from the package directory (deploy.sh created ~/atcmd-host)
scp -r atcmd/host/nrc-canopy pi@<pi-address>:atcmd-host/
```

Then on the Pi:

```sh
cd ~/atcmd-host/nrc-canopy
sh packaging/build_deb.sh                    # -> dist/nrc-canopy_<version>_all.deb
sudo apt install ./dist/nrc-canopy_*_all.deb
```

The package installs the service `nrc-canopy` (enabled and started at once), the program
`/usr/bin/nrc-canopy`, the configuration `/etc/nrc-canopy.conf` and its data in `/var/lib/nrc-canopy`.
The service user `nrc-canopy` is added to the `spi`, `gpio` and `dialout` groups.

**Build id.** The SDK package's `nrc-canopy` directory holds a `BUILD_ID` file (the SDK version and
source revision); `build_deb.sh` puts it into the package version and the description, so a package
built from that directory, wherever it is copied, says which SDK it came with. `build_deb.sh` prints it:

```
.../dist/nrc-canopy_0.2.0+sdk1.3.7~rc1.c72.a451942_all.deb (632K, build SDK 1.3.7-rc1.c72 (a451942))
```

The package version is `<Canopy version>+sdk<SDK version>.<revision>`; the `~` stands for the `-` of an
SDK release candidate (`1.3.7-rc1` becomes `1.3.7~rc1`, which Debian sorts before `1.3.7`). To see it on
the Pi:

- `dpkg -s nrc-canopy`: the `Version:` line, and the `Build:` line at the end of the description;
- in the WebUI, hover over **Canopy** at the top of the navigation;
- `curl -s http://<pi-address>:8090/api/auth` (`"canopy": {"version", "build"}`).

`Build: unknown` (and a version without `+sdk`) means the package was built from an `nrc-canopy`
directory without its `BUILD_ID`, for example one copied from somewhere other than the SDK package:
copy the directory from the SDK package again and rebuild.

Upgrading later: install the `.deb` built from the new SDK package the same way and keep your
configuration when asked (or `sudo dpkg -i --force-confold nrc-canopy_<version>_all.deb`). Labels,
history and settings in `/var/lib/nrc-canopy` are kept. A newer SDK gives a newer package version, so
`apt install` upgrades it; check the build id afterwards. A configuration kept from an older package
keeps its own values: if it says `controls = none` (older packages' default), set `controls = light` in
`[app]` (section 5.4) to get light on / off in Send.

### 5.4 Configure Canopy

Edit `/etc/nrc-canopy.conf` (`sudo nano /etc/nrc-canopy.conf`), at least:

```ini
[interface]
; ATCMD root on this Pi's HSPI, through wsio-console
adapter = at_spi
port = /dev/spidev0.0
; -n: wsio-console leaves the root SoftAP to Canopy, -x: full frame bytes
console_args = -n -x
; read the root's node table every 10 s (no air time)
tree_poll_s = 10
; ask each node for its info once per 300 s (spread over the interval)
node_poll_s = 300
; no node polls in the first 300 s after the link or the root comes up
node_poll_delay_s = 300

[root]
; the root SoftAP: must match the nodes (section 3.2)
country = US
freq = 918.0@4
ssid = wsio_tree
security = wpa3-sae
password = wsio_tree_12345678
; start the SoftAP again after a root reset that did not restore it
auto_start = 1

[app]
; the package's default: the nodes run sample_wsio_tree (light on / off in Send); none for another node application
controls = light

[auth]
; logins with roles; none only on a closed network
mode = basic
```

Then `sudo systemctl restart nrc-canopy`.

Settings you normally change (everything else can stay at the package defaults):

| Section | Key | Set to |
|---|---|---|
| `[interface]` | `adapter` | `at_spi` (ATCMD root on this Pi's HSPI) |
| `[interface]` | `port` | `/dev/spidev0.0` |
| `[root]` | `ssid`, `freq`, `security`, `password` | your network (section 3.2), if not the sample defaults |
| `[auth]` | `mode` | `basic` (logins), or `none` only on a closed network |

Notes:

- The file holds the root passphrase and is readable by `root` and the service only. The WebUI never
  shows it back (`****`).
- The node poll is spread over `node_poll_s` and held for `node_poll_delay_s` after the root comes up, so
  a recovering tree is not loaded with queries. Node details (firmware id, uptime) can therefore lag
  the node list by a few minutes.
- With `[auth] mode = basic` the first visit asks you to set the admin password. From another computer
  you also need the one-time setup token: `sudo journalctl -u nrc-canopy | grep "setup token"`. Or create
  the user on the Pi, then restart the service (the login works only after the restart):
  ```sh
  sudo -u nrc-canopy nrc-canopy --add-user <name>     # asks for the password
  sudo systemctl restart nrc-canopy
  ```
  A new user gets the role `admin` (`--role viewer|operator|admin` to choose). The password can also be
  given on stdin, e.g. `echo '<password>' | sudo -u nrc-canopy nrc-canopy --add-user <name>`.

### 5.5 Start Canopy and open the WebUI

```sh
sudo systemctl status nrc-canopy        # active (running)
sudo journalctl -u nrc-canopy -f        # its log
```

Open `http://<pi-address>:8090/` in a browser. Press **? Tour** in the navigation for a guided tour of the
main controls.

The interface chip in the navigation shows **AT SPI** in green when the link to the root is up. If
`adapter` is left at `none`, open **Settings -> Interface**, pick the **ATCMD · SPI** card and press
**Connect**.
A card marked "unavailable here" means `wsio-console` or `/dev/spidev*` is missing (sections 5.1, 5.2).

### 5.6 Start the root AP

The first time (a freshly flashed root has no SoftAP):

1. Check **Settings -> Network** (the Root AP card): SSID, security, passphrase, country,
   frequency@bandwidth and maximum stations. These come from `[root]` until you save other values here.
2. Leave **Fast connect** in the same page at `1`, Canopy's default. The root firmware keeps fast
   connect off until its host turns it on (a freshly flashed root has it off). Before every **Start**
   and **Restart** of the root AP, also the auto-start's, Canopy asks the root (`AT+WFASTCONN?`) and
   sends `AT+WFASTCONN=1` when it is off, so that start already saves the SoftAP and its stations. Set
   it to `0` and apply only for a root that must not use fast connect: Canopy keeps that choice and the
   next starts turn it off. A root that refuses (an image without fast connect) does not stop the
   start: the log and **Events** say so.
3. In the navigation's ROOT block (or **Settings -> Interface**) press **Start**. Canopy shows the exact
   AT commands (`AT+WCOUNTRY`, `AT+WSIO=1`, `AT+WSOFTAP=...`) and the fast connect check, and asks you to
   confirm.
4. The ROOT block shows **running**. Nodes in range start to join within seconds to minutes: they spread
   their joins on purpose (distributed authentication control), so a large tree takes several minutes.

With fast connect on, the root keeps its SoftAP and its stations across resets (`AT+WFASTCONN?` answers
`+WFASTCONN:<enabled>,<restored>`). The same **Fast connect** setting turns it off (`0`: the records are
erased at once) or erases the records (`2`; fast connect stays as it is). Both erase also when fast connect
was off at that boot; `2` answers `ERROR` when the erase failed or could not check the records. Turned on (`1`) while the
SoftAP runs, it is saved in the root's NVS at once but takes effect at the next SoftAP start: the running
SoftAP writes no records until then, so the nodes that joined before are not covered until that start
(a **Restart**, which makes every node join again). With it off, a root reset ends every association:
auto-start starts the SoftAP again after about 20 s and the nodes join again. **Stop** / **Restart** are
in the ROOT block; a Stop by the operator is remembered, so auto-start does not undo it.

Check that the nodes joined:

- **Tree map**: the KPIs on top count the online nodes; the map shows each node under its parent.
- The root's node table, which Canopy reads every `tree_poll_s`: `GET /api/poll` returns
  `"last": {"rows": <n>}`, the number of nodes in the root's table at the last read (with
  `[auth] mode = basic`, from a logged-in browser session: `http://<pi-address>:8090/api/poll`).

A few nodes should all be listed within about 3 minutes of the start. A large tree spreads its joins
over several minutes; wait for the count to settle before you look for missing nodes.

#### Reusing a root

A root that already has a fast connect record (it ran a SoftAP before) comes up **running** with its
old SSID, channel and security, whatever `[root]` says. To give it another network:

1. Set the new values in **Settings -> Network** (or `[root]`, then restart Canopy).
2. In Canopy's **Events · log -> Log** console, send the raw line `AT+WFASTCONN=2` (erases the root's
   fast connect record, also when fast connect is off on the root; `ERROR` if it could not).
3. Press **Restart** in the ROOT block (or in **Settings -> Network**). The root starts its SoftAP with
   the new settings.

Nodes that still hold the old network need the clean (section 4.4).

### 5.7 The main pages

| Page | What it is for |
|---|---|
| **Tree map** | The live tree: the root, relays and leaves with their links (coloured by RSSI). KPIs on top (online / stale / disconnected, worst link, roams). Click a node for its panel: fields, events, Diagnose (ping, path to the root, RSSI history) and its controls. Above 60 nodes only relays are drawn; click a relay to open its leaves. **Drag a node onto a relay or the root** to move it there: a move plan shows the hop change and the nodes that move with it, then **Move once** (one roam, then the node's own rules) or **Pin** (it stays there, also after a reboot; if it loses that parent or the link gets weak it joins another by its usual rules and goes back once it hears the pinned parent well again; **Unpin** in the node panel or the node clean procedure ends it). A move that would push the deepest node it carries past hop_max is warned of in the plan. A pinned node shows a pin in its panel and in **Nodes**. Only nodes whose firmware takes the move offer it. |
| **Nodes** | Every node in a table: label, groups, status, hop. Search, sort, edit labels and groups, import / export a CSV of labels. |
| **Control** | **Send**: ping, read info, reboot, clean (**Reboot · tree memory dropped**), MCS, report mode, light on / off to chosen nodes, with a result per node. **Node FOTA**: firmware update of the nodes (section 6), with the firmware files at the bottom: upload `.bin` files (up to 4 MiB), see size, md5 and the firmware id each image carries. **Root FOTA**: not covered by this guide; update the root by cable (section 4.2). **Polling**: the node poll interval and the offline rule. |
| **Events · log** | **Events**: joins, leaves, reboots, FOTA results, root up / down, alerts. Filter, mark read, export CSV. **Log**: the raw console stream (**Save log** downloads it, **Past sessions** a whole recorded session), and a console: one AT line to the root with its reply and the lines that follow it (URCs), or one CLI line to the root's debug UART when the connection has a log port. A line that resets or reconfigures the root, or reboots / cleans a node, asks for a confirmation first. |
| **Replay** | Replay of the topology history; **Compare** two times. |
| **Settings** | **Network**: the root SoftAP and radio settings (the Root AP card), the root's fast connect and the tree's run-time settings the root runs, applied after a preview of the commands. **Nodes**: the nodes' values, names and places. **Alerts**: rules such as node gone, root down, FOTA failed. **Storage**, **Admin** (users, change log, backup), **Diagnostics**. Sub pages: **Interface** (the link to the root: adapter, port, connect / disconnect, and the ROOT AP block), **Sites** (other roots' Canopy in one UI), **Planner** (estimates for a tree size: report latency, FOTA time, rekey time; can propose settings). |

### 5.8 A sample root on its console UART instead

A board flashed with the node image (section 3.4) and set to the root role (`nvs set system_role softap`, then a
reset) is a root too. Canopy can use it through its console UART, on the Pi or on a PC, with no other software:

```sh
# Settings -> Interface: Sample root, the console's serial port, 115200 -> Connect
# or from the command line (PC: py -3 canopy_server.py --port COM12)
python3 -m canopy --adapter cli --serial /dev/ttyUSB0
```

At connect Canopy turns on the root's host interface (`wsioh on`): from then on the console echoes nothing and
prints `@W ...` lines for Canopy next to its usual log, until `wsioh off` or the next reset. While Canopy is
attached the root leaves out the status collector's per-report lines (`[MR] ev ...`, the summary line): Canopy
shows those reports itself. A root no host is attached to behaves exactly as before. Canopy builds every frame
itself, as with the ATCMD root. The first `wsioh on` takes about 11 KB of the root's heap until its next reset.

If Canopy goes away without a goodbye (stopped, the PC asleep, the cable pulled), the root gives it up by itself
after 120 s without a line from it: it prints `[MR] host: no line from the host for 120 s: off ...` and the console
echoes again. To use the console sooner, type `wsioh off` and Enter (nothing is echoed until then), or reset the
root. Canopy, when it comes back, attaches again by itself.

| | ATCMD root (`at_spi` / `at_uart`) | Sample root (`cli`) |
|---|---|---|
| Tree map, Nodes, node info poll, Events | yes | yes (`wsio tree`, `wsio info`) |
| Send: ping, read info, reboot, clean, MCS, report mode, light | yes | yes (`canopy nctrl`, the application's frames); broadcast: neither |
| Diagnose ping | yes | yes (`wsio ping`) |
| Node FOTA (section 6) | yes | yes; slower: the console is 115200 baud without flow control, a full broadcast pass of a 1.2 MB image takes about 4 min (bench: a whole job to 4 nodes 11 min; the ATCMD root on HSPI: the air is the limit) |
| Settings -> Network: tree settings | yes (`AT+WSIOCFG`; saved, see below) | yes (`wsio cfg`; saved, see below) |
| Root AP card, root fast connect setting | yes | no: the SoftAP and fast connect are the build's (`wifi_user_config.h`) and NVS |
| Root start / stop / restart, SoftAP auto-start | yes | no: the root role starts at boot; restart = reset line or power cycle |
| Root FOTA | yes | no: re-flash by cable (section 4.2), or disconnect Canopy (it holds the console port) and use the console's `canopy fota load` + `canopy fota apply self` |
| Move a node to another parent (drag) | yes | no |

A tree setting applied from Canopy (`AT+WSIOCFG="<key>",<v>` on an ATCMD root, `wsio cfg <key> <v>` on a
sample root) takes effect and is saved in the root's NVS: it survives a reset (a setting that is not live takes
effect at the next start of the root AP). `AT+WSIOCFG="reset"` / `wsio cfg reset` erases the saved settings and
returns the root's tree settings to their defaults.

Do not run the console's own `canopy fota ...` sender while a Canopy Node FOTA job runs (the job holds the
nodes' answers); after the job it works again without a reset.

---

## 6. Node FOTA through Canopy

Canopy updates the **nodes** over the tree: it broadcasts the image through the root, repairs what each
node missed, tells the complete nodes to install (deepest first), and checks which firmware each node
runs afterwards (census). The **root is not updated** by this: re-flash it as in section 4.2.

### 6.1 Prepare the image

Build the new node image as in section 3.4 from the new SDK package. Nodes report their firmware id as
`<SDK version>-<build>`, and FOTA decides "updated" by comparing it with the image's id, so the image must
come from a different SDK release than the one the nodes run. Two images with the same id cannot be told
apart.

The id is `<major>.<minor>.<revision>[-<description>]-<build>` and comes from the SDK package
(`system/build_ver.h`), not from the application: a rebuild from the same package with only
`wifi_user_config.h` changed (for example `NRC_WIFI_FAST_CONNECT`) has the same id. A node that gets such an
image does no clean boot (its `fw_ver` is equal), and the census cannot tell that it was updated; roll such a
change out by cable (section 4.3), or build it from a package with a new build id.

Keep the network parameters (section 3.2) the same as the running tree, or the updated nodes will not
find the root again. Keep `NRC_WIFI_FAST_CONNECT` (section 3.3) as the running tree has it: a node
whose new image has it off joins again after every later power loss.

The first boot of the new image is a clean boot: the node erases its fast connect record and most of
its NVS, then joins with a scan. Its later reboots restore by fast connect again (when it is on).

### 6.2 Upload it

**Control -> Node FOTA**, the firmware files at the bottom: **Upload** (button or drag and drop). Check
that the row shows the firmware id you expect and that the image **fits** the Canopy FOTA.

### 6.3 Run the update

1. **Control -> Node FOTA**.
2. Image: the one you uploaded.
3. Targets: every node, label groups, or nodes found by label / MAC. The picker shows the count and the
   split per hop. Monitor-only nodes (no Canopy module) are left out.
4. Leave slots (Relay), passes and the advanced options at their defaults.
5. **Preview** shows the plan, the time estimate and the commands. **Start**, then confirm.
6. Follow the steps: targets, prepare, broadcast, repair, apply, restore, census. The progress bar,
   the per-hop table and the job log update as it runs.
   - **Skip step** ends the current step and goes on; **Abort** stops the job (both ask first).
   - After the first install command (APPLY) has gone out, an abort no longer stops the nodes that
     accepted it: they install on their own timer.
7. Nodes reboot into the new image spread over about 10 minutes (the default apply spread) and rejoin.

While a FOTA job runs it owns the link: settings, sends and the node poll wait until it ends. The job
reads the root's node table itself every 30 s, so the tree map and the node statuses stay current. Do not
power-cycle
the root or the Pi during a job; a Canopy restart forgets the running job.

The duration depends on the tree's size and depth and on the options: check the estimate in
**Preview** (or in **Settings -> Planner**) before you start, and plan a maintenance window that covers it.

### 6.4 Verify the versions

- At the end the job shows the **census**: how many targets run the new firmware id, which run
  something else, which did not answer. Nodes the reboot watch already saw on the new image count
  without being asked again; the others are asked up to three rounds, 10 s apart, since some are still
  rejoining after their reboot. Use **-> targets** to put the ones that did not update back into
  the picker and run the job again for them.
- Per node: the node panel and the Nodes view show the firmware id (`fw`) from the node poll. Allow one
  poll interval (`node_poll_s`, 300 s) after the node rebooted.
- EPD BASE boards built with `CONFIG_EPAPER = y` also show `FW <id>` on their e-paper.

### 6.5 Updating a tree from v1.3.7-rc1.c72

A tree whose root and nodes run the v1.3.7-rc1.c72 images needs the steps below on top of sections 4.2
and 6.1-6.4.

What changed: the c72 images took a missing `fast_connect` setting in NVS as "on", so a c72 tree used
fast connect although nobody turned it on (the c72 Canopy sent `AT+WFASTCONN` only when an operator
applied its **Fast connect** setting). The images of this SDK take a missing setting as "off"; the node
image of this SDK turns fast connect on with its define (section 3.3, the default). Without the steps below
the updated root (and nodes built with the define at 0) lose fast connect, and every reboot or power loss
makes the nodes join again.

1. **Canopy first.** Install the Canopy package of this SDK on the Raspberry Pi (section 5.3). It turns
   the root's fast connect on at every start of the root AP (section 5.6, **Fast connect** `1`).
2. **The root, by cable.** A c72 root takes a new image only by a cable re-flash (section 4.2). The c72
   root has no `fast_connect` key in NVS unless someone set it (Canopy's Settings, or `wsio-console`
   run without `-n`), so the updated root normally comes up with fast connect off and without its
   SoftAP. Canopy starts the
   SoftAP (auto-start, about 20 s after the root came up, or **Start**) and turns fast connect on before
   that start; afterwards `AT+WFASTCONN?` answers `+WFASTCONN:1,...`. Every node joins the root again at
   that start. A host other than Canopy sends `AT+WFASTCONN=1` before its `AT+WSOFTAP`.
3. **A node image with the define.** Build the node image of this SDK with
   `#define NRC_WIFI_FAST_CONNECT 1` in `wifi_user_config.h` (section 3.3), as the sample has it by
   default; do not set it to 0. The c72 nodes had fast connect on without it; an image of this SDK
   without it (or with 0) has fast connect off. The NVS key is no substitute: the new image's first boot
   erases it.
4. **The nodes, by node FOTA** (sections 6.1-6.4), after the root. The first boot of the new image is a
   clean boot: the node erases its NVS (except its role, board number, counters and roam tuning) and
   its fast connect record, then joins with a scan. A clean sent from Canopy (**Reboot · tree memory
   dropped**, section 4.4) erases NVS the same way, so only the define keeps a node's fast connect on.

What to expect: the update itself is a full join of the whole tree, once when the root's SoftAP starts
on the new image and again as each node boots its new image. Plan the maintenance window for the time a
large tree takes to join (several minutes, section 5.6), not for a fast connect restore. Fast connect
restores again from the first reboot or power loss after a node joined on its new image, provided the
root's SoftAP was started with fast connect on (step 2: Canopy of this SDK does that at the start; a root
turned on later needs one more SoftAP start) and the node image has the define (step 3).

---

## 7. Operation and troubleshooting

### 7.1 Node status

| Status | Meaning |
|---|---|
| online | The root's table lists the node and the root heard from it within 3 x Canopy's report period (`[canopy] period`, default 300 s: 15 min). |
| stale | The root has not heard from the node for that long, or its table no longer lists the node (switched off and aged out, or not back yet after a root restart). |
| disconnected | Not heard for 6 x that period (30 min). |
| unseen | A labelled or whitelisted MAC that never appeared. |

Every table row the root returns (`AT+WSIOTREE?`, read every `tree_poll_s`) carries the row's age: the
time since the root last heard the node (any frame of it: a report, an answer to the node poll, FOTA
traffic). Canopy counts from that moment, not from the time it read the row. The node panel shows it as
**heard by the root**, and `GET /api/state` gives it per node as `root_age_s` (with `root_row_ts`, the time
of the read).

Why these limits: with the SDK defaults a node reports on an attach, a change and a request, and sends
one heartbeat report after `heartbeat_s` (600 s) without any; Canopy's node poll asks every node every
`node_poll_s` (300 s), and each answer refreshes the row. A live node is therefore heard at least every
300 s (600 s with the node poll off). 15 minutes is 1.5 x the heartbeat: a live node is never stale, and
a node that went quiet shows stale 15 minutes after its last word, even though the root keeps its row
for up to 30 min (2 x the 900 s BSS max idle expiry, at least 2.1 x `heartbeat_s`) or until the node's
association ends.

**Events** records a **Quiet** event when an online node goes stale and **Back** when it is online again.
After a root restart (reset, power, ROOT_UP) the tree map starts empty and each node comes back as its
report reaches the restarted root; this does not raise a Quiet event per node.

The KPI strip on the Tree map shows the counts. **Settings -> Alerts** can raise an event, a browser
notification, a webhook or an e-mail, for example when online nodes drop below a number or the root goes
down.

### 7.2 Common problems

| Symptom | Check / fix |
|---|---|
| WebUI does not open | `sudo systemctl status nrc-canopy`; port 8090 reachable from your PC; `[server] bind` is `0.0.0.0`. |
| ATCMD · SPI card "unavailable here" | `wsio-console` not installed or not found (section 5.2); no `/dev/spidev*` (section 5.1). |
| Interface does not connect, "wsio-console exited" | Another program holds the SPI link (stop it); `dtoverlay=newracom` still active; root not flashed with the ATCMD HSPI image or not booted in XIP (jumper 1-2). Details: `sudo journalctl -u nrc-canopy -f`. |
| Connected but no nodes | ROOT block **stopped**: press Start. Root and node parameters differ (SSID, security, passphrase, country, channel, bandwidth: section 3.2). Nodes not powered or out of range. |
| Nodes appear slowly after a power-up | Expected without fast connect: every node joins again, and nodes spread their joins (up to about half a minute each, longer in a crowd). Node details are polled only 300 s after the root comes up. Judge a recovery by the node count on the Tree map, not by ping. For a fast recovery keep fast connect on (sections 3.3 and 5.6). |
| Only hop-1 nodes, no relays in a large site | Nodes built with `NRC_WIFI_RELAY_SSID` defined join the root only. Leave it undefined in `wifi_user_config.h` (section 3.3), rebuild and update. |
| Node shown grey / "monitor-only", controls disabled | The node runs an older image without the Canopy module. Update or re-flash it with an image built from this SDK. |
| Node shows "Canopy ?" | The root lists it but Canopy has no node info yet; wait one node poll interval. |
| Root reset (power, watchdog) | With fast connect on (section 5.6) the root restores the SoftAP from its record in about 2 s and the nodes stay associated. With it off (the default), or without a record, auto-start starts the SoftAP after 20 s (Events shows "root SoftAP auto-started") and the nodes join again. If auto-start reports no settings, fill in Settings -> Network. |
| `AT+WFASTCONN?` answers `+WFASTCONN:0,...` after a root update | Expected until the first start of the root AP: the firmware keeps fast connect off until its host turns it on. Canopy turns it on at the next **Start** / **Restart** when **Settings -> Network**, Fast connect, is `1` (section 5.6); a running SoftAP is covered from that start on. |
| A node of an older SDK does not join, or does not stay | A node that runs a v1.3 image with Smart Connection does not work in a tree of this SDK (section 1). Update it by cable (section 4.3). |
| Nodes join again after every power loss although they were restored before | Their image was built without `#define NRC_WIFI_FAST_CONNECT 1` (section 3.3; the sample's default is 1, the image had it at 0 or removed); a fast connect turned on by the NVS key is erased by an update or a clean. Rebuild with the define and update. |
| No updates after a root-only reset (the AT link stopped answering) | Canopy restarts its link by itself: when three AT commands in a row get no reply, or the root does not answer `AT` 8 s after its boot message. The Log view shows "the root's AT link stalled ... restarting the link", Events a link down / up. If the link still does not come back within a minute, `sudo systemctl restart nrc-canopy`. |
| Root AP does not come back after an operator Stop | Intended: a Stop is remembered. Press Start. |
| A node refuses a control | Another control to it is still pending; try again after a few seconds. |
| A move (drag) is refused, or "unknown parent" | Refused: the target is the node itself or below it, too deep (hop_max), without a path to the root, or the node is pinned to another parent (unpin it first); or the control did not come from the root the node knows (a node takes a control from its tree's root only: a second root or another device in the network is refused, and so is any control while the node does not know its root yet, about one beacon period after a boot; the node logs "refused, not from the root" or "the root not known yet"). Unknown parent: only from a node built without the directed probe (every nrc7394 build with the AID-path Smart Connection has it). A node with it takes a move to a relay it did not hear in its last scan, probes that relay on its next scan cycle and, with no answer (out of range, or another network), drops the move (a once dropped, a pin lifted; the node's pin shows the refusal); move it to a relay it can hear. A taken move shows in the map within a few scan cycles; if the roam fails the node returns to its previous parent. |
| A pinned node sits under another parent | Its pinned parent was lost (power, link, its own path) or its link was weak; the node keeps the tree's rules until it hears that parent with a path and a good enough signal again, then goes back. Unpin it to let it choose freely. |
| The node panel says the pin was "refused by the node's path rules" | The node took the move on its previous scan but its loop / depth rules refuse that parent now: it does not move. Pick another parent, or unpin. |
| **Send**: the **Broadcast** button is greyed out | Expected with an ATCMD root. The ATCMD root has no tree-wide command for the Send card's actions (ping, reboot, clean, MCS, light), so they go to each node one by one (**Unicast**, each node's answer shown). To reach every node, pick **All** and keep **Unicast**: the result lists every node. The button's tooltip says the same. |
| FOTA: some nodes did not update | Run the job again with **-> targets** (only those nodes). A node that stays unreachable needs a cable re-flash (section 4.3). |
| The build stops with a one-line message | A line of the application's `.config` or the make command line asks for what the library sets or does not have: see the table in section 3.4. |
| Changed password / channel, old boards rejoin the old network | Clear the saved state (section 4.4). (A changed SSID or security is noticed by a sample_wsio_tree node: it drops the old record at boot.) |

### 7.3 Where to look

- Canopy service log: `sudo journalctl -u nrc-canopy -f`.
- Canopy **Events · log -> Log**: the root's console stream (**Save log** for a file to attach to a
  report); one raw AT line can be sent to the root. With the root's debug UART on a USB serial of the Pi,
  set it as the connection's **Log port** (Settings -> Interface, or `[interface] log_port` in
  `/etc/nrc-canopy.conf`): its lines join the stream and the console's **Debug UART** sends CLI lines to it.
- Canopy **Events**: joins, leaves, reboots, root up / down, FOTA results.
- A node's own console: its USB-UART at 115200 baud. Its log shows the node's joins, parent changes and
  reports; `wsio cfg` shows the node's run-time settings.

---

## Appendix: AT commands Canopy uses

Canopy talks to the root with these commands (through `wsio-console` on HSPI). The full list with every
field is in `docs/atcmd_wsio.md` of the SDK source and in the AT command user guide.

| Command | Response | Used for |
|---|---|---|
| `AT+WCOUNTRY="<cc>"` | `OK` | Root AP start: country |
| `AT+WSIO=1` | `OK` | Root AP start: the next SoftAP is a WSIO tree root |
| `AT+WSOFTAP=<MHz>@<bw>,"<ssid>"[,"<security>","<password>"]` | `+WSIOEVENT:"ROOT_UP","<mac>",<restored>,1`, then `OK` | Root AP start; `AT+WSOFTAP=0` stops the SoftAP |
| `AT+WSIO?` | `+WSIO:<on>,<role>,<ap up>,<sta up>,<restored>,<stations>` | Root state (is the SoftAP up) |
| `AT+WSIORXMODE=1` | `OK` | Received frames in hex (set at every link up) |
| `AT+WSIOTREE?` | `+WSIOTREE:"<sta mac>",<hop>,"<parent>",<age ms>,<rssi>,<children>` per node, `OK` | The root's node table (every `tree_poll_s`) |
| `AT+WSIOTREE="<mac>"` | `OK`, then `+WSIONODE:"<mac>",<hop>,"<parent>",<rssi>,<children>,<uptime s>,<free heap>,<tx mcs>,"<path>",<ext>,<boots>,<rst>,"<fw>",<fota state>,<fota pct>,<fota session>,<fota result>,<fota reason>,<ctrl op>,<ctrl result>,<caps>,<pin>,"<pin bssid>"` (the fields from `<fota state>` on: the Canopy module's) | Node info (poll, ping, census). `<caps>` bit 2: the node takes a move; `<pin>` bit 0: pinned to `<pin bssid>` |
| `AT+CANOPYNCTRL="<mac>",<op>[,<arg>]` | `OK`, then `+WSIONODE:...` with `<ctrl op>` the op | Send: `<op>` 1 reboot, 2 clean, 3 MCS |
| `AT+CANOPYPARENT="<mac>","<parent bssid>",<mode>` | `OK`, then `+WSIONODE:...` with `<ctrl op>` 4, `<ctrl result>` 0 taken (a parent not heard: taken, probed first), 1 refused, 2 unknown parent (a node without the directed probe only) | Tree map drag: move a node; `<mode>` 0 once, 1 pin, 2 unpin |
| `AT+WSIOPING="<mac>"[,<count>]` | `+WSIOPING:"<mac>",<seq>,<rtt ms>` per reply, then `+WSIOEVENT:"PING_DONE",...` | Diagnose -> ping |
| `AT+WSIOSEND="<mac>",<len>,"<hex>"` | `OK` | The sample application's frames (light on / off) |
| `AT+WSIOCFG?`, `AT+WSIOCFG=?`, `AT+WSIOCFG="<key>",<value>` | `+WSIOCFG:...` | Settings: the tree's run-time settings |
| `AT+WSIOSENDP`, `AT+WSIOPROTO`, `AT+WSIOTXRES`, `AT+WSIOBCMC`, `AT+WBCMCMCS`, `AT+WBCMCBUF` | | Node FOTA (set and restored by the job) |
| `AT+WFASTCONN?` | `+WFASTCONN:<enabled>,<restored>` | Root AP start (before `AT+WSOFTAP`) and Settings -> Network, Fast connect: is fast connect on (`0` until a host turned it on), did this boot restore the SoftAP |
| `AT+WFASTCONN=<n>` | `OK` | Root AP start, only when the root differs from Canopy's setting; Settings -> Network, Fast connect: `0` off (records erased), `1` on (from the next SoftAP start), `2` erase the records; saved in NVS |
| `AT+WDEAUTH=<mac>` | `OK` | Root AP Stop with "deauth all" |
| `ATZ` | | Root AP Restart with "module reset" |

Events Canopy follows: `+WSIOEVENT:"ROOT_UP"` / `"ROOT_FAIL"`, `+WEVENT:"STA_CONNECT"` /
`"STA_DISCONNECT"` (hop-1 stations), `+WSIORXD` (frames from the nodes), and the root's boot line (a
root reset, which triggers the auto-start check).

Not sent by Canopy, available on the root: `AT+WGRPREKEY=<s>` sets the SoftAP's group key (GTK) rekey
period in seconds (60 or more; 0: the default, 86400), `AT+WGRPREKEY?` reads it
(`+WGRPREKEY:<s>`). The setting is not saved: send it again after every root start.
