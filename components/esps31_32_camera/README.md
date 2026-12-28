# esps31_32_camera

GC2145 的 8 位 DVP 预览组件。调用方提供 I²C0，组件以 100 kHz SCCB 控制传感器。启动时先关闭 DVP 数据输出，设置时钟消隐、同步极性和驱动强度，读回确认后再打开输出。

| 例程 | 采集 | 显示 |
| --- | --- | --- |
| `camera` | `esps31_32_camera_open_uxga()`，1600×1200 RGB565，高字节先传，板上 XCLK 10 MHz | `esps31_32_camera_render_fullscreen()` 居中裁切，缩放并逐像素调整字节顺序，直接写入 480×854 的 LCD 后缓冲 |
| `stress` | `esps31_32_camera_open()`，320×240 YUYV，10 MHz XCLK | `esps31_32_camera_convert()` 生成 480×360 RGB565 联调预览 |

在同一任务内打开传感器、调用 `esps31_32_camera_capture()` 采集并用 `esps31_32_camera_close()` 释放。每次采集取一帧再停止 DMA，返回的采集缓冲在下次采集或关闭前有效。1600×1200 模式的两块采集缓冲共占 7,680,000 字节 PSRAM。

GC2145 的 UXGA 寄存器表以 20 MHz 标称，但在 ESPS31-32-DevKit 上实测 DMA 每帧只收到约 231 万字节。驱动在 10 MHz XCLK 下收到了完整的 3,840,000 字节。采集前在两块 UXGA 缓冲尾部写入标记，仍保留标记的帧返回 `ESP_ERR_INVALID_SIZE`，调用方可继续显示上一帧。

[独立预览](../../examples/camera/)将画面画到 LCD 中央。[综合联调](../../examples/stress/)在此基础上叠加显示、触摸、音频与负载统计。
