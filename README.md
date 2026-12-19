# 小米 12X（`psyche`）HakiOS（iOS 16.5）移植项目

基于 [HakiOS](https://github.com/oosexgang/hakios-xnu-kernel)（XNU `xnu-8796.121.2` + iOS 16.5 `20F66` 用户态）与 [hakios-xiaomi-munch](https://github.com/thyids/hakios-xiaomi-munch) 为 **小米 12X（`psyche`，2112123AC / 2112123AG，骁龙 870 / SM8250-AC，8 GiB RAM，256 GB UFS 3.1）** 打造的**脱机双系统 iOS 16.5** 移植仓库。

## 核心亮点

- **100% 脱机 UFS 独立双系统（槽 B + `sda37` `darwin`）**：开机/重启约 15 秒直进 iOS 16.5 桌面，无需连接电脑；**槽 A 原版安卓（`boot_a` + `sda36`）100% 完好未动**，随时在 Fastboot 执行 `fastboot set_active a && fastboot reboot` 秒回安卓。
- **真实日志型 HFS+ 持久化硬盘（`var_hfs=ufs_darwin_data`）**：将 `sda37` 后段约 **6.21 GiB**（14.0 GiB `darwin` 分区中）格式化并挂载为真实 HFS+ `/private/var` 卷，Wi-Fi 密码、系统设置、应用数据与已装 IPA 实时直写硬盘，重启不丢。
- **哈曼卡顿对称双扬声器 + ADSP + 麦克风**：适配 SM8250 ADSP 与双路 **Cirrus Logic CS35L41** 功放（`adsp=1 adsp_umi=1 sound=4 mic=4`）。
- **意法半导体 ST FTS 触控驱动**：移植并适配小米 12X 的 ST FTS SPI 触控（`devices/psyche/drivers/input/hakios.psyche_touch.c`，`st_fts_l3a.ftb`，支持十指触控）。
- **Apple Mobile Device USB（`VID_05AC&PID_12A8`）与 Windows 爱思助手直连**：`lockdown-usb` 完整兼容 Windows 26 位数字 `SystemBUID` 与 `HostCertificate`/`RootCertificate` TLS 1.2 双向认证，支持爱思助手识别、AFC 文件传输及 `installation_proxy` 应用安装/卸载/查询。
- **原生免证书本地「IPA安装器」（`HakiInstaller.app`）**：内置原生 UIKit 本地 `.ipa` 扫描列表与 `127.0.0.1:62099` 本地 root 安装服务（`devices/psyche/tools/haki-installer.m`），无需电脑、无需证书、无需软件源，直接在手机上脱机安装已砸壳/开源 `.ipa` 并自动持久化。
- **默认简体中文 + Sileo 越狱环境**：开机直接进入简体中文界面，内置 Procursus rootless 越狱与 Sileo，并自动在 `dpkg/status` 注入虚拟 `firmware 16.5` 依赖记录。

## 硬件适配进度（小米 12X 真机实测）

| 模块 | 状态 | 说明 |
|---|---|---|
| 脱机 UFS 启动 | 正常 | `boot_b`（1.92 MiB `BootShim + SILICIUM_UEFI.fd + loader.efi`）直接从 `darwin` LBA `1,500,000` 加载 49 MiB `XNUP` 载荷，绕过 SM8250 ABL <20 MiB gzip 限制 |
| 屏幕与背光 | 正常 | 1080×2400 @ 60 Hz AMOLED，DSI0 DCS `0x51` 物理调光（`panel=2 fb_backlight=1`） |
| 触控 | 正常 | STMicroelectronics ST FTS（QUP0 SE4 SPI，`devices/psyche/drivers/input/hakios.psyche_touch.c`） |
| CPU 与温控 | 正常 | 8 核 Kryo 585 全开 + 动态调频（`cpufreq=1`）+ 温度传感器（`thermal=1`） |
| GPU 渲染 | 正常 | Adreno 650（Mesa freedreno OpenGL ES，`gpu=1`） |
| 音频与麦克风 | 正常 | 哈曼卡顿双 CS35L41 扬声器 + SM8250 ADSP 语音与录音（`adsp=1 adsp_umi=1 sound=4 mic=4`） |
| Wi-Fi 与蓝牙 | 正常 | QCA6390 PCIe0 Wi-Fi + QUP0 SE6 蓝牙（`wifi=1 munch_bt=4`） |
| 手电筒 | 正常 | 控制中心闪光灯多档亮度调节（`munch_torch=3`） |
| 电池与充电 | 正常 | TI bq27z561 电量计 + PM8150B 充电管理（`battery=1 munch_charge=1`） |
| 持久化存储 | 正常 | 6.21 GiB 日志型 HFS+ 真实磁盘（`ufs=2 ufs_write=1 var_hfs=ufs_darwin_data`） |
| USB 与爱思助手 | 正常 | `usb_gadget=3` + `lockdown-usb`（`05AC:12A8`，Windows 配对、TLS 1.2、AFC、IPA 推送安装） |
| Sileo 与本地 IPA | 正常 | Procursus rootless + `HakiInstaller.app`（支持已砸壳/开源 UIKit 应用；不支持 FairPlay `cryptid=1` 加密包及依赖 Metal 的 Flutter 新版应用） |
| 蜂窝网络 / AirDrop | 不支持 | QCA6390 无苹果私有 AWDL 协议；无苹果 Secure Enclave / FairPlay 硬件 |

## 分区布局（256 GB UFS LUN 0，4096 B LBA）

- **`boot_a` + `sda36`（Android `userdata`，F2FS）**：原版安卓系统与数据，全程零改动。随时在 Fastboot 执行 `fastboot set_active a && fastboot reboot` 切回安卓。
- **`boot_b`**：1.92 MiB HakiOS UEFI + `loader.efi` 启动镜像。
- **`sda37`（`darwin`，14.0 GiB，共 `3,671,035` 块）**：
  - 块 `0 .. 675,395`：只读 `system.apfs`（iOS 16.5 系统卷）
  - 块 `1,500,000 .. 1,512,630`：`XNUP` 启动载荷（`hakios-kernel` + `root.apfs` + ADSP 固件引导卷）
  - 块 `2,042,368 .. 3,671,034`：6.21 GiB 日志型 HFS+ `/private/var` 数据卷（`ufs_darwin_data`，由 `DARWIN_BLOCKS=3671035 python3 tools/mkdatavol.py datavol-14g.simg` 生成）

## 仓库目录说明

- `devices/psyche/`：小米 12X 专属驱动（ST FTS 触控、bq27z561 电池、USB/lockdown、`HakiInstaller.app`）、内核配置与 UEFI 平台代码
- `xnuloader/loader.c`：支持直接从 `darwin` 分区 LBA `1,500,000` 加载载荷，并自动初始化 DWC3 USB 移交给 XNU
- `tools/mkdatavol.py`：生成适配 `sda37` 的稀疏 HFS+ 日志数据卷镜像
- `.github/workflows/`：云端编译内核、`loader.efi`、`lockdown-usb` + `HakiInstaller.ipa` 及 `datavol-14g.simg` 的 GitHub Actions 工作流

## 版权与免责声明

本仓库**仅包含开源代码与构建脚本**，不包含任何受版权保护的二进制文件：
- 不包含任何 Apple iOS 系统文件、IPSW、`system.apfs` 或 dyld 共享缓存（请自行从官方渠道获取 iPhone X iOS 16.5 `20F66` IPSW）。
- 不包含任何高通或小米专有固件（请使用 `devices/psyche/pull-firmware.sh` 从你自己的小米 12X 提取）。
- 不包含任何个人序列号、密钥或隐私数据。

## 致谢与援引项目

- [HakiOS (`oosexgang/hakios-xnu-kernel`)](https://github.com/oosexgang/hakios-xnu-kernel) — XNU 内核与用户态基础框架
- [hakios-xiaomi-munch (`thyids/hakios-xiaomi-munch`)](https://github.com/thyids/hakios-xiaomi-munch) — 同平台 SM8250-AC（Redmi K40S / POCO F4）HakiOS 移植基线
- [Mu-Silicium (`Project-Silicium/Mu-Silicium`)](https://github.com/Project-Silicium/Mu-Silicium) — 高通 SM8250 UEFI 引导固件框架
- [UniXNU-psyche (`C4i-0825/UniXNU-psyche`)](https://github.com/C4i-0825/UniXNU-psyche) — 本机前期 UniXNU 硬件验证与 ST FTS 触控带起仓库
