# 从源码到虚拟机

参考环境：Debian 13（trixie）amd64，GNU Make 4.3 以上、GCC、binutils、NASM、Python 3.11 以上。宿主与目标均为 x86‑64，不是跨架构工具链。内核用 freestanding 模式，用户程序需要 Debian 13 兼容的开发环境。预留约 4 GiB 工作空间；做多次副本和捕获时预留更多。**不要在正在使用的虚拟磁盘上运行生成器。**

## 1. 主机依赖

在自己的 Debian 13 开发机安装以下工具，或提供等效的无特权环境。之后的下载、解包、构建、验盘都不需要管理员权限。

```sh
sudo apt update
sudo apt install build-essential binutils nasm pkg-config python3 python3-numpy python3-pil \
  curl ca-certificates dpkg-dev tar xz-utils ffmpeg shared-mime-info \
  libglib2.0-dev libglib2.0-bin libcairo2-dev libpango1.0-dev libgdk-pixbuf-2.0-dev \
  libjpeg62-turbo-dev libexpat1 libffi8 qemu-system-x86 qemu-utils
```

`ffmpeg` 应支持 libx264、AAC 和 `rawvideo`。开发机不需要预装 WebKit、X 桌面或 VirtualBox；QEMU 只用于测试。`wayland-scanner`、xdg-shell 描述和 WebKitGTK 等开发文件由准备步骤解到工作目录。工具链、`glib-compile-schemas`、`update-mime-database` 和 FFmpeg 等宿主版本并未全部钉死；这里保证的是构建步骤可重跑，不宣称跨主机二进制逐字节相同。

## 2. 准备与编译

从包含 `Makefile` 的项目根目录运行。`JMDIR` 使用**无空格的独立绝对路径**，不要指向 `/`、系统目录或已有虚拟机。先准备、后编译，分两次调用 Make，避免在解包前展开源码通配符。

```sh
export JMDIR=/var/tmp/jiming
make prepare
make -j2 vbox notices
```

* `make prepare` 读取 `tools/packages.lock`，按 SHA‑256 验证 165 个 Debian 包及 lwIP 归档。下载目录是 `$JMDIR/cache/`，解包到 `$JMDIR/sys/` 和 `$JMDIR/lwip/`。只解出文件，不安装发行版、不执行包的维护脚本。支持 `python3 tools/prepare.py --dir "$JMDIR" --jobs 4`。缓存齐全后可用 `--offline` 重建。
* `make -j2 kernel` 构建汇编入口、内核、lwIP 对象和 BIOS 加载器。`make -j2 apps` 构建窗口服务器、Sail 客户端、PCM 输出插件、Wayland 协议代码和 XKB 键表。
* `make -j2 image` 生成离线影片，按白名单组装根目录。`tools/rootfs.py` 解析需要的共享库并拒绝不在锁定 sysroot 内的库。`tools/image.py` 直接写磁盘字节，不用 loop 设备、分区工具或宿主系统镜像。
* `make -j2 verify` 会重建**构建目录中的原始盘**，并检查 MBR、目录、范围与重叠、ELF 解释器和依赖、关键媒体及 TLS 文件、空白个人卷、正式版诊断开关。
* `make -j2 vbox` 在验盘后生成差分盘以外的独立动态 VDI，逐块读回并比较整个 1 GiB 逻辑盘的 SHA‑256。每次新建虚拟机都会产生新 UUID 和网卡 MAC。脚本不改宿主注册表，不调用 VBoxManage。不覆盖有运行记录、快照或校验不匹配的虚拟机目录。
* `make notices` 收集依赖许可。`tools/sources.lock` 和 `tools/fetch_sources.py` 用于另取第三方源码，见 [THIRD_PARTY.md](THIRD_PARTY.md)。

输出在 `$JMDIR/work/`：

