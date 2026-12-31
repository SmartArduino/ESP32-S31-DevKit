# ESP32-S31-DevKit 实板验证记录

2026-12-31，单块 ESPS31-32-DevKit，ESP32-S31 v0.0，16 MiB Flash，16 MiB PSRAM，ESP-IDF v6.1.1。现场确认屏幕显示、触摸和扬声器正常。

加载 SDK 后，在仓库根目录执行 `./tools/check_all.sh`，可复现主机输入测试、14 个独立工程的构建与镜像校验。实板测试另行进行。测试板已备份完整 Flash 并校验，保留原引导程序和分区表，逐项写入并校验位于 `0x10000` 的 6 MiB factory 分区内的应用镜像。其他板卡请先[核对分区及备份](03_开发环境搭建.md)，不要照搬地址。未测试空白 Flash 全量部署。

| 工程 | 实测结果 |
| --- | --- |
| audio | ES8311 播放 9399 帧提示音。修正 I²S 通道启动顺序后未再出现重复停用错误 |
| sdcard | 4 MiB 写入、回读校验及卸载成功，写 6.23 MB/s，读 7.89 MB/s |
| camera | GC2145 1600×1200 RGB565 预览约 4.1 fps，无采集超时和短帧 |
| lcd_lvgl | ST7102 和触控初始化完成，LVGL 480×854 |
| lvgl_widgets | 控件页启动，触摸控制器就绪 |
| qr_display | 成功生成 29 模块宽的二维码，缩放 10 倍，手机扫码识别为 `https://github.com/doit-open-org/ESPS31-32`，与固件配置一致 |
| json_panel | 依次发送 75、101、25，更新到 75，丢弃越界值，再更新到 25 |
| wifi | 扫描到 18 个接入点，显示 16 个。联网和 DHCP 由下列网络例程验证 |
| ble | Windows GATT 客户端读取 ready，写入 hello 后回读一致 |
| bluetooth_classic | Windows RFCOMM 客户端发送 8 字节，SPP 回显一致 |
| gpio_viewer | 首页、/sampling、/release、/espinfo 均返回 HTTP 200，Edge 加载板载页面显示 62 个编号，GPIO61 经下载电路切换三次，事件流与页面均按 HIGH → LOW → HIGH 变化。其余引脚未逐个施加信号 |
| web_camera | 首页返回 200，连续 6 次 /capture 均可解码为 320×240 JPEG，首帧偏亮 |
| web_radio | 局域网 HTTP 测试音，识别 WAV 48000 Hz，音量 7 → 8 → 7，按 x 后返回地址输入。另测本地 44.1 kHz MP3 和公网 France Info HTTPS 直播（48 kHz MP3），均报告播放进度，停止后可重新输入地址 |
| stress | CPU+RAM 负载下相机、麦克风、扬声器和 TF 卡联调，15 轮 4 MiB 文件校验通过，停止时 SD 错误为 0，音频与相机计数未报错 |

一次交互中出现 `crc=1`、`failed_reports=1`。后续采样记录 14 份触摸报告、两次按下和抬起，`crc=0`。未确定首次异常原因，不能排除偶发丢点。以上为短时功能测试，未做长时间老化或多板一致性测试。

最后一轮 CPU+RAM 短测连续记录 61 个周期，相机累计 495 帧，未见超时、显示停顿或异常重启。本轮没有触摸输入，触摸结论依据前一轮交互。
