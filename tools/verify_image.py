#!/usr/bin/env python3
"""Read-only structural verifier for JiMing raw images and dynamic VDI 1.1 disks.

Understands the native MBR, JMFS system and dual user catalogues, and ELF64
PT_INTERP / DT_NEEDED. No root access, mounting, loading or code execution.
"""

import argparse
import hashlib
import stat
import struct
import sys
import uuid
from pathlib import Path, PurePosixPath

MIB = 1 << 20
SIZE = 1024 * MIB
HOME = SIZE // 2
BANK_RECORDS = 384
BANK_LENGTH = (BANK_RECORDS + 8) * 512
RECORD = struct.Struct("<QQII384s104x")
LIB = "/usr/lib/x86_64-linux-gnu/"


def require(test, reason):
    if not test:
        raise ValueError(reason)


class Disk:
    """Seekable logical disk. Reject snapshots, differencing or compressed images."""

    def __init__(self, image):
        self.path = Path(image)
        self.file = self.path.open("rb")
        self.map = None
        self.uuid = None
        try:
            self._load_header()
        except BaseException:
            self.file.close()
            raise

    def _load_header(self):
        h = self.file.read(512)
        require(len(h) == 512, "truncated disk header")
        size = self.path.stat().st_size
        if h[64:68] == b"\x7f\x10\xda\xbe":
            version, header, kind = struct.unpack_from("<III", h, 68)
            require(version == 0x10001 and header >= 384 and kind == 1, "not a dynamic VDI 1.1")
            require(not any(h[424:456]), "parent-linked VDI unsupported; use a full clone")
            index, self.offset = struct.unpack_from("<II", h, 340)
            capacity, unit, padding, count, used = struct.unpack_from("<QIIII", h, 368)
            require(
                capacity == SIZE and unit == MIB and not padding and count == 1024,
                "unsupported VDI geometry",
            )
            require(
                max(512, 72 + header) <= index and index + 4 * count <= self.offset,
                "overlapping VDI metadata",
            )
            require(used <= count and size == self.offset + used * unit, "VDI length mismatch")
            self.file.seek(index)
            self.map = struct.unpack(f"<{count}I", self.file.read(count * 4))
            allocated = sorted(i for i in self.map if i < 0xFFFFFFFE)
            require(allocated == list(range(used)), "bad VDI block map")
            self.uuid = uuid.UUID(bytes_le=h[392:408])
        else:
            require(size == SIZE, "the raw disk must be exactly 1 GiB")

    def read(self, at, n):
        require(0 <= at <= at + n <= SIZE, f"invalid byte range {at} + {n}")
        if self.map is None:
            self.file.seek(at)
            result = self.file.read(n)
        else:
            parts = []
            end = at + n
            while at < end:
                block, off = divmod(at, MIB)
                take = min(end - at, MIB - off)
                physical = self.map[block]
                if physical >= 0xFFFFFFFE:
                    parts.append(bytes(take))
                else:
                    self.file.seek(self.offset + physical * MIB + off)
                    parts.append(self.file.read(take))
                at += take
            result = b"".join(parts)
        require(len(result) == n, "short read")
        return result

    def sha256(self):
        h = hashlib.sha256()
        for at in range(0, SIZE, MIB):
            h.update(self.read(at, MIB))
        return h.hexdigest()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.file.close()


def fnv32(data):
    result = 2166136261
    for byte in data:
        result = ((result ^ byte) * 16777619) & 0xFFFFFFFF
    return result


