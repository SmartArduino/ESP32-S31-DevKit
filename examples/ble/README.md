# ble · Bluetooth LE GATT 外设

本例程用 NimBLE 广播 `ESPS31-32-DevKit BLE`。连接后可读取初始值 `ready`，写入一段数据，再读回相同内容。每次允许一个 BLE 客户端，断开后恢复广播。

## 编译与烧录

加载 [ESP-IDF v6.1.1 或 v6.2-beta1](../../docs/03_开发环境搭建.md) 后，从项目根目录执行以下命令。

```sh
cd examples/ble
idf.py --preview set-target esp32s31
idf.py --preview build
idf.py --preview -p /dev/ttyUSB0 flash monitor
```

串口按实际设备修改。使用出厂固件的板卡，先参阅[分区及备份说明](../../docs/03_开发环境搭建.md#3-烧录及串口监视)。

## 手机或电脑验证

1. 串口显示 `Advertising as ESPS31-32-DevKit BLE` 后，在 BLE GATT 调试工具中主动扫描并连接。设备名在扫描响应里，工具也可按下表中的服务 UUID 搜索。
2. 在自定义服务下，读取特征值，应看到 UTF-8 文本 `ready`。选择带响应的写入，发送 `hello`（十六进制 `68 65 6C 6C 6F`），串口应打印 `GATT write: 5 bytes`。
3. 再次读取同一特征值，应得到 `hello`。客户端断开后，可重新扫描和连接。

| GATT 对象 | UUID |
| --- | --- |
| 主服务 | `32310001-c3fb-4374-86ad-48d417f44cd1` |
| 可读写特征值 | `32310002-c3fb-4374-86ad-48d417f44cd1` |

数据上限为 64 字节，单次写入还受客户端协商的 ATT MTU 限制。初次测试可先使用 5 字节的 `hello`。特征值保存在 RAM 中，重启恢复 `ready`。该特征值无需配对即可读写，适合使用测试数据。

参见[乐鑫 NimBLE 与 Bluedroid API 索引](https://docs.espressif.com/projects/esp-idf/en/v6.1.1/esp32s31/api-reference/bluetooth/index.html)。
