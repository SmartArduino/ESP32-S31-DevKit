# sdcard · TF 卡文件测速

插入有 FAT 文件系统且可用空间超过 4 MiB 的 TF 卡。例程用 SDMMC0 四线模式（20 MHz 上限），独占创建一个 `Txxxxxxx.TMP` 文件，写入 4 MiB 并同步，再读回逐字校验。写入统计含 `fsync`，单位为十进制 MB/s。

## 编译和烧录

从项目根目录执行，先加载支持 `esp32s31` 的 ESP-IDF 环境。

```sh
cd examples/sdcard
idf.py --preview set-target esp32s31
idf.py --preview build
idf.py --preview -p /dev/ttyUSB0 flash monitor
```

将 `/dev/ttyUSB0` 换成实际的 USB-UART 设备。有出厂固件的板子请先参阅[分区确认及备份说明](../../docs/03_开发环境搭建.md#3-烧录及串口监视)。

## 运行结果

串口显示卡信息、`4 MiB verified` 和读写速度。测试会删除本次临时文件并卸载卡，看到 `Card unmounted` 后可拔卡。中途断电留下的 `Txxxxxxx.TMP` 可在确认其来源后手动删除。格式化和裸扇区写入均未启用。
