#!/usr/bin/env python3
"""Read selected VirtualBox 7.2 settings for a registered JiMing guest.

No launch, VM changes, input, disk reads or screenshots. Uses only VBoxManage
showvminfo and getextradata. Does not print full settings, paths, IDs or MACs.
"""

import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path


def parse(output):
    # VBoxManage reports both key="value" and "key"="value". No shell or eval.
    fields = {}
    for line in output.splitlines():
        key, sep, value = line.partition("=")
        if sep:
            fields[key.strip('" ')] = value.strip('" ')
    return fields


def audit(data, summary, mode):
    """Return severity and actionable, privacy-preserving messages in screen order."""
    rows = []

    def test(ok, title, fix, blocking=True):
        status = "OK" if ok else ("FIX" if blocking else "NOTE")
        rows.append((status, title if ok else fix))

    def same(**kwargs):
        return all(data.get(k, "").lower() == v.lower() for k, v in kwargs.items())

    def number(name):
        value = data.get(name, "")
        return int(value) if re.fullmatch(r"[0-9]{1,8}", value) else 0

    test(
        same(firmware="BIOS", chipset="piix3", longmode="on", boot1="disk"),
        "BIOS / PIIX3 / x86-64，硬盘优先",
        "使用 64 位 x86 虚拟机、PIIX3、BIOS（关闭 EFI），第一引导项为硬盘。",
    )
    test(
        same(cpus="1", ioapic="on", acpi="on"),
        "1 个 CPU，ACPI、I/O APIC 已启用",
        "设置为 1 个 CPU，打开 ACPI 与 I/O APIC。",
    )
    memory = number("memory")
    test(
        memory == 2048,
        "2048 MiB 内存",
        f"内存 {memory or '未知'} MiB。推荐 2048 MiB；资源有限时可用 1024 MiB 测桌面。",
        False,
    )
    # Also handle renamed IDE controllers and additional controllers, if present.
    controllers = [
        data.get("storagecontrollername" + key.removeprefix("storagecontrollertype"))
        for key, kind in data.items()
        if key.startswith("storagecontrollertype") and kind.upper() == "PIIX4"
    ]
    test(
        any(n and data.get(n + "-0-0", "").lower().endswith(".vdi") for n in controllers),
        "PIIX4 IDE 主通道主设备已挂载 VDI",
        "将系统 VDI 挂到 PIIX4 IDE 的端口 0、设备 0，不用 SATA。",
    )
    test(
        same(graphicscontroller="vboxvga", accelerate3d="off") and number("vram") >= 32,
        "VBoxVGA，显存 ≥ 32 MiB，3D 已关闭",
        "推荐 VBoxVGA、32 MiB 显存，关闭 3D。",
    )
    test(
        any(l.partition(":")[2].strip() == "1280x800x32" for l in mode.splitlines()),
        "自定义显示模式 1280 × 800 × 32",
        "未确认 CustomVideoMode1=1280x800x32，桌面可能回退到较低分辨率。",
        False,
    )
    test(
        same(hidpointing="ps2mouse", hidkeyboard="ps2kbd"),
        "PS/2 键盘与鼠标",
        "选择 PS/2 键盘与鼠标，不用 USB 平板指针。",
    )
    test(
        same(nic1="nat", nictype1="82540EM", cableconnected1="on"),
        "网卡 1：82540EM / NAT，已接入虚拟网线",
        "如需联网，启用网卡 1，选 NAT、Intel PRO/1000 MT Desktop，并接入网线。",
        False,
    )
    test(
        same(rtcuseutc="on"),
        "硬件时钟采用 UTC",
        "将虚拟硬件时钟设为 UTC。时间不正确会影响证书校验。",
        False,
    )
    test(
        same(audio_out="on") and re.search(r"Controller:\s*AC97\b", summary, re.I),
        "ICH AC97，播放已开启",
        "未确认 ICH AC97 与音频播放。请在音频面板手动核对。",
        False,
    )
    test(
        data.get("audio", "").lower() not in ("", "null", "none"),
        "主机音频驱动非 Null",
        "Null 或未识别的主机音频驱动；要听声音请选择主机默认输出。",
        False,
    )
    test(
        same(audio_in="off", clipboard="disabled", draganddrop="disabled"),
        "音频输入、共享剪贴板与拖放已关闭",
        "建议关闭音频输入、共享剪贴板与拖放。",
        False,
    )
    return rows


def find_tool():
    # Prefer the installation path on Windows over the working directory.
    if os.name == "nt":
        for key in ("VBOX_MSI_INSTALL_PATH", "VBOX_INSTALL_PATH", "ProgramFiles"):
            if os.environ.get(key):
                root = Path(os.environ[key])
                if key == "ProgramFiles":
                    root = root / "Oracle" / "VirtualBox"
                if (root / "VBoxManage.exe").is_file():
                    return str(root / "VBoxManage.exe")
    return shutil.which("VBoxManage")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--vm", default="JiMing", help="registered virtual-machine name")
    parser.add_argument("--tool", help="absolute path to the installed VBoxManage executable")
    args = parser.parse_args()
    tool = args.tool or find_tool()
    if not tool:
        parser.error("找不到 VBoxManage，请用 --tool 指定安装目录内的可执行文件。")
    if not args.vm.strip() or args.vm.startswith("-"):
        parser.error("请用 --vm 指定已注册的虚拟机名称。")

    def query(command, *extra):
        result = subprocess.run(
            [tool, command, args.vm, *extra],
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            timeout=20,
            env={**os.environ, "LC_ALL": "C", "LANG": "C"},
        )
        if result.returncode:
            raise RuntimeError(command)
        return result.stdout.decode("utf-8", errors="replace")

    try:
        data = parse(query("showvminfo", "--machinereadable"))
        rows = audit(data, query("showvminfo"), query("getextradata", "CustomVideoMode1"))
    except (OSError, RuntimeError, subprocess.TimeoutExpired):
        sys.exit("无法读取配置。请确认 VirtualBox 的安装、注册名称和当前主机用户。")
    print("JiMing / VirtualBox   只读配置检查")
    for kind, text in rows:
        print(f"[{kind:4s}] {text}")
    errors = sum(k == "FIX" for k, _ in rows)
    notes = sum(k == "NOTE" for k, _ in rows)
    print(f"{errors} 项需核对，{notes} 项提示。仅检查选定配置，不验证启动、联网、播放或磁盘内容。")
    if errors:
        sys.exit(2)


if __name__ == "__main__":
    main()
