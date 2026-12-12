#!/usr/bin/env python3
"""Report sample statistics for 16-bit little-endian PCM in QEMU/VBox WAVE captures.

The optional --live flag accepts a debug WAV copied before VirtualBox flushed
its RIFF sizes. If a closed extensible WAV has both lengths appended at EOF
rather than in the header, check BOTH values and omit the eight metadata
bytes automatically. Read only complete interleaved frames. --start-frame and
--frames select a window in the capture, NOT a position on a media timeline.
--timeline FILE writes one row per captured second (the last may be shorter).
"""

import argparse
import csv
import hashlib
import json
import struct
from pathlib import Path
import numpy as np


def stats(path, *, live=False, start_frame=0, frames=None, timeline=None):
    data = path.read_bytes()
    if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise ValueError("not RIFF/WAVE")
    pos = 12
    fmt = None
    while pos + 8 <= len(data):
        name, n = struct.unpack_from("<4sI", data, pos)
        pos += 8
        if name == b"fmt ":
            fmt, channels, rate, _, stride, bits = struct.unpack_from("<HHIIHH", data, pos)
            if fmt == 65534 and n >= 40:
                fmt = struct.unpack_from("<I", data, pos + 24)[0]
            if fmt != 1 or bits != 16 or channels < 1 or stride != 2 * channels or rate <= 0:
                raise ValueError("expected PCM S16LE")
        if name == b"data":
            break
        pos += n + n % 2
    else:
        raise ValueError("missing data chunk")
    if fmt is None or start_frame < 0:
        raise ValueError("missing format or invalid start frame")
    # Observed in some VBox 7.2 debug traces on Linux. On close, the two
    # little-endian lengths are appended instead of patching offsets 4/64.
    # Require the exact header layout and self-consistent lengths; never
    # interpret the trailer itself as another two stereo frames.
    tail = {}
    if (
        n == 0
        and pos == 68
        and len(data) >= pos + 8
        and data[4:8] == bytes(4)
        and data[12:22] == b"fmt \x28\x00\x00\x00\xfe\xff"
        and struct.unpack_from("<II", data, len(data) - 8) == (len(data) - 16, len(data) - 8 - pos)
    ):
        n = len(data) - pos - 8
        tail = {"vbox_riff_lengths_at_eof": [len(data) - 16, n]}
    elif live and not n:
        n = len(data) - pos
    if not n or n > len(data) - pos:
        raise ValueError("missing or incomplete wave data")
    end = n // stride
    if frames is not None:
        end = min(end, start_frame + frames)
    if end <= start_frame:
        raise ValueError("empty window")
    pcm = memoryview(data)[pos + start_frame * stride : pos + end * stride]
    a = np.frombuffer(pcm, dtype="<i2")
    # Accumulate one second at a time, rather than allocating a float64 copy
    # of the entire trace. Times are measured from the capture, not the page.
    squares = 0
    rows = []
    for at in range(0, a.size, channels * rate):
        block = a[at : at + channels * rate]
        energy = int(np.square(block, dtype=np.int64).sum(dtype=np.int64))
        squares += energy
        if timeline is not None:
            first = start_frame + at // channels
            rows.append(
                (
                    first,
                    round(first / rate, 6),
                    block.size // channels,
                    int(np.count_nonzero(block)),
                    int(block.min()),
                    int(block.max()),
                    round((energy / block.size) ** 0.5, 3),
                )
            )
    if timeline is not None:
        with timeline.open("x", newline="", encoding="utf-8") as dest:
            writer = csv.writer(dest)
            writer.writerow(
                ("start_frame", "capture_s", "frames", "s16_nonzero", "min", "max", "rms_s16")
            )
            writer.writerows(rows)
    return {
        "source": path.name,
        "capture_sha256": hashlib.sha256(data).hexdigest(),
        "pcm_sha256": hashlib.sha256(pcm).hexdigest(),
        "channels": channels,
        "sample_rate": rate,
        "start_frame": start_frame,
        "stereo_frames" if channels == 2 else "frames": end - start_frame,
        "audio_seconds": round((end - start_frame) / rate, 6),
        "s16_nonzero": int(np.count_nonzero(a)),
        "min": int(a.min()),
        "max": int(a.max()),
        "rms_s16": round((squares / a.size) ** 0.5, 3),
        **tail,
    }


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("path", type=Path)
    ap.add_argument("--live", action="store_true")
    ap.add_argument("--start-frame", type=int, default=0)
    ap.add_argument("--frames", type=int)
    ap.add_argument("--timeline", type=Path, help="new CSV file for per-second levels")
    print(json.dumps(stats(**vars(ap.parse_args())), indent=2))
