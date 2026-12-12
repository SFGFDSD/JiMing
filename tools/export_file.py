#!/usr/bin/env python3
"""Copy one visible document from a powered-off, standalone JiMing disk.

Read-only, no mounts or VM manager required. Snapshot chains are not supported.
Existing host files are never overwritten. Example:
  python3 tools/export_file.py JiMing.vdi 'Note 01.txt' ./recovered.txt
"""

import argparse
import hashlib
import os
from pathlib import Path

from verify_image import Disk, MIB, home_catalogue, require


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("disk", type=Path)
    parser.add_argument("name", help="visible file name in the My Files view, not a path")
    parser.add_argument("output", type=Path, help="new file on the host")
    args = parser.parse_args()
    name = args.name
    if not name or name.startswith(".") or "/" in name or "\\" in name:
        parser.error("use only a visible document name")
    if args.output.exists():
        parser.error("output already exists")
    digest = hashlib.sha256()
    with Disk(args.disk) as disk:
        generation, files = home_catalogue(disk)
        source = "/home/sky/" + name
        require(source in files, f"no such document in generation {generation}")
        position, size, mode = files[source]
        require((mode & 0o170000) == 0o100000, "not a regular file")
        # Use the exact, explicitly supplied destination, never a disk-supplied path.
        fd = os.open(
            args.output, os.O_WRONLY | os.O_EXCL | os.O_CREAT | getattr(os, "O_BINARY", 0), 0o600
        )
        try:
            with os.fdopen(fd, "wb") as out:
                for offset in range(0, size, MIB):
                    data = disk.read(position + offset, min(MIB, size - offset))
                    out.write(data)
                    digest.update(data)
        except BaseException:
            args.output.unlink(missing_ok=True)
            raise
    print(f"JMFS generation {generation}: {size} bytes, SHA-256 {digest.hexdigest()}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError) as error:
        raise SystemExit(str(error))
