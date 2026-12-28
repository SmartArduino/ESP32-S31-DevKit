[中文](README.md) | English

# ESPS31-32-DevKit

This repository contains ESP-IDF examples, board support components, documentation and the schematic for the **ESPS31-32-DevKit v1.0**, which uses the **ESPS31-32 module** with Espressif’s **ESP32-S31** SoC.

## Quick start

Use ESP-IDF v6.1.1 or v6.2-beta1. Espressif introduced the `esp32s31` preview target in ESP-IDF 6.1. [ESP-IDF 6.1 release notes](https://github.com/espressif/esp-idf/releases/tag/v6.1).

Connect the display to JP2 and its touch cable to JP4. Connect the board's USB-UART port to the computer. From the repository root, run these commands using your ESP-IDF installation path.

```sh
source ~/esp/esp-idf-v6.1.1/export.sh  # or load v6.2-beta1
cd examples/lcd_lvgl
idf.py --preview set-target esp32s31
idf.py --preview build
```

For a blank board, run `idf.py --preview -p /dev/ttyUSB0 flash monitor` with your serial device. For a board with factory firmware, check the partition layout and back up the app before replacing it. See the [development setup guide](docs/03_开发环境搭建.md). The first build downloads managed components used by the example.

## Examples

| Example | Output |
| --- | --- |
| [lcd_lvgl](examples/lcd_lvgl/) | Touch controls and the official LVGL Benchmark on the 480×854 ST7102 RGB display |
| [camera](examples/camera/) | GC2145 1600×1200 RGB565 DVP capture, center cropped to fill the 480×854 LCD, with serial frame statistics |
| [audio](examples/audio/) | ES8311 greeting playback and optional microphone loopback |
| [sdcard](examples/sdcard/) | Four-bit SDMMC FAT file throughput and data verification |
| [wifi](examples/wifi/) | 2.4 GHz access point scan, optional station connection and DHCP |
| [ble](examples/ble/) | NimBLE peripheral advertising and GATT characteristic reads and writes |
| [bluetooth_classic](examples/bluetooth_classic/) | Bluedroid Bluetooth Classic pairing and an SPP echo server |
| [stress](examples/stress/) | Combined display, touch, camera, audio, SD and dual-core CPU/PSRAM test |

Each example is its own ESP-IDF project. Keep `components/` and `examples/` in the same tree because the examples load the shared board components by relative path.

## Board information

The display uses a 16-bit RGB565 bus with SPI9 initialization. The ST7102 reset is shared by the LCD and touch controller on GPIO9. GPIO0/1 switch from LCD SPI9 to I²C0 after display initialization and are shared with touch, camera and audio. GPIO61 doubles as BOOT and the display chip select. The console uses UART0 on GPIO58/59 at 921600 baud. The [ST7102 component](components/st7102/) handles panel reset, SPI9 commands, register readback and bus handover.

See the [board and pinout](docs/02_开发板介绍.md), [hardware files](hardware/), [development setup](docs/03_开发环境搭建.md), [troubleshooting](docs/04_常见问题.md), and the [ST7102 debugging guide](docs/05_ST7102调试指南.md). These guides are in Chinese.

All eight examples produced firmware for `esp32s31` with both ESP-IDF v6.1.1 and v6.2-beta1. Peripheral behavior still needs to be verified on the physical board.
