# wifi · 2.4 GHz 扫描与 STA 入网

本例程使用 ESPS31-32 模组上的 ESP32-S31 无线功能。上电后扫描附近的 2.4 GHz 接入点，并通过 USB-UART 打印 SSID、信道和 RSSI。可在 `menuconfig` 配置路由器，通过 DHCP 获取 IPv4 地址。

## 编译与烧录

加载 [ESP-IDF v6.1.1 或 v6.2-beta1](../../docs/03_开发环境搭建.md) 后，从项目根目录执行以下命令。

```sh
cd examples/wifi
idf.py --preview set-target esp32s31
idf.py --preview build
idf.py --preview -p /dev/ttyUSB0 flash monitor
```

串口按实际设备修改。使用出厂固件的板卡，先参阅[分区及备份说明](../../docs/03_开发环境搭建.md#3-烧录及串口监视)。

## 扫描和连接

1. 使用默认配置上电。看到 `Scan complete` 后，检查列表中的 `ch`、`RSSI` 和 `ssid`。扫描模式每次上电执行一次，随后停止 Wi-Fi。
2. 要连接路由器，在 `examples/wifi` 内运行 `idf.py --preview menuconfig`。打开 **ESPS31-32-DevKit Wi-Fi example**，填写 **2.4 GHz Wi-Fi SSID** 和 **Wi-Fi password**，保存后重新编译烧录。使用启用 DHCP 的 WPA2-Personal 或 WPA3-Personal 网络。口令为 8 至 63 字节，SSID 最多 32 字节。
3. 日志显示 `Joining` 后，等到 `IPv4 address:` 即表示已入网并取得地址。反复断连时记录日志中的 `reason`。重连最多尝试五次，更正配置后重新烧录。

Wi-Fi 密码不会出现在串口日志。`menuconfig` 输入会保存在本地 `sdkconfig` 并编入镜像，分享工程或固件时请使用空配置重新构建，或使用测试网络凭据。

参见[乐鑫 ESP32-S31 Wi-Fi 驱动指南](https://docs.espressif.com/projects/esp-idf/en/v6.1.1/esp32s31/api-guides/wifi-driver/overview.html)。
