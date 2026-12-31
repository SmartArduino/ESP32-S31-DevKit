中文 | [English](README_EN.md)

# ESP32-S31-DevKit

**ESPS31-32-DevKit** 开发板采用 **ESPS31-32** 模组，主控为乐鑫 **ESP32-S31**。本项目适配 v1.0 板卡，包含 ESP-IDF 例程、板级组件、原理图和开发文档。

![License](https://img.shields.io/badge/license-Apache--2.0-blue)

项目默认使用 Apache-2.0。个别文件和例程受其目录内注明的第三方许可证约束，尤其是采用 GPL-3.0 的网络音频播放器。详见 [第三方许可证说明](THIRD_PARTY_NOTICES.md)。

<p align="center">
  <img src="hardware/board.png" width="220" alt="ESPS31-32-DevKit v1.0">
</p>

[接口标注](hardware/connectors.png) · [外形尺寸](hardware/dimensions.png)

## 快速开始

支持 ESP-IDF 6.1 和 6.2，详细版本及安装方式见[开发环境搭建](docs/03_开发环境搭建.md)。

接好 JP2 显示排线和 JP4 触摸排线，再用 USB-UART 口连接电脑。以下命令在本项目根目录执行，ESP-IDF 路径和串口按本机环境修改。

```sh
source ~/esp/esp-idf-v6.1.1/export.sh  # 或加载 v6.2-beta1
cd examples/lcd_lvgl
idf.py --preview set-target esp32s31
idf.py --preview build
```

空板使用 `idf.py --preview -p /dev/ttyUSB0 flash monitor`。已有出厂固件的开发板，先按[开发环境搭建](docs/03_开发环境搭建.md)确认分区、备份应用，再选择烧录方式。首次构建在线组件时需要联网。

## 上板注意事项

- 断电后插拔 JP2 显示与 JP4 触摸排线。烧录和日志使用 USB-UART 口，日志速率为 921600 bps。进入下载模式后要松开 BOOT，GPIO61 同时用作 LCD_CS。
- 屏与触摸共用 GPIO9 复位。GPIO0/1 先用于 SPI9 初始化，再交给触摸、相机和音频共用的 I²C0。调试触摸时，避免在运行中单独切换 GPIO9。
- 有背光但无画面、纯色错位或相机开启后漏触时，按[ST7102 调试指南](docs/05_ST7102调试指南.md)检查寄存器、RGB 色条和触摸统计。

## 例程

| 目录 | 功能 | 所需外设 |
| --- | --- | --- |
| [lcd_lvgl](examples/lcd_lvgl/) | 480×854 RGB 显示、触摸测试和 LVGL 官方 Benchmark | ST7102 显示屏，触摸按需连接 |
| [camera](examples/camera/) | DVP 采集 1600×1200 RGB565，裁切缩放至 480×854 全屏并输出帧率 | GC2145、LCD |
| [audio](examples/audio/) | 播放提示音，可开启麦克风回放 | ES8311、喇叭 |
| [sdcard](examples/sdcard/) | TF 卡 4 线 SDMMC 文件测速与逐字校验 | 已格式化的 FAT TF 卡 |
| [wifi](examples/wifi/) | 2.4 GHz 扫描、STA 入网与 DHCP | 2.4 GHz 路由器（入网时） |
| [ble](examples/ble/) | NimBLE 广播、GATT 特征值读写 | BLE GATT 客户端 |
| [bluetooth_classic](examples/bluetooth_classic/) | Bluedroid 经典蓝牙配对与 SPP 回显 | SPP/RFCOMM 客户端 |
| [stress](examples/stress/) | 显示、相机、音频、TF、双核 CPU 和 PSRAM 联调 | 按需接入各测试外设 |

### 屏幕应用

三个例程共用 [ST7102 显示循环](components/devkit_ui/)，各自生成独立固件。加载 ESP-IDF v6.1.1 后在根目录运行 `./tools/check_display.sh`，可复现主机输入测试、构建和镜像校验。实测范围见[验证记录](docs/validation.md)。

- [lvgl_widgets](examples/lvgl_widgets/) — LVGL 触控控件
- [qr_display](examples/qr_display/) — 二维码显示
- [json_panel](examples/json_panel/) — 串口 JSON 仪表盘

### 网络应用

以下工程各自生成固件，无需连接屏幕。首次构建前在仓库根目录运行 `python3 tools/setup_network.py`，或按例程说明只下载所需依赖。

| 目录 | 功能 | 所需外设 |
| --- | --- | --- |
| [gpio_viewer](examples/gpio_viewer/) | 浏览器查看数字 GPIO 状态 | 开发板、2.4 GHz 路由器 |
| [web_camera](examples/web_camera/) | 浏览器预览与保存 JPEG | GC2145、2.4 GHz 路由器 |
| [web_radio](examples/web_radio/) | 串口选台、播放网络音频和调音量 | ES8311、喇叭、2.4 GHz 路由器 |

[网络组件说明](components/esps31_32_network/)包含依赖、配网和验证方法。仅在受信任的局域网测试，网页未设置登录验证。**web_radio 使用独立的 2 MiB 应用分区，烧录前请核对现有分区并备份。**

## 文档与硬件资料

| 文档 | 内容 |
| --- | --- |
| [01 模组介绍](docs/01_模组介绍.md) | ESP32-S31 平台及本项目配置 |
| [02 开发板介绍](docs/02_开发板介绍.md) | 接口、引脚表和共享信号 |
| [03 开发环境搭建](docs/03_开发环境搭建.md) | 安装 ESP-IDF、编译、烧录和串口监视 |
| [04 常见问题](docs/04_常见问题.md) | 下载模式、黑屏、触摸、相机和存储排查 |
| [05 ST7102 调试指南](docs/05_ST7102调试指南.md) | 接线、复位、SPI9 读回、RGB 时序与触摸漏报定位 |
| [hardware](hardware/) | DevKit v1.0 原理图与显示屏资料 |

## 公共组件

- [st7102](components/st7102/) 提供 ST7102 面板的共享复位、SPI9 初始化、状态读回与总线移交。
- [esps31_32_board](components/esps31_32_board/) 提供引脚定义、RGB565 帧缓冲和通道补偿、背光、触摸采样及共享 I²C0。
- [esps31_32_camera](components/esps31_32_camera/) 提供 GC2145 DVP 采集、全屏预览和联调用 YUYV 转换。
- [esps31_32_audio](components/esps31_32_audio/) 提供 ES8311 双工 I²S 接入、提示音、麦克风回放和压测音频。

每个 `examples/` 子目录都是独立的 ESP-IDF 工程，通过相对路径使用公共组件。把项目完整复制到其他目录即可构建。

## 构建验证

| ESP-IDF | 编译结果（`esp32s31`） |
| --- | --- |
| v6.1.1 | 全部 14 个独立工程通过构建及镜像检查 |
| v6.2-beta1 | 原有 8 个例程均已生成固件 |

官方 ESP-IDF 6.0.x 缺少 ESP32-S31 目标，需使用 6.1 或更新版本。[乐鑫 ESP-IDF 6.1 发布说明](https://github.com/espressif/esp-idf/releases/tag/v6.1)

加载 ESP-IDF v6.1.1 后执行 `./tools/check_all.sh` 可复查所有工程，不会烧录。各例程的实测结果和限制见[实板验证记录](docs/validation.md)。
