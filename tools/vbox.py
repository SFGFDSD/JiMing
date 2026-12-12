#!/usr/bin/env python3
"""Write a portable 1 GiB dynamic VDI 1.1 and relative VirtualBox machine file.

No VBox installation, local VM registration, snapshots or absolute host paths.
A replacement build may not overwrite a VM that has been started or edited.
"""

import argparse
import hashlib
import os
import struct
import tempfile
import uuid
from pathlib import Path
from xml.etree import ElementTree as ET

from verify_image import Disk, MIB, SIZE, require, verify

VDI = "JiMing.vdi"
VM = "JiMing.vbox"
SUMS = "SHA256SUMS"


def digest(path):
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def convert(raw, out, image_id):
    # VDI pre-header (72 bytes) + v1.1 header. Map and data are MiB aligned.
    h = bytearray(512)
    struct.pack_into("<64sII", h, 0, b"<<< JiMing dynamic disk image >>>\n", 0xBEDA107F, 0x10001)
    struct.pack_into("<III256sII", h, 72, 400, 1, 0, b"JiMing First Light", MIB, 2 * MIB)
    struct.pack_into("<I", h, 360, 512)
    struct.pack_into("<QIII", h, 368, SIZE, MIB, 0, SIZE // MIB)
    h[392:408] = image_id.bytes_le
    h[408:424] = uuid.uuid4().bytes_le
    struct.pack_into("<4I", h, 456, SIZE // 512 // 255 // 63, 255, 63, 512)
    mapping, used = [], 0
    blank = bytes(MIB)
    wanted = hashlib.sha256()
    with out.open("xb") as dest:
        dest.seek(2 * MIB)
        for sector in range(0, SIZE, MIB):
            block = raw.read(sector, MIB)
            wanted.update(block)
            if block == blank:
                mapping.append(0xFFFFFFFF)
            else:
                mapping.append(used)
                dest.write(block)
                used += 1
        struct.pack_into("<I", h, 388, used)
        dest.seek(0)
        dest.write(h)
        dest.seek(MIB)
        dest.write(struct.pack(f"<{len(mapping)}I", *mapping))
    with Disk(out) as vdi:
        require(vdi.uuid == image_id, "VDI UUID mismatch")
        require(vdi.sha256() == wanted.hexdigest(), "VDI logical disk does not match raw image")
    print(f"OK  VDI: {used} allocated MiB; logical SHA-256 {wanted.hexdigest()}")


def write_vm(out, image_id, machine_id):
    # Format 1.19: no forced execution engine. useDefault selects the host's
    # own output audio driver. AC97, VBoxVGA and PS/2 are specified explicitly.
    mac = "080027" + machine_id.hex[-6:].upper()
    disk_uuid = "{" + str(image_id) + "}"
    xml = f"""<?xml version="1.0" encoding="UTF-8"?>
<VirtualBox xmlns="http://www.virtualbox.org/" version="1.19-linux">
  <Machine uuid="{{{machine_id}}}" name="JiMing" OSType="Other_64" snapshotFolder="Snapshots">
    <Description>霁明 JiMing · First Light — x86-64 / Dawn / WebKitGTK</Description>
    <MediaRegistry>
      <HardDisks>
        <HardDisk uuid="{disk_uuid}" location="{VDI}" format="VDI" type="Normal"/>
      </HardDisks>
    </MediaRegistry>
    <ExtraData>
      <ExtraDataItem name="CustomVideoMode1" value="1280x800x32"/>
    </ExtraData>
    <Hardware>
      <CPU count="1">
        <PAE enabled="true"/>
        <LongMode enabled="true"/>
      </CPU>
      <Memory RAMSize="2048"/>
      <Boot>
        <Order position="1" device="HardDisk"/>
        <Order position="2" device="None"/>
        <Order position="3" device="None"/>
        <Order position="4" device="None"/>
      </Boot>
      <Display controller="VBoxVGA" VRAMSize="32" accelerate3D="false"/>
      <Firmware type="BIOS"/>
      <BIOS>
        <IOAPIC enabled="true"/>
        <Logo fadeIn="false" fadeOut="false" displayTime="1"/>
      </BIOS>
      <Input Pointing="PS2Mouse" Keyboard="PS2Keyboard"/>
      <Network>
        <Adapter slot="0" enabled="true" MACAddress="{mac}" type="82540EM" cable="true">
          <NAT/>
        </Adapter>
      </Network>
      <AudioAdapter useDefault="true" driver="ALSA" controller="AC97" codec="STAC9700" enabled="true" enabledIn="false" enabledOut="true"/>
      <StorageControllers>
        <StorageController name="IDE" type="PIIX4" PortCount="2" useHostIOCache="true" Bootable="true">
          <AttachedDevice type="HardDisk" hotpluggable="false" port="0" device="0">
            <Image uuid="{disk_uuid}"/>
          </AttachedDevice>
        </StorageController>
      </StorageControllers>
      <RTC localOrUTC="UTC"/>
    </Hardware>
  </Machine>
</VirtualBox>
"""
    ET.fromstring(xml)
    out.write_text(xml, encoding="utf-8")


def safe_destination(dest):
    if not dest.exists():
        return
    existing = set(p.name for p in dest.iterdir())
    if not existing:
        return
    message = f"Refusing to replace a changed or used machine: {dest}. Use a new directory."
    require(existing == {SUMS, VDI, VM}, message)
    require(sums(dest) == (dest / SUMS).read_text(), message)


def sums(folder):
    return "".join(f"{digest(folder / name)}  {name}\n" for name in (VDI, VM))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("raw", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    dest = args.destination.resolve()
    dest.parent.mkdir(parents=True, exist_ok=True)
    safe_destination(dest)
    image_id, machine_id = uuid.uuid4(), uuid.uuid4()
    with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
        stage = Path(tmp)
        with Disk(args.raw) as raw:
            require(raw.map is None, "use a raw disk as the input")
            verify(raw, pristine=True)
            convert(raw, stage / VDI, image_id)
        write_vm(stage / VM, image_id, machine_id)
        (stage / SUMS).write_text(sums(stage))
        dest.mkdir(exist_ok=True)
        safe_destination(dest)
        for name in (VDI, VM, SUMS):
            os.replace(stage / name, dest / name)
    print("Open", dest / VM)


if __name__ == "__main__":
    main()
