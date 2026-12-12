# 霁明 / JiMing · 第三方组件、素材与源代码

## 哪些部分是本项目实现的

`boot/` 和 `kernel/` 中的引导、页表、线程与系统调用实现、磁盘与设备驱动、JMFS、套接字适配层，以及 `desktop/` 的窗口与合成策略、`browser/` 的浏览器前端与音频输出插件、`assets/apps/` 的本地应用和 `tools/` 的打包逻辑均随源码提供。网络协议栈主体是 lwIP，浏览器引擎是 WebKitGTK。霁明没有把 Linux 内核、某个现成发行版、现成桌面或现成浏览器可执行文件作为操作系统，也没有从零实现 WebKit、字体、编解码器或全部网络协议。

* **lwIP 2.2.1+dfsg1**：由 `tools/prepare.py` 单独获取并校验，TCP/IPv4、UDP、DHCP 等代码静态链接进内核。保留 [lwIP 许可](../licenses/lwIP.txt)，原始归档在 `https://deb.debian.org/debian/pool/main/l/lwip/lwip_2.2.1+dfsg1.orig.tar.xz`，SHA‑256 为 `83729c274c499d3348e9fbbe043a3113f3fa8953e7efddc7c21c7fcbb1f2b7b1`。
* **用户态二进制**：取自 Debian 13 amd64 的特定包，按文件白名单与 ELF 依赖复制；未改动这些共享库的机器码。主要包括 glibc、GTK 3、GLib、Cairo、Pango、libwayland、libxkbcommon、WebKitGTK / JavaScriptCore 2.54.3、GnuTLS、GStreamer、OpenH264、FAAD2、libvpx、libaom 等。许可证因库及其内部组件而异，含 LGPL、GPL、BSD、MIT 等；请以包的 `copyright` 和对应源码中的声明为准。动态库可通过修改打包清单、替换兼容构建并重建镜像来更换。编解码技术的专利或商业分发许可不由本说明授予。
* **字体及数据**：Inter、WenQuanYi Micro Hei、DejaVu、XKB 键表、Adwaita 指针、MIME、CA 根证书及时区资料取自相应 Debian 包。`assets/pinyin.txt` 由 `tools/mk_pinyin.py` 用 pypinyin 0.55.0 的单字读音生成并加入本项目词组；pypinyin 与 pinyin-data 的 MIT 声明见 `licenses/`。普通构建不需要运行这个可选生成器。
* **素材**：`assets/first-light.jpg` 是本项目生成的壁纸。`tools/dawn_movie.py` 基于该图逐帧绘制离线短片《晨航》，以振荡器和包络合成双声道音乐，构建主机上的 FFmpeg 负责封装和编码。播放器不含第三方视频文件。云帆的网络书签只是链接，不随包分发 B 站媒体流、账号、令牌或 Cookie。测试截图中的网页和标识归各权利人所有，不表示合作或授权。
* **宿主工具**：VirtualBox、QEMU、FFmpeg、GCC、binutils、NASM、开发头文件以及宿主诊断工具均不随虚拟机分发。构建时用 Linux 用户态头文件取得 ABI 的结构与常量，这不等于在客机中启动 Linux。

## 核对与获取来源

虚拟机包内 `Notices.zip` 收录二进制包的版权说明、Debian 常用许可全文、相关附加许可、两份锁表和下载脚本。解开后 `Notices/usr/share/doc/包名/copyright` 对应包内同一路径。三个 GCC 运行库的版权文件在 Debian 中指向版本一致的 `gcc-14-base`，这里保留完整文本。构建者可用 `make notices` 再生成。构建用包也列入，不代表整个包的所有文件都写入了客机。

* `tools/packages.lock`：每行是 SHA‑256、相对池路径、二进制包名、版本、来源包名、`runtime` 或 `build`。基础 URL 为 `https://deb.debian.org/debian/`；脚本也尝试第二个镜像和时间快照。
* `tools/sources.lock`：每行是 SHA‑256、相对池路径、来源包名、准确来源版本、字节数。按对应 `.deb` 的 `Source` 字段（含单独标注的来源版本）追溯至 **117 份 Debian `.dsc` 描述文件**。清单还包含 `.dsc` 的 `Checksums-Sha256` 段列出的上游归档、补丁或 Debian 打包文件。锁表不是声称所有源码已内嵌进 1 GiB 镜像。

在源码根目录或解开的 `Notices/` 下，使用 Python ≥ 3.11 和 curl：

```sh
python3 tools/fetch_sources.py --list
python3 tools/fetch_sources.py webkit2gtk glibc
# 如需全部对应源包，下载约 649 MB；不执行解包脚本，也不安装软件包
python3 tools/fetch_sources.py --all
python3 tools/fetch_sources.py --all --offline
# 在单个包的目录中可用 Debian 的 dpkg-source 解开来源
cd /var/tmp/jiming/sources/webkit2gtk
dpkg-source -x ./*.dsc
```

若设置 `JMDIR`，默认输出随之改变，也可用 `--dir` 指定。镜像站内容会变动；若个别文件下架，应按清单在 Debian Snapshot 查找并核对哈希，勿跳过校验。锁表校验用于一致性检查，不替代独立来源认证或数字签名验证。若计划重新分发二进制，请先逐项核对适用条款，随附相应许可、必要的完整对应源码和可重新链接的材料；这些下载指引本身不是对再分发合规性的保证。
