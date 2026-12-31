# 网络应用公共代码

main.cmake 由三个应用各自的 main 组件引入。通过 ESP-IDF 编译 Arduino-ESP32 内核和选定的库，避免把 Arduino 加入原有工程。network.hpp 负责串口输入和 STA 配网。板级引脚、16 MB Flash、PSRAM 及串口设置沿用 esps31_32_board。

## 构建与检查

在已加载 ESP-IDF v6.1.1 的 Bash 终端，从仓库根目录运行以下命令。首次需要访问 GitHub 和 ESP 组件注册表。

```sh
./tools/check_network.sh
```

setup_network.py 固定源码提交，已有目录版本不一致会停止。各应用的 dependencies.lock 固定注册表组件。不要提交 deps、managed_components、sdkconfig 或 build。发布二进制前请核对上游许可证及对应源码提供要求，尤其是 GPL-3.0 的 ESP32-audioI2S。

## 上板

先核对 16 MB Flash、PSRAM、串口和原分区，按[开发环境搭建](../../docs/03_开发环境搭建.md)备份。仅在可覆盖固件和分区表时，从例程目录运行 `idf.py --preview -p <实际端口> flash monitor`。USB-UART 使用 921600，按行输入 SSID、密码，回车发送。连接超时后重新输入。串口输入不加密，不要分享包含口令的终端记录。

浏览器和板卡须在可互访的局域网内。页面没有身份验证，禁止对公网开放。摄像头和音频分别占用 GPIO0/1，两个应用均不启动 LCD 或触摸。见[实板验证记录](../../docs/validation.md)。
