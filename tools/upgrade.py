"""Install the application from a YeeESP32C4G upgrade package over USB."""

import argparse
import hashlib
from pathlib import Path
import struct
import sys
import zlib


PARTITION_TABLE = 0x8000
OTA_DATA = 0xE000
OTA_DATA_SIZE = 0x2000
OTA_ENTRY_SIZE = 32
OTA_SECTOR_SIZE = 0x1000
OTA_SLOT_COUNT = 2
OTA_IMG_VALID = 0x2
APP_OFFSET = 0x10000
APP_SLOT_SIZE = 0x1A0000


def ota_select_entry(data):
    if len(data) != OTA_ENTRY_SIZE:
        raise ValueError("Unexpected OTA data entry size.")
    seq, _label, state, crc = struct.unpack("<I20sII", data)
    if data == b"\xff" * OTA_ENTRY_SIZE:
        return None
    expected = zlib.crc32(struct.pack("<I", seq), 0xFFFFFFFF)
    if seq == 0xFFFFFFFF or crc != expected:
        raise ValueError("OTA data partition contains an invalid entry.")
    return seq, state


def boot_slot(otadata):
    """Return the OTA slot selected by otadata, defaulting to ota_0 when blank."""
    entries = []
    for offset in (0, OTA_SECTOR_SIZE):
        entry = ota_select_entry(otadata[offset:offset + OTA_ENTRY_SIZE])
        if entry:
            entries.append(entry)
    if not entries:
        return 0
    seq, state = max(entries)
    if state != OTA_IMG_VALID:
        raise ValueError(f"OTA data partition is not in VALID state (state={state}).")
    return (seq - 1) % OTA_SLOT_COUNT


def load_package(package):
    checksums = {}
    for line in (package / "SHA256SUMS").read_text(encoding="ascii").splitlines():
        if line.strip():
            digest, name = line.split(maxsplit=1)
            checksums[name.lstrip("*")] = digest
    images = []
    for name in ("wifi4g_gateway.bin", "partition-table.bin"):
        image = (package / name).read_bytes()
        if hashlib.sha256(image).hexdigest() != checksums.get(name):
            raise ValueError(f"SHA-256 mismatch: {name}")
        images.append(image)
    app, table = images
    if not app or app[0] != 0xE9 or len(app) > APP_SLOT_SIZE:
        raise ValueError("Invalid application image or image exceeds the ota_0 slot.")
    if len(table) != 0xC00:
        raise ValueError("Unexpected partition table size.")
    entries = {}
    for magic, kind, subtype, start, size, label, _ in struct.iter_unpack("<HBBII16sI", table):
        if magic != 0x50AA:
            break
        entries[label.rstrip(b"\0")] = (kind, subtype, start, size)
    expected = {
        b"nvs": (1, 2, 0x9000, 0x5000),
        b"otadata": (1, 0, OTA_DATA, OTA_DATA_SIZE),
        b"ota_0": (0, 0x10, APP_OFFSET, APP_SLOT_SIZE),
        b"ota_1": (0, 0x11, 0x1B0000, APP_SLOT_SIZE),
        b"smsfs": (1, 0x83, 0x350000, 0xA0000),
        b"coredump": (1, 3, 0x3F0000, 0x10000),
    }
    if entries != expected:
        raise ValueError("Unsupported partition layout for this upgrade tool.")
    return app, table


def install(esptool, port, app, table):
    with esptool.detect_chip(port) as rom:
        if rom.CHIP_NAME != "ESP32-C3":
            raise ValueError(f"Expected ESP32-C3, found {rom.CHIP_NAME}.")
        flash = esptool.run_stub(rom)
        esptool.attach_flash(flash)
        try:
            if esptool.read_flash(flash, PARTITION_TABLE, len(table)) != table:
                raise ValueError("Device partition table differs from the upgrade package.")
            slot = boot_slot(esptool.read_flash(flash, OTA_DATA, OTA_DATA_SIZE))
            if slot:
                raise ValueError(
                    f"Device is configured to boot ota_{slot}; this package only updates ota_0."
                )
        except ValueError:
            esptool.reset_chip(flash)
            raise
        esptool.write_flash(flash, [(APP_OFFSET, app)])
        esptool.reset_chip(flash)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", help="USB serial port, for example COM8")
    parser.add_argument("--package", type=Path, default=Path(__file__).resolve().parent)
    parser.add_argument("--check", action="store_true", help="Validate the package without opening a serial port")
    args = parser.parse_args()
    if not args.check and not args.port:
        parser.error("--port is required for installation")
    try:
        app, table = load_package(args.package)
        if args.check:
            print(f"Upgrade package verified. Application size: {len(app)} bytes.")
            return 0
        import esptool
        install(esptool, args.port, app, table)
    except (OSError, ValueError, ImportError, RuntimeError) as error:
        print(f"Upgrade stopped: {error}", file=sys.stderr)
        return 1
    print("Upgrade complete. Only the ota_0 application slot was written.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
