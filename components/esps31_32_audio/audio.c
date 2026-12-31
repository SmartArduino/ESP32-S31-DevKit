/*
 * Speaker playback: ES8311 codec (U5) -> NS4150 class-D amp (U4) -> J2.
 *
 * Pin map from the schematic (module symbol, doc3 page 1):
 *   IO49 ES_MCLK   codec master clock, 256 x fs = 4.096 MHz at 16 kHz
 *   IO48 ES_SCLK   I2S bit clock
 *   IO46 ES_LRCK   I2S word select
 *   IO47 ES_DSDIN  I2S data, SoC -> codec (playback)
 *   IO45 ES_SDOUT  I2S data, codec -> SoC (capture, not used here)
 *   IO39 AMP_EN    NS4150 enable; the ES8311 driver drives it through pa_pin
 *
 * ES8311 (0x18), touch and camera SCCB share I2C0 (IO0/IO1). The
 * stress test borrows the touch bus even when the camera is off.
 * The SoC is the I2S master: it
 * produces MCLK/BCLK/WS and the codec runs in slave mode.
 *
 * The greeting itself is a 16 kHz mono s16 clip embedded by EMBED_FILES.
 * The codec's DAC is fed a stereo I2S stream, so each sample is duplicated
 * to both slots while writing.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdatomic.h>
#include <math.h>
#include "driver/gpio.h"
#include <string.h>
#include "esp_timer.h"
#include "stress.h"
#include "touch_bus_window.h"
#include "stress_music.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/i2s_std.h"
#include "esp_check.h"
#include "esp_log.h"

#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "es8311_codec.h"

#include "audio.h"
#include "lcd_board.h"

static const char *TAG = "audio";

#define AUDIO_I2S_PORT   I2S_NUM_0

#define AUDIO_RATE_HZ    16000
#define AUDIO_MCLK_X     256   /* MCLK = 4.096 MHz, ES8311's 16 kHz column */
#define AUDIO_VOLUME     50    /* 0..100, 100 = 0 dB on the DAC */
#define AUDIO_MIC_GAIN   24    /* dB on the ES8311 ADC (0..42, 6 dB steps) */

/* Mono frames converted to stereo per write; keeps each
 * i2s_channel_write() well inside the driver's 1 s timeout. */
#define CHUNK_FRAMES     512

/* Stereo frames per loopback round trip.  480 frames = 30 ms, so the mic
 * signal reaches the speaker roughly 30-60 ms later. */
#define LOOP_FRAMES      480

/* EMBED_FILES flattens the path, so the symbols carry only the file name. */
extern const uint8_t hello_pcm_start[] asm("_binary_hello_16k_mono_pcm_start");
extern const uint8_t hello_pcm_end[]   asm("_binary_hello_16k_mono_pcm_end");

static esp_codec_dev_handle_t s_codec;
static i2s_chan_handle_t s_tx, s_rx;
enum { STRESS_FRAMES = 320, STRESS_VOLUME = 60 };
static int16_t s_chunk[CHUNK_FRAMES * 2];
static int16_t s_loop[LOOP_FRAMES * 2];

/* The ES8311 control interface is already open and owned by audio_setup.
 * Schedule individual register operations, not an entire multi-ms open or
 * close sequence. The I2S data path never waits on RGB. */
static const audio_codec_ctrl_if_t *s_ctrl;
static bool ctrl_opened(const audio_codec_ctrl_if_t *self)
{
    return s_ctrl->is_open(s_ctrl);
}

static int ctrl_info(const audio_codec_ctrl_if_t *self, audio_codec_ctrl_info_t *info)
{
    return s_ctrl->get_info(s_ctrl, info);
}

static int ctrl_read(const audio_codec_ctrl_if_t *self, int reg, int n, void *data, int size)
{
    touch_bus_window_defer_control();
    return s_ctrl->read_reg(s_ctrl, reg, n, data, size);
}

static int ctrl_write(const audio_codec_ctrl_if_t *self, int reg, int n, void *data, int size)
{
    touch_bus_window_defer_control();
    return s_ctrl->write_reg(s_ctrl, reg, n, data, size);
}

static const audio_codec_ctrl_if_t s_timed_ctrl = {
    .is_open = ctrl_opened, .get_info = ctrl_info, .read_reg = ctrl_read, .write_reg = ctrl_write,
};

