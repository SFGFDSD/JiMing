"""Assemble a read-only JiMing userland from a *whitelist*, never a distro image."""

from pathlib import Path
from hashlib import sha256
import os, shutil, subprocess, re

base = Path(__file__).resolve().parents[1]
work = Path(os.environ["O"])
root = work / "root"
sysroot = Path(os.environ.get("SYS", "/"))

lockhash = sha256((base / "tools/packages.lock").read_bytes()).hexdigest()
if (
    not (sysroot / ".jiming-prepared").is_file()
    or (sysroot / ".jiming-prepared").read_text().strip() != lockhash
):
    raise SystemExit("Missing or out-of-date userland sysroot; run make prepare")
arch = "x86_64-linux-gnu"
lib = Path("usr/lib") / arch
share = Path("usr/share")
plugins = lib / "gstreamer-1.0"


def put(dst, src=None, text=None):
    p = root / str(dst).lstrip("/")
    p.parent.mkdir(parents=True, exist_ok=True)
    if text != None:
        p.write_text(text)
        return p
    if src == None:
        src = sysroot / str(dst).lstrip("/")
    shutil.copyfile(src, p)
    shutil.copymode(src, p)
    return p


def apps():
    for name in ["sky", "sail"]:
        put("bin/" + name, work / name)
    put(plugins / "libgstjiming.so", work / "libgstjiming.so")
    put("etc/us.xkb", work / "us.xkb")
    put("etc/sky.env", base / "assets/sky.env")
    put("etc/fonts/fonts.conf", base / "assets/fonts.conf")
    put("etc/pinyin.txt", base / "assets/pinyin.txt")
    put("system/first-light.jpg", base / "assets/first-light.jpg")
    shutil.copytree(base / "assets/apps", root / "apps", dirs_exist_ok=True)
    put("media/sunrise.mp4", work / "sunrise.mp4")


def deps(exes):
    env = dict(os.environ, LD_LIBRARY_PATH=str(sysroot / lib))
    out = subprocess.run(
        ["ldd", *map(str, exes)], capture_output=True, text=True, env=env, check=True
    ).stdout
    missing = set(re.findall(r"(\S+) => not found", out))
    if missing:
        raise SystemExit("Missing dynamic libraries: " + str(missing))
    return {name: Path(p) for name, p in re.findall(r"\s(\S+) => (/\S+) \(0x", out)}


