# stress · 综合联调

接好 JP2 和 JP4。按需接入 JP1 GC2145、J2 喇叭及 FAT TF 卡。此工程从同板参考项目移植综合压测入口，默认运行全屏动画、触摸、双核 CPU 和 PSRAM 负载。CAM 约 3 秒后自动启动，SND 约 10 秒后启动。

## 编译和烧录

从项目根目录执行，先加载支持 `esp32s31` 的 ESP-IDF 环境。

```sh
cd examples/stress
idf.py --preview set-target esp32s31
idf.py --preview build
idf.py --preview -p /dev/ttyUSB0 flash monitor
```

将 `/dev/ttyUSB0` 换成实际的 USB-UART 设备。有出厂固件的板子请先参阅[分区确认及备份说明](../../docs/03_开发环境搭建.md#3-烧录及串口监视)。

## 运行结果

上电后观察屏幕和串口 `STRESS` 记录。触摸 **BASE**、**CPU**、**CPU+RAM** 切换额外负载，**CLEAR** 清零计数。可点按 **CAM**、**SND**、**SD**、**MIC** 分别控制相机预览、音乐、TF 文件测试和麦克风电平。TF 和麦克风默认关闭，拔卡前先停止 SD 并等界面显示 **OFF**。

默认按原理图直出 RGB565。SPI9 读回异常与触摸连续三次成功读到零扫描计数共用最多两次启动重试。首帧状态页完成 DMA 交接后亮屏。可用 `edge on` 打开色条，用 `map std`、`map rb`、`map alt` 分别对照原理图顺序、红蓝交换和三通道交换。

串口可发送 `cam on/off`、`snd on/off`、`sd on/off`、`mic on/off`，其中 `on/off` 选择一个参数。每条指令用回车或换行结束。`VS` 是显示扫描频率，`UI` 是交接的新画面帧率，`RPT` 是读到的有效触点报告数，`CRC` 与 `FAIL` 分别是校验失败和最终读取或解码失败窗口数。比较 CAM/SND 开关时，先等配置完成，再比较稳定运行期间的增量。

屏幕上电、颜色与时序检查，及触摸异常的复测步骤见 [ST7102 调试指南](../../docs/05_ST7102调试指南.md)。
