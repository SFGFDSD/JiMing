## 霁明 JiMing · First Light

一套面向 x86-64 虚拟机的实验操作系统。包含自研 BIOS 引导器和内核、Dawn 中文桌面、云帆浏览器、离线拼音、便笺、文件管理器、白板与放映室。网页引擎使用 WebKitGTK，媒体处理使用 GStreamer。

**想直接运行，请下载下方 Assets 中的 `JiMing-FirstLight-VirtualBox.zip`。** `JiMing-FirstLight-Guide.pdf` 是中文图文指南。自动生成的 `Source code` 是源码，不含虚拟硬盘。

1. 在 Intel / AMD 64 位电脑上安装 VirtualBox 7.2 系列，完整解压启动包到可写目录。
2. 打开 `JiMing/JiMing.vbox` 并启动。保持同目录下的 `JiMing.vdi`，无需 ISO 或导入 OVA。
3. F4 打开便笺，Ctrl + 空格切换中文；F3 播放离线样片；F1 打开浏览器。建议先试本地片，再测试网络。
4. 保存文档后，从右上角电源菜单选择“保存并关机”。

默认 1 个虚拟 CPU、2048 MiB 内存。网站兼容性与性能因主机、网络和站点策略而异。实验系统的沙箱和权限隔离不完整，请勿登录真实账号、支付或存放敏感数据。不要写入物理磁盘。

**附件校验值**（SHA-256，解压前核对）：

```text
011bbe48e92a2d8591cd9e0e034f9a4b93f881858668ecfab10c95cedad3f440  JiMing-FirstLight-VirtualBox.zip
99ed7e2eb66fee4c70eb593c45bd11aeb440a04cad53e79df3cde9812a70e43f  JiMing-FirstLight-Guide.pdf
```

启动包保留 `Notices.zip`。第三方组件的许可和源码信息见仓库 `docs/THIRD_PARTY.md`。
