# 霁明 JiMing · First Light

**面向 x86-64 虚拟机的实验操作系统** · BIOS 引导 · 自研内核 · 中文桌面 · 网页与影音

霁明取“雨过天晴、天光初现”之意。虚拟机从硬盘的第一个扇区启动，进入霁明内核，再由内核装载 Dawn 桌面。网页由客机内的 WebKitGTK 渲染，GStreamer 负责媒体解码，声音通过虚拟 AC97 声卡输出。

[快速上手](docs/START-HERE.txt) · [系统结构](docs/ARCHITECTURE.md) · [从源码构建](docs/BUILD.md) · [实测与限制](docs/TESTING.md) · [第三方说明](docs/THIRD_PARTY.md)

![霁明 First Light 从正式盘启动的 Dawn 桌面，VirtualBox 客机截图，1280×800](docs/desktop.webp)

## 想直接运行？

在本仓库的 **Releases → Assets** 中找 `JiMing-FirstLight-VirtualBox.zip`。若版本页还没有该附件，可按 [构建说明](docs/BUILD.md) 自行制盘。绿色 **Code → Download ZIP** 和自动生成的 **Source code (zip)** 都是源码，不含可启动磁盘。

1. 准备 Intel / AMD 64 位主机与 VirtualBox 7.2 系列。推荐启用 VT-x 或 AMD-V。
2. 完整解压启动包到可写目录。打开 `JiMing/JiMing.vbox`，或在管理器里用“添加”选择它。保持 `JiMing.vdi` 与它同目录，无需 ISO。
3. 启动后按 **F4** 打开便笺，按 **Ctrl + 空格** 切到中文。输入 `nihao`，空格确认，再输入 `jiming`，空格确认。按 **Ctrl + S**，首次保存时输入文件名，再按回车。
4. 从右上角电源菜单选择“保存并关机”。再次开机，按 **F2** 选取刚才的文档，按回车重新打开。

> **仅用于隔离虚拟机实验。** 浏览器未启用 Linux 沙箱，内核权限隔离尚不完整。请勿登录真实账号、输入密码或支付资料，也不要把镜像写入物理磁盘。

## 桌面上可以做什么？

| 入口 | 功能 |
| --- | --- |
| **F1** 云帆 | Ctrl + L 输入网址，Ctrl + D 收藏，Ctrl + B 打开书签，Ctrl + F 页内查找。输入网址前切回英文。 |
| **F2** 文件 · **F4** 便笺 | 创建、重命名和打开 UTF-8 文档；个人卷跨重启保留。 |
| **F3** 放映室 | 播放内置的 20 秒短片《晨航》。空格暂停或继续，M 静音，左右方向键跳转。 |
| **F6** 监视器 · **F7** 设置 | 查看 IP、内存、线程和 PCM 帧数；调整音量和壁纸。 |
| **F8** 网站 · **F10** 白板 | 打开哔哩哔哩首页；在白板画线、撤销并保留画布。 |
| **F9** 桌面 · **F11** 全屏 | 显示桌面，或切换网页和媒体窗口的全屏状态。 |

先按 F3 试本地播放。要测试联网视频，等网卡连通后，从桌面顶栏选择 **书签 → 泰山日出 · 哔哩哔哩**，等原网页播放器出现时长再点播放。网络、站点策略和访客限制都可能影响结果。内置片与网页视频是两项独立测试。

## 源码从哪里读起？

| 目录 | 入口与实现 |
| --- | --- |
| [boot](boot/) | BIOS 两阶段引导、E820、VBE、进入 64 位模式 |
| [kernel](kernel/) · [include](include/) | 页表、进程与线程、ELF64、系统调用、JMFS、IDE、PS/2、E1000、AC97 |
| [desktop](desktop/) | Dawn 的 Wayland SHM 合成、窗口交互、中文输入法与桌面应用 |
| [browser](browser/) | 云帆浏览器前端、WebKitGTK 集成、GStreamer 声音输出插件 |
| [assets](assets/) | 壁纸、拼音词表、起始页、放映室和白板 |
| [tools](tools/) · [tests](tests/) | 固定版本的依赖清单、制盘、校验、导出和自动测试 |

本项目在 AI 辅助下开发。客机运行霁明内核，不启动 Linux 内核；它实现了随盘程序需要的 Linux x86-64 用户态 ABI 子集。网络协议栈复用 lwIP，绘图使用 Cairo、Pango 和 libwayland，网页与媒体复用 WebKitGTK、GStreamer 及相关开源库。它不是通用 Linux 兼容层，也没有从零重写浏览器引擎。

## 开发与复测

只跑宿主工具的 10 项离线测试，需要 Python 3.11 以上，不需要虚拟机：

```sh
python3 tests/test_offline.py
```

在 Debian 13 amd64 上按 [BUILD.md](docs/BUILD.md) 装好宿主依赖，使用全新的构建目录：

```sh
export JMDIR=/var/tmp/jiming
make prepare
make -j2 vbox notices
make -j2 smoke
```

虚拟机位于 `$JMDIR/work/VirtualBox/`，请将整个目录复制到构建目录外再使用。构建目录中的磁盘不是保存个人文件的地方。

- [VirtualBox 设置与故障排查](docs/VIRTUALBOX.md)
- [实测环境、网页播放与已知限制](docs/TESTING.md)
- [First Light 版本说明与启动包校验值](docs/RELEASE.md)

## 许可和来源

第三方组件按各自的条款使用，详见 [第三方说明](docs/THIRD_PARTY.md) 与 [licenses](licenses/)。虚拟机包中的 `Notices.zip` 包含版权说明与源码定位信息。仓库公开可读不等同于已对所有代码和二进制授予统一的开源许可。重新分发前请核对相应的授权及源码提供要求。