| 文件 | 作用 |
|---|---|
| `kernel.elf`、`kernel.bin`、`boot.bin` | 带符号的调试文件、扁平内核和 4096 字节引导器 |
| `sky`、`sail`、`libgstjiming.so` | 三个本项目的用户态产物 |
| `root/`、`sunrise.mp4` | 系统卷来源、离线 H.264/AAC 样片 |
| `JiMing.img` | 1 GiB 原始稀疏盘，前半为系统，后半为个人卷 |
| `VirtualBox/JiMing.vbox`、`VirtualBox/JiMing.vdi`、`VirtualBox/SHA256SUMS` | 可整体复制到其他文件夹或机器的虚拟机 |
| `Notices.zip` | 第三方版权、许可和源码索引 |

先把 `VirtualBox/` 整个文件夹复制到构建目录之外，再注册副本。切勿同时在两个虚拟机中读写同一块盘。图像构建会初始化个人卷；把笔记保存在构建目录中再执行 `make image` 会丢失它们。需要全新工作树时更换 `JMDIR`，或在保留好个人副本后仅删除自己的 `work/`。

## 3. 复测

```sh
make -j2 smoke
python3 tools/verify_image.py "$JMDIR/work/VirtualBox/JiMing.vdi" --release --pristine --sha256
qemu-img compare -f raw -F vdi "$JMDIR/work/JiMing.img" "$JMDIR/work/VirtualBox/JiMing.vdi"
```

`tests/smoke.py` 用 QEMU TCG 的标准设备启动一个**稀疏盘副本**。它从 PS/2 送入按键，在便笺里写中文、保存、启动放映室、点播本地片，验收 WAV 样本。随后只在临时副本上翻转最新目录的校验字一位，检查上一代文件内容，第二次 BIOS 启动时确认内核确实挂载前一代。测试使用 `restrict=on`，不是外网或 B 站测试。日志、截图和音频在 `$JMDIR/work/checks/`。故意翻转后的 `invalid checksum` 警告是预期的。若 QEMU 不在标准前缀，脚本可读 `QEMU`、`QEMU_BIOS_DIR`、`QEMU_LIBDIR`。

如需人工测试 QEMU，在图形桌面中使用一块可写副本。按主机选 `pa`、`pipewire`、`sdl` 等实际支持的音频后端，或选择 `wav,id=aud,path=guest.wav,out.frequency=48000` 录制而不外放。

```sh
cp --sparse=always "$JMDIR/work/JiMing.img" ./my-jiming.img
qemu-system-x86_64 -machine pc -cpu max -m 1840 -smp 1 -vga std \
  -accel tcg,thread=single -icount shift=0,sleep=on -rtc base=utc,clock=vm \
  -drive file=my-jiming.img,format=raw,if=ide,index=0 \
  -netdev user,id=n -device e1000,netdev=n,romfile= \
  -audiodev pa,id=aud -device AC97,audiodev=aud -serial file:guest.log
```

使用打包的 VDI 副本时改成 `file=my-jiming.vdi,format=vdi`。`-icount` 是慢速软件模拟下的客机时钟策略，**客机视频进度不能当成宿主墙钟速度**。硬件加速 QEMU 可改用 `-accel kvm -cpu host -rtc base=utc` 并去掉 `-icount`；本次未验证该模式。

## 4. 只读验盘与诊断开关

不要对个人盘执行 `make verify`。请关闭虚拟机后，用 `python3 tools/verify_image.py /path/to/JiMing.vdi --list-home`。该脚本只读基础盘，不会合并快照。`--pristine` 只用于新盘，已用盘出现非空个人卷是正常现象。`tools/pcm_stats.py capture.wav` 输出采样数、时长、范围、RMS 和哈希。对尚未回写 RIFF 长度的 VirtualBox 调试录音副本加 `--live`。

正式版默认 `OBSERVE=0`。诊断构建 `make -j2 image OBSERVE=1` 只在该系统卷环境中加 `SAIL_OBSERVE=1`；可通过串口记录加载、部分 HTTP 状态、标题和定时读取的媒体状态。**不要在诊断版登录或打开私密页面**。重建正式版请显式回到 `OBSERVE=0`，并用 `--release` 核对。VirtualBox 交付配置不开串口、不写 WAV、不调慢时钟。

## 5. 制作启动 ZIP、检查与取回文档