static esp_err_t audio_setup(i2c_master_bus_handle_t bus, bool stress_mode)
{
    ESP_RETURN_ON_FALSE(s_codec == NULL, ESP_ERR_INVALID_STATE, TAG,
                        "already initialised");

    ESP_RETURN_ON_FALSE(bus != NULL, ESP_ERR_INVALID_STATE, TAG,
                        "shared I2C bus not ready");

    /* --- I2S TX: 16 kHz, 16-bit, stereo, master --------------------- */
    i2s_chan_config_t chan_cfg =
        I2S_CHANNEL_DEFAULT_CONFIG(AUDIO_I2S_PORT, I2S_ROLE_MASTER);
    /* Send zeros while no clip is queued instead of repeating the tail. */
    chan_cfg.auto_clear = true;
    if (stress_mode) {
        chan_cfg.dma_desc_num = 3;
        chan_cfg.dma_frame_num = STRESS_FRAMES;
    }

    /* Allocate both directions together, as required for shared I2S clocks. */
    i2s_chan_handle_t tx = NULL;
    i2s_chan_handle_t rx = NULL;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan_cfg, &tx, &rx), TAG,
                        "i2s_new_channel failed");

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_RATE_HZ),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                        I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = AUDIO_MCLK_IO,
            .bclk = AUDIO_BCLK_IO,
            .ws = AUDIO_WS_IO,
            .dout = AUDIO_DOUT_IO,
            .din = AUDIO_DIN_IO,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };
    std_cfg.clk_cfg.mclk_multiple = AUDIO_MCLK_X;

    esp_err_t err = i2s_channel_init_std_mode(tx, &std_cfg);
    if (err != ESP_OK) {
        i2s_del_channel(tx);
        if (rx) i2s_del_channel(rx);
        ESP_LOGE(TAG, "i2s std init failed: %s", esp_err_to_name(err));
        return err;
    }

    if (rx) {
        /* The RX half shares the TX clocks and only needs its own data pin. */
        std_cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;
        std_cfg.gpio_cfg.bclk = I2S_GPIO_UNUSED;
        std_cfg.gpio_cfg.ws = I2S_GPIO_UNUSED;
        std_cfg.gpio_cfg.dout = I2S_GPIO_UNUSED;
        std_cfg.gpio_cfg.din = AUDIO_DIN_IO;
        err = i2s_channel_init_std_mode(rx, &std_cfg);
        if (err != ESP_OK) {
            i2s_del_channel(tx);
            i2s_del_channel(rx);
            ESP_LOGE(TAG, "i2s rx init failed: %s", esp_err_to_name(err));
            return err;
        }
    }

    /* --- codec control + data interfaces ---------------------------- */
    /* The control interface takes the 8-bit form of the address and shifts
     * it right by one; ES8311_CODEC_DEFAULT_ADDR (0x30) -> 7-bit 0x18. */
    audio_codec_i2c_cfg_t i2c_cfg = {
        .port = I2C_NUM_0,
        .addr = ES8311_CODEC_DEFAULT_ADDR,
        .bus_handle = bus,
        .clock_speed_hz = 100 * 1000,
    };
    const audio_codec_ctrl_if_t *ctrl = audio_codec_new_i2c_ctrl(&i2c_cfg);
    if (ctrl == NULL) {
        ESP_LOGE(TAG, "codec i2c ctrl init failed");
        i2s_del_channel(tx);
        if (rx) i2s_del_channel(rx);
        return ESP_FAIL;
    }

    audio_codec_i2s_cfg_t i2s_cfg = {
        .port = AUDIO_I2S_PORT,
        .rx_handle = rx,
        .tx_handle = tx,
        .clk_src = 0, /* I2S_CLK_SRC_DEFAULT */
    };
    const audio_codec_data_if_t *data_if = audio_codec_new_i2s_data(&i2s_cfg);
    if (data_if == NULL) {
        ESP_LOGE(TAG, "codec i2s data init failed");
        audio_codec_delete_ctrl_if(ctrl);
        i2s_del_channel(tx);
        if (rx) i2s_del_channel(rx);
        return ESP_FAIL;
    }

    /* --- ES8311 in DAC (playback) mode ------------------------------ */
    if (stress_mode) s_ctrl = ctrl;
    es8311_codec_cfg_t es_cfg = {
        .ctrl_if = stress_mode ? &s_timed_ctrl : ctrl,
        .gpio_if = audio_codec_new_gpio(),
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_BOTH,
        .pa_pin = AUDIO_AMP_EN_IO,
        .pa_reverted = false, /* AMP_EN is active high */
        .master_mode = false, /* the SoC drives BCLK/WS */
        .use_mclk = true,     /* MCLK comes from IO49 */
        .digital_mic = false,
        .invert_mclk = false,
        .invert_sclk = false,
        .hw_gain = {
            .pa_voltage = 5.0f,        /* NS4150 runs from VBUS_5V */
            .codec_dac_voltage = 3.3f,
            .pa_gain = 0.0f,
        },
        .no_dac_ref = true,
        .mclk_div = AUDIO_MCLK_X,
    };
    /* The codec sits on the camera's SCCB bus, which occasionally drops a
     * transaction; give the probe a few tries before giving up. */
    const audio_codec_if_t *codec_if = NULL;
    for (int attempt = 1; attempt <= 3 && codec_if == NULL; attempt++) {
        codec_if = es8311_codec_new(&es_cfg);
        if (codec_if == NULL) {
            ESP_LOGW(TAG, "ES8311 probe %d/3 failed (SCCB 0x18)", attempt);
            vTaskDelay(pdMS_TO_TICKS(30));
        }
    }
    if (codec_if == NULL) {
        ESP_LOGE(TAG, "ES8311 not responding (SCCB 0x18)");
        audio_codec_delete_gpio_if(es_cfg.gpio_if);
        audio_codec_delete_data_if(data_if);
        audio_codec_delete_ctrl_if(ctrl);
        i2s_del_channel(tx);
        if (rx) i2s_del_channel(rx);
        return ESP_FAIL;
    }

    esp_codec_dev_cfg_t dev_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_IN_OUT,
        .codec_if = codec_if,
        .data_if = data_if,
    };
    /* 编解码器首次设置采样格式前会先停用两个通道。 */
    err = i2s_channel_enable(tx);
    bool tx_started = err == ESP_OK;
    if (tx_started) err = i2s_channel_enable(rx);
    if (err == ESP_OK) s_codec = esp_codec_dev_new(&dev_cfg);
    if (s_codec == NULL) {
        ESP_LOGE(TAG, "codec setup failed (%s)", err == ESP_OK ? "allocation" : esp_err_to_name(err));
        if (err == ESP_OK) i2s_channel_disable(rx);
        if (tx_started) i2s_channel_disable(tx);
        audio_codec_delete_codec_if(codec_if);
        audio_codec_delete_gpio_if(es_cfg.gpio_if);
        audio_codec_delete_data_if(data_if);
        audio_codec_delete_ctrl_if(ctrl);
        i2s_del_channel(tx);
        if (rx) i2s_del_channel(rx);
        return ESP_FAIL;
    }

    s_tx = tx;
    s_rx = rx;
    if (stress_mode) return ESP_OK;

    /* Stored in the device and re-applied on every esp_codec_dev_open(),
     * so setting them once here is enough. */
    int vol_ret = esp_codec_dev_set_out_vol(s_codec, AUDIO_VOLUME);
    if (vol_ret != ESP_CODEC_DEV_OK) {
        ESP_LOGW(TAG, "set volume failed (%d)", vol_ret);
    }
    int gain_ret = esp_codec_dev_set_in_gain(s_codec, AUDIO_MIC_GAIN);
    if (gain_ret != ESP_CODEC_DEV_OK) {
        ESP_LOGW(TAG, "set mic gain failed (%d)", gain_ret);
    }

    ESP_LOGI(TAG, "ES8311 ready: %d Hz, 16-bit stereo duplex, MCLK %.3f MHz, "
             "amp on IO%d, mic on IO%d at %d dB", AUDIO_RATE_HZ,
             AUDIO_RATE_HZ * AUDIO_MCLK_X / 1e6, AUDIO_AMP_EN_IO, AUDIO_DIN_IO,
             AUDIO_MIC_GAIN);
    return ESP_OK;
}

