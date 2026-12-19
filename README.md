# HakiOS for Xiaomi 12X (`psyche`)

**HakiOS (XNU `xnu-8796.121.2` + iOS 16.5 `20F66`)** port for **Xiaomi 12X (`psyche`, 2112123AC / 2112123AG)** — Qualcomm Snapdragon 870 (**SM8250-AC**), Adreno 650, 8 GiB RAM, 256 GB UFS 3.1.

Built on [HakiOS](https://github.com/oosexgang/hakios-xnu-kernel) and derived from the SM8250-AC port [hakios-xiaomi-munch](https://github.com/thyids/hakios-xiaomi-munch).

## Highlights

- **100% PC-Free Standalone Dual-Boot (`boot_b` + `sda37` `darwin`)**: Boots straight into iOS 16.5 in ~15 seconds from UFS flash without a computer, while keeping Slot A (`boot_a` + `sda36` Android `userdata`) completely untouched (`fastboot set_active a` returns to Android anytime).
- **Real Journaled HFS+ Persistent Storage (`var_hfs=ufs_darwin_data`)**: Mounts the tail of `sda37` (~6.21 GiB on a 14.0 GiB `darwin` partition) as a real journaled HFS+ `/private/var` volume — Wi-Fi passwords, settings, app data, and installed IPAs persist natively across reboots.
- **Harman Kardon Dual Speakers + ADSP + Mic**: SM8250 ADSP with dual **Cirrus Logic CS35L41** amplifiers (`adsp=1 adsp_umi=1 sound=4 mic=4`).
- **STMicroelectronics ST FTS Touchscreen**: Ported SPI touch driver (`devices/psyche/drivers/input/hakios.psyche_touch.c`, `st_fts_l3a.ftb`, 10-finger multitouch).
- **Apple Mobile Device USB (`VID_05AC&PID_12A8`) & Windows Pairing**: `lockdown-usb` supports Windows `Apple Mobile Device Service` (`SystemBUID` non-UUID format + `HostCertificate` / `RootCertificate` TLS 1.2 client auth), i4Tools (`爱思助手`), AFC, and `installation_proxy` (`Install` / `Uninstall` / `Browse` / `Lookup`).
- **On-Device Zero-Certificate Local IPA Installer (`HakiInstaller.app`)**: Native UIKit app (`devices/psyche/tools/haki-installer.m`) with a built-in filesystem `.ipa` scanner and `127.0.0.1:62099` root install service — installs decrypted/open-source IPAs offline with automatic reboot persistence.
- **Simplified Chinese (`zh-Hans-CN`) Default + Procursus Rootless Sileo**: Boots directly in Simplified Chinese with Sileo and virtual `firmware 16.5` dpkg status registration.

## Hardware Status (Verified on Real Xiaomi 12X)

| Subsystem | Status | Notes |
|---|---|---|
| Standalone UFS Boot | Works | `boot_b` (1.92 MiB `BootShim + SILICIUM_UEFI.fd + loader.efi`) loads 49 MiB `XNUP` payload from `darwin` LBA `1,500,000` (bypasses SM8250 ABL <20 MiB gzip limit) |
| Display & Backlight | Works | 1080×2400 @ 60 Hz AMOLED, DSI0 DCS `0x51` brightness (`panel=2 fb_backlight=1`) |
| Touch | Works | STMicroelectronics ST FTS over QUP0 SE4 SPI (`devices/psyche/drivers/input/hakios.psyche_touch.c`) |
| CPU & Thermal | Works | All 8 Kryo 585 cores + `cpufreq=1` + `thermal=1` |
| GPU | Works | Adreno 650 via Mesa freedreno OpenGL ES (`gpu=1`) |
| Audio & Mic | Works | Harman Kardon dual CS35L41 + SM8250 ADSP (`adsp=1 adsp_umi=1 sound=4 mic=4`) |
| Wi-Fi & Bluetooth | Works | QCA6390 PCIe0 Wi-Fi + QUP0 SE6 Bluetooth (`wifi=1 munch_bt=4`) |
| Flashlight | Works | Control Center torch (`munch_torch=3`) |
| Battery & Charging | Works | TI bq27z561 fuel gauge + PM8150B charger (`battery=1 munch_charge=1`) |
| Persistent Storage | Works | 6.21 GiB Journaled HFS+ on `ufs_darwin_data` (`ufs=2 ufs_write=1 var_hfs=ufs_darwin_data`) |
| Apple USB / i4Tools | Works | `usb_gadget=3` + `lockdown-usb` (`05AC:12A8`, Windows `SystemBUID` + TLS 1.2 + AFC + IPA install) |
| Sileo & Local IPAs | Works | Procursus rootless bootstrap + `HakiInstaller.app` (decrypted/open-source UIKit IPAs; Flutter/Metal & FairPlay `cryptid=1` IPAs not supported) |
| Cellular / AirDrop | Not supported | No AWDL on QCA6390; no Secure Enclave / FairPlay |

## Partition Layout (256 GB UFS LUN 0, 4096 B LBA)

- **`boot_a` + `sda36` (`userdata`, Android F2FS)**: Untouched original Android. Switch back anytime via `fastboot set_active a && fastboot reboot`.
- **`boot_b`**: 1.92 MiB HakiOS UEFI + `loader.efi` boot image.
- **`sda37` (`darwin`, 14.0 GiB, `3,671,035` blocks)**:
  - Blocks `0 .. 675,395`: Read-only `system.apfs` (iOS 16.5)
  - Blocks `1,500,000 .. 1,512,630`: `XNUP` boot payload (`hakios-kernel` + `root.apfs` + ADSP bootstrap)
  - Blocks `2,042,368 .. 3,671,034`: 6.21 GiB Journaled HFS+ `/private/var` (`ufs_darwin_data`, generated via `DARWIN_BLOCKS=3671035 python3 tools/mkdatavol.py datavol-14g.simg`)

## Not Included (By Design)

This repository contains **source code and build scripts only**:
- No Apple iOS files, IPSW, `system.apfs`, or dyld shared cache (supply your own official iPhone X iOS 16.5 `20F66` IPSW).
- No Qualcomm or Xiaomi proprietary firmware blobs (extract from your own Xiaomi 12X using `devices/psyche/pull-firmware.sh`).
- No device-specific serial numbers, keys, or personal data.

## Key Paths

- `devices/psyche/` — Xiaomi 12X drivers (ST FTS touch, bq27z561 battery, USB/lockdown, `HakiInstaller.app`), configs, and UEFI platform files
- `xnuloader/loader.c` — Direct UFS `darwin` LBA `1,500,000` payload loader + automatic DWC3 USB handoff
- `tools/mkdatavol.py` — Generates sparse Journaled HFS+ data volume (`datavol-14g.simg`)
- `.github/workflows/` — GitHub Actions workflows for kernel, `loader.efi`, `lockdown-usb` + `HakiInstaller.ipa`, and `datavol-14g.simg`

## Credits

- [HakiOS](https://github.com/oosexgang/hakios-xnu-kernel)
- [hakios-xiaomi-munch](https://github.com/thyids/hakios-xiaomi-munch)
- [Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium)
