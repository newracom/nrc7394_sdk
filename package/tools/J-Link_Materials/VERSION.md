
# Version Information

## Current Version

- Version: 1.2.0
- Date: 2026-12-15
- Target: NRC7394

---

## Components

### J-Link Device Support
- FlashNRCXXXX.elf
- JLinkDevices.xml
- nrc7394_jflash.py

### Ozone Project
- project_example.jdebug

---

## Revision History

### v1.2.0 (2026-12-15)

- FlashNRCXXXX.elf: a new flash loader (device name, JLinkDevices.xml and the scripts unchanged)
  - It sets the flash controller mode itself. A firmware that wrote the flash leaves FLMOD.BUSEEn = 1 and quad read mode, and a reset keeps them; the previous loader then skipped erases and wrote a corrupt image, the boot loader included
  - It takes GDMA channel 0 over from a running firmware. The ATCMD application keeps its UART RX on that channel; the previous loader then stopped with "Timeout while programming sector, core does not stop", and the reset after that abort could damage the boot loader
  - A failed write leaves the flash controller refusing bus writes, so a reset after it cannot write the flash
  - It stops the watchdog and releases the flash from deep power-down before a write
  - 16 KB per program call instead of 256 B
  - Verified on the NRC7394 EVK with nrc7394_jflash.py while the ATCMD application ran (GDMA channel 0 active), from FLMOD = 0x18A, two different images in turn: 6/6 written and verified, boot loader unchanged, AT commands answered after a power cycle
- Readme.md: replace older copies in the J-Link installation directory; SWD only (no 4-pin JTAG, its pins are shared with UART1); GPIO10/11 left to SWD, ATCMD refuses them in CONFIG_JTAG builds; AT commands after a halt or a debugger reset need a power cycle
- UG-7394-031 Ver 1.2: the same items

### v1.1.0 (2026-11-18)

- No boot_config.json needed: CONFIG_JTAG=y keeps the SWD pins available, the firmware keeps its watchdog off while a debugger is attached, and a CONFIG_JTAG=y build writes <app>_fw_info.bin
- Added jlink/nrc7394_jflash.py: .bin and FW_INFO over J-Link (memory map address, else the flash-size default)
- Read and validate the 4 KB memory-map slot before choosing the FW_INFO write address
- Read flash data through the NRC7394 XIP window and verify app/FW_INFO in a fresh J-Link session before reset/run
- Board test results are recorded in Readme.md
- nrc7394_jflash.py supports remote flashing through SEGGER J-Link Remote Server via --remote
- project_example.jdebug: TargetDownload writes the .bin and FW_INFO (Ozone script rules: declarations on top, no for/++)
- project_example.jdebug and nrc7394_jflash.py stop the watchdog before a flash write; the project also on every halt
- nrc7394_ozone_select.py finds the project next to itself (SDK source tree and release package)
- Firmware: a debugger-attached boot stops the watchdog left running by a debugger reset
- Firmware: deep sleep is refused while jtag_keep_awake is set, as on the NRC5294
- nRESET is left unconnected and every reset is SYSRESETREQ, as on the NRC5294
- EEPROM boards: build with ALIAS=eeprom; the SDK release package's EEPROM build compiles again (system_eeprom_bus_release declared in its system_eeprom.h); verified on an EEPROM board
- nrc7394_ozone_select.py accepts _eeprom image names
- project_example.jdebug breaks at user_init on a debugger reset
- Readme and UG: checking the SWD connection; first UART write on a board without DTR/RTS wiring (--no-reset)
- Removed the obsolete boot configuration tool and files

### v1.0.2 (2026-11-03)

- nrc7394_boot_config.exe v1.0.2: no functional change
- Rebuilt on Python 3.15.2 without OpenSSL, bzip2, xz, zstd and libmpdec
- Updated THIRD_PARTY_NOTICES.txt for the components the EXE bundles

### v1.0.0 (2026-05-07)

- Initial release
- Added J-Link device support files
- Added Ozone example project
- Added JSON-based boot configuration tool