"""Verify the F7 KS03 update against the pinned BLE Full image and its flash layout."""

import argparse
import hashlib
import struct
import tarfile
import zlib
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
FLASH_BASE = 0x08000000
# STM32WB5xxG (1 MiB), CubeWB 1.20.0 Release_Notes.html.
FULL_ADDRESS = 0x080CE000
FULL_BINARY = REPO / "lib/stm32wb_copro/firmware/stm32wb5x_BLE_Stack_full_fw.bin"


def require(condition, message):
    if not condition:
        raise ValueError(message)


def verify(directory):
    fields = dict(
        line.split(": ", 1)
        for line in (directory / "update.fuf").read_text().splitlines()
        if ": " in line and not line.startswith("#")
    )
    require(fields["Target"] == "7", "Expected an F7 update")
    require(fields["Version"] == "2", "Unexpected update manifest version")
    address = int.from_bytes(bytes.fromhex(fields["Radio address"]), "little")
    require(address == FULL_ADDRESS, "Radio load address differs from ST release notes")
    version = bytes.fromhex(fields["Radio version"])
    require(version == bytes.fromhex("01 14 00 00 02 01"), "Expected BLE Full 1.20.0")
    files = {"Loader": "updater.bin", "Firmware": "firmware.dfu",
             "Radio": "radio.bin", "Resources": "resources.ths", "Splashscreen": "splash.bin"}
    blobs = {}
    for key, name in files.items():
        require(fields[key] == name, f"Unexpected {key} filename")
        blobs[key] = (directory / name).read_bytes()
        require(blobs[key], f"{name} is empty")
    require(blobs["Radio"] == FULL_BINARY.read_bytes(), "Radio differs from pinned binary")
    require(len(blobs["Loader"]) <= 128 * 1024, "Updater exceeds FBT compatibility threshold")
    for key in ("Loader", "Radio"):
        crc = int.from_bytes(bytes.fromhex(fields[f"{key} CRC"]), "little")
        require(crc == zlib.crc32(blobs[key]), f"{key} CRC mismatch")

    dfu = blobs["Firmware"]
    prefix_fmt = "<5sBIB"
    target_fmt = "<6sBI255sII"
    sig, rev, size, count = struct.unpack_from(prefix_fmt, dfu)
    require((sig, rev, size, count) == (b"DfuSe", 1, len(dfu) - 16, 1),
            "Unexpected DFU prefix or file length")
    offset = struct.calcsize(prefix_fmt)
    name, _, _, _, target_size, elements = struct.unpack_from(target_fmt, dfu, offset)
    require(name == b"Target" and elements == 1, "Expected one CPU1 DFU element")
    offset += struct.calcsize(target_fmt)
    start, length = struct.unpack_from("<II", dfu, offset)
    require(start == FLASH_BASE and 0 < length <= address - start, "CPU1 flash overlap")
    require(length + 8 == target_size and offset + target_size == size,
            "Invalid DFU element length")
    require(struct.unpack_from("<I", dfu, len(dfu) - 4)[0] == (~zlib.crc32(dfu[:-4]) & 0xFFFFFFFF),
            "DFU CRC mismatch")
    require(b"KS03 Remote\0" in dfu and b"ks03_remote\0" in dfu, "Missing KS03 application")
    archive = directory.parent / f"flipper-z-{directory.name}.tgz"
    expected = {f"{directory.name}/{name}" for name in ("update.fuf", *files.values())}
    with tarfile.open(archive, "r:gz") as bundle:
        for entry in bundle:
            if entry.isdir() and entry.name == directory.name:
                continue
            require(entry.isfile() and entry.name in expected, f"Unexpected member {entry.name}")
            expected.remove(entry.name)
            source = directory.parent / entry.name
            require(entry.size == source.stat().st_size, f"Size mismatch for {entry.name}")
            require(bundle.extractfile(entry).read() == source.read_bytes(), f"Bad {entry.name}")
    require(not expected, f"Missing archive members {expected}")
    print(f"CPU1 0x{start:08X}..0x{start + length:08X} (end exclusive), {length} bytes")
    print(f"CPU2 BLE Full at 0x{address:08X}, {address - start - length} bytes between images")
    for name in ["update.fuf", *files.values()]:
        data = (directory / name).read_bytes()
        print(f"{hashlib.sha256(data).hexdigest()}  {len(data):>9}  {name}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    try:
        verify(args.directory)
    except (KeyError, ValueError, OSError, struct.error, tarfile.TarError) as error:
        parser.exit(1, f"Verification failed: {error}\n")
