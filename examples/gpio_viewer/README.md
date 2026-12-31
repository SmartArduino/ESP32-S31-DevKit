# 数字 GPIO 网页监控

基于 [thelastoutpostworkshop/gpio_viewer](https://github.com/thelastoutpostworkshop/gpio_viewer)，使用 ESP-IDF v6.1.1。以下命令从仓库根目录执行。

```sh
python3 tools/setup_network.py gpio_viewer
cd examples/gpio_viewer
idf.py --preview build
```

无需外接屏幕。按 SOC_GPIO_PIN_COUNT 设置监控范围，采样间隔 100 ms。上游对 S31 跳过 ADC 监控。打开串口中 S31 GPIO 对应的地址（默认端口 80）。板载页面无需外网，显示 GPIO0 至 GPIO61 的输入读数，横线表示不可用。保持页面显示 Live，短按并松开 BOOT，GPIO61 应从 HIGH 变成 LOW 再恢复 HIGH。复位期间不要按住 BOOT。

原版 GPIOViewer 在端口 8080，浏览器需要访问上游 GitHub Pages。实测通用视图仅列出 GPIO0 至 GPIO49。两个页面共用端口 8080 的事件流。

检查页面能刷新数字电平、堆与 PSRAM 用量。请勿向存储器、启动或其他板载外设占用的引脚施加信号。网页没有登录验证，仅在受信任的局域网使用。

[烧录与配网说明](../../components/esps31_32_network/)。USB-UART 921600，按提示逐行输入 2.4 GHz Wi-Fi 名称和密码。见[实板验证记录](../../docs/validation.md)。
