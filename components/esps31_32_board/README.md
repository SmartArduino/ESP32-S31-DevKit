# esps31_32_board

ESPS31-32-DevKit v1.0 的引脚定义和公共初始化。各例程通过 `EXTRA_COMPONENT_DIRS` 引用本目录，`sdkconfig.defaults.board` 放在例程配置之前。

| 文件 | 功能 |
| --- | --- |
| [`lcd_board.h`](include/lcd_board.h) | LCD、SPI9、触摸、DVP、I²S、SDMMC 引脚 |
| [`esps31_32_board.h`](include/esps31_32_board.h) | RGB 显示初始化、帧提交和 I²C0 创建接口 |
| `board_io.c` | 将开发板引脚传给独立的 [ST7102 组件](../st7102/)，创建共享 I²C0 |
| `touch.c`、`touch_bus_window.c` | ST7102 报告解析、触摸状态和 VSYNC 前消隐调度 |
| `Kconfig.lcd` | 三个显示例程共用的 RGB565 通道选项 |
| `sdkconfig.defaults.board` | `esp32s31`、Flash、PSRAM 和 UART0 默认配置 |

使用屏幕和触摸时，先调用 `esps31_32_display_start()`，再调用 `esps31_32_i2c_open()` 与 `touch_init()`。启动时，板级代码在创建 RGB 和 I²C0 前处理 SPI9 读回异常。触摸扫描重试沿用同一预算，完整流程见 `lcd_lvgl` 的 `touch_init_checked()` 和 `esps31_32_display_retry_startup()` 用法。接相机或音频时，将同一个 I²C0 句柄传给外设组件，保持句柄存活。

显示由 RGB DMA 持续扫描，两块 PSRAM 帧缓冲分别用于扫描和绘制。先绘制 `back`，调用 `esps31_32_display_present()` 完成首帧 DMA 交接后点亮背光。此后每次提交成功即可重用上一块 `front`。DMA 交接超时后停止写这两块缓冲。综合联调工程共用 ST7102 启动、RGB565 路由和背光接口，自行管理扫描时序和帧率统计。