`make -j2 vbox notices` 完成后，如需将这两项产物与快速指南装进**同一启动包**，请在本机另选一个不存在的 ZIP 路径：

```sh
python3 tools/bundle.py create "$JMDIR/work" ./my-jiming.zip
python3 tools/bundle.py check ./my-jiming.zip
```

`create` 将相对路径虚拟机、独立 VDI、两个文件的校验清单、UTF‑8 BOM / CRLF 指南和 `Notices.zip` 放入 `JiMing/` 子目录，然后重新读取整个压缩包。不允许把诊断盘、已写入个人数据的盘或更改的机器配置当作正式盘。若只校验已有发布包，直接用 `check`，可附 `--sha256` 和另行取得的 64 位十六进制摘要。会临时解出约 300 MiB 到系统临时目录；空间不足时可设置 `TMPDIR`。这是针对本项目当前格式与锁表的一致性检查，不能替代外部信任链。`check` 不需要构建依赖、QEMU 或 VirtualBox。

在**完全关机、无快照的独立盘副本**上，可以不用 VirtualBox 取回便笺或下载文件。Python 3.11 以上，无需安装 Python 第三方包。先列出名称，再显式提供一个新输出路径：

```sh
python3 tools/verify_image.py ./JiMing.vdi --list-home
python3 tools/export_file.py ./JiMing.vdi '笔记.txt' ./recovered.txt
```

只接收 `/home/sky/` 下可见的单个普通文件名，不接收目录、绝对路径和隐藏配置。不自动打开或执行导出的文件。导出以有效代数最大的目录为准，并显示字节数及 SHA‑256。快照链中的基础 VDI 不代表当前内容；需先通过虚拟机管理器取得当前状态的**完整独立克隆**，不要手动拼接差分盘。不要在虚拟机挂起或写盘时读取。

## 6. 无虚拟机的回归测试与异目录重建

```sh
python3 tests/test_offline.py
# 已安装 VirtualBox 且已注册时才运行下面的只读检查：
python3 tools/vbox_check.py --vm JiMing
```

第一项只需 Python 标准库。它在临时目录创建小型动态 VDI 测试数据，不挂个人盘；覆盖稀疏映射边界、错误块表、差分盘拒绝、两代个人目录选取、校验与结构回退、文档导出不覆盖已有文件、制盘目标保护及虚拟机配置解析。第二项检查已经注册的虚拟机参数，不启动或改动虚拟机。参见 [VirtualBox 复测](VIRTUALBOX.md)。

异目录重建时，使用相同的宿主工具版本、环境和 `SOURCE_DATE_EPOCH`（默认 `1797033600`）。只需复制通过校验的 `cache`，不能复用之前的 `work` 或 `sys`。以下示例在项目源码根目录运行，`JMDIR` 指向第一次构建目录。`original` 与 `second` 只是主机上的独立构建目录，不是正在使用的用户虚拟机。

```sh
original="$JMDIR"
second=$(mktemp -d)
cp -a "$original/cache" "$second/cache"
(
  unset O SYS LW
  export JMDIR="$second"
  python3 tools/prepare.py --dir "$JMDIR" --offline
  make -j2 vbox notices OBSERVE=0
)
cmp "$original/work/JiMing.img" "$second/work/JiMing.img"
qemu-img compare -f raw -F vdi "$second/work/JiMing.img" "$original/work/VirtualBox/JiMing.vdi"
sha256sum "$second/work/JiMing.img"
```

lwIP 的断言会带上 `__FILE__`。为匹配首发镜像，Makefile 用 GCC 的 `-fmacro-prefix-map` 固定这些字符串的前缀，不从该前缀读取任何文件。本轮在同一台主机另换源码目录和构建目录，`cmp` 确认从引导扇区到盘尾逐字节相同；首发逻辑盘 SHA‑256 为 `7c00b0d850be9df277012ca317ed3ce85dd3920c317d2b498e9600fd86b46d76`。这不要求 VDI 外层标识或 ZIP 完全相同，也不能保证其他版本的 FFmpeg、字体工具、编译器或宿主环境产生相同机器码和媒体内容。
