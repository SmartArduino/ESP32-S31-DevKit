# lcd_lvgl · 屏幕、触摸与 LVGL 跑分

JP2 接 ST7102 屏幕的 40 针排线，JP4 接触摸的 6 针排线。例程使用 LVGL 9.2.2 和 RGB565 全屏双缓冲，包含触摸测试页和 LVGL 官方 Benchmark。

## 编译和烧录

从项目根目录执行，先加载支持 `esp32s31` 的 ESP-IDF 环境。

```sh
cd examples/lcd_lvgl
idf.py --preview set-target esp32s31
idf.py --preview build
idf.py --preview -p /dev/ttyUSB0 flash monitor
```

将 `/dev/ttyUSB0` 换成实际的 USB-UART 设备。有出厂固件的板子请先参阅[分区确认及备份说明](../../docs/03_开发环境搭建.md#3-烧录及串口监视)。

## 屏幕和触摸测试

串口输出 `first RGB565 frame handed off, backlight on` 后，确认 **RED / GREEN / BLUE** 色条从左至右显示红、绿、蓝。默认按 PXA 参考驱动的原理图接线直出 RGB565，串口显示 `RGB565 route=native565`。色条出现红蓝对调时，可在 `menuconfig` 的 **ESPS31-32-DevKit LCD → RGB565 output color routing** 中选择 **Exchange red and blue** 后复核。

点击按钮，`Touches` 每次加 1。拖动滑块可核对位置与连续触摸。若触摸识别失败，屏幕仍会显示并提示检查 JP4。

## LVGL 官方 Benchmark

1. 在触摸测试页点 **Run LVGL Benchmark**，启动 LVGL 9.2.2 自带的 `lv_demo_benchmark()`。没有接触摸排线时，运行 `idf.py --preview menuconfig`，在 **ESPS31-32-DevKit LVGL example** 中开启 **Start LVGL Benchmark at boot**，重新编译并烧录即可开机自动跑分。
2. 测试期间让屏幕保持无触摸输入。完整跑完 16 个场景约需 70 秒，最后一个场景是 Widgets Demo。
3. 结果会保留在屏幕汇总表中。串口也会输出 `Benchmark Summary` 和 `All scenes avg.`，包括平均 CPU 占用、FPS、绘制耗时和帧缓冲交接耗时。要重跑，按 RST 后重新点按钮，开机自动模式会直接开始下一轮。

测试使用 480×854 RGB565、两块全屏 PSRAM 帧缓冲和 10 ms 的 LVGL 刷新周期。LVGL 的 FPS 对应绘制与刷新统计，面板的 RGB 扫描频率约为 49.78 Hz。CPU 占用按 LVGL 默认的 `lv_timer_handler()` 忙碌时间统计。[LVGL 9.2.2 官方 Benchmark 指标说明](https://github.com/lvgl/lvgl/blob/v9.2.2/demos/benchmark/lv_demo_benchmark.h)

如果已有旧版生成的 `sdkconfig`，先将需要保留的配置记录下来，再运行 `idf.py --preview set-target esp32s31` 重新加载此例程的默认配置。

## 排查显示与触摸

屏幕上电、颜色与时序检查，及触摸异常的复测步骤见 [ST7102 调试指南](../../docs/05_ST7102调试指南.md)。
