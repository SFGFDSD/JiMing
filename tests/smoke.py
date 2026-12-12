#!/usr/bin/env python3
"""Headless, offline integration test: two real BIOS boots of a *copy*.

The only input is emulated keyboard scan codes. The first boot saves Chinese
text, then plays the bundled local film. The second tests the redundant home
catalogue after the latest header's check word is spoiled on the scratch disk.
No host files are served to the guest. No online site is tested by this script.
"""

import argparse
import hashlib
import os
import socket
import subprocess
import sys
import tempfile
import time
import wave
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from verify_image import BANK_LENGTH, HOME, Disk, home_catalogue, require, verify

TEXT = "你好霁明\n中文输入测试"
NOTE = "/home/sky/笔记.txt"


def until(condition, seconds=35):
    limit = time.monotonic() + seconds
    while time.monotonic() < limit:
        if condition():
            return
        time.sleep(0.15)
    raise RuntimeError(f"timed out after {seconds}s: {condition.__name__}")


class Machine:
    def __init__(self, work, dest, name):
        self.path = work / "monitor"
        self.path.unlink(missing_ok=True)
        self.log = dest / f"{name}.log"
        self.wav = dest / f"{name}.wav"
        self.dest = dest
        self.tmp = work
        self.sock = socket.socket(socket.AF_UNIX)
        self.sock.settimeout(7)
        env = os.environ.copy()
        if "QEMU_LIBDIR" in env:
            env["LD_LIBRARY_PATH"] = env["QEMU_LIBDIR"]
        cmd = [os.getenv("QEMU", "qemu-system-x86_64")]
        if "QEMU_BIOS_DIR" in env:
            cmd += ["-L", env["QEMU_BIOS_DIR"]]
        cmd += [
            "-machine",
            "pc",
            "-cpu",
            "max",
            "-m",
            "1536",
            "-accel",
            "tcg,thread=single",
            "-icount",
            "shift=0,sleep=on",
            "-rtc",
            "base=utc,clock=vm",
            "-vga",
            "std",
            "-drive",
            "file=scratch.img,format=raw,if=ide,index=0",
            "-audiodev",
            f"wav,id=snd,path={self.wav},out.frequency=48000",
            "-device",
            "AC97,audiodev=snd",
            "-netdev",
            "user,id=net,restrict=on",
            "-device",
            "e1000,netdev=net,romfile=",
            "-display",
            "none",
            "-no-reboot",
            "-serial",
            f"file:{self.log}",
            "-monitor",
            "unix:monitor,server=on,wait=off",
        ]
        self.errors = (dest / f"{name}-qemu.log").open("wb")
        self.vm = subprocess.Popen(
            cmd, cwd=work, stdout=self.errors, stderr=subprocess.STDOUT, env=env
        )

    def __enter__(self):
        try:
            until(self.path.exists, 12)
            self.sock.connect(str(self.path))
            self.prompt()
            self.wait_for("desktop displayed")
            self.wait_for("IPv4")
            return self
        except Exception:
            self.__exit__()
            raise

    def __exit__(self, *args):
        try:
            if self.vm.poll() is None:
                self.sock.sendall(b"quit\n")
                self.vm.wait(timeout=8)
        except (OSError, subprocess.TimeoutExpired):
            self.vm.terminate()
            self.vm.wait(timeout=5)
        finally:
            self.sock.close()
            self.errors.close()
        if not args or args[0] is None:
            require(self.vm.returncode == 0, "unexpected QEMU exit")
            self.status()

    def status(self):
        log = self.log.read_text(errors="replace") if self.log.exists() else ""
        if any(s in log for s in ("HALT", "PANIC", "JMFS commit failed", "web process terminated")):
            raise RuntimeError(f"guest failure, see {self.log}")
        return log

    def wait_for(self, marker, timeout=55):
        def check_serial():
            require(self.vm.poll() is None, "VM exited before " + marker)
            return marker in self.status()

        until(check_serial, timeout)

    def prompt(self):
        response = b""
        while not response.endswith(b"(qemu) "):
            chunk = self.sock.recv(8192)
            require(chunk, "disconnected monitor")
            response += chunk

    def cmd(self, cmd):
        self.sock.sendall((cmd + "\n").encode())
        self.prompt()

    def keys(self, *keys):
        for key in keys:
            self.cmd("sendkey " + key + " 48")
            time.sleep(0.14)

    def photo(self, name):
        time.sleep(0.7)
        self.cmd("screendump frame.ppm")
        with Image.open(self.tmp / "frame.ppm") as im:
            require(
                im.width >= 800 and im.height >= 600 and im.convert("L").getextrema()[1] > 210,
                "blank display",
            )
            im.save(self.dest / (name + ".png"))


