#!/usr/bin/env python3
"""Retrieve exact Debian source packages listed in sources.lock, without building or installing them.

Example: python3 tools/fetch_sources.py webkit2gtk glibc
Then: cd /var/tmp/jiming/sources/webkit2gtk && dpkg-source -x *.dsc
"""

import argparse
import os
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
from prepare import HERE, MIRRORS, sha256


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", nargs="*", help="source package name, not binary package name")
    parser.add_argument(
        "--dir", type=Path, default=Path(os.getenv("JMDIR", "/var/tmp/jiming")) / "sources"
    )
    parser.add_argument("--list", action="store_true", help="list names and versions, no network")
    parser.add_argument(
        "--all", action="store_true", help="download every source package, about 649 MB"
    )
    parser.add_argument("--offline", action="store_true", help="just check existing downloads")
    args = parser.parse_args()
    items = [
        line.split()
        for line in (HERE / "sources.lock").read_text().splitlines()
        if line and not line.startswith("#")
    ]
    available = dict((r[2], r[3]) for r in items)
    if args.list:
        for k in sorted(available):
            print(k, available[k])
        return
    if not args.source and not args.all:
        parser.error("choose a source, --list, or --all")
    for pkg in args.source:
        if pkg not in available:
            parser.error(f"not a known source package: {pkg}")
    selected = [r for r in items if args.all or r[2] in args.source]
    print(f"{len(selected)} files / {sum(int(r[4]) for r in selected):,} bytes", flush=True)

    def fetch(item):
        digest, rel, pkg, version, size = item
        dst = args.dir / pkg / Path(rel).name
        dst.parent.mkdir(parents=True, exist_ok=True)

        def valid(path):
            return path.is_file() and path.stat().st_size == int(size) and sha256(path) == digest

        if valid(dst):
            return True
        if not args.offline:
            tmp = dst.with_name(dst.name + ".part")
            for mirror in MIRRORS:
                result = subprocess.run(
                    [
                        "curl",
                        "--proto",
                        "=https",
                        "--retry",
                        "2",
                        "-fsSL",
                        "--max-time",
                        "900",
                        "-o",
                        tmp,
                        mirror + rel,
                    ]
                )
                if result.returncode == 0 and valid(tmp):
                    os.replace(tmp, dst)
                    return True
                tmp.unlink(missing_ok=True)
        print(
            f"Missing or corrupt: {pkg} {version} {dst.name} (expected SHA256 {digest})", flush=True
        )
        return False

    with ThreadPoolExecutor(max_workers=4) as pool:
        good = sum(pool.map(fetch, selected))
    print(f"Checked {good}/{len(selected)} files in {args.dir}")
    if good != len(selected):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
