"""Package the JiMing system volume. Native disk layout, not a Linux disk image."""

import struct, os, time, sys, shutil
from pathlib import Path

K = 1024


def package(folder, system, dest):
    root = Path(system)
    work = Path(folder)
    entries = {}
    now = int(os.environ.get("SOURCE_DATE_EPOCH", time.time())) * 10**9
    entries["/"] = None
    for p in root.rglob("*"):
        name = "/" + str(p.relative_to(root))
        entries[name] = p if p.is_file() else None
    if (work / "boot.bin").stat().st_size != 4096 or (work / "kernel.bin").stat().st_size > 524288:
        raise ValueError("invalid stage sizes")
    if len(entries) > 4095:
        raise ValueError("too many nodes")
    data = 8 * 1024**2
    with open(dest, "wb") as out:
        out.truncate(1024**3)
        out.write((work / "boot.bin").read_bytes())
        out.write((work / "kernel.bin").read_bytes())
        out.seek(1024 * K)
        out.write(struct.pack("<8sI500x", b"JMROOT1", len(entries)))
        for name, p in sorted(entries.items()):
            if len(name.encode()) >= 384:
                raise ValueError(f"overlong name: {name}")
            if not p:
                out.write(struct.pack("<QQII384s104x", 0, now, 0, 0o40755, name.encode()))
                continue
            size = p.stat().st_size
            mode = 0o100755 if os.access(p, os.X_OK) else 0o100644
            out.write(struct.pack("<QQII384s104x", size, now, data // 512, mode, name.encode()))
            cursor = out.tell()
            out.seek(data)
            data += (size + 4095) & ~4095
            with p.open("rb") as f:
                shutil.copyfileobj(f, out)
            if data >= 512 * 1024**2:
                raise ValueError("system partition too large")
            out.seek(cursor)
        print(f"JMFS · {len(entries)} system nodes · {data/2**20:.2f} MiB + writable home volume")


if __name__ == "__main__":
    package(*sys.argv[1:])
