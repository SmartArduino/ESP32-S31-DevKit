# 二维码显示

基于 [nayuki/QR-Code-generator](https://github.com/nayuki/QR-Code-generator)，版本 `9a217d443937f60cc56c1458c39a211d7f2d3af5`。使用 ST7102 480×854 屏幕与 LVGL 9.2.2。断电后再接排线。

```sh
cd examples/qr_display
idf.py --preview build
```

连接 JP2 即可。默认二维码指向上游开发板仓库。用手机扫码，核对识别结果。运行 idf.py --preview menuconfig 后搜索 DEVKIT_QR_TEXT 可改为自己的文本，保存后重新编译。使用版本 1–10，超长时屏幕提示缩短输入。不要将凭据写入配置。

首次编译需联网下载 LVGL。参阅[分区备份及烧录说明](../../docs/03_开发环境搭建.md)。见[实板验证记录](../../docs/validation.md)。
