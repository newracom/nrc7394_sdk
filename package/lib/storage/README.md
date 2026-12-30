# Storage layout and backup copies

The user data regions are kept on two copies (A and B). Every write goes to
both; reads use one. A damaged copy is served from the other and rebuilt.
Status: `nrc_storage_status()` (`nrc_storage.h`), console `lfs status`.

`hal_sf_write()` and `hal_sf_erase()` on a user data region also go to both
copies: damage written with them is on both and cannot be recovered (USER_FS
goes back to an older state unnoticed). To damage one copy only, as a test
does, use `hal_sf_write_raw()`/`hal_sf_erase_raw()` (`system_sflash_.h`) or
J-Link.

## Backup set

`nrc_storage_backup_regions` (`nrc_storage.h`) selects the regions kept on
two copies; default USER_FS and USER_NVS. An app defines it to choose:

```c
#include "nrc_storage.h"
const uint8_t nrc_storage_backup_regions = 1u << NRC_STORAGE_USER_FS;   /* NVS on one copy */
```

- A region without a backup is written once (no doubled write time), and a
  damaged copy of it cannot be recovered: `nrc_storage_status()` reports
  `NRC_STORAGE_BACKUP_NONE`. USER_FS: a volume that does not mount is
  formatted (every file lost, `NRC_STORAGE_REFORMATTED_CORRUPT`), and a
  damaged newest root goes back to an older state unnoticed (no copy to
  compare with). USER_NVS: a damaged key is dropped (a warning in the log).
- The map does not change: its B area stays reserved and the image limit
  stays 1,760 KB.
- Changing the set by FOTA keeps the data. A region given a backup has its
  B built from A in the background from the first boot; a region whose backup is dropped is read
  from the copy that served it (copied onto A once, if that was B). An
  older firmware of this layout rebuilds every B at its first boot.

## Default maps

4 MB:

| Range               | Size    | Use                                   |
|---------------------|---------|---------------------------------------|
| 0x010000 - 0x1C8000 | 1760 KB | FW image (max)                        |
| 0x1C8000 - 0x1CC000 | 16 KB   | CRED B (reserved)                     |
| 0x1CC000 - 0x1DC000 | 64 KB   | SYS_NVS B (reserved)                  |
| 0x1DC000 - 0x1F5000 | 100 KB  | USER_FS B                             |
| 0x1F5000 - 0x3AD000 | 1760 KB | FOTA image (max)                      |
| 0x3AD000 - 0x3BE000 | 68 KB   | reserve                               |
| 0x3BE000 - 0x3C2000 | 16 KB   | USER_NVS B                            |
| 0x3C2000 - 0x3C3000 | 4 KB    | SYSCONFIG B (reserved)                |
| 0x3C3000 - 0x3C4000 | 4 KB    | RF_CAL B (reserved)                   |
| 0x3C4000 - 0x3C8000 | 16 KB   | CRED A (reserved)                     |
| 0x3C8000 - 0x3D8000 | 64 KB   | SYS_NVS A (reserved)                  |
| 0x3D8000 - 0x3D9000 | 4 KB    | state 1 (layout and status record)    |
| 0x3D9000 - 0x3DA000 | 4 KB    | state 2                               |
| 0x3DA000 - 0x3F3000 | 100 KB  | USER_FS A (USER_DATA, LittleFS)       |
| 0x3F3000 - 0x3F7000 | 16 KB   | CORE_DUMP                             |
| 0x3F7000 - 0x3FB000 | 16 KB   | USER_NVS A (USER_CONFIG_1)            |

"Reserved" slots have fixed addresses and are not written by this SDK.

With a custom flash map each region keeps its size and is placed from the
end of its slot by the same rule (`storage_layout.c`). The layout needs a
flash of 4 MB or more and a USER_DATA of exactly 100 KB. Any other map (every
2 MB map and profile) runs as before, without a layout or an image limit:
LittleFS on the whole USER_DATA, USER_NVS on USER_CONFIG_1.

## Rules

- The last 180 KB of the FW slot and of the FOTA slot are not image space:
  the build fails above the image limit
  (`FW_IMAGE_MAX`), FOTA refuses a larger image before erasing anything, and
  writes into these tails are refused.
- Reserve is taken only from its NVS-side end, growing toward the image; the
  image never grows into it. Every allocation from reserve is recorded in the
  layout record (state log record 0xE1); a firmware that finds a region
  record it does not know keeps the record, keeps its own regions and never
  writes into that range.
