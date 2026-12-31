[中文](README.md) | English

# ESP32-S31-DevKit

This repository contains ESP-IDF examples, board support components, documentation and the schematic for the **ESPS31-32-DevKit v1.0**, which uses the **ESPS31-32 module** with Espressif’s **ESP32-S31** SoC.

![License](https://img.shields.io/badge/license-Apache--2.0-blue)

Apache-2.0 applies by default. Some files and examples have separate third-party license terms, including the GPL-3.0 network audio player. See [third-party license notes](THIRD_PARTY_NOTICES.md).

<p align="center">
  <img src="hardware/board.png" width="220" alt="ESPS31-32-DevKit v1.0">
</p>

[Connectors](hardware/connectors.png) · [Dimensions](hardware/dimensions.png)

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

### Display applications

The three independent ST7102 applications passed host input tests and ESP-IDF v6.1.1 image checks with `./tools/check_display.sh`. See the [hardware test results](docs/validation.md).

- [lvgl_widgets](examples/lvgl_widgets/) — Interactive LVGL widgets
- [qr_display](examples/qr_display/) — Configurable QR code
- [json_panel](examples/json_panel/) — UART JSON percentage display

### Network applications

Run `python3 tools/setup_network.py` at the repository root before building these independent projects with ESP-IDF v6.1.1. No LCD is required. The web_radio image needs a 2 MiB factory partition. Check the current layout and back up before flashing. Enter the 2.4 GHz SSID and password over UART at 921600 baud. Use a trusted LAN since the web pages have no authentication.

| Example | Function |
| --- | --- |
| [gpio_viewer](examples/gpio_viewer/) | Live digital pin monitoring in a browser on port 8080 |
| [web_camera](examples/web_camera/) | GC2145 browser preview and JPEG snapshots |
| [web_radio](examples/web_radio/) | Network audio playback through the ES8311 and NS4150 |

Each example is its own ESP-IDF project. Keep `components/` and `examples/` in the same tree because the examples load the shared board components by relative path.

## Board information

The display uses a 16-bit RGB565 bus with SPI9 initialization. The ST7102 reset is shared by the LCD and touch controller on GPIO9. GPIO0/1 switch from LCD SPI9 to I²C0 after display initialization and are shared with touch, camera and audio. GPIO61 doubles as BOOT and the display chip select. The console uses UART0 on GPIO58/59 at 921600 baud. The [ST7102 component](components/st7102/) handles panel reset, SPI9 commands, register readback and bus handover.

See the [board and pinout](docs/02_开发板介绍.md), [hardware files](hardware/), [development setup](docs/03_开发环境搭建.md), [troubleshooting](docs/04_常见问题.md), and the [ST7102 debugging guide](docs/05_ST7102调试指南.md). These guides are in Chinese.

The original eight examples produced firmware for `esp32s31` with both ESP-IDF v6.1.1 and v6.2-beta1. All 14 examples were flashed individually on one 16 MB board using v6.1.1. Run `./tools/check_all.sh` for build and image checks only.

The three network applications passed the ESP-IDF v6.1.1 build, image and symbol checks in `tools/check_network.sh`. Network tests used a trusted LAN. The new examples were not verified with v6.2-beta1.
