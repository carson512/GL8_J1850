# macOS 直接烧录说明

## 1. 只更新固件（推荐，保留 LittleFS 历史日志）

```bash
esptool.py --chip esp32 --port /dev/cu.usbserial-* --baud 460800 \
  write_flash 0x10000 release/firmware.bin
```

## 2. 完整烧录（新板子 / 分区异常时使用）

```bash
esptool.py --chip esp32 --port /dev/cu.usbserial-* --baud 460800 \
  write_flash -z \
  0x1000  release/bootloader.bin \
  0x8000  release/partitions.bin \
  0xe000  release/boot_app0.bin \
  0x10000 release/firmware.bin
```

> 说明：如使用新版 `esptool` v5，`esptool` 与 `write-flash` 亦可；串口名可通过 `ls /dev/cu.*` 查看。
> 本次构建基于 `espressif32 @ 9.0.0` / `framework-arduinoespressif32 @ 4.40000.0`，包含：
> - 启动时立即锁存 `GPIO26 = HIGH`（防上电占线）
> - `FUEL_COUNTS_PER_LITER = 23560.0f`（实车 MAF 标定）
> - 开机 10 秒且检测到发动机运转后自动开启一次连续轮询
> - 增强读码从 `J2190 Mode 13` 替换为 `GM Class 2 Mode $19`（兼容多帧 `0x59` 与 `0x7F 0x19`）
