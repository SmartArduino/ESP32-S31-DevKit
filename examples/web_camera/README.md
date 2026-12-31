# GC2145 网页相机

基于 [espressif/esp32-camera](https://github.com/espressif/esp32-camera)，使用 ESP-IDF v6.1.1。以下命令从仓库根目录执行。

```sh
python3 tools/setup_network.py web_camera
cd examples/web_camera
idf.py --preview build
```

断电后接入 JP1，核对 GC2145 和排线方向。无需 LCD。复用 lcd_board.h 的 CAM_PIN_* 和原板 QVGA 例程的 10 MHz XCLK，通过 esp32-camera 采集 320×240 RGB565，在请求时软件压缩 JPEG。单帧缓冲放在 PSRAM。

浏览器打开串口输出的网址。首页连续请求 /capture，点击 Save JPEG 保存。验证画面能随场景变化、文件可打开且分辨率正确。若启动失败，保留串口错误码，先检查 PSRAM、传感器和排线。本例未启用 HTTP 鉴权，请在私有网络使用。

[烧录与配网说明](../../components/esps31_32_network/)。USB-UART 921600，按提示逐行输入 2.4 GHz Wi-Fi 名称和密码。见[实板验证记录](../../docs/validation.md)。
