# Xiaomi 12X (`psyche`, Snapdragon 870 / SM8250-AC)

HakiOS (XNU `xnu-8796.121.2` + iOS 16.5 user space) port for **Xiaomi 12X (`psyche`, 2112123AC / 2112123AG, SM8250-AC, 8 GiB RAM, 256 GB UFS 3.1)**, derived from `devices/munch` (POCO F4 / Redmi K40S, same SM8250-AC SoC).

## Slot A / Android Protection Rules

- **`boot_a` (`sde12`) + `sda36` (`userdata`, Android F2FS)**: Original Android system — **NEVER flash, format, or repartition**.
- **`boot_b` (`sde37`, 192 MiB)**: Dedicated HakiOS boot slot (`fastboot flash boot_b ...`, or RAM-only testing via `fastboot boot`).
- **`sda37` (`darwin`, LBA `58209280..61880314`, `3,671,035` × 4096 B = 14.0 GiB)**: Dedicated existing iOS/Darwin partition on UFS LUN 0:
  - Blocks `0 .. 2042367` (~7.79 GiB): Read-only Darwin APFS + Cryptexes
  - Blocks `2042368 .. 3671034` (~6.21 GiB): Persistent HFS+ `/private/var` (`ufs_darwin_data`)
- Always keep Slot A active (`fastboot set_active a`) after flashing `boot_b` so normal reboots return to Android.

## Hardware Differences from `munch` (POCO F4)

| Subsystem | `munch` (POCO F4) | `psyche` (Xiaomi 12X) | Status |
|---|---|---|---|
| SoC / GPU | SM8250-AC / Adreno 650 (`0x06050002`) | Same | Shared (`CONFIG_SOC="sm8250"`) |
| Touch | FocalTech FT3658U (`ldoc1` 1.8V + `ldoc10` 3.2V) | **STMicroelectronics ST FTS (`st,spi`, `st_fts_l3a.ftb`, `chip_id=0x3640`)** on QUP0 SE4 @ 8 MHz, Reset GPIO 33, IRQ GPIO 39, **VDD `ldoa7` 1.8V + AVDD `ldoc10` 3.0V**, `10800×24000` | Ported (`devices/psyche/drivers/input/hakios.psyche_touch.c`) |
| Wi-Fi / BT | QCA6390 (PCIe0 / QUP0 SE6) | Same | Shared (`MUNCH_WIFI`, `MUNCH_BT`) |
| Buttons | PM8150 PON + GPIO6 | Same (hardware-verified on 12X) | Shared (`BUTTONS`) |
| Battery | TI bq27z561 + PM8150B | Same (`bq27z561_fg_psyche.c`) | Shared (`MUNCH_BATTERY`) |
| Display | 1080×2400 AMOLED, DSI0 DCS `0x51` | 1080×2400 AMOLED (`cont_splash_region 0x9c000000+0x2300000`) | Shared (`MUNCH_PANEL`) |
| Speakers | Dual TFA9874 | Harman Kardon dual speakers (confirm CS35L41 vs TFA9874 from live DTS) | Disabled for initial bring-up |
| Camera | OV64B40 / IMX596 | IMX766 main sensor | Disabled for initial bring-up |

## Building

```sh
make psyche_defconfig DEVICE=psyche
make kernel JOBS=8
make loader
```
