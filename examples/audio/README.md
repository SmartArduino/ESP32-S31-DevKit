# audio · ES8311 音频

J2 接喇叭，板载麦克风用于可选回放。例程启动后通过 ES8311 播放一次 PCM 提示音。

## 编译和烧录

从项目根目录执行，先加载支持 `esp32s31` 的 ESP-IDF 环境。

```sh
cd examples/audio
idf.py --preview set-target esp32s31
idf.py --preview build
idf.py --preview -p /dev/ttyUSB0 flash monitor
```

将 `/dev/ttyUSB0` 换成实际的 USB-UART 设备。有出厂固件的板子请先参阅[分区确认及备份说明](../../docs/03_开发环境搭建.md#3-烧录及串口监视)。

## 运行结果

听到提示音后，串口输出 `ESPS31-32-DevKit ES8311 greeting played`。可通过 `idf.py --preview menuconfig` 的 **ESPS31-32-DevKit audio example** 菜单开启麦克风直通。回放时将外接喇叭与麦克风拉开距离，避免啸叫。
