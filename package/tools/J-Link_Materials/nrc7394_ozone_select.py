#!/usr/bin/env python3
"""Select a built NRC7394 BIN for the Ozone example project."""
import argparse
import os
import re
import struct
import tempfile
import zlib
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
PROJECT = Path(__file__).resolve().parent / "ozone" / "project_example.jdebug"
BUILD_NAME = re.compile(r"nrc7394_standalone_xip_.+_(2M|4M)(_eeprom)?")


def project_path(path: Path) -> str:
    relative = os.path.relpath(path, PROJECT.parent)
    return "$(ProjectDir)/" + Path(relative).as_posix()


def replace_one(text: str, pattern: str, replacement: str, label: str) -> str:
    matches = list(re.finditer(pattern, text, re.MULTILINE))
    if len(matches) != 1:
        raise ValueError(f"expected exactly one {label} in {PROJECT}, found {len(matches)}")
    match = matches[0]
    return text[:match.start()] + replacement + text[match.end():]


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bin", type=Path, help="NRC7394 application .bin from a 2M or 4M build")
    args = parser.parse_args()

    bin_path = args.bin.resolve()
    if bin_path.suffix.lower() != ".bin" or not bin_path.is_file():
        parser.error(f"application .bin not found: {bin_path}")
    try:
        bin_path.relative_to(ROOT)
    except ValueError:
        parser.error(f"application .bin must be inside the repository: {ROOT}")

    match = BUILD_NAME.fullmatch(bin_path.stem)
    if match is None:
        parser.error("filename must be nrc7394_standalone_xip_<app>_<2M|4M>[_eeprom].bin")

    elf_path = bin_path.with_suffix(".elf")
    info_path = bin_path.with_name(bin_path.stem + "_fw_info.bin")
    for path in (elf_path, info_path):
        if not path.is_file():
            parser.error(f"matching build artifact not found: {path}")

    image = bin_path.read_bytes()
    fw_info = info_path.read_bytes()
    actual = struct.unpack("<II", fw_info) if len(fw_info) == 8 else None
    expected = (len(image), zlib.crc32(image) & 0xFFFFFFFF)
    if actual != expected:
        parser.error(f"{info_path} does not match {bin_path}")

    text = PROJECT.read_text(encoding="utf-8")
    text = replace_one(
        text,
        r'^[ \t]*File\.Open[ \t]*\([^;\r\n]*\);[ \t]*$',
        f'  File.Open ("{project_path(elf_path)}");',
        "ELF path",
    )
    text = replace_one(
        text,
        r'^[ \t]*Target\.LoadMemory[ \t]*\([^;\r\n]*,[ \t]*0x10000[ \t]*\);[ \t]*$',
        f'  Target.LoadMemory ("{project_path(bin_path)}", 0x10000);',
        "application BIN path",
    )
    text = replace_one(
        text,
        r'^[ \t]*Target\.LoadMemory[ \t]*\([^;\r\n]*,[ \t]*FwInfo[ \t]*\);[ \t]*$',
        f'  Target.LoadMemory ("{project_path(info_path)}", FwInfo);',
        "FW_INFO path",
    )
    fallback = "0xF5000" if match.group(1) == "2M" else "0x3FE000"
    text = replace_one(
        text,
        r'^[ \t]*FwInfo[ \t]*=[ \t]*0x[0-9A-Fa-f]+[ \t]*;[ \t]*$',
        f"  FwInfo = {fallback};",
        "FW_INFO fallback",
    )

    temp_name = None
    try:
        with tempfile.NamedTemporaryFile(
            dir=PROJECT.parent, prefix=PROJECT.name + ".", suffix=".tmp", delete=False
        ) as temp_file:
            temp_name = temp_file.name
            temp_file.write(text.encode("utf-8"))
        os.replace(temp_name, PROJECT)
        temp_name = None
    finally:
        if temp_name is not None and os.path.exists(temp_name):
            os.unlink(temp_name)

    print(f"Ozone project selected: {elf_path}")
    print(f"FW_INFO fallback: {fallback}")


if __name__ == "__main__":
    main()
