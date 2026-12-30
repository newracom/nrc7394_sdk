#!/usr/bin/env python3
"""Flash an NRC7394 app over J-Link without boot_config.json.

Writes the app's .bin to 0x10000 and FW_INFO {u32 size, u32 crc32(.bin)} where
the boot loader looks for it: the address in the flash's memory map (slot 'nrct'
at 0xF000, FW_INFO at 0xF014), else the default for the flash size. The boot
loader's CRC check then passes, so crc_check_skip is not needed. Verifies both
in a fresh J-Link session, then resets and runs.

  python nrc7394_jflash.py <app>.bin [--flash 4M|2M] [--jlink <JLink.exe>]
                                     [--device NRCXXXX] [--speed 4000]
                                     [--remote <server>] [--reset-type 0|1|2]

Needs JLinkDevices.xml and FlashNRCXXXX.elf installed (Readme.md, section 3).
"""
import argparse
import glob
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

FW_ADDR = 0x10000
MAP_SLOT_ADDR = 0xF000
MAP_SLOT_SIZE = 0x1000
XIP_BASE_ADDR = 0x11000000
# The application's watchdog keeps counting while the CPU is halted.
WDT_OFF = ["w4 0x40003C00 0x1ACCE551", "w4 0x40003008 0"]
MAP_SLOT_SIGNATURE = b"nrct"
MAP_SLOT_HEADER_SIZE = 12
MAP_SLOT_MAX_LEN = MAP_SLOT_SIZE - MAP_SLOT_HEADER_SIZE
MAP_FW_INFO_OFFSET = 8
MAP_STRUCT_SIZE = 14 * 4
FLASH_MAX_SIZE = 0x1000000
FW_INFO_DEFAULT = {"4M": 0x3FE000, "2M": 0xF5000}


def default_jlink():
    if os.name != "nt":
        return "JLinkExe"
    found = shutil.which("JLink.exe")
    if found:
        return found
    base = os.path.join(os.environ.get("ProgramFiles", r"C:\Program Files"), "SEGGER")
    plain = os.path.join(base, "JLink", "JLink.exe")
    if os.path.isfile(plain):
        return plain
    versioned = sorted(glob.glob(os.path.join(base, "JLink_V*", "JLink.exe")))
    return versioned[-1] if versioned else plain


def commander(args, lines):
    with tempfile.NamedTemporaryFile("w", suffix=".jlink", delete=False) as f:
        commands = ([f"IP {args.remote}"] if args.remote else [])
        commands += [f"RSetType {args.reset_type}"] + lines + ["exit"]
        f.write("\n".join(commands) + "\n")
        path = f.name
    try:
        r = subprocess.run([args.jlink, "-device", args.device, "-if", "SWD", "-speed", str(args.speed),
                            "-autoconnect", "0" if args.remote else "1",
                            "-NoGui", "1", "-ExitOnError", "1", "-CommandFile", path],
                           capture_output=True, text=True, errors="replace")
    finally:
        os.unlink(path)
    return r.returncode, r.stdout + r.stderr


# A halt that lands while the firmware waits for a flash program to finish
# makes the first read of that halt return zeros; the next read is right.
READ_ATTEMPTS = 3


def read_memory_map(args):
    paths = []
    for _ in range(2):
        with tempfile.NamedTemporaryFile("wb", suffix=".bin", delete=False) as f:
            paths.append(f.name)
    try:
        map_xip_addr = XIP_BASE_ADDR + MAP_SLOT_ADDR
        saves = [f'savebin "{p}" 0x{map_xip_addr:X} 0x{MAP_SLOT_SIZE:X}' for p in paths]
        for _ in range(READ_ATTEMPTS):
            rc, out = commander(args, ["halt", *saves])
            if rc or "ERROR" in out:
                sys.exit(f"J-Link: could not read the 4 KB memory map at flash offset 0x{MAP_SLOT_ADDR:X}"
                         f" (XIP 0x{map_xip_addr:X})\n{out}")
            reads = []
            for p in paths:
                with open(p, "rb") as f:
                    reads.append(f.read())
            if any(len(d) != MAP_SLOT_SIZE for d in reads):
                sys.exit(f"J-Link: expected a {MAP_SLOT_SIZE}-byte memory map, read "
                         f"{'/'.join(str(len(d)) for d in reads)} bytes\n{out}")
            if reads[0] == reads[1]:
                return reads[1]
        sys.exit(f"J-Link: the memory map at flash offset 0x{MAP_SLOT_ADDR:X} read differently "
                 f"{READ_ATTEMPTS} times in a row")
    finally:
        for p in paths:
            os.unlink(p)


