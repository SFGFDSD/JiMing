# 用 VirtualBox 复核霁明

## 在自己的电脑上运行

先读 [快速上手](START-HERE.txt)。使用普通 Intel / AMD 64 位主机与 VirtualBox 管理器即可，**不需要 SDK、QEMU、Linux 主机或下面的调试设置**。请完整解压并添加 `JiMing.vbox`，不要选“导入 OVA”。不要让两个实例同时使用同一块可写磁盘。

**推荐先测桌面、离线片，再测联网。** 这样能分清是播放器、声音设备、网络还是站点的问题。

1. 启动后看见日出标记和带 Dock 的桌面。按 F4 试打中文，保存笔记，右上角“保存并关机”。重启后按 F2，选中文档按回车。正文和文件名都应该不变。
2. 按 F3，等放映室加载好，点击画面或按空格。看小船位置与进度变化，听内置音乐。按 F6 查看 PCM 计数，再过几秒对照。计数增加说明客机向声卡写了数据，不能单凭它断定主机扬声器有声。可在 F7 看桌面音量，检查播放器静音、VirtualBox 播放开关、主机所选输出设备。用 Alt+F4 关闭不再需要的窗口。
3. 在 F6 查看网卡地址。默认配置为 82540EM + NAT；不要用桥接代替。先用 F1 浏览器访问非敏感的 `https://example.com/`。若失败，先检查虚拟网线、时钟与主机网络。不要忽略证书错误。
4. 最好另一次冷启动测试站内视频，不打开其他音源。从桌面顶栏点“书签 → 泰山日出 · 哔哩哔哩”，不是 F3 的本地片。等总时长出现、按播放，观察原播放器的画面、进度、暂停和恢复。同步检查真实听感和 F6 计数。封面、HTTP 206、加载动画或单帧截图都不等于在播放。若看到登录或验证提示，请勿输入账户信息。F8 只打开站点首页。
5. 需要记录时，记下主机 CPU 与系统、VirtualBox 版本与执行方式、内存、网络、是否调钟、客机页面进度与主机经过时间。只保存不含隐私的画面。软件解释器和硬件虚拟化不能混记。参考 [实测与限制](TESTING.md)。

## 只读配置检查（可选）

安装 Python 3.11 以上，用运行 VirtualBox 的同一主机用户，在**源码包**目录执行：

```sh
python3 tools/vbox_check.py --vm JiMing
```

Windows 可用 `py -3 tools\vbox_check.py --vm JiMing`。若程序不在 PATH，可另加 `--tool "C:\Program Files\Oracle\VirtualBox\VBoxManage.exe"`。若已改名，把 JiMing 换成实际注册名称。脚本只调用 `showvminfo` 和 `getextradata`，不启动、改配置、读客机文件、抓屏或上传。`FIX` 为应核对的设备配置，`NOTE` 为推荐值或无法确认的项目，可能受版本、语言或自定义命名影响。**没有异常也不说明虚拟机实际启动过**，硬件虚拟化可用性、宿主剩余内存、磁盘内容和站点访问需要另测。

* 默认要求 2048 MiB 内存。若在 BIOS 前遇到 `VERR_NO_MEMORY`，先释放宿主内存，或关机后给测试副本设为 1024 MiB 试桌面。改 RAM 不会把 1 GiB 的逻辑盘变大。
* 关注 BIOS 而非 EFI、PIIX3、单核、I/O APIC、PIIX4 IDE 主盘、VBoxVGA、PS/2。低分辨率时可在**关机状态**设 `VBoxManage setextradata JiMing CustomVideoMode1 1280x800x32`。
* 同 UUID 冲突时先备份整台虚拟机，移除旧注册而不是删除文件。用管理器做完整克隆，或在仅有一台同 UUID 机器的环境下添加。不要通过编辑二进制头等方式改 ID。
* 虚拟机使用后，不要对它运行制盘、重新打包或原厂哈希比对。关机后可用 `tools/verify_image.py` 只读检查独立盘，`tools/export_file.py` 取回文档。快照和差分链需先做独立完整克隆。

## 仅开发复测：7.2.22 Linux SDK 与 IEM

这是无硬件虚拟化条件下的实验路径，不是对日常配置的建议。实测使用 Oracle VirtualBox 7.2.22 r175245（linux.amd64），对应版本的 SDK，`VBoxRT.so` 和 SDK 的 C 语言胶水代码。`tests/vbox_session.c` 是一个无窗口的宿主前端，不是虚拟机实现；它调用 VirtualBox 的注册机接口、`IConsole_PowerUp` 和事件循环。它依赖该版本的 `RTR3InitExe`，这是内部运行时入口，并非跨版本可移植保证。该前端拒绝非 Interpreter 测试机。虚拟机仍由 VirtualBox 本身执行，不能由此报告为 VT-x / AMD-V 验证。

以下为等效的命令示例。**只在隔离的、可丢弃的实验环境里使用一份单独解压、已注册、已关机的副本。** 假设其中只注册了这台名为 `JiMing` 的测试机。不要把这些修改应用于自己的日用虚拟机。不要用管理员权限运行前端。`SDK` 指向解开后含 `bindings/` 的目录，`VB` 指向本机匹配版本的已安装运行库目录。

