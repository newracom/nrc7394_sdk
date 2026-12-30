# README.md

# NRC7394 J-Link Materials

## 1. Overview

This package contains J-Link and Ozone-related materials for NRC7394 development and debugging.

The package includes:

* J-Link device support files
* A J-Link flash script (no boot configuration needed)
* Ozone project configuration

These materials are intended for firmware development, debugging, and flash programming.

Since v1.1.0 a J-Link session needs no `boot_config.json`:

| Former boot config item | Now |
|---|---|
| `jlink_enable` | Build the app with `CONFIG_JTAG=y`: the firmware turns GPIO10/11 into SWDIO/SWCLK after its boot-time flash reads (GPIO12/13 stay with the app) |
| `wdt_disable` | The firmware keeps its watchdog off while a debugger is attached (DHCSR C_DEBUGEN), or while the global `jtag_keep_awake` is non-zero; `jtag_keep_awake` also makes it refuse deep sleep |
| `crc_check_skip` | A build with `CONFIG_JTAG=y` writes `<app>_fw_info.bin` (size and CRC32 of `<app>.bin`); the J-Link flash writes it to FW_INFO, so the boot loader's CRC check passes |

The firmware no longer reads these legacy boot configuration fields. Do not write a separate `boot_config.json`.
An older bootloader treats erased bytes after the 8-byte FW_INFO record as no legacy configuration and performs its normal CRC check. However, if old JSON data remains there, it may still honor `crc_check_skip` and bypass verification. The J-Link tools below flash the app and FW_INFO, not the bootloader; update the bootloader as part of migration before relying on this behavior.

On EEPROM boards, `nrc_config_init()` first copies sysconfig and RF calibration into retention RAM and releases the EEPROM I2C bus. Only then does the `CONFIG_JTAG=y` path mux the SWD pins.

---

## 2. Package Structure

```text
J-Link_Materials/
├─ Readme.md
├─ VERSION.md
├─ nrc7394_ozone_select.py
│
├─ jlink/
│  ├─ FlashNRCXXXX.elf
│  ├─ JLinkDevices.xml
│  └─ nrc7394_jflash.py
│
├─ ozone/
│  └─ project_example.jdebug
```

---

## 3. J-Link Device Support Files

Location:

```text
jlink/
```

Files:

* `FlashNRCXXXX.elf`
* `JLinkDevices.xml`

These files are required for:

* Device recognition in J-Link tools
* External flash programming support

The flash loader sets the flash controller's mode itself, so a board whose
firmware has written the flash (the controller then refuses bus writes, and a
reset keeps that) needs no preparation before a J-Link write. It also takes
GDMA channel 0 over from a running firmware (the ATCMD application keeps its
UART RX there).

### Installation

Copy the files into the SEGGER J-Link installation directory, replacing older
copies.

Example:

```text
C:\Program Files\SEGGER\JLink\
```