esp_err_t audio_init(i2c_master_bus_handle_t bus)
{
    return audio_setup(bus, false);
}

static esp_err_t audio_open(void)
{
    ESP_RETURN_ON_FALSE(s_codec != NULL, ESP_ERR_INVALID_STATE, TAG,
                        "audio_init() not called");

    esp_codec_dev_sample_info_t fs = {
        .bits_per_sample = 16,
        .channel = 2,      /* the DAC is fed a stereo stream */
        .channel_mask = 0,
        .sample_rate = AUDIO_RATE_HZ,
        .mclk_multiple = AUDIO_MCLK_X,
    };
    int ret = ESP_CODEC_DEV_DRV_ERR;
    for (int attempt = 1; attempt <= 3; attempt++) {
        ret = esp_codec_dev_open(s_codec, &fs);
        if (ret == ESP_CODEC_DEV_OK) {
            break;
        }
        ESP_LOGW(TAG, "codec open %d/3 failed (%d)", attempt, ret);
        esp_codec_dev_close(s_codec);
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    if (ret != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "codec open failed (%d)", ret);
        return ESP_FAIL;
    }

    return ESP_OK;
}

esp_err_t audio_play_hello(void)
{
    ESP_RETURN_ON_ERROR(audio_open(), TAG, "open failed");
    size_t total = (size_t)(hello_pcm_end - hello_pcm_start);
    const int16_t *mono = (const int16_t *)hello_pcm_start;
    size_t frames = total / sizeof(int16_t);
    ESP_LOGI(TAG, "playing greeting: %u frames, %.0f ms",
             (unsigned)frames, frames * 1000.0f / AUDIO_RATE_HZ);

    esp_err_t err = ESP_OK;
    while (frames > 0) {
        size_t n = frames < CHUNK_FRAMES ? frames : CHUNK_FRAMES;
        for (size_t i = 0; i < n; i++) {
            s_chunk[2 * i] = mono[i];
            s_chunk[2 * i + 1] = mono[i];
        }
        int wr = esp_codec_dev_write(s_codec, s_chunk, (int)(n * 2 * sizeof(int16_t)));
        if (wr != ESP_CODEC_DEV_OK) {
            ESP_LOGE(TAG, "write failed (%d)", wr);
            err = ESP_FAIL;
            break;
        }
        mono += n;
        frames -= n;
    }

    /* Let the DMA FIFO and the codec play out the tail before the amp is
     * shut down, otherwise the last syllable gets cut off. */
    vTaskDelay(pdMS_TO_TICKS(120));
    esp_codec_dev_close(s_codec);

    if (err == ESP_OK) {
        ESP_LOGI(TAG, "greeting done");
    }
    return err;
}