def catalogue(data, start, end):
    files, spans = {}, []
    for size, _, lba, mode, buf in RECORD.iter_unpack(data):
        name, sep, _ = buf.partition(b"\0")
        name = name.decode("utf-8")
        components = PurePosixPath(name)
        require(
            sep
            and name.startswith("/")
            and not name.startswith("//")
            and str(components) == name
            and ".." not in components.parts,
            f"bad path: {name}",
        )
        require(name not in files, f"duplicate: {name}")
        pos = lba * 512
        if stat.S_ISREG(mode):
            if size:
                limit = pos + ((size + 4095) & ~4095)
                require(pos % 4096 == 0 and start <= pos < limit <= end, f"{name}: invalid extent")
                spans.append((pos, limit, name))
        else:
            require(stat.S_ISDIR(mode) and size == 0 and not pos, f"bad directory: {name}")
        files[name] = (pos, size, mode)
    spans.sort()
    for a, b in zip(spans, spans[1:]):
        require(a[1] <= b[0], f"overlap: {a[2]} / {b[2]}")
    return files


def home_catalogue(disk, *, pristine=False):
    valid = []
    for bank in range(2):
        at = HOME + bank * BANK_LENGTH
        head = disk.read(at, 512)
        if head == bytes(512):
            continue
        require(not pristine, "expected a blank home volume")
        sig, count, gen, expected = struct.unpack_from("<8sIII", head)
        if sig != b"JMHOME1\0" or count > BANK_RECORDS or not gen:
            print(f"Warning: invalid header, user bank {bank}", file=sys.stderr)
            continue
        records = disk.read(at + 512, count * RECORD.size)
        if fnv32(records) != expected:
            print(f"Warning: invalid checksum, user bank {bank}", file=sys.stderr)
            continue
        # Like the guest, evaluate the two banks independently. A matching
        # record checksum alone does not establish valid extents or paths.
        try:
            user = catalogue(records, HOME + 2 * BANK_LENGTH, SIZE)
            require(
                all(n.startswith("/home/") and not n.startswith("/home/sky/.cache") for n in user),
                "nonpersistent path in user bank",
            )
            require(all(size or not pos for pos, size, _ in user.values()), "extent on empty file")
            require(all(not row[4][-1] for row in RECORD.iter_unpack(records)), "invalid path end")
        except ValueError as exc:
            print(f"Warning: invalid catalogue, user bank {bank}: {str(exc)!r}", file=sys.stderr)
            continue
        valid.append((gen, user))
    if not valid:
        require(
            not any(disk.read(HOME + b * BANK_LENGTH, 512) != bytes(512) for b in (0, 1)),
            "no readable home catalogue remains",
        )
        return 0, {}
    return max(valid, key=lambda p: p[0])


def check_elf(disk, files, name):
    base, length, _ = files[name]

    def read(offset, count):
        require(offset >= 0 and offset + count <= length, f"{name}: ELF read out of range")
        return disk.read(base + offset, count)

    header = read(0, 64)
    require(
        header[:6] == b"\x7fELF\x02\x01" and header[18:20] == b">\0", f"{name}: not an amd64 ELF"
    )
    (phoff,) = struct.unpack_from("<Q", header, 32)
    entsize, count = struct.unpack_from("<HH", header, 54)
    require(entsize == 56 and 0 < count <= 256, f"{name}: invalid program headers")
    segments, dynamic = [], b""
    for kind, _, at, va, _, size, _, _ in struct.iter_unpack(
        "<IIQQQQQQ", read(phoff, count * entsize)
    ):
        if kind == 1:
            require(at + size <= length, f"{name}: truncated PT_LOAD")
            segments.append((va, va + size, at))
        if kind == 2:
            dynamic = read(at, size)
        if kind == 3:
            interp = read(at, size).rstrip(b"\0").decode()
            require(interp in files, f"{name}: missing {interp}")
    needed, strings = [], 0
    for key, value in struct.iter_unpack("<QQ", dynamic):
        if not key:
            break
        if key == 1:
            needed.append(value)
        if key == 5:
            strings = value
    for off in needed:
        ptr = strings + off
        for lo, hi, pos in segments:
            if lo <= ptr < hi:
                dep = read(pos + ptr - lo, min(hi - ptr, 512)).split(b"\0", 1)[0].decode()
                require(
                    any(
                        prefix + dep in files
                        for prefix in ("/lib/x86_64-linux-gnu/", "/lib64/", LIB)
                    ),
                    f"{name}: unresolved DT_NEEDED {dep}",
                )
                break
        else:
            raise ValueError(f"{name}: missing DT_STRTAB")
    return len(needed)


