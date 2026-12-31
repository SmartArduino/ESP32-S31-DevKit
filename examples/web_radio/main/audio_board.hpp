#pragma once
extern "C" {
#include "esps31_32_board.h"
}
#include "driver/i2c_master.h"
#include "esp_codec_dev_defaults.h"
static bool codec() {
    i2c_master_bus_handle_t handle;
    if (esps31_32_i2c_open(&handle) != ESP_OK) return false;
    audio_codec_i2c_cfg_t ctrl{};
    ctrl.bus_handle = handle;
    ctrl.addr = ES8311_CODEC_DEFAULT_ADDR;
    if (i2c_master_probe(handle, ctrl.addr >> 1, 100) != ESP_OK) {
        ctrl.addr = 0x32;
        if (i2c_master_probe(handle, ctrl.addr >> 1, 100) != ESP_OK) return false;
    }
    es8311_codec_cfg_t cfg{};
    cfg.ctrl_if = audio_codec_new_i2c_ctrl(&ctrl);
    cfg.gpio_if = audio_codec_new_gpio();
    if (!cfg.ctrl_if || !cfg.gpio_if) return false;
    cfg.codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC;
    cfg.pa_pin = AUDIO_AMP_EN_IO;
    cfg.use_mclk = true;
    cfg.mclk_div = 256;
    const auto *dac = es8311_codec_new(&cfg);
    if (!dac) return false;
    // 与音频库的 32 位双声道 Philips I2S 时隙一致。
    esp_codec_dev_sample_info_t format{};
    format.sample_rate = 48000;
    format.bits_per_sample = 32;
    format.channel = 2;
    format.mclk_multiple = 256;
    return !dac->set_fs(dac, &format) && !dac->set_vol(dac, -12.0f)
        && !dac->enable(dac, true);
}
