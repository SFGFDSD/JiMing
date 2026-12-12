#!/usr/bin/env python3
"""Collect binary dependency notices and source-package locators for the VM archive."""

from pathlib import Path
from zipfile import ZipFile, ZipInfo, ZIP_DEFLATED
import sys

BASE = Path(__file__).resolve().parents[1]
TOOLS = BASE / "tools"


def collect(sysroot, output):
    if not (sysroot / ".jiming-prepared").is_file():
        raise SystemExit("Run make prepare first")
    output.parent.mkdir(parents=True, exist_ok=True)
    inputs = [
        s.split()
        for s in (TOOLS / "packages.lock").read_text().splitlines()
        if s and not s.startswith("#")
    ]
    names = {}
    for _, path, name, version, source, role in inputs:
        doc = sysroot / "usr/share/doc" / name / "copyright"
        if not doc.is_file() and source == "gcc-14":
            doc = BASE / "licenses/gcc-14-copyright.txt"
        if not doc.is_file():
            raise FileNotFoundError(f"missing notice: {doc}")
        names[name] = doc
    with ZipFile(output, "w", ZIP_DEFLATED, compresslevel=9) as z:

        def put(relative, file):
            data = file.read_bytes()
            item = ZipInfo("Notices/" + relative, date_time=(2026, 12, 12, 0, 0, 0))
            item.external_attr = 0o100644 << 16
            z.writestr(item, data, compress_type=ZIP_DEFLATED, compresslevel=9)

        for name, doc in sorted(names.items()):
            put("usr/share/doc/" + name + "/copyright", doc)
        for doc in sorted(Path("/usr/share/common-licenses").iterdir()):
            if doc.is_file():
                put("usr/share/common-licenses/" + doc.name, doc)
        for doc in sorted((BASE / "licenses").glob("*.txt")):
            put("licenses/" + doc.name, doc)
        for name in ("packages.lock", "sources.lock", "fetch_sources.py", "prepare.py"):
            put("tools/" + name, TOOLS / name)
        put("README.md", BASE / "docs/THIRD_PARTY.md")
    print(f"{output}: {len(names)} package notices, common licenses, source locators")


if __name__ == "__main__":
    collect(Path(sys.argv[1]), Path(sys.argv[2]))
