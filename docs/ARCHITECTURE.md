# 霁明的执行路径

这个系统只有一颗虚拟 CPU。固件从原始扇区启动，`/bin/sky` 是由霁明内核加载的第一个用户态进程。WebKit 在客机内部运行，页面通过虚拟网卡获取；宿主工具只提供虚拟设备、采集画面和注入普通键鼠事件。

```text
BIOS → disk.asm → 64 位内核 → ELF /bin/sky（PID 1）
                              │
                              ├─ Dawn：桌面、窗口、文件、便笺、设置、监视器
                              ├─ AF_UNIX / SOCK_SEQPACKET：标题、地址、进度、控制命令
                              └─ Wayland / xdg-shell：输入、wl_shm、damage、frame
                                  ├─ /bin/sail  云帆       → WebKitNetworkProcess / WebKitWebProcess
                                  ├─ /bin/sail  放映室     → 独立的本地 HTML 媒体界面
                                  └─ /bin/sail  白板       → 独立的 Canvas 应用

网络：WebKit → GIO / TLS → BSD socket 兼容调用 → lwIP → E1000 → NAT
图像：WebKit 软件绘制 → SHM → Dawn 纹理 → Cairo / Pango → /dev/fb0 → VBE
声音：网页媒体 → GStreamer 解码、转换 → libgstjiming.so → /dev/pcm → AC97
```

## 引导、CPU 和虚拟内存

`boot/disk.asm` 是 BIOS 两阶段加载器。第一个扇区带 `55 aa` 和一个 0xDA 分区标记；其余 7 个扇区存放第二阶段。LBA 8 开始是扁平内核，按 32 KiB 批量读取，当前构建上限 512 KiB。第二阶段收集 E820 映射，尝试 1280×800、1280×720、1024×768、800×600 的 32 位 VBE 模式，开 A20，进入保护模式，拷贝到物理 1 MiB 后建立长模式页表。高半区入口在 `0xffffffff80100000`，内核的物理直映区始于 `0xffff800000000000`。这不是 UEFI、GRUB 或 Linux 引导协议。

`kernel/entry.asm` 和 `machine.c` 处理异常、时钟、中断、系统调用与用户态返回。`vm.c` 用引用计数管理 E820 可用区内的 4 KiB 页；本版页池只覆盖前 3 GiB。进程有独立地址空间。映射记录区分私有与共享、匿名与文件页，缺页时建立映射；`fork` 的私有可写页先共享，第一次写时复制。文件页缓存、`memfd`、Wayland 共享内存和显示设备映射复用这套机制。

`exec.c` 解析 ELF64 装载段、解释器、参数、环境和辅助向量；用户程序采用 amd64 System V / Linux x86‑64 用户态二进制接口，使用同架构的 glibc 动态装载器。Linux ABI 指调用约定和结构布局，**不是在虚拟机中再运行一个 Linux 内核**。这里的实现针对随盘程序，不是任意 Linux ELF 的通用运行环境。

`tasks.c` 使用单核轮转和约 4 ms 时间片。在用户寄存器上下文上记录可运行、等待 I/O、等待 futex 和定时睡眠等状态，唤醒后重新检查等待条件。切换时处理 FS/GS、浮点和 SIMD 状态；可用时使用 XSAVE/XRSTOR。实现了所需的 `clone`、`execve`、`wait`、信号、线程局部存储等子集。上限见 `k.h`：24 个进程、384 个任务、每进程 1024 个描述符和 8192 个映射区。

## 磁盘和 JMFS

`kernel/devices.c` 通过 PCI 识别 PIIX IDE，优先总线主控 DMA，失败后重置并退到 PIO。设备层拒绝向用户卷以外的扇区发出写入。`kernel/store.c` 中的磁盘扇区单位是 512 字节。

| 位置 | 内容 |
|---|---|
| LBA 0–7 | 两阶段引导器 |
| LBA 8 起 | 引导器直接读取的内核 |
| LBA 2048、2049 起 | `JMROOT1` 系统卷头、每项 512 字节的系统目录 |
| 8 MiB 至 512 MiB | 按 4096 字节对齐的系统文件实体 |
| LBA 1048576、1048968 | 两个 `JMHOME1` 目录槽，每槽 392 扇区，最多 384 条记录 |
| LBA 1049360 至盘尾 | 个人卷数据区，约 511.6 MiB；不支持碎片化单文件 |

