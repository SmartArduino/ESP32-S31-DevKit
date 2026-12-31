# LVGL 触控控件

基于 [lvgl/lvgl](https://github.com/lvgl/lvgl)，版本 `9.2.2`。使用 ST7102 480×854 屏幕与 LVGL 9.2.2。断电后再接排线。

```sh
cd examples/lvgl_widgets
idf.py --preview build
```

连接 JP2 和 JP4，启动后进入官方 Widgets 演示。切换页签，拖动滑块并检查状态变化。触摸初始化失败时保留显示，串口会报告错误。

首次编译需联网下载 LVGL。参阅[分区备份及烧录说明](../../docs/03_开发环境搭建.md)。见[实板验证记录](../../docs/validation.md)。
