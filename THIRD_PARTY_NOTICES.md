# 第三方组件与许可证

本仓库由 SmartArduino 授权按 Apache License 2.0 发布，完整文本见根目录 [LICENSE](LICENSE)。以下列出的第三方组件仍按各自上游许可证使用。通过依赖清单或 `tools/setup_network.py` 获取的上游源码不会由本仓库的根许可证重新授权。

| 组件 | 本仓库中的用途 | 许可证与版本 |
| --- | --- | --- |
| LVGL | 屏幕控件和 JSON/二维码显示 | MIT，9.2.2，由 ESP-IDF Component Manager 获取 |
| QR-Code-generator | 二维码生成 | MIT，固定提交见 `examples/qr_display/README.md`；源文件保留作者版权及许可说明 |
| cJSON | JSON 仪表盘 | MIT，v1.7.19；随源码附带 `examples/json_panel/main/vendor/LICENSE` |
| GPIOViewer | GPIO 网页监控 | MIT，固定提交见 `tools/setup_network.py` |
| ESP32-Camera | 摄像头网页例程 | Apache-2.0，固定提交见 `tools/setup_network.py` |
| ESP32-audioI2S | 网络音频解码和播放 | GPL-3.0-only，固定提交见 `tools/setup_network.py`；应用级许可见 `examples/web_radio/LICENSE` |
| ESPAsyncWebServer | GPIOViewer HTTP 服务 | LGPL-3.0-only，固定提交见 `tools/setup_network.py` |
| AsyncTCP | ESPAsyncWebServer TCP 后端 | LGPL-3.0-only，固定提交见 `tools/setup_network.py` |
| Arduino-ESP32 | 三个网络例程的 Arduino 兼容层 | LGPL-2.1-only，固定提交见 `tools/setup_network.py` |
| Espressif ESP-IDF 组件 | 摄像头、音频、mDNS 等底层能力 | 按各组件注册表版本及随组件发布的许可证 |

GPL-3.0-only 的 `web_radio` 是单独例程。不要将根目录 Apache-2.0 误认为覆盖其组合程序。发布该例程的修改版本或固件时，请遵守其 GPL-3.0 义务，并保留适用的第三方声明。

各上游组件的固定提交或注册表版本记录在 `tools/setup_network.py`、各例程 `dependencies.lock` 和 `idf_component.yml` 中。依赖代码不会随源码包一起复制，构建时按固定版本下载。
