"""Build an original offline short and its stereo music. No network media."""

import math, os, sys, subprocess, wave
from pathlib import Path
from PIL import Image, ImageDraw
import numpy as np

out = Path(os.environ["O"])
dest = out / "sunrise.mp4"
secs = 20
w, h, fps = 480, 270, 15
rate = 48000


def score():
    y = np.zeros((secs * rate, 2))
    rng = np.random.default_rng(23)
    for i, k in enumerate([0, 5, 7, 2, 0, 5, 7, 12, 0, -3]):
        for j, n in enumerate([0, 7, 16, 19, 14, 7]):
            start = int((i * 2 + j / 3) * rate)
            part = y[start : start + rate * 3]
            t = np.arange(len(part)) / rate
            f = 146.832 * 2 ** ((k + n - (12 if j == 0 else 0)) / 12)
            phi = t * f * 2 * np.pi
            env = (1 - np.exp(-65 * t)) * np.exp(-t * (2.7 if j > 0 else 1.4))
            tone = (
                np.sin(phi)
                + 0.25 * np.sin(phi * 2.001)
                + 0.16 * np.sin(phi * 2.998)
                + 0.07 * np.sin(phi * 5.01)
            )
            pan = 0.22 * math.sin(3.2 * i + j)
            part += np.outer(tone * env, [0.55 + pan, 0.55 - pan])
    y[11040:] += y[:-11040, ::-1] * 0.32
    y[-rate * 2 :] *= np.linspace(1, 0, rate * 2)[:, None]
    with wave.open(str(out / "melody.wav"), "wb") as f:
        f.setparams((2, 2, rate, 0, "NONE", "NONE"))
        f.writeframes((y * 28000 / np.max(abs(y))).astype("<i2").tobytes())


def movie():
    score()
    im = Image.open(Path(__file__).resolve().parent.parent / "assets/first-light.jpg").convert(
        "RGB"
    )
    src = im.resize((620, 386), Image.Resampling.LANCZOS)
    cmd = [
        "ffmpeg",
        "-y",
        "-loglevel",
        "error",
        "-f",
        "rawvideo",
        "-s",
        f"{w}x{h}",
        "-pixel_format",
        "rgb24",
        "-framerate",
        str(fps),
        "-i",
        "-",
        "-i",
        str(out / "melody.wav"),
        "-c:v",
        "libx264",
        "-threads",
        "1",
        "-preset",
        "fast",
        "-crf",
        "20",
        "-profile:v",
        "baseline",
        "-pix_fmt",
        "yuv420p",
        "-g",
        "30",
        "-c:a",
        "aac",
        "-b:a",
        "112k",
        "-movflags",
        "+faststart",
        str(dest),
    ]
    with subprocess.Popen(cmd, stdin=subprocess.PIPE) as ff:
        for i in range(secs * fps):
            p = i / (secs * fps)
            t = i / fps
            u = 0.5 - math.cos(math.pi * p) * 0.5
            x, y = 112 - 108 * u, 68 - 29 * u
            image = src.transform(
                (w, h), Image.Transform.AFFINE, (1, 0, x, 0, 1, y), Image.Resampling.BILINEAR
            )
            dr = ImageDraw.Draw(image, "RGBA")
            for j in range(12):
                a = 332 - x + 46 * math.sin(j * 19.6 + t * 0.75)
                b = 209 - y + j * 3 + math.cos(t * 2 + j)
                dr.line(
                    [(a, b), (a + 14 + 8 * math.sin(t + j * 0.5), b)],
                    (255, 255, 185, int(70 + 65 * math.cos(t * 4 + j))),
                )
            for j in range(7):
                a = 458 - p * 346 + 26 * abs(j - 3)
                b = 98 - 33 * math.sin(p * 4.8 + j * 0.08) + 9 * (j - 3)
                f = 4 + 2 * (j % 2)
                d = math.cos(t * 3.9 + j) * 3
                dr.line(
                    [(a - f, b - d), (a - 2, b - 1), (a, b), (a + 2, b - 1), (a + f, b - d)],
                    fill=(26, 50, 67, 230),
                    width=1,
                )
            a = 101 + 252 * p
            b = 200 + 2 * math.sin(2 * t) - 12 * math.sin(math.pi * p)
            dr.polygon(
                [(a - 23, b), (a + 27, b - 2), (a + 20, b + 5), (a - 12, b + 5)], fill="#122c3e"
            )
            dr.line((a, b, a, b - 57), fill="#1a3849", width=2)
            dr.polygon([(a + 1, b - 57), (a + 17, b - 6), (a + 1, b - 4)], fill="#fee3a7")
            dr.polygon([(a - 2, b - 52), (a - 21, b - 4), (a - 2, b - 6)], fill="#fff6dc")
            dr.polygon([(a, b - 58), (a - 12, b - 55), (a, b - 52)], fill="#de6245")
            for j in range(6):
                k = math.cos(t * 3 + j) * 3
                dr.line(
                    [(a - 10 + k, b + 7 + j * 3), (a + 11 + k, b + 7 + j * 3)],
                    fill=(252, 226, 189, 100 - j * 13),
                )
            ff.stdin.write(image.tobytes())
        ff.stdin.close()
    if ff.returncode:
        sys.exit(ff.returncode)


if __name__ == "__main__":
    movie()