/* Duplex stream: the ES8311 ADC puts the microphone on the left slot and
 * leaves the right slot empty (no_dac_ref), so the right slot is filled with
 * a copy of the left one.  That also guarantees the DAC sees the signal
 * whichever slot it latches onto. */
static void audio_loopback_task(void *arg)
{
    (void)arg;
    esp_codec_dev_sample_info_t fs = {
        .bits_per_sample = 16,
        .channel = 2,
        .channel_mask = 0,
        .sample_rate = AUDIO_RATE_HZ,
        .mclk_multiple = AUDIO_MCLK_X,
    };
    int ret = ESP_CODEC_DEV_DRV_ERR;
    for (int attempt = 1; attempt <= 3; attempt++) {
        ret = esp_codec_dev_open(s_codec, &fs);
        if (ret == ESP_CODEC_DEV_OK) {
            break;
        }
        ESP_LOGW(TAG, "loopback open %d/3 failed (%d)", attempt, ret);
        esp_codec_dev_close(s_codec);
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    if (ret != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "loopback unavailable (%d)", ret);
        vTaskDelete(NULL);
        return;
    }

    esp_codec_dev_set_in_gain(s_codec, AUDIO_MIC_GAIN);
    ESP_LOGI(TAG, "mic loopback running: %d frames per pass (%.0f ms), "
             "mic gain %d dB, volume %d", LOOP_FRAMES,
             LOOP_FRAMES * 1000.0f / AUDIO_RATE_HZ, AUDIO_MIC_GAIN, AUDIO_VOLUME);

    const int bytes = (int)sizeof(s_loop);

    for (;;) {
        int rd = esp_codec_dev_read(s_codec, s_loop, bytes);
        if (rd != ESP_CODEC_DEV_OK) {
            ESP_LOGW(TAG, "mic read failed (%d)", rd);
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        /* Left slot carries the mic; copy it to the right slot for the DAC. */
        for (int i = 0; i < LOOP_FRAMES; i++) {
            s_loop[2 * i + 1] = s_loop[2 * i];
        }
        int wr = esp_codec_dev_write(s_codec, s_loop, bytes);
        if (wr != ESP_CODEC_DEV_OK) {
            ESP_LOGW(TAG, "speaker write failed (%d)", wr);
        }
    }
}

esp_err_t audio_loopback_start(void)
{
    ESP_RETURN_ON_FALSE(s_codec != NULL, ESP_ERR_INVALID_STATE, TAG,
                        "audio_init() not called");
    BaseType_t ok = xTaskCreate(audio_loopback_task, "mic_loop", 4096, NULL, 6,
                                NULL);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "failed to create loopback task");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

#if CONFIG_LCD_STRESS_AUDIO
static atomic_int s_sound_state = SOUND_WAIT;
static atomic_int s_want_sound = -1;

sound_state_t audio_stress_state(void)
{
    return atomic_load(&s_sound_state);
}

/* Codec I/O stays on the worker; a bus error must not block the UI. */
void audio_stress_enable(bool enabled) { atomic_store(&s_want_sound, enabled); }
void audio_stress_toggle(void) { audio_stress_enable(atomic_load(&s_want_sound) == 0); }

static atomic_bool s_want_mic;
static portMUX_TYPE s_meter_lock = portMUX_INITIALIZER_UNLOCKED;
static mic_stats_t s_meter;

void mic_stress_enable(bool enabled) { atomic_store(&s_want_mic, enabled); }
void mic_stress_toggle(void) { mic_stress_enable(!atomic_load(&s_want_mic)); }

mic_stats_t mic_stress_stats(void)
{
    portENTER_CRITICAL(&s_meter_lock);
    mic_stats_t result = s_meter;
    portEXIT_CRITICAL(&s_meter_lock);
    return result;
}

static void publish_meter(mic_stats_t m)
{
    portENTER_CRITICAL(&s_meter_lock);
    s_meter = m;
    portEXIT_CRITICAL(&s_meter_lock);
}

static int dbfs(float amplitude)
{
    return amplitude < 1 ? -96 : (int)lroundf(20.0f * log10f(amplitude / 32768.0f));
}

static esp_err_t mic_sample(mic_stats_t *m)
{
    size_t received = 0;
    esp_err_t rc = i2s_channel_read(s_rx, s_loop, STRESS_FRAMES * 4, &received, 40);
    if (rc != ESP_OK || received != STRESS_FRAMES * 4) return rc == ESP_OK ? ESP_FAIL : rc;
    /* Only the left slot carries the microphone. Publish levels, never PCM. */
    int peak = 0;
    int64_t squares = 0;
    for (int i = 0; i < STRESS_FRAMES; ++i) {
        int v = s_loop[2*i];
        if (v < 0) v = -v;
        if (v > peak) peak = v;
        if (v >= 32767) ++m->clips;
        squares += v * v;
    }
    m->rms_db = dbfs(sqrtf((float)squares / STRESS_FRAMES));
    m->peak_db = dbfs(peak);
    m->active = true;
    publish_meter(*m);
    return ESP_OK;
}

static bool want_music(int64_t due)
{
    int want = atomic_load(&s_want_sound);
    return want < 0 ? esp_timer_get_time() >= due : want != 0;
}

static void audio_stress_worker(void *arg)
{
    const int64_t due = esp_timer_get_time() + 10000000;
    unsigned blocks = 0, errors = 0;
    for (;;) {
        while (!want_music(due) && !atomic_load(&s_want_mic)) {
            if (audio_stress_state() != SOUND_ERROR)
                atomic_store(&s_sound_state, atomic_load(&s_want_sound) < 0 ? SOUND_WAIT : SOUND_OFF);
            vTaskDelay(pdMS_TO_TICKS(25));
        }
        atomic_store(&s_sound_state, SOUND_INIT);
        stress_phase_mark("AUDIO", "CONFIG_BEGIN");
        stress_config_busy(true);
        esp_err_t err = s_codec ? ESP_OK : audio_setup(arg, true);
        if (err == ESP_OK) err = audio_open();
        if (err == ESP_OK && esp_codec_dev_set_out_vol(s_codec, STRESS_VOLUME) != ESP_CODEC_DEV_OK)
            err = ESP_FAIL;
        /* Codec open starts both directions. Keep RX stopped until requested.
         * With MIC alone, the TX clock runs with zero data and PA disabled. */
        if (err == ESP_OK) err = i2s_channel_disable(s_rx);
        if (err == ESP_OK) err = gpio_set_level(AUDIO_AMP_EN_IO, 0);
        stress_config_busy(false);
        if (err == ESP_OK) stress_phase_mark("AUDIO", "CONFIG_DONE");
        bool playing = false, recording = false;
        mic_stats_t meter = {0};
        unsigned inputs = 0;
        int64_t last = esp_timer_get_time();
        while (err == ESP_OK) {
            bool sound = want_music(due), mic = atomic_load(&s_want_mic);
            if (!sound && !mic) break;
            if (mic != recording) {
                if (mic && esp_codec_dev_set_in_gain(s_codec, 24.0f) != ESP_CODEC_DEV_OK) err = ESP_FAIL;
                if (err == ESP_OK) err = mic ? i2s_channel_enable(s_rx) : i2s_channel_disable(s_rx);
                if (err != ESP_OK) break;
                recording = mic;
                meter = (mic_stats_t){0};
                publish_meter(meter);
                stress_phase_mark("MIC", mic ? "START" : "STOP");
            }
            if (sound != playing) {
                if (sound) stress_music_start();
                err = gpio_set_level(AUDIO_AMP_EN_IO, sound);
                if (err != ESP_OK) break;
                playing = sound;
            }
            if (!sound) atomic_store(&s_sound_state, atomic_load(&s_want_sound) < 0 ? SOUND_WAIT : SOUND_OFF);
            if (sound) {
                stress_music_render(s_chunk, STRESS_FRAMES);
                size_t sent = 0;
                err = i2s_channel_write(s_tx, s_chunk, STRESS_FRAMES * 4, &sent, 100);
                if (err == ESP_OK && sent != STRESS_FRAMES * 4) err = ESP_FAIL;
                if (err != ESP_OK) break;
                if (audio_stress_state() != SOUND_PLAY) {
                    atomic_store(&s_sound_state, SOUND_PLAY);
                    stress_phase_mark("AUDIO", "PLAY");
                }
                ++blocks;
            }
            if (mic) {
                err = mic_sample(&meter);
                if (err != ESP_OK) break;
                ++inputs;
            }
            int64_t now = esp_timer_get_time();
            if (now - last >= 2000000) {
                printf("AUDIO blocks=%u music=%d errors=%u volume=%d mic=%d inputs=%u rms_db=%d peak_db=%d clips=%u\n",
                       blocks, sound, errors, STRESS_VOLUME, mic, inputs, meter.rms_db, meter.peak_db, meter.clips);
                last = now;
            }
        }
        stress_phase_mark("AUDIO", "STOP_BEGIN");
        if (recording) stress_phase_mark("MIC", "STOP");
        gpio_set_level(AUDIO_AMP_EN_IO, 0);
        stress_config_busy(true);
        if (s_codec) esp_codec_dev_close(s_codec);
        stress_config_busy(false);
        memset(s_loop, 0, sizeof(s_loop));
        if (err != ESP_OK) {
            ++errors;
            printf("AUDIO failed rc=%s errors=%u\n", esp_err_to_name(err), errors);
            bool mic_failed = atomic_exchange(&s_want_mic, false);
            atomic_store(&s_want_sound, 0);
            atomic_store(&s_sound_state, SOUND_ERROR);
            publish_meter((mic_stats_t){.failed = mic_failed});
        } else {
            publish_meter((mic_stats_t){0});
            atomic_store(&s_sound_state, SOUND_OFF);
        }
        stress_phase_mark("AUDIO", "STOP_DONE");
    }
}

esp_err_t audio_stress_start(i2c_master_bus_handle_t bus)
{
    if (bus && xTaskCreate(audio_stress_worker, "es8311_play", 6144, bus, 5, NULL) == pdPASS)
        return ESP_OK;
    atomic_store(&s_sound_state, SOUND_ERROR);
    return bus ? ESP_ERR_NO_MEM : ESP_ERR_INVALID_STATE;
}
#endif
