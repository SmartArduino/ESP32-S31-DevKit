# ES8311 网络播放器

本例程按 GPL-3.0-only 发布，见本目录的 [LICENSE](LICENSE)。仓库根目录的 Apache-2.0 不适用于本例程的组合程序。

基于 [schreibfaul1/ESP32-audioI2S](https://github.com/schreibfaul1/ESP32-audioI2S)，使用 ESP-IDF v6.1.1。以下命令从仓库根目录执行。

```sh
python3 tools/setup_network.py web_radio
cd examples/web_radio
idf.py --preview build
```

**本例单独使用 2 MiB factory 分区，起始地址为 0x10000。** 原项目默认的 1500 KiB 分区放不下当前镜像。若现有分区不足，请先备份并核对整张分区表，不能直接使用 app-flash。完整烧录会改写引导程序、分区表和应用。

断电后将扬声器跨接 J2 的 1、2 脚，任一端均不可接地。复用板级 I²C0 和 AUDIO_* 引脚。由音频库独占 I²S，ES8311 工作在 DAC 模式，48 kHz、32 位双声道时隙，单声道输出至 NS4150。

联网后按行输入有权使用的 HTTP(S) 音频直链，建议先测试局域网 MP3 文件。检查是否有清晰声音，按 + 或 - 调节音量，按 x 停止并输入下一条地址。若编解码器初始化失败，检查 GPIO0/1 和 ES8311。

[烧录与配网说明](../../components/esps31_32_network/)。USB-UART 921600，按提示逐行输入 2.4 GHz Wi-Fi 名称和密码。见[实板验证记录](../../docs/validation.md)。
