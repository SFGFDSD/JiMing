#!/usr/bin/env python3
"""Assemble or verify a JiMing boot ZIP. Standard library, no hypervisor or mounts.

  python3 tools/bundle.py check JiMing-FirstLight-VirtualBox.zip
  python3 tools/bundle.py create /var/tmp/jiming/work new-machine.zip

Check a fresh ZIP, not a used disk. If --sha256 is provided, verify the whole
archive against this independently obtained value before reading its contents.
"""

import argparse
import codecs
import os
from pathlib import Path
import shutil
import struct
import sys
import tempfile
from xml.etree import ElementTree as ET
from zipfile import BadZipFile, ZIP_DEFLATED, ZipFile

from verify_image import Disk, MIB, SIZE, require, verify
from vbox import VM, VDI, SUMS, digest, sums

ROOT = Path(__file__).resolve().parents[1]
GUIDE = "START-HERE.txt"
NOTICES = "Notices.zip"
PREFIX = "JiMing/"
SIZES = {GUIDE: 128 * 1024, VM: 128 * 1024, VDI: SIZE + 2 * MIB, NOTICES: 32 * MIB, SUMS: 4096}


def check_machine(folder):
    require(sums(folder) == (folder / SUMS).read_text(encoding="ascii"), "VM file hash mismatch")
    xml = ET.parse(folder / VM).getroot()
    for node in xml.iter():
        node.tag = node.tag.rsplit("}", 1)[-1]
    machine = xml.find("Machine")
    require(machine is not None and machine.get("OSType") == "Other_64", "wrong guest type")
    require(not machine.get("executionEngine"), "release must use the host execution engine")
    hw = machine.find("Hardware")
    require(hw is not None, "missing hardware")
    for path, attrs in (
        ("CPU", {"count": "1"}),
        ("CPU/LongMode", {"enabled": "true"}),
        ("Memory", {"RAMSize": "2048"}),
        ("Boot/Order", {"position": "1", "device": "HardDisk"}),
        ("Firmware", {"type": "BIOS"}),
        ("BIOS/IOAPIC", {"enabled": "true"}),
        ("RTC", {"localOrUTC": "UTC"}),
        ("Display", {"controller": "VBoxVGA", "accelerate3D": "false", "VRAMSize": "32"}),
        ("Input", {"Pointing": "PS2Mouse", "Keyboard": "PS2Keyboard"}),
        ("Network/Adapter", {"slot": "0", "type": "82540EM", "enabled": "true", "cable": "true"}),
        ("StorageControllers/StorageController", {"type": "PIIX4", "Bootable": "true"}),
        (".//AttachedDevice", {"type": "HardDisk", "port": "0", "device": "0"}),
        (
            "AudioAdapter",
            {
                "controller": "AC97",
                "enabled": "true",
                "codec": "STAC9700",
                "useDefault": "true",
                "enabledOut": "true",
                "enabledIn": "false",
            },
        ),
    ):
        node = hw.find(path)
        require(node is not None and attrs.items() <= node.attrib.items(), f"unexpected {path}")
    require(hw.find("Network/Adapter/NAT") is not None, "not NAT")
    require(hw.find("UART") is None, "serial tracing configured")
    require(len(hw.findall(".//AttachedDevice")) == 1, "extra medium attached")
    require(
        not any(x.get("name", "").startswith("VBoxInternal") for x in xml.iter("ExtraDataItem")),
        "internal VM options found",
    )
    with Disk(folder / VDI) as disk:
        require(disk.uuid is not None, "expected a dynamic VDI")
        ident = "{" + str(disk.uuid) + "}"
        media = machine.findall("MediaRegistry/HardDisks/HardDisk")
        require(
            len(media) == 1 and media[0].get("uuid") == ident and media[0].get("location") == VDI,
            "unmatched disk",
        )
        linked = hw.find(".//AttachedDevice/Image")
        require(
            linked is not None and linked.get("uuid") == ident, "disk is not IDE primary master"
        )
        verify(disk, release=True, pristine=True)
        print("OK  SHA-256 of logical disk:", disk.sha256())
    print("OK  BIOS + IDE, VBoxVGA, E1000/NAT, AC97, relative disk UUID, file hashes")