def verify(disk, *, pristine=False, release=False, show_home=False):
    boot = disk.read(0, 4096)
    require(
        boot[510:512] == b"\x55\xaa" and boot[446] == 128 and boot[450] == 0xDA,
        "MBR signature/type",
    )
    require(struct.unpack_from("<II", boot, 454) == (2048, SIZE // 512 - 2048), "wrong partition")
    require(any(boot[512:]) and any(disk.read(4096, 4096)), "missing stage 2 or kernel")
    sig, count = struct.unpack_from("<8sI", disk.read(MIB, 512))
    require(sig == b"JMROOT1\0" and 1 <= count <= 4095, "invalid system catalogue")
    files = catalogue(disk.read(MIB + 512, count * RECORD.size), 8 * MIB, HOME)
    for name in files:
        parent = str(PurePosixPath(name).parent)
        require(parent in files and stat.S_ISDIR(files[parent][2]), f"{name}: missing parent")
    required = [
        "/bin/sky",
        "/bin/sail",
        "/lib64/ld-linux-x86-64.so.2",
        "/lib/x86_64-linux-gnu/libwebkit2gtk-4.1.so.0",
        "/etc/sky.env",
        "/etc/us.xkb",
        "/etc/ssl/certs/ca-certificates.crt",
        "/system/first-light.jpg",
        "/usr/share/fonts/wqy-microhei.ttc",
        "/media/sunrise.mp4",
        LIB + "gio/modules/libgiognutls.so",
        LIB + "webkit2gtk-4.1/WebKitWebProcess",
        LIB + "webkit2gtk-4.1/WebKitNetworkProcess",
        *[
            LIB + "gstreamer-1.0/libgst" + x + ".so"
            for x in ("isomp4", "openh264", "faad", "playback", "jiming")
        ],
        *["/apps/" + x + "/index.html" for x in ("start", "cinema", "ink")],
    ]
    for name in required:
        require(name in files and files[name][1] > 0, f"missing payload: {name}")
    if release:
        require(
            "/etc/trace" not in files
            and b"SAIL_OBSERVE" not in disk.read(*files["/etc/sky.env"][:2]),
            "diagnostics enabled in a release image",
        )
    elf = edges = 0
    for name, (pos, size, _) in files.items():
        if size >= 64 and disk.read(pos, 4) == b"\x7fELF":
            edges += check_elf(disk, files, name)
            elf += 1
    generation, user = home_catalogue(disk, pristine=pristine)
    if pristine:
        blank = bytes(MIB)
        require(
            all(disk.read(n, MIB) == blank for n in range(HOME, SIZE, MIB)), "residual user data"
        )
    print(
        f"OK  BIOS + JMFS: {len(files)} system entries, {elf} ELF64 files, {edges} DT_NEEDED edges"
    )
    print(f"OK  Home: generation {generation}, {len(user)} entries")
    if show_home:
        for name, (_, size, mode) in sorted(user.items()):
            print(f"{stat.filemode(mode)} {size:10d} {name}")
    if disk.uuid:
        print(f"OK  VDI 1.1, 1 GiB, UUID {disk.uuid}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--pristine", action="store_true", help="require an all-zero home volume")
    parser.add_argument("--release", action="store_true", help="fail on diagnostic configuration")
    parser.add_argument(
        "--list-home", action="store_true", help="show paths and sizes, not file contents"
    )
    parser.add_argument(
        "--sha256", action="store_true", help="hash logical disk (raw and VDI hash identically)"
    )
    args = parser.parse_args()
    with Disk(args.image) as disk:
        verify(disk, pristine=args.pristine, release=args.release, show_home=args.list_home)
        if args.sha256:
            print(f"{disk.sha256()}  logical disk")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, struct.error) as exc:
        sys.exit(f"Verification failed: {exc}")
