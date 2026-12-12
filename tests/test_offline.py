#!/usr/bin/env python3
"""Exercise host tools without a guest, a real user disk, a network or a hypervisor.

The dynamic VDI fixture maps only logical MiB 512. It contains a test home
catalogue but intentionally no bootable system. All writes stay in a tempdir.
"""

import contextlib
import io
import struct
import subprocess
import sys
import tempfile
import unittest
import uuid
from pathlib import Path

TOOLS = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(TOOLS))
import vbox
import vbox_check
from verify_image import BANK_LENGTH, HOME, MIB, RECORD, SIZE, Disk, fnv32, home_catalogue


class OfflineDisk(unittest.TestCase):
    NAME = "笔记.txt"
    TEXT = "你好，霁明！\n雨过天晴".encode()
    DOC = "/home/sky/" + NAME
    PAYLOAD = HOME + 2 * BANK_LENGTH

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)
        self.path = self.folder / "fixture.vdi"
        self.ident = uuid.uuid4()
        h = bytearray(512)
        struct.pack_into("<4I", h, 64, 0xBEDA107F, 0x10001, 400, 1)
        struct.pack_into("<II", h, 340, MIB, 2 * MIB)
        struct.pack_into("<I", h, 360, 512)
        struct.pack_into("<Q4I", h, 368, SIZE, MIB, 0, SIZE // MIB, 1)
        h[392:408] = self.ident.bytes_le
        blocks = [0xFFFFFFFF] * (SIZE // MIB)
        blocks[HOME // MIB] = 0
        with self.path.open("xb") as f:
            f.write(h)
            f.seek(MIB)
            f.write(struct.pack("<1024I", *blocks))
            f.truncate(3 * MIB)
        self.write(self.PAYLOAD, self.TEXT)

    def write(self, offset, data, *, physical=False):
        pos = offset if physical else offset - HOME + 2 * MIB
        self.assertTrue(0 <= pos <= pos + len(data) <= 3 * MIB)
        with self.path.open("r+b") as f:
            f.seek(pos)
            f.write(data)

    def entry(self, name=DOC, at=PAYLOAD, size=None):
        return RECORD.pack(
            len(self.TEXT) if size is None else size, 0, at // 512, 0o100644, name.encode()
        )

    def commit(self, seq, records=None, corrupt=False):
        if records is None:
            records = self.entry()
        at = HOME + (seq & 1) * BANK_LENGTH
        check = fnv32(records) ^ int(corrupt)
        self.write(at + 512, records)
        self.write(at, struct.pack("<8sIII492x", b"JMHOME1", len(records) // 512, seq, check))

    def select(self):
        self.warnings = io.StringIO()
        with Disk(self.path) as d, contextlib.redirect_stderr(self.warnings):
            return home_catalogue(d)

    def export(self, name, out):
        return subprocess.run(
            [sys.executable, "-X", "utf8", TOOLS / "export_file.py", self.path, name, out],
            text=True,
            encoding="utf-8",
            capture_output=True,
        )

    def test_sparse_mapping_and_boundaries(self):
        # An even generation places its header at the very start of logical MiB 512.
        self.commit(2)
        with Disk(self.path) as d:
            self.assertEqual(d.uuid, self.ident)
            self.assertEqual(d.read(HOME - 8, 16), bytes(8) + b"JMHOME1\x00")
            self.assertEqual(d.read(SIZE - 5, 5), bytes(5))
            with self.assertRaises(ValueError):
                d.read(SIZE - 2, 3)
            with self.assertRaises(ValueError):
                d.read(-1, 1)

    def test_reject_duplicate_physical_mapping(self):
        self.write(MIB + 4, struct.pack("<I", 0), physical=True)
        with self.assertRaisesRegex(ValueError, "block map"):
            Disk(self.path)

    def test_reject_parent_link_and_differencing_disk(self):
        self.write(424, uuid.uuid4().bytes_le, physical=True)
        with self.assertRaisesRegex(ValueError, "parent-linked"):
            Disk(self.path)
        self.write(76, struct.pack("<I", 4), physical=True)
        with self.assertRaisesRegex(ValueError, "dynamic VDI"):
            Disk(self.path)

    def test_blank_and_latest_generation(self):
        self.assertEqual(self.select(), (0, {}))
        self.commit(5)
        self.commit(6)
        seq, files = self.select()
        self.assertEqual(seq, 6)
        self.assertEqual(files[self.DOC], (self.PAYLOAD, len(self.TEXT), 0o100644))
        with Disk(self.path) as d, self.assertRaisesRegex(ValueError, "blank home"):
            home_catalogue(d, pristine=True)

    def test_last_valid_then_no_valid_generation(self):
        self.commit(5)
        self.commit(6, corrupt=True)
        self.assertEqual(self.select()[0], 5)
        self.assertIn("invalid checksum", self.warnings.getvalue())
        self.commit(5, corrupt=True)
        with self.assertRaisesRegex(ValueError, "no readable home catalogue"):
            self.select()

    def test_checksummed_but_unusable_directory_does_not_hide_backup(self):
        self.commit(5)
        for name, records in {
            "duplicate": self.entry() * 2,
            "overlap": self.entry() + self.entry("/home/sky/X"),
            "system block": self.entry(at=8 * MIB),
            "reserved bank": self.entry(at=HOME),
            "beyond end": self.entry(at=SIZE),
            "unallocated empty file": self.entry(size=0),
            "bad component": self.entry("/home/sky/../x"),
            "outside home": self.entry("/tmp/abc"),
            "volatile path": self.entry("/home/sky/.cache/x"),
        }.items():
            with self.subTest(name):
                self.commit(6, records)
                self.assertEqual(self.select()[0], 5)
                self.assertIn("invalid catalogue", self.warnings.getvalue())

    def test_document_export_is_exact_and_read_only(self):
        self.commit(5)
        output = self.folder / "result.txt"
        before = vbox.digest(self.path)
        first = self.export(self.NAME, output)
        self.assertEqual(first.returncode, 0, first.stderr)
        self.assertEqual(output.read_bytes(), self.TEXT)
        self.assertIn("generation 5: 31 bytes", first.stdout)
        output.write_text("already present", encoding="utf-8")
        self.assertNotEqual(self.export(self.NAME, output).returncode, 0)
        self.assertEqual(output.read_bytes(), b"already present")
        self.assertEqual(vbox.digest(self.path), before)

    def test_export_blocks_paths_and_hidden_files(self):
        self.commit(5, self.entry("/home/sky/.dawn"))
        output = self.folder / "should-not-exist.txt"
        for name in (".dawn", "../file", "a/b", "a\\b", "not-present.txt"):
            with self.subTest(name):
                self.assertNotEqual(self.export(name, output).returncode, 0)
                self.assertFalse(output.exists())

    def test_used_machine_is_not_a_build_destination(self):
        dest = self.folder / "VirtualBox"
        dest.mkdir()
        (dest / vbox.VM).write_bytes(b"test machine")
        (dest / vbox.VDI).write_bytes(b"test vdi")
        (dest / vbox.SUMS).write_text(vbox.sums(dest), encoding="ascii")
        vbox.safe_destination(dest)
        (dest / vbox.VDI).write_bytes(b"changed")
        with self.assertRaisesRegex(ValueError, "Refusing to replace"):
            vbox.safe_destination(dest)


class VMSettings(unittest.TestCase):
    def test_boot_settings_and_renamed_ide(self):
        raw = '''firmware="BIOS"
chipset="piix3"
longmode="on"
boot1="disk"
cpus=1
ioapic="on"
acpi="on"
storagecontrollername1="IDE 1"
storagecontrollertype1="PIIX4"
"IDE 1-0-0"="/local/test disk.vdi"
graphicscontroller="vboxvga"
accelerate3d="off"
vram=32
hidpointing="ps2mouse"
hidkeyboard="ps2kbd"'''
        fields = vbox_check.parse(raw)
        good = vbox_check.audit(fields, "", "")
        self.assertFalse(any(k == "FIX" for k, text in good))
        bad = vbox_check.audit({**fields, "firmware": "EFI", "IDE 1-0-0": "none"}, "", "")
        self.assertEqual(sum(k == "FIX" for k, text in bad), 2)
        self.assertNotIn("/local/", repr(good))


if __name__ == "__main__":
    unittest.main(verbosity=2)