- State log records of type 0xE0-0xEF are kept across sector switches by
  every firmware, also when it does not know the type.
- A valid A always wins. First boot of this layout, or both state sectors
  lost (an older firmware's FOTA erases the whole FOTA slot, tail included):
  A is taken as valid and every B is rebuilt from it in the background from
  that boot (until then the data is on A only). A power cut leaves B marked
  stale and the next boot goes on.
- Before that, the tails are checked for data of others. Any byte not 0xFF
  is data of others unless it is part of the image recorded in FW_INFO (FW
  tail) or FOTA_INFO (FOTA tail), or this layer's own: USER_FS B when its
  block 0 or 1 holds a LittleFS volume; USER_NVS B and the state sectors
  when a state sector starts with the layout magic; a state sector with data
  in its first 32 B only (a header cut by a power cut). Data of others found:
  nothing is written, the boot runs as with a map without the layout (no B,
  no tail refusal, LittleFS on the whole USER_DATA, USER_NVS on
  USER_CONFIG_1), one warning names the first such address and
  `nrc_storage_status()` reports `NRC_STORAGE_BACKUP_OFF_FOREIGN_DATA`. The
  check runs at every boot without a layout record and is not stored: once
  the app frees the tails, the next boot makes the layout. The image limit
  stays 1,760 KB.
- B is a backup and never newer than A: when B is found behind A at boot
  (A was written without it, e.g. by an older firmware after a downgrade),
  all of B is rebuilt from A; nothing is taken from B.
- USER_NVS pages that differ where both page headers are valid (e.g. an NVS
  image written onto A only by a flash tool): the page is taken from B when
  only A holds items whose CRC fails, else all of B is rebuilt from A (the
  copy nvs_flash reads). Checked at boot before nvs_flash opens and by the
  background compare.
- Status `mismatch` > 0: the last background compare found that many
  sectors where the copies differ and neither copy can be verified (USER_FS
  data blocks of files without a CRC, or a sector whose repair write
  failed); they are left as is.
- Flash is erased in 4 KB sectors only.

## Upgrade notes

- USER_FS A (0x3DA000) and USER_NVS A (0x3F7000) do not move: files and NVS
  keys of an older firmware are kept, and every B is built from them at the
  first boot in the background (7394 EVK, full 100 KB volume: in sync about
  5 s after the app starts, once; the boot itself does not wait for it). The
  build runs at the lowest priority above idle: an app task that writes flash
  without a pause holds it back until it stops.
- Boot time: about 60 ms more per cold boot (7394 EVK: the LittleFS root
  check 20 ms, the storage layer start 40 ms). A deep-sleep wake skips both
  checks.
- Write cost: every write is done on both copies, so the flash erase and
  program work doubles (7394 EVK, a deep-sleep wake that appends 32 B to a
  file and sets one NVS key: +32 ms, +1.6 % charge per wake). A region
  left out of the backup set is written once.
- A full USER_FS costs more: LittleFS still erases and programs a block
  before it returns `LFS_ERR_NOSPC` (-28), and the copy does it twice (same
  wake: +235 ms, +31 % charge). After `LFS_ERR_NOSPC`, free space before
  writing again; do not retry the write on every wake.
- After a downgrade and back: a file the older firmware rewrote with the
  same size keeps a file CRC that no longer holds; the first boot drops it
  (one warning with the count) and the file is read unchecked until written.
- NVS pages are written in the format every firmware reads (page version
  0xfd): after a downgrade and back no key is lost (7394 EVK, 200 keys, the
  released v1.3.3 binary and v1.3 before this change). Pages an older
  firmware wrote, renumbered or freed on A are taken as newer: B is rebuilt
  from A at the next boot.
- An image over 1,760 KB is refused by the build, by every FOTA path and by
  the J-Link flashing script (`nrc7394_jflash.py`). FirmwareUploader does
  not check it.
- An app of an older firmware that wrote its own data into the tails
  (raw `nrc_sf_erase`/`nrc_sf_write`) keeps it: that device runs without the
  backup (see Rules) until the data is gone. Cost of the check: a scan of
  both tails (360 KB) as memory at each boot without a layout record,
  stopped at the first byte of data of others.
- USER_NVS status (`nrc_storage_status()`) reports the copies only; whether
  nvs_flash opened the partition is the return code of `nvs_flash_init()`.
