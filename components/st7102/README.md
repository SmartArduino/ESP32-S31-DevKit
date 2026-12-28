# st7102

适用于 ST7102 480×854 RGB＋SPI9 面板的 ESP-IDF 控制组件。它管理显示与触摸共用的 RESET、9 位 SPI 命令、面板寄存器读回，以及 SPI/I²C 共享引脚的移交。控制引脚通过 `st7102_pins_t` 配置，组件支持单块面板。配套华星屏的初始化表与 PXA 板级驱动 `doit_s31_panel.c` 一致。

## 接入

将本目录放到工程的 `components/st7102`，或通过 `EXTRA_COMPONENT_DIRS` 引入。调用方组件在 `idf_component_register()` 中添加 `REQUIRES st7102`，并包含 `st7102.h`。

1. 在背光关闭、RGB 停止、共享 SPI/I²C 引脚空闲时，调用 `st7102_reset(&pins)`。驱动先释放 CS，再执行高 100 ms、低 100 ms、高 120 ms 的硬件复位并检查 GPIO 电平。
2. 调用 `st7102_init()` 发送屏厂初始化表，读取电源模式、COLMOD 和 MADCTL。若读到 `0x94/0x77`，驱动补发 `NORON` 并再次读取电源模式。用 `st7102_get_startup()` 取得读回值与启动时间戳。
3. 调用 `st7102_bus_release()`，移交 SDA/SCL 后启动 RGB 扫描，再创建 I²C 主总线。`st7102_retry_startup()` 供启动阶段重试，调用前先停止 RGB 并删除共享 I²C 总线。

ESPS31-32-DevKit 的引脚、RGB565 通道补偿、背光和触摸采样由[板级组件](../esps31_32_board/)管理。[ST7102 调试指南](../../docs/05_ST7102调试指南.md)