def build():
    if root.exists():
        shutil.rmtree(root)
    for name in [
        "bin",
        "lib",
        "lib64",
        "dev/shm",
        "proc/self/fd",
        "proc/self/task",
        "sys",
        "home/sky",
        "etc",
        "mnt",
        "tmp/cache",
        "tmp/fonts",
        "run",
        "media",
        "var/tmp",
        "usr/share",
        "usr/share/X11/xkb",
    ]:
        (root / name).mkdir(parents=True, exist_ok=True)
    apps()
    wk = lib / "webkit2gtk-4.1"
    executables = [root / "bin/sky", root / "bin/sail", root / plugins / "libgstjiming.so"]
    for name in [
        "WebKitNetworkProcess",
        "WebKitWebProcess",
        "WebKitGPUProcess",
        "injected-bundle/libwebkit2gtkinjectedbundle.so",
    ]:
        executables.append(put(wk / name))
    tls = lib / "gio/modules/libgiognutls.so"
    executables.append(put(tls))
    put(lib / "gio/modules/giomodule.cache", text="libgiognutls.so: gio-tls-backend\n")
    names = """coreelements playback typefindfunctions isomp4 videoparsersbad audioparsers openh264 faad audioconvert audioresample audiomixer volume videoconvertscale videorate videofilter videobox videocrop compositor autodetect app gio soup matroska vpx opus opusparse ogg vorbis theora wavparse mpg123 id3demux flac png jpeg gdkpixbuf subenc subparse adaptivedemux2 inter audiotestsrc videotestsrc rawaudioparse rawparse audiofx deinterlace aom""".split()
    for s in names:
        path = plugins / ("libgst" + s + ".so")
        if (sysroot / path).exists():
            executables.append(put(path))
    for name in ["libEGL.so.1", "libGLESv2.so.2"]:
        dll = sysroot / lib / name
        if dll.exists():
            executables.append(put(Path("lib") / arch / name, dll))
    files = deps(executables)
    for name, p in files.items():
        if not p.resolve().is_relative_to(sysroot.resolve()):
            raise SystemExit("Unpinned dependency: " + str(p))
        put(Path("lib") / arch / name, p)
    usr = sysroot / "usr"
    put("lib64/ld-linux-x86-64.so.2", usr / lib.relative_to("usr") / "ld-linux-x86-64.so.2")
    for p in (usr / "lib/locale/C.utf8").rglob("*"):
        if p.is_file():
            put("usr" / p.relative_to(usr), p)
    for name in ("Inter-Regular.otf", "Inter-SemiBold.otf", "Inter-Bold.otf"):
        put(share / "fonts" / name, sysroot / share / "fonts/opentype/inter" / name)
    put(share / "fonts/wqy-microhei.ttc", sysroot / share / "fonts/truetype/wqy/wqy-microhei.ttc")
    for name in ("DejaVuSans.ttf", "DejaVuSerif.ttf", "DejaVuSansMono.ttf"):
        put(share / "fonts" / name, usr / "share/fonts/truetype/dejavu" / name)
    xkb = "compat/accessx compat/basic compat/caps compat/complete compat/iso9995 compat/ledcaps compat/lednum compat/ledscroll compat/level5 compat/misc compat/mousekeys compat/xfree86 keycodes/aliases keycodes/evdev rules/evdev symbols/inet symbols/keypad symbols/pc symbols/srvr_ctrl symbols/us types/basic types/complete types/extra types/iso9995 types/level5 types/mousekeys types/numpad types/pc"
    for item in xkb.split():
        put(share / "X11/xkb" / item)
    for name in ("Asia/Shanghai", "UTC", "zone.tab"):
        put(share / "zoneinfo" / name)
    put("etc/localtime", usr / "share/zoneinfo/Asia/Shanghai")
    for name in [
        "mime.cache",
        "globs",
        "globs2",
        "magic",
        "aliases",
        "subclasses",
        "icons",
        "generic-icons",
        "types",
    ]:
        put(share / "mime" / name)
    for name in [
        "left_ptr",
        "pointer",
        "hand2",
        "xterm",
        "text",
        "default",
        "arrow",
        "crosshair",
        "wait",
        "watch",
        "progress",
        "help",
        "move",
        "not-allowed",
    ]:
        path = share / "icons/Adwaita/cursors" / name
        if (sysroot / path).is_file():
            put(path)
    put(share / "icons/Adwaita/index.theme")
    schema = share / "glib-2.0/schemas"
    (root / schema).mkdir(parents=True, exist_ok=True)
    subprocess.run(
        ["glib-compile-schemas", "--targetdir", root / schema, sysroot / schema], check=True
    )
    put(
        "etc/ssl/certs/ca-certificates.crt",
        text="".join(
            p.read_text().strip() + "\n"
            for p in sorted((usr / "share/ca-certificates/mozilla").glob("*.crt"))
        ),
    )
    for k, v in {
        "etc/hosts": "127.0.0.1 localhost sky",
        "etc/nsswitch.conf": "passwd: files\ngroup: files\nhosts: files dns",
        "etc/passwd": "sky:x:1000:1000:Sky:/home/sky:/bin/sky",
        "etc/group": "sky:x:1000:sky",
        "etc/hostname": "sky",
        "etc/machine-id": "894f8a60582344d68853f96a490ad790",
        "etc/services": "https 443/tcp\nhttp 80/tcp\ndomain 53/udp",
        "etc/os-release": 'NAME=JiMing\nID=jiming\nPRETTY_NAME="JiMing First Light"',
        "proc/cpuinfo": "processor\t: 0\nmodel name\t: Virtual x86-64\nflags\t: fpu tsc sse sse2",
        "proc/sys/kernel/osrelease": "6.1-abi",
        "proc/sys/vm/overcommit_memory": "1",
        "sys/devices/system/cpu/online": "0",
        "sys/devices/system/cpu/possible": "0",
        "sys/devices/system/cpu/present": "0",
    }.items():
        put(k, text=v + "\n")
    if os.environ.get("OBSERVE") == "1":
        with (root / "etc/sky.env").open("a") as f:
            f.write("SAIL_OBSERVE=1\n")
    print(
        "User libraries:",
        len(files),
        "system payload",
        sum(p.stat().st_size for p in root.rglob("*") if p.is_file()) // 2**20,
        "MiB",
    )


if __name__ == "__main__":
    build()