def parse_memory_map(data):
    if len(data) != MAP_SLOT_SIZE:
        raise ValueError(f"memory map must be exactly {MAP_SLOT_SIZE} bytes")
    if data[:4] != MAP_SLOT_SIGNATURE:
        return None

    expected_crc, length = struct.unpack_from("<II", data, 4)
    if length < MAP_STRUCT_SIZE or length > MAP_SLOT_MAX_LEN or length % 4:
        return None
    if zlib.crc32(data[8:12 + length]) & 0xFFFFFFFF != expected_crc:
        return None

    fw_info, = struct.unpack_from("<I", data, MAP_SLOT_HEADER_SIZE + MAP_FW_INFO_OFFSET)
    if fw_info in (0, 0xFFFFFFFF) or fw_info % 4:
        raise ValueError(f"valid memory map has invalid FW_INFO address 0x{fw_info:X}")
    return fw_info


# Image limit of lib/storage/storage_layout.c: the slot less its tail, on 4 MB
# maps whose USER_DATA is 100 KB (map fields: 10 FOTA, 12 USER_DATA, 13 FOTA_INFO)
STORAGE_USER_FS = 0x19000
STORAGE_SYS_NVS = 64 * 1024  # STORAGE_SYS_NVS_KB (lib/storage/storage_layout.h)
STORAGE_TAIL = 0x4000 + STORAGE_SYS_NVS + STORAGE_USER_FS  # CRED, SYS_NVS, USER_FS
STORAGE_FLASH_MIN = 0x400000
DEFAULT_MAP_4M = (0, 0x10000, 0x3FE000, 0x3F3000, 0x3F7000, 0x3F8000, 0x3F9000, 0x3FA000,
                  0x3FC000, 0x3FD000, 0x1F5000, 0x3FB000, 0x3DA000, 0x3FF000)


def map_fields(data):
    """The 14 fields of a valid memory map slot, else None"""
    if len(data) != MAP_SLOT_SIZE or data[:4] != MAP_SLOT_SIGNATURE:
        return None
    expected_crc, length = struct.unpack_from("<II", data, 4)
    if length < MAP_STRUCT_SIZE or length > MAP_SLOT_MAX_LEN or length % 4:
        return None
    if zlib.crc32(data[8:12 + length]) & 0xFFFFFFFF != expected_crc:
        return None
    return struct.unpack_from("<14I", data, MAP_SLOT_HEADER_SIZE)


def image_limit(fields, flash_size):
    """The largest image the map allows, or None when it holds no storage layout"""
    fw, fota, ud = FW_ADDR, fields[10], fields[12]
    others = [f for i, f in enumerate(fields) if i >= 2 and f not in (0, 0xFFFFFFFF)]

    def next_above(a):
        return min([f for f in others if f > a] + [flash_size])

    if flash_size < STORAGE_FLASH_MIN or fota in (0, 0xFFFFFFFF) or ud in (0, 0xFFFFFFFF) or fota <= fw:
        return None
    if next_above(ud) - ud != STORAGE_USER_FS:
        return None
    slot = min(next_above(fw) - fw, next_above(fota) - fota) & ~0xFFF
    return slot - STORAGE_TAIL if slot > STORAGE_TAIL + 0x10000 else None


# Extra firmware areas the app declares (lib/storage/storage_layout.h,
# ext_fw_area_t): the image limit is less the larger one
EXT_FW_AREA_MAGIC = b"NRCEXTFW"
EXT_FW_AREA_VERSION = 1


def ext_fw_area(img):
    """Bytes the image's extra firmware areas take from the image limit (0: none)"""
    i = img.find(EXT_FW_AREA_MAGIC)
    if i < 0:
        return 0
    if i % 4 or i + 24 > len(img):
        raise ValueError("extra firmware area record is cut or unaligned")
    version, fw, fota, _ = struct.unpack_from("<4I", img, i + 8)
    if version != EXT_FW_AREA_VERSION or (fw | fota) % 0x1000:
        raise ValueError(f"extra firmware area record is invalid (version {version}, sizes {fw}/{fota})")
    return max(fw, fota)