def check_sound(path):
    with wave.open(str(path), "rb") as f:
        require(
            (f.getnchannels(), f.getframerate(), f.getsampwidth()) == (2, 48000, 2),
            "wrong audio format",
        )
        pcm = f.readframes(f.getnframes())
    require(len(pcm) >= 4 * 48000 and len(pcm) - pcm.count(0) > 12000, "silent or missing audio")
    print(f"AC97: {len(pcm) // 4} stereo frames; PCM SHA-256 {hashlib.sha256(pcm).hexdigest()}")


def check_file(path, break_header=False):
    with Disk(path) as disk:
        gen, entries = home_catalogue(disk)
        require(NOTE in entries, f"{NOTE} missing")
        content = disk.read(*entries[NOTE][:2]).decode("utf-8")
        require(content == TEXT, "incorrect note: " + repr(content))
        print(f"JMFS generation {gen}: {NOTE} = {content!r}")
    if break_header:
        # Deliberately limited to the private scratch copy in the new temporary directory.
        require(path.name == "scratch.img" and gen >= 2, "two generations required")
        with path.open("r+b") as f:
            offset = HOME + BANK_LENGTH * (gen & 1) + 16
            f.seek(offset)
            bitflip = bytes([f.read(1)[0] ^ 1])
            f.seek(offset)
            f.write(bitflip)
    return gen


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("disk", type=Path)
    parser.add_argument("results", type=Path)
    args = parser.parse_args()
    dest = args.results.resolve()
    dest.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="jm-", dir=dest.parent) as folder:
        tmp = Path(folder)
        img = tmp / "scratch.img"
        with Disk(args.disk) as disk:
            verify(disk, pristine=True)
            require(disk.map is None, "pass the raw image, not a registered VDI")
        subprocess.run(["cp", "--sparse=always", "--", args.disk, img], check=True)
        with Machine(tmp, dest, "first") as machine:
            machine.photo("desktop")
            machine.keys("f4", "ctrl-spc", *"nihao", "spc", *"jiming", "spc", "ret")
            machine.keys(*"zhongwen", "spc", *"shuru", "spc", *"ceshi", "spc")
            machine.keys("ctrl-s", *"biji", "spc", "ret")
            machine.photo("note")
            machine.keys("ctrl-spc", "f3")
            machine.wait_for("xdg shell window 3")
            machine.wait_for("SHM ")
            # Focus may become active before the first document has loaded.
            machine.wait_for("local media ready", 85)
            machine.keys("spc")
            machine.wait_for("playing-audio=1", 40)
            machine.wait_for("[PCM]")
            until(lambda: machine.wav.is_file() and machine.wav.stat().st_size > 460800, 45)
            machine.photo("local-media")
            machine.keys("alt-f4")
            machine.wait_for("sail status=0")
        check_sound(dest / "first.wav")
        generation = check_file(img, break_header=True)
        previous = check_file(img)
        require(previous + 1 == generation, "did not find the previous bank")
        with Machine(tmp, dest, "second") as machine:
            machine.wait_for(f"home generation {previous},")
            machine.keys("f2", "down", "ret")
            machine.photo("recovered")
        print("PASS: desktop, DHCP, Chinese text, local media/PCM, cold-boot JMFS recovery")


if __name__ == "__main__":
    main()
