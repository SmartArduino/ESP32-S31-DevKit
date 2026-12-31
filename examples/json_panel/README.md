# 串口 JSON 仪表盘

基于 [DaveGamble/cJSON](https://github.com/DaveGamble/cJSON)，版本 `v1.7.19`。使用 ST7102 480×854 屏幕与 LVGL 9.2.2。断电后再接排线。

```sh
cd examples/json_panel
idf.py --preview build
```

连接 JP2 和 USB-UART，串口设为 921600。用串口终端逐行发送 `{"value":75}`，屏幕应显示 75% 并更新进度条。支持 0 到 100 的整数，每行最多 127 字节，使用 CR 或 LF 结束。错误输入显示提示并保留上次读数。

首次编译需联网下载 LVGL。参阅[分区备份及烧录说明](../../docs/03_开发环境搭建.md)。见[实板验证记录](../../docs/validation.md)。