def device_image_limit(data, flash):
    """From the flash's memory map, else the 4 MB default map (2 MB: none)"""
    fields = map_fields(data)
    if fields is not None:
        fota_info = fields[13]
        size = fota_info + 0x1000 if fota_info not in (0, 0xFFFFFFFF) else int(flash[:-1]) << 20
        return image_limit(fields, size)
    return image_limit(DEFAULT_MAP_4M, 0x400000) if flash == "4M" else None


def verification_commands(app_path, info_path, fw_info):
    return [
        f"verifybin \"{app_path}\" 0x{XIP_BASE_ADDR + FW_ADDR:X}",
        f"verifybin \"{info_path}\" 0x{XIP_BASE_ADDR + fw_info:X}",
    ]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("bin")
    ap.add_argument("--flash", choices=sorted(FW_INFO_DEFAULT), default="4M",
                    help="flash size, for the FW_INFO default when the memory map has none")
    ap.add_argument("--jlink", default=default_jlink())
    ap.add_argument("--device", default="NRCXXXX")
    ap.add_argument("--speed", type=int, default=4000)
    ap.add_argument("--remote", help="J-Link Remote Server address or Commander connection string")
    ap.add_argument("--reset-type", type=int, choices=(0, 1, 2), default=0,
                    help="J-Link reset strategy (default 0: SYSRESETREQ); 2 needs nRESET, which stays unconnected on NRC7394 boards")
    args = ap.parse_args()
    if args.remote is not None and (
        not args.remote or args.remote != args.remote.strip() or any(c.isspace() for c in args.remote)
    ):
        ap.error("--remote must be a non-empty, single-line J-Link connection string")

    img = open(args.bin, "rb").read()
    info = struct.pack("<II", len(img), zlib.crc32(img) & 0xFFFFFFFF)
    print(f"{args.bin}: size 0x{len(img):X}, crc32 0x{zlib.crc32(img) & 0xFFFFFFFF:08X}")

    try:
        ext = ext_fw_area(img)
        map_data = read_memory_map(args)
        map_fw_info = parse_memory_map(map_data)
    except ValueError as e:
        sys.exit(f"J-Link: {e}")
    limit = device_image_limit(map_data, args.flash)
    if ext:
        print(f"extra firmware areas: {ext} bytes off the image limit")
    if limit is not None:
        limit -= ext
    if limit is not None and len(img) > limit:
        sys.exit(f"J-Link: image of {len(img)} bytes is over the image limit of {limit} bytes "
                 f"(the slot less its storage tail and the image's extra firmware areas); nothing was written")
    if map_fw_info is not None:
        fw_info = map_fw_info
        print(f"FW_INFO 0x{fw_info:X} (the flash's memory map)")
    else:
        fw_info = FW_INFO_DEFAULT[args.flash]
        print(f"FW_INFO 0x{fw_info:X} (no valid 4 KB memory map: the {args.flash} default)")

    flash_size = int(args.flash[:-1]) * 1024 * 1024
    if FW_ADDR + len(img) > fw_info or fw_info + len(info) > FLASH_MAX_SIZE:
        sys.exit(f"J-Link: FW_INFO address 0x{fw_info:X} overlaps or exceeds the supported flash range")
    if map_fw_info is None and fw_info + len(info) > flash_size:
        sys.exit(f"J-Link: FW_INFO address 0x{fw_info:X} is outside the selected {args.flash} flash")

    with tempfile.NamedTemporaryFile("wb", suffix=".bin", delete=False) as f:
        f.write(info)
        info_path = f.name
    try:
        rc, out = commander(args, ["halt", *WDT_OFF,
                                   f"loadbin \"{args.bin}\" 0x{FW_ADDR:X}",
                                   f"loadbin \"{info_path}\" 0x{fw_info:X}"])
        if rc or "ERROR" in out or "failed" in out.lower():
            sys.exit(f"J-Link: flash failed\n{out}")
        flash_out = out

        for _ in range(2):
            rc, out = commander(args, ["halt", *verification_commands(args.bin, info_path, fw_info)])
            if not (rc or "Verify failed" in out or "ERROR" in out):
                break
        else:
            sys.exit(f"J-Link: independent flash verification failed"
                     f"\nFlash command output:\n{flash_out}\nRead-back output:\n{out}")

        rc, out = commander(args, ["r", "g"])
    finally:
        os.unlink(info_path)
    if rc or "ERROR" in out:
        sys.exit(f"J-Link: reset/run failed\n{out}")
    print("flashed, verified, running")


if __name__ == "__main__":
    main()
