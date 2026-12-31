# ST7102 显示循环

三个独立的屏幕应用共用 display_loop.c，沿用原 lcd_lvgl 的双缓冲、背光、触摸重试和 LVGL 定时处理。每个 main 组件只实现 create_ui，所有控件均在同一任务更新。显示和触摸初始化由 esps31_32_board 管理。

二维码和 JSON 解析器的 C 源码位于对应例程的 main/vendor，保留上游 MIT 许可，仅整理行尾空白。版本见各自 README。

在仓库根目录运行输入边界测试，无需开发板。

```sh
cc -std=c11 tests/display_inputs.c examples/json_panel/main/vendor/cJSON.c \
  examples/qr_display/main/vendor/qrcodegen.c -lm -o /tmp/devkit-inputs
/tmp/devkit-inputs
```
