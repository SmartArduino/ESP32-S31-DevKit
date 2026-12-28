# bluetooth_classic · 经典蓝牙 SPP 回显

本例程用 Bluedroid 启动 Bluetooth Classic（BR/EDR）SPP 服务，设备名为 `ESPS31-32-DevKit SPP`。支持 SPP/RFCOMM 的客户端发送字节后，开发板会把这些字节原样回送到同一连接。

## 编译与烧录

加载 [ESP-IDF v6.1.1 或 v6.2-beta1](../../docs/03_开发环境搭建.md) 后，从项目根目录执行以下命令。

```sh
cd examples/bluetooth_classic
idf.py --preview set-target esp32s31
idf.py --preview build
idf.py --preview -p /dev/ttyUSB0 flash monitor
```

串口按实际设备修改。使用出厂固件的板卡，先参阅[分区及备份说明](../../docs/03_开发环境搭建.md#3-烧录及串口监视)。

## 配对和回显

1. 串口显示 `Discoverable as ESPS31-32-DevKit SPP` 后，在支持经典蓝牙的 Android 或电脑的蓝牙设置中扫描并配对。可用启动日志中的 `Bluetooth address` 区分同名板卡。配对方式为 SSP Just Works，板端没有数字比较界面。
2. 配对后，在支持经典蓝牙 SPP/RFCOMM 的串口工具里选择 `ESPS31-32-DevKit SPP` 并点击连接。Windows 可打开为设备分配的出站蓝牙 COM 口。若客户端要求填写 RFCOMM 通道，使用启动日志打印的 `RFCOMM channel`。UART 日志出现 `SPP client connected` 后即可发送数据。
3. 发 `hello` 做第一次测试。客户端应收到相同数据，UART 日志应出现 `Echoed 5 bytes`。客户端开启自动换行时，换行也会被回传，计数随之增加。测试时可关闭客户端本地回显，便于核对设备实际回传。
4. 测试结束后断开客户端，板子会恢复可发现状态。同一时刻可连接一个 SPP 客户端。

只有支持 SPP/RFCOMM 的客户端可完成此例程。BLE GATT 工具请连接独立的 [BLE 例程](../ble/)。如果更换固件后出现旧配对失败，在客户端取消旧配对再重试。

## 配对成功但没有回显

- `Pairing complete`（旧版为 `Pairing status=0`）表示配对成功。若只有这一项，随后出现 `hcif disc complete`，客户端可能只完成了系统配对。打开经典蓝牙串口工具并发起 SPP 连接，看到 `SPP client connected` 再发送 `hello`。[乐鑫 SPP 连接事件说明](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s31/api-reference/bluetooth/esp_spp.html)
- 若日志先出现 `hci cmd send: disconnect ... rsn:0x13`，随后出现 `hcif disc complete ... rsn 0x16`，前者是本端发出的 HCI 断开命令，后者表示本端链路断开完成。这两行无法确定具体的断开触发原因。若在串口工具点击连接后仍没有 `SPP client connected`，记录客户端名称、错误提示和这次连接的完整串口日志。[Bluetooth SIG HCI Disconnect 说明](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/Core-62/out/en/host-controller-interface/host-controller-interface-functional-specification.html)
- 旧版启动日志中的 `esp_bt_controller_mem_release not implement yet` 来自 ESP32-S31 SDK 的占位实现，SDK 仍会返回成功并继续初始化。`Detected boya flash chip but using generic driver` 是 Flash 驱动提示。若后续已显示 `Discoverable as ...`，继续检查客户端是否打开了 SPP 数据连接。

参见[乐鑫 ESP32-S31 Bluetooth Classic 说明](https://docs.espressif.com/projects/esp-idf/en/v6.1.1/esp32s31/migration-guides/release-6.x/6.1/bluetooth-classic.html)与[官方 SPP VFS 示例](https://github.com/espressif/esp-idf/tree/v6.1.1/examples/bluetooth/bluedroid/classic_bt/bt_spp_vfs_acceptor)。
