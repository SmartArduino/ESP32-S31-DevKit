# camera · GC2145 摄像头

JP1 接 GC2145 模组，JP2 接 ST7102 屏幕。摄像头使用 1600×1200 RGB565 DVP 模式（约 200 万像素），取画面中央并按原比例缩放至 480×854 全屏。窄竖屏会裁掉原画面的左右两侧。[Espressif GC2145 驱动](https://components.espressif.com/components/espressif/esp_cam_sensor/versions/2.7.0/readme?language=en)

## 编译和烧录

从项目根目录执行，先加载支持 `esp32s31` 的 ESP-IDF 环境。

```sh
cd examples/camera
idf.py --preview set-target esp32s31
idf.py --preview build
idf.py --preview -p /dev/ttyUSB0 flash monitor
```

将 `/dev/ttyUSB0` 换成实际的 USB-UART 设备。有出厂固件的板子请先参阅[分区确认及备份说明](../../docs/03_开发环境搭建.md#3-烧录及串口监视)。

## 运行结果

屏幕全屏更新预览。启动日志会打印 `1600x1200`、`board XCLK=10000000 Hz` 和 `480x854 fullscreen`。驱动表名称中的 `20Minput` 和 `13fps` 是标称配置，实板使用 10 MHz XCLK 来避免 DVP 丢数据。串口每秒报告实际预览帧率、采集超时数和丢弃的短帧数。丢弃短帧时，LCD 继续显示上一张有效画面。

上电先检查 ST7102 的 SPI9 读回，异常时最多重试两次，再把 GPIO0/1 移交给相机使用的 I²C0。首帧预览完成 DMA 交接后点亮背光。默认按原理图直出 RGB565，若需检查红蓝或三通道交换，在 `menuconfig` 的 **ESPS31-32-DevKit LCD → RGB565 output color routing** 中选择对应选项。[ST7102 调试指南](../../docs/05_ST7102调试指南.md)
