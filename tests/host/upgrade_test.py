import csv
import hashlib
import importlib.util
from pathlib import Path
import struct
import tempfile
import unittest
import zlib
from contextlib import nullcontext
from unittest.mock import Mock

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("upgrade", ROOT / "tools/upgrade.py")
upgrade = importlib.util.module_from_spec(spec)
spec.loader.exec_module(upgrade)


class UpgradeTest(unittest.TestCase):
    def setUp(self):
        self.app = b"\xe9" + b"app" * 4096
        subtypes = {"nvs": 2, "ota": 0, "ota_0": 0x10, "ota_1": 0x11, "coredump": 3}
        entries = bytearray()
        with (ROOT / "firmware/partitions/gateway_4m.csv").open(encoding="utf8") as source:
            for label, kind, subtype, address, size in csv.reader(source, skipinitialspace=True):
                if label.startswith("#"):
                    continue
                entries.extend(struct.pack(
                    "<HBBII16sI", 0x50AA, int(kind == "data"),
                    int(subtype, 0) if subtype.startswith("0x") else subtypes[subtype],
                    int(address, 0), int(size, 0), label.encode(), 0,
                ))
        self.table = bytes(entries).ljust(0xC00, b"\xff")
        self.rom = Mock(CHIP_NAME="ESP32-C3")
        self.flash = Mock()
        self.esptool = Mock()
        self.esptool.detect_chip.return_value = nullcontext(self.rom)
        self.esptool.run_stub.return_value = self.flash
        self.esptool.read_flash.side_effect = [self.table, b"\xff" * 0x2000]

    def select_entry(self, seq, state=upgrade.OTA_IMG_VALID):
        crc = zlib.crc32(struct.pack("<I", seq), 0xFFFFFFFF)
        return struct.pack("<I20sII", seq, b"\xff" * 20, state, crc)

    def otadata(self, *entries):
        data = bytearray(b"\xff" * upgrade.OTA_DATA_SIZE)
        for index, entry in enumerate(entries):
            offset = index * upgrade.OTA_SECTOR_SIZE
            data[offset:offset + upgrade.OTA_ENTRY_SIZE] = entry
        return bytes(data)

    def package(self, directory, app, table):
        files = {"wifi4g_gateway.bin": app, "partition-table.bin": table}
        (directory / "SHA256SUMS").write_text(
            "".join(f"{hashlib.sha256(data).hexdigest()}  {name}\n" for name, data in files.items()),
            encoding="ascii",
        )
        for name, data in files.items():
            (directory / name).write_bytes(data)

    def test_checksums_and_slot_size(self):
        with tempfile.TemporaryDirectory() as directory:
            package = Path(directory)
            self.package(package, self.app, self.table)
            self.assertEqual((self.app, self.table), upgrade.load_package(package))
            (package / "wifi4g_gateway.bin").write_bytes(b"changed")
            with self.assertRaisesRegex(ValueError, "SHA-256"):
                upgrade.load_package(package)
            self.package(package, self.app.ljust(0x1A0001, b"\xff"), self.table)
            with self.assertRaisesRegex(ValueError, "exceeds"):
                upgrade.load_package(package)

    def test_claimed_layout_must_match_project(self):
        with tempfile.TemporaryDirectory() as directory:
            package = Path(directory)
            self.package(package, self.app, self.table.replace(b"smsfs", b"other"))
            with self.assertRaisesRegex(ValueError, "partition layout"):
                upgrade.load_package(package)

    def test_only_writes_the_application(self):
        upgrade.install(self.esptool, "COM8", self.app, self.table)
        self.esptool.read_flash.assert_any_call(self.flash, 0x8000, 0xC00)
        self.esptool.read_flash.assert_any_call(self.flash, 0xE000, 0x2000)
        self.esptool.write_flash.assert_called_once_with(self.flash, [(0x10000, self.app)])
        self.esptool.reset_chip.assert_called_once_with(self.flash)

    def test_active_ota0_selection_is_allowed(self):
        self.esptool.read_flash.side_effect = [self.table, self.otadata(self.select_entry(1))]
        upgrade.install(self.esptool, "COM8", self.app, self.table)
        self.esptool.write_flash.assert_called_once_with(self.flash, [(0x10000, self.app)])

    def test_active_ota0_after_rollover_is_allowed(self):
        self.esptool.read_flash.side_effect = [self.table, self.otadata(self.select_entry(3))]
        upgrade.install(self.esptool, "COM8", self.app, self.table)
        self.esptool.write_flash.assert_called_once_with(self.flash, [(0x10000, self.app)])

    def test_wrong_partition_table_stops_before_write(self):
        self.esptool.read_flash.side_effect = [self.table.replace(b"smsfs", b"other")]
        with self.assertRaisesRegex(ValueError, "partition table differs"):
            upgrade.install(self.esptool, "COM8", self.app, self.table)
        self.esptool.write_flash.assert_not_called()

    def test_nondefault_ota_selection_stops_before_write(self):
        self.esptool.read_flash.side_effect = [self.table, self.otadata(self.select_entry(2))]
        with self.assertRaisesRegex(ValueError, "ota_1"):
            upgrade.install(self.esptool, "COM8", self.app, self.table)
        self.esptool.write_flash.assert_not_called()

    def test_highest_sequence_selects_slot(self):
        self.esptool.read_flash.side_effect = [
            self.table,
            self.otadata(self.select_entry(1), self.select_entry(2)),
        ]
        with self.assertRaisesRegex(ValueError, "ota_1"):
            upgrade.install(self.esptool, "COM8", self.app, self.table)
        self.esptool.write_flash.assert_not_called()

    def test_invalid_otadata_crc_stops_before_write(self):
        entry = bytearray(self.select_entry(1))
        entry[28] ^= 0xFF
        self.esptool.read_flash.side_effect = [self.table, self.otadata(bytes(entry))]
        with self.assertRaisesRegex(ValueError, "invalid entry"):
            upgrade.install(self.esptool, "COM8", self.app, self.table)
        self.esptool.write_flash.assert_not_called()

    def test_nonvalid_otadata_state_stops_before_write(self):
        self.esptool.read_flash.side_effect = [
            self.table,
            self.otadata(self.select_entry(1, state=1)),
        ]
        with self.assertRaisesRegex(ValueError, "VALID state"):
            upgrade.install(self.esptool, "COM8", self.app, self.table)
        self.esptool.write_flash.assert_not_called()

    def test_garbage_otadata_stops_before_write(self):
        self.esptool.read_flash.side_effect = [self.table, bytes(upgrade.OTA_DATA_SIZE)]
        with self.assertRaisesRegex(ValueError, "invalid entry"):
            upgrade.install(self.esptool, "COM8", self.app, self.table)
        self.esptool.write_flash.assert_not_called()


if __name__ == "__main__":
    unittest.main()