def check_notices(path):
    with ZipFile(path) as z:
        require(sum(m.file_size for m in z.infolist()) <= 96 * MIB, "notices too large")
        require(z.testzip() is None, "notices CRC mismatch")
        for fname in ("sources.lock", "packages.lock"):
            require(
                z.read("Notices/tools/" + fname) == (ROOT / "tools" / fname).read_bytes(),
                "notices and source lock files differ",
            )
        for row in (ROOT / "tools/packages.lock").read_text(encoding="utf-8").splitlines():
            if not row or row.startswith("#"):
                continue
            package = row.split()[2]
            require(
                z.getinfo(f"Notices/usr/share/doc/{package}/copyright").file_size > 0,
                "missing notice: " + package,
            )
    print("OK  bundled copyright files and dependency locks")


def check(archive, expected=None):
    actual = digest(archive)
    if expected is not None:
        require(actual == expected.lower(), "boot ZIP SHA-256 mismatch")
    print("ZIP SHA-256:", actual, flush=True)
    with tempfile.TemporaryDirectory(prefix="jm-bundle-") as tmp, ZipFile(archive) as z:
        # Never extract through archive-supplied paths; stream only the five known files.
        require(sorted(z.namelist()) == sorted(PREFIX + n for n in SIZES), "unexpected ZIP layout")
        folder = Path(tmp)
        for name, limit in SIZES.items():
            info = z.getinfo(PREFIX + name)
            require(0 < info.file_size <= limit, f"unexpected size for {name}")
            with z.open(info) as src, (folder / name).open("xb") as dest:
                shutil.copyfileobj(src, dest, MIB)
        require(
            "JiMing.vbox" in (folder / GUIDE).read_text(encoding="utf-8-sig"),
            "missing launch guide",
        )
        check_notices(folder / NOTICES)
        check_machine(folder)
    print("PASS: fresh JiMing VirtualBox bundle")


def create(work, target):
    require(not target.exists(), f"output already exists: {target}")
    folder = work / "VirtualBox"
    guide = codecs.BOM_UTF8 + (ROOT / "docs" / GUIDE).read_text(encoding="utf-8").replace(
        "\n", "\r\n"
    ).encode("utf-8")
    with tempfile.TemporaryDirectory(dir=target.parent) as temp:
        tmp = Path(temp) / "candidate.zip"
        with ZipFile(tmp, "x", compression=ZIP_DEFLATED, compresslevel=9) as z:
            z.writestr(PREFIX + GUIDE, guide)
            for name in (VM, VDI, NOTICES, SUMS):
                z.write((work if name == NOTICES else folder) / name, PREFIX + name)
        check(tmp)
        require(not target.exists(), f"output already exists: {target}")
        os.replace(tmp, target)
    print("Wrote", target)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    jobs = ap.add_subparsers(dest="job", required=True)
    inspect = jobs.add_parser("check", help="verify this release ZIP without starting a VM")
    inspect.add_argument("archive", type=Path)
    inspect.add_argument("--sha256", help="expected SHA-256 of the boot ZIP")
    build = jobs.add_parser("create", help="build and read back a new ZIP after make vbox notices")
    build.add_argument("work", type=Path)
    build.add_argument("archive", type=Path)
    args = ap.parse_args()
    if args.job == "check":
        check(args.archive, args.sha256)
    else:
        create(args.work, args.archive)


if __name__ == "__main__":
    try:
        main()
    except (OSError, KeyError, ValueError, BadZipFile, ET.ParseError, struct.error) as error:
        sys.exit(f"Bundle check failed: {error}")
