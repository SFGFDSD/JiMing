#!/usr/bin/env python3
"""Get the pinned user-space ABI overlay and lwIP. No root, maintainer scripts or OS image."""

import argparse
import hashlib
import os
import shutil
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
LOCK = HERE / "packages.lock"
LWIP = (
    "83729c274c499d3348e9fbbe043a3113f3fa8953e7efddc7c21c7fcbb1f2b7b1",
    "pool/main/l/lwip/lwip_2.2.1+dfsg1.orig.tar.xz",
)
MIRRORS = (
    "https://deb.debian.org/debian/",
    "https://ftp.debian.org/debian/",
    "https://snapshot.debian.org/archive/debian/20261210T000000Z/",
)


def sha256(p):
    with p.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dir", type=Path, default=Path(os.getenv("JMDIR", "/var/tmp/jiming")))
    parser.add_argument("--offline", action="store_true", help="only use previously cached files")
    parser.add_argument("--jobs", type=int, default=5)
    args = parser.parse_args()
    base = args.dir.resolve()
    cache = base / "cache"
    cache.mkdir(exist_ok=True, parents=True)

    def get(pair):
        digest, rel = pair
        dest = cache / Path(rel).name
        if dest.is_file() and sha256(dest) == digest:
            return dest
        if not args.offline:
            temp = dest.with_suffix(".part")
            for mirror in MIRRORS:
                status = subprocess.call(
                    [
                        "curl",
                        "--proto",
                        "=https",
                        "--retry",
                        "2",
                        "-fsSL",
                        "--max-time",
                        "180",
                        "-o",
                        temp,
                        mirror + rel,
                    ]
                )
                if status == 0 and sha256(temp) == digest:
                    os.replace(temp, dest)
                    return dest
                temp.unlink(missing_ok=True)
        raise SystemExit(f"Missing or bad SHA-256: {rel}\nExpected: {digest}")

    pairs = [
        line.split()[:2]
        for line in LOCK.read_text().splitlines()
        if line and not line.startswith("#")
    ]
    print(f"Verifying {len(pairs)} Debian packages and lwIP ...", flush=True)
    with ThreadPoolExecutor(max_workers=args.jobs) as exe:
        files = list(exe.map(get, [LWIP, *pairs]))
    with tempfile.TemporaryDirectory(dir=base) as tmp:
        root = Path(tmp)
        (root / "lwip").mkdir()
        subprocess.run(
            [
                "tar",
                "-xJf",
                files[0],
                "--no-same-owner",
                "--strip-components=1",
                "-C",
                root / "lwip",
            ],
            check=True,
        )
        for i, f in enumerate(files[1:], 1):
            subprocess.run(["dpkg-deb", "-x", f, root / "sys"], check=True)
            if not i % 30:
                print("Extracted:", i, flush=True)
        mime = root / "sys/usr/share/mime"
        subprocess.run(
            ["update-mime-database", mime],
            check=True,
            env=dict(os.environ, XDG_DATA_DIRS=str(mime.parent)),
        )
        for name in ["sys", "lwip"]:
            target = base / name
            if target.exists():
                if not (target / ".jiming-prepared").exists():
                    raise SystemExit(f"Refusing to overwrite unmanaged {target}")
                shutil.rmtree(target)
            (root / name / ".jiming-prepared").write_text(sha256(LOCK) + "\n")
            (root / name).rename(target)
    print("Ready:", base)


if __name__ == "__main__":
    main()