```sh
SDK=/path/to/sdk
VB=/usr/lib/virtualbox
C="$SDK/bindings/c"
LAB=$(mktemp -d)
mkdir "$LAB/wav"
for part in session pointer; do
  gcc -O2 -I"$C/glue" -I"$C/include" "$C/glue/VBoxCAPIGlue.c" \
    "tests/vbox_$part.c" -ldl -o "$LAB/jm-$part" \
    -Wl,-rpath,"$VB" -L"$VB" -l:VBoxRT.so
done
VBoxManage modifyvm JiMing --vm-execution-engine=interpreter --memory=1024 \
  --audio-driver=null --uart1 0x3f8 4 --uart-mode1 file "$LAB/guest.log"
"$LAB/jm-session" JiMing
```

首次和第二次笔记测试使用上面等效的 VM 参数、早期版本的 SDK 前端，未刻意调慢客机时钟。第三次测试在关机状态，**先**设置以下额外项，**再**运行新版 `jm-session`。使用新的空 WAV 目录和串口文件，避免覆盖上一次结果。键值是此特定版本的诊断选项，不保证其他版本生效。

```sh
VBoxManage setextradata JiMing VBoxInternal/TM/WarpDrivePercentage 3
VBoxManage setextradata JiMing VBoxInternal2/Audio/Debug/Enabled 1
VBoxManage setextradata JiMing VBoxInternal2/Audio/Debug/PathOut "$LAB/wav"
VBoxManage setextradata JiMing VBoxInternal/Devices/ichac97/0/Config/DebugEnabled 1
VBoxManage setextradata JiMing VBoxInternal/Devices/ichac97/0/Config/DebugPathOut "$LAB/wav"
```

在第二个终端可用 `VBoxManage controlvm JiMing screenshotpng frame.png` 获取一帧。只在测试副本、确认焦点和画面后，使用 `VBoxManage controlvm JiMing keyboardputscancode 3d bd` 输入 F3。等串口 `local media ready (document)` 和播放器画面出现后，用 `keyboardputscancode 39 b9` 送入空格。串口和画面有延迟，不要连续发送。

`tests/vbox_pointer.c` 是只针对**运行中的 Interpreter 测试机**的鼠标辅助程序，从另一个终端运行，需把 `LAB` 设为上面同一个临时目录。`"$LAB/jm-pointer" JiMing move 40 -20` 用 SDK 的 `IMouse::putMouseEvent` 将客机鼠标相对右移 40、上移 20，**不点击**。先用截图确认指针实际落点，再单独执行 `"$LAB/jm-pointer" JiMing click` 左击一次。相对输入可能合并或丢失，请不要盲点。使用右上角电源菜单“保存并关机”，等待 `PoweredOff`。不要提前关闭 SDK 事件循环。每轮保留 `Logs/VBox.log` 及对应 UART 的独立副本。菜单可能在按下鼠标时就执行关机；若松开事件报错，不要重试点击，请先确认是否已到 `PoweredOff`。

`VBox.log` 的 `Audio: Opened file` 和 `Audio: Acquired stream config` 表示对应的流名与实际文件名，编号未必固定。Null 驱动本身可能只有文件头。对**同一轮、同一采样窗口**的 DMA 读取端、输出调试端分别运行：

```sh
python3 tools/pcm_stats.py "$LAB/wav/ac97DMAReadSD1-0.wav" --timeline dma.csv
python3 tools/pcm_stats.py "$LAB/wav/DrvAudioPlay-4.wav" --timeline output.csv
```

这些是示例文件名。若是运行中复制且 `data` 块长度尚未回写的副本，附加 `--live`。对于本轮遇到的另一种情况（关机后两处长度仍为零、末尾追加准确的 RIFF 长度和数据长度），工具会检查并标注 `vbox_riff_lengths_at_eof`，不会把这 8 字节算作 PCM。必要时按每通道的帧数用 `--start-frame N --frames M` 限定**相同窗口**，记录选取依据。比较 `pcm_sha256`、`stereo_frames`、`s16_nonzero` 与 RMS；`capture_sha256` 还包括容器头。不要为得到吻合结果删除不匹配的样本。与媒体相关的测试只在本地进行，勿分享受保护的录音、登录码、带参数的地址或浏览历史。

### 验证波形是不是内置配乐

如果本次只播了《晨航》，可用 NumPy 把 DMA 采样与同一次构建中、编码前的原始配乐作比较。不能把这个脚本用于确认某个站点来源。`melody.wav` 是生成内置 MP4 时产生的中间文件，不是从网站提取的音频。

```sh
python3 tests/score_match.py "$JMDIR/work/melody.wav" "$LAB/wav/ac97DMAReadSD1-0.wav"
```

两个输入均须为每声道 48 kHz、16 位、立体声且 `data` 块在末尾的 WAV。对运行中复制出的、块长为零的捕获副本可加 `--live`；不要直接读取正在增长的文件。脚本先报告不平移的左右声道 Pearson 相关系数，再用最初 5 秒的单声道均值互相关在 ±4096 帧范围内估计**一个**固定偏移，按这个偏移比较两声道的全部交叠时间，列出首尾未交叠的帧数，不改变采样率或中途调整时轴。`reference_minus_capture_index=1024` 表示第一个采样帧与参考曲的第 1024 帧对齐（从 0 开始）。相关性表示波形相似程度，不是百分制音质、画面同步、系统延迟或扬声器听感。