每条记录包含字节长度、时间、起始 LBA、模式和绝对路径。`/home/` 中的持久节点（排除 `sky/.cache`）按提交代数保存。修改文件时先在空闲区写入新数据，写另一槽目录，刷新硬盘，再发布包含代数和 FNV‑1a 校验字的头并再次刷新。挂载时对两个目录槽分别核验，挑选有效且代数最大的一个。`tests/smoke.py` 会在临时副本上实际测试回退。**目录校验并不覆盖所有文件内容**；代际回退不是快照服务，也不能代替备份。连续区不足、目录槽已满或页池耗尽都可能令写入失败。下载大文件前应预留空间。

`/tmp`、`/run` 等运行时节点不持久化；部分 `/proc` 与 `/sys` 路径为兼容用户库而合成，不能据此判断宿主或客机的完整内核版本。`include/jm.h` 是本机设备约定。`/dev/events` 提供 PS/2 扫描码、相对指针和滚轮，`/dev/fb0` 映射线性帧缓冲，`/dev/pcm` 接受 48 kHz、双声道、小端有符号 16 位样本。

## 进程间通信与桌面

`ipc.c` 提供管道、Unix 域套接字、凭据、`SCM_RIGHTS` 传描述符、poll/select/epoll、eventfd 和 timerfd 的所需子集。`network.c` 是 E1000 与 lwIP raw API 的适配，使用 IPv4 TCP/UDP。等待虚拟网线连通后再启动 DHCP；超时按常见的单机 NAT 拓扑尝试 `10.0.2.15`、`10.0.2.2`、`10.0.2.3`。因此推荐默认 NAT，而不是直接桥接进实际局域网。TLS 和证书处理由客机用户库提供。

`desktop/surface.c` 使用 libwayland-server 做协议编解码和 SHM 缓冲校验；合成、焦点、输入和窗口归属由 Dawn 决定。依据内核通过 `SO_PEERCRED` 给出的 PID 将客户端绑定到对应窗口。提交时合并损伤矩形、复制到合成器自己的纹理再释放客户端缓冲。前景纹理尺寸不变且无菜单覆盖时，只在受影响矩形内更新屏幕；窗口重排等场景走完整合成。没有 X 服务器、宿主窗口映射或远程桌面。

`desktop/shell.c` 负责启动和回收子进程、切换焦点、拖动、隐藏、最大化、文件操作、设置和书签。`ui.c`、`paint.c` 绘制桌面。`pinyin.c` 使用静态拼音到候选词映射，支持中文逐音节和少量常用连拼；云帆的输入通过 WebKit 编辑命令插入，不靠修改页面脚本。它不是预测式输入法，也不读取现有网页表单值。

## 浏览器和多媒体

`browser/sail.c` 通过 GTK 3 建立无系统装饰的 Wayland 顶层；导航栏由 Dawn 绘制，控制通道格式见 `include/sail.h`。主窗口支持单页浏览、历史前进/后退、HTTPS、页内查找、书签、下载、缩放、媒体与全屏。白板和放映室使用同一套前端代码、不同进程和独立窗口，不共享主窗口的导航。并非完整多标签浏览器或通用 Wayland 桌面环境。

网络视频由页面自己的 JavaScript、MSE、WebKit 和 GStreamer 协作处理。没有提取站外直链、替换原播放器或通过宿主解码转发。`browser/pcm.c` 注册 GStreamer 音频 sink，`devices.c` 将 PCM 数据送入 AC97 输出描述符环。`SAIL_OBSERVE=1` 的测试版会定时读取 `currentTime`、`readyState`、`paused`、`muted`、`totalVideoFrames` 等属性；默认发布配置没有这个开关。帧数不是已显示帧率，播放进度也不是墙钟基准。

## 适用边界

它是用于虚拟机实验、源码阅读和验证的原型。没有 SMP、GPU 加速、Guest Additions、USB 平板指针、UEFI 引导、完整 POSIX 权限模型或浏览器安全沙箱；部分兼容入口返回固定值或不支持。网页与设备输入不是受安全审计的信任边界，随机源也不应作为生产级密钥来源。只在隔离虚拟机中处理非敏感内容。不要登录真实账户，也不要用它承担通用计算机或物理机的任务。
