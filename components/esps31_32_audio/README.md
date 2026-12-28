# esps31_32_audio

开发板的 ES8311 音频代码。共用 I²C0 配置 `0x18` 的 ES8311。I²S0 使用 16 kHz、16 位立体声，MCLK 为 4.096 MHz，GPIO39 控制功放。初始化接口 `audio_init(bus)` 接收调用方创建的 I²C0 总线，播放、回放期间保持总线有效。

`sample/hello_16k_mono.pcm` 是同板参考工程的 16 kHz、16 位小端单声道提示音，经 ESP-IDF 嵌入后由播放函数复制到两个 I²S 槽。

独立播放见 [audio](../../examples/audio/)。[stress](../../examples/stress/) 额外启用连续音乐和麦克风电平，寄存器访问会避开触摸采样窗口。