J-Link reads the installation directory's `JLinkDevices.xml` after the one in
the user's SEGGER folder (`%APPDATA%\SEGGER\JLinkDevices`), so a device entry
there wins: an older `FlashNRCXXXX.elf` left in the installation directory is
the loader used. Loaders before v1.2.0 stop part way through a write on a board
running the ATCMD application ("Timeout while programming sector, core does not
stop"), and the reset after such an abort can damage the boot loader.

---

## 4. Build for J-Link

```bash
make APP_NAME=<app> CONFIG_JTAG=y ALIAS=
```

Run from the repository root in WSL, with the build target selected as `nrc7394.standalone` (`make select target=nrc7394.standalone` if needed). `ALIAS=` prevents an inherited alias such as `lib` from changing the build. The output folder then holds, next to `<app>.elf`:

* `<app>.bin`: the program, written to flash offset 0x10000 (CPU XIP address 0x11010000)
* `<app>_fw_info.bin`: produced only with `CONFIG_JTAG=y`; contains FW_INFO {u32 size, u32 crc32} of that `.bin`

A board that keeps its system config and RF calibration in an EEPROM needs `eeprom` in the alias, in the source tree and in the SDK release package alike; the files are then named `..._eeprom.bin` and `..._eeprom_fw_info.bin`:

```bash
make APP_NAME=<app> CONFIG_JTAG=y ALIAS=eeprom
```

The SWD pins come up after the firmware's boot-time flash reads, so the board must run a `CONFIG_JTAG=y` image once (flashed over the UART) before J-Link can connect. An image built without it uses GPIO10/11 as plain GPIO and J-Link cannot connect.

Write that first image over the UART with FirmwareUploader (`tools/FirmwareUploader` in the SDK package; see UG-7394-004 chapter 3).

### SWD wiring

Connect the probe signals to the target board signals as follows. Use the actual connector/pad pinout for your board and J-Link adapter; connector pin numbers vary, and this repository does not include a board schematic that identifies the physical pads.

| J-Link signal | NRC7394 target |
|---|---|
| VTref | Target I/O supply reference (the board's I/O voltage, 3.3 V or 1.8 V) |
| GND | Board GND |
| SWDIO | SoC GPIO10 |
| SWCLK | SoC GPIO11 |
| nRESET / RESET | Leave unconnected. J-Link pulses nRESET by itself when a connect fails (this cannot be turned off), which can leave the chip hung until a power cycle; every reset here is SYSRESETREQ |

Power the target board from its normal supply. VTref is a voltage-reference input for J-Link, not a way to power the board; do not connect the probe's 5 V supply to the target. Confirm the board's I/O voltage before wiring, share ground, and keep SWD leads short. This setup uses SWD; TDI, TDO, and SWO are not required.

Only SWD is supported: 4-pin JTAG is not, because its other pins are shared with UART1 (the ATCMD host UART). The application must leave GPIO10/11 alone in a `CONFIG_JTAG=y` build; the ATCMD application refuses them in its AT GPIO commands.

On the default EEPROM configuration, I2C SCL/SDA use GPIO20/GPIO14, not the SWD GPIO10/GPIO11. Firmware reads and caches the EEPROM configuration and releases the I2C bus before enabling the SWD mux. Board-specific pin overrides or wiring can differ, so check the board schematic before connecting.

### Checking the SWD connection

```text
JLink.exe -device Cortex-M3 -if SWD -speed 4000 -autoconnect 1
J-Link> halt
J-Link> regs
J-Link> go
J-Link> exit
```

A working connection prints `VTref=` with the board's I/O voltage, `Found SW-DP with ID 0x2BA01477`, `Cortex-M3 identified.` and a PC. Otherwise:

* `VTref=0.000V`: VTref is not on the board's I/O supply, or the board is off.
* `Could not connect to the target device` with a valid VTref: the board runs an image without `CONFIG_JTAG=y`, has not finished its boot-time storage reads yet, is in deep sleep, or SWDIO/SWCLK are swapped.

On an EEPROM board, the console shows `[CONFIG] storage released.` right before the firmware turns GPIO10/11 into SWD.

### FW_INFO address

Before writing FW_INFO, the flash script reads the 4 KB memory-map slot at flash offset 0xF000-0xFFFF through the CPU XIP window at 0x1100F000-0x1100FFFF. The slot has an `nrct` signature, CRC, length, and map payload; the FW_INFO address is the payload's `FW_INFO` field at flash offset 0xF014. A valid slot's CRC and length are checked before using that address. Ozone applies the same checks through the XIP window. If the slot is absent or invalid, both use the flash-size default (4 MB: 0x3FE000, 2 MB: 0xF5000). Flash writes use physical flash offsets; read-back verification uses the CPU XIP address, `0x11000000 + flash offset`. A valid map with an invalid FW_INFO address is treated as an error rather than risking a write to an unsafe location.

---

## 5. Flash with J-Link (no Ozone)

Location:

```text
jlink/nrc7394_jflash.py
```

```bash
python nrc7394_jflash.py <app>.bin [--flash 4M|2M] [--jlink <path to JLink.exe>] [--remote <server>] [--reset-type 0|1|2]
```

The BIN argument is the only application path to change when switching apps. The script computes FW_INFO from that BIN, reads the flash memory map, writes the app and FW_INFO, verifies both in a separate J-Link session, then resets and runs. A failed independent verification stops before the script's final reset/run and is reported as an error. It needs Python 3 and J-Link Commander (`JLink.exe`, `JLinkExe` on Linux). `--flash` only matters when the board has no valid memory map. Reset type 0 is the default; type 2 uses the physical nRESET line and requires it to be wired.

An image over the image limit is refused before anything is written: 1,760 KB on the 4 MB map, less the extra firmware areas the image declares (record `NRCEXTFW`, `lib/storage/README.md`).

From the repository root, for example, flash the package-built `sample_scan` image with:

```powershell
python .\tool\J-Link_Materials\jlink\nrc7394_jflash.py `
  .\out\nrc7394\standalone_xip\library\release\out\nrc7394\standalone_xip\sample_scan\nrc7394_standalone_xip_sample_scan_4M.bin
```

Replace only the final `.bin` path when selecting a different app or build.

### Board test status (non-EEPROM NRC7394)

* SWD connection was confirmed: VTref 3.3 V, SW-DP ID `0x2BA01477`, Cortex-M3 CPUID `0x412FC231`.
* The 4 KB slot at `0xF000` had no valid memory map, so the script selected the 4 MB default FW_INFO address `0x3FE000`.
* The corrected script wrote and independently verified the `sample_scan` app and FW_INFO through the XIP window at `0x11010000` and `0x113FE000`. Programming uses flash offsets; read-back must use `0x11000000 + flash offset`. The earlier mismatch came from verifying at flash offsets as if they were CPU addresses.
* After reset/run, J-Link halt and register inspection succeeded. PC `0x17F4A` mapped to `xPortPendSVHandler` in the `sample_scan` ELF, confirming the application was running and debug access worked.
* `hello_world` also built with `CONFIG_JTAG=y`; its `nrc_jtag_requested` symbol and FW_INFO size/CRC were checked. The corrected flash script reported `flashed, verified, running`.
* The SDK release package was built at `out/nrc7394/standalone_xip/library/release`. `sample_scan` was then built from that package with `CONFIG_JTAG=y`; its 8-byte FW_INFO matched the BIN (size `0x12C110`, CRC32 `0xAFB54460`). The package-built BIN was flashed and independently verified at the default 4 MB FW_INFO address `0x3FE000`; the script reported `flashed, verified, running`.
* EEPROM board (SCL GPIO20, SDA GPIO14, WP GPIO25, 1.8 V I/O), `sample_scan` built with `ALIAS=eeprom` from the source tree and from the SDK release package: first write over the UART, `[CONFIG] storage released.` before SWD, `nrc7394_jflash.py` write, debugger reset, stop at `user_init`, Step, and a 25 s run without a watchdog reset. Ozone on the same board (package build): Download & Reset stops at `user_init`, a source breakpoint, Step Over and Continue, with the console showing `[CONFIG] storage released.` and the scan running; attach followed by a reset at the break symbol also stops at `user_init`.
* Ozone download (TargetDownload) was verified on the SDK source build and the SDK release package build: write, stop at `user_init`, source breakpoint, Step Over, and a 30 s halt without a watchdog reset. Ozone attach to the running `sample_scan` image, ELF source-symbol loading, and stopping at `user_init()` after `Reset & Run` were verified.
* Flash loader v1.2.0 on the NRC7394 EVK: `nrc7394_jflash.py` while the ATCMD application (`CONFIG_JTAG=y`) ran, GDMA channel 0 active and FLMOD `0x18A`, two different images in turn: 6/6 written and verified, the boot loader region (`0x0`-`0xF000`) unchanged, AT commands answered after a power cycle.

### UART console (Tera Term)

UART logs are separate from J-Link SWD. NRC7394's default console is UART0 at 115200 baud (`CONSOLE_UART_CH` and `CONSOLE_UART_BAUDRATE` in `hal/nrc7394/hal_uart.h`). In Tera Term, select the board's USB-to-UART serial port and use:

| Setting | Value |
|---|---|
| Speed | 115200 |
| Data | 8 bit |
| Parity | None |
| Stop | 1 bit |
| Flow control | None |

COM numbers are assigned by Windows and can change. To list serial devices and their IDs in PowerShell:

```powershell
Get-PnpDevice -Class Ports |
  Where-Object { $_.FriendlyName -match '\(COM\d+\)' } |
  Format-Table Status, FriendlyName, InstanceId -AutoSize
```

Identify the port by its device/instance ID rather than relying on COM numbers.

Keep Tera Term connected to the console port while collecting logs. Closing that serial connection does not disconnect J-Link SWD; reopen the correct port to resume UART capture. Do not open the same COM port in two terminal applications at once.

### Reproducible local-USB test

The following steps were run for NRC7394 with the probe attached to the same PC. No `--remote` option or Remote Server is needed for this setup.

1. In WSL, from the repository root, clean only the generated ucode and selected app outputs if switching branches or recovering from stale dependency files, then build:

   ```bash
   make -f make/Makefile.nrc7394.ucode ALIAS=pscb clean
   make -f make/Makefile.nrc7394.standalone APP_NAME=hello_world CONFIG_JTAG=y ALIAS= clean
   make APP_NAME=hello_world CONFIG_JTAG=y ALIAS=
   ```

   Confirm the compile flags contain `-DINCLUDE_JTAG` and the output exists at:
   `out/nrc7394/standalone_xip/hello_world/nrc7394_standalone_xip_hello_world_4M.bin`.
   The build also creates the 8-byte `_fw_info.bin`.

2. In PowerShell, from the repository root, flash, verify, reset, and run. Substitute the installed `JLink.exe` path if necessary:

   ```powershell
   python .\tool\J-Link_Materials\jlink\nrc7394_jflash.py `
     .\out\nrc7394\standalone_xip\hello_world\nrc7394_standalone_xip_hello_world_4M.bin `
     --jlink 'D:\Program Files\SEGGER\JLink_V938a\JLink.exe'
   ```

   Expected output includes `FW_INFO 0x3FE000` when no valid map is present and ends with `flashed, verified, running`. For a local USB probe, do not add `--remote`.

3. To inspect the running target, connect with J-Link Commander and halt/read registers. Read flash through the XIP window, not the physical flash offsets:

   ```text
   JLink.exe -device NRCXXXX -if SWD -speed 4000 -autoconnect 1
   halt
   regs
   mem8 0x11010000 16
   mem8 0x113FE000 8
   ```

   `0x11010000` is the CPU-visible XIP address for flash offset `0x10000`; `0x113FE000` is the XIP address for the 4 MB default FW_INFO offset `0x3FE000`. A J-Link read-back at `0x10000` is not a valid CPU-memory verification address on this target.

4. To switch back to the known `sample_scan` image, run the same flash command with:
   `.\out\nrc7394\standalone_xip\sample_scan\nrc7394_standalone_xip_sample_scan_4M.bin`.

### Remote J-Link and automated flashing

For remote use, connect the J-Link and target board to a host computer and start the SEGGER command-line server there:

```text
JLinkRemoteServerCL.exe -USB <J-Link serial number>
```

Keep the server running. On the client computer, pass the server host's IP address or hostname (not the probe's IP) to the flash script:

```bash
python nrc7394_jflash.py <app>.bin --remote 192.168.1.50
```

The script sends J-Link Commander `IP <server>` before reading or writing target memory. The Remote Server listens on port 19020 by default. Restrict access to trusted hosts on a private LAN or VPN; do not expose the server directly to the public internet. The script's exit status reports failure, and it verifies the application and FW_INFO before resetting and running the target. Run only one flashing job at a time per probe.

Keep the default reset (`--reset-type 0`, SYSRESETREQ). A target that does not answer at all needs a power cycle; a pin reset does not recover it.

When using SEGGER tunnel mode instead of a LAN connection, Ozone accepts `tunnel:<probe>[:<password>[:<server>]]` in the Host Interface dialog; J-Link Commander accepts the same connection string with its `IP` command and it can be supplied to `--remote`. Treat tunnel passwords as secrets and avoid committing them or including them in CI logs.

---

## 6. Ozone Project File

Location:

```text
ozone/
```

File:

* `project_example.jdebug`

This file provides an example Ozone debug project configuration for NRC7394. Ozone's project-script parser requires literal file paths here, so use the selector to update all related paths and the default FW_INFO address from one BIN path:

```powershell
python .\tool\J-Link_Materials\nrc7394_ozone_select.py `
  .\out\nrc7394\standalone_xip\sample_scan\nrc7394_standalone_xip_sample_scan_4M.bin
```

For an application built from the SDK release package, pass its BIN instead, for example:

```powershell
python .\tool\J-Link_Materials\nrc7394_ozone_select.py `
  .\out\nrc7394\standalone_xip\library\release\out\nrc7394\standalone_xip\sample_scan\nrc7394_standalone_xip_sample_scan_4M.bin
```

The selector requires the matching `.elf` and `_fw_info.bin`, verifies that the 8-byte FW_INFO record matches the BIN, then updates the ELF path, application path, FW_INFO path, and fallback address in `ozone/project_example.jdebug`. It supports 2 MB and 4 MB build names. A valid flash memory map still overrides the fallback. Run the selector before opening or reloading the project. `XipBaseAddr` is the NRC7394 XIP base and does not change between application builds. `TargetDownload()` writes the `.bin` to flash offset `0x10000` and `_fw_info.bin` to the FW_INFO address (section 4).

To select a probe, use the `Host Interface` field in Ozone's `Debug Settings` dialog. Select USB for a local probe, or configure the Remote Server host address for a remote probe. The project does not pin a USB serial number.

### Attach to a running app and set breakpoints

Use the matching ELF built from the same source/configuration as the image on the board; the ELF supplies source and symbol information. The example project initially points to `sample_scan`/`4M`. Run the selector above with the chosen BIN before opening the project if using a different build.

To attach without reflashing the current application:

1. Connect the local J-Link probe to the board over SWD and leave the board powered. UART/Tera Term may remain open on its separate COM port.
2. In Ozone, open `project_example.jdebug` and select `Debug > Start Debug Session > Attach to Running Program` ([SEGGER's documented menu path](https://kb.segger.com/Arduino_Uno_R4_Minima#Indirect_debugging_of_the_Arduino_sketch)). Do not choose a download or reset command for this attach-only flow.
3. In the `Debug Settings` dialog, confirm `Target Device` is `NRCXXXX`, `Target Interface` is `SWD: 4 MHz`, and `Host Interface` is `USB` for a local probe. After connection, Ozone may halt the core; this is expected when attaching for inspection. Warning (138) about FreeRTOS-awareness being disabled is non-fatal; it only disables FreeRTOS-aware views.
4. Open the source file from the matching build and click the gutter beside an executable source line (or use Ozone's breakpoint toggle command). Confirm the breakpoint marker appears.
5. `Attach to Running Program` connects to the current execution; it does not restart the application. The project sets Ozone's break-at symbol to `user_init`, so a debugger reset (Download & Reset, or Reset with `Break at Symbol`) stops at `user_init()`. To stop at another startup function, set the breakpoint first, then use `Debug > Reset & Run`. This reruns startup and lets the breakpoint catch the next call. Use Pause/Halt to inspect the target without disconnecting; `Debug > Stop` ends the debug session.
6. When the breakpoint hits, inspect the source line, call stack, registers, and variables. Use the Debug menu's step commands to step over/into/out of code, and resume again to continue.

For this standalone build, `user_app_main()` calls `nrc_wifi_init()` before `user_init()`. Messages such as `nrc_event_mgr_init` and `handler add` therefore appear before the application breakpoint and are normal initialization progress. After `user_init()` calls `run_sample_scan()`, its first loop retries `wifi_init()` once per second until it succeeds; the next loop scans every 10 seconds. Repeated retry or scan logs are expected from this sample.

To start a new debug run from Ozone instead, use the project's download/start-debug flow. `TargetDownload()` writes the application `.bin` to flash offset `0x10000` and `_fw_info.bin` to the validated FW_INFO address; `File.Open()` loads the ELF for symbols. Verify that the explicit project paths and FW_INFO fallback address match the generated files before starting. Ozone project scripts are a simplified C: declare local variables at the top of a function, use `while` instead of `for`, and `i = i + 1` instead of `i++`; a path that starts with `//` (for example `//wsl.localhost/...`) is read as a comment, so use `$(ProjectDir)`-relative paths or a drive letter.

---

## 7. Notes

* These materials are intended for development and debugging purposes
* `CONFIG_JTAG=y` is for debug builds: leave it out of production firmware (GPIO10/11 stay SWD pins)
* While a debugger is attached the watchdog stays off until the next reset. The application's watchdog (20 s) keeps counting while the CPU is halted, so the example Ozone project stops it on every halt and before the download, and nrc7394_jflash.py before its write; the firmware also stops it about 2 s after it runs with a debugger attached
* A board in deep sleep does not answer J-Link; wake it (or power-cycle it) before connecting. To debug an application that sleeps, stop at `user_init` and set `jtag_keep_awake` to 1 (Ozone: Watched Data window; J-Link Commander: `w4 <address> 1`, the address from `arm-none-eabi-nm <app>.elf`). Its deep-sleep requests then fail with `jtag_keep_awake set. can't deep sleep` and the watchdog stays off. The variable is cleared on every boot, so set it again after each reset
* ATCMD application: after a J-Link halt or a debugger reset, the AT commands on UART1 get no answer (the console still works) until the board is power-cycled
