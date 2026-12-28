#pragma once

#include "driver/i2c_master.h"
#include "esp_err.h"
#include "sdkconfig.h"

/*
 * Speaker output: ES8311 codec -> NS4150 class-D amp -> J2 connector.
 * Microphone input: on-board mic -> ES8311 ADC -> ES_SDOUT (IO45).
 *
 * audio_init() borrows the caller-owned I2C0 bus and prepares the duplex
 * I2S stream. Keep the bus alive while using the codec.
 */
esp_err_t audio_init(i2c_master_bus_handle_t bus);

/* Play the greeting baked into the binary, blocking until it has been fed to
 * the DMA.  Safe to call repeatedly; the codec is powered down in between. */
esp_err_t audio_play_hello(void);

/* Start a real-time microphone -> speaker loopback.  Opens the codec in
 * duplex mode and runs forever on its own task, so it returns as soon as the
 * task is created.  Call it after audio_init(). */
esp_err_t audio_loopback_start(void);

#if CONFIG_LCD_STRESS_AUDIO
typedef enum { SOUND_WAIT, SOUND_INIT, SOUND_PLAY, SOUND_OFF, SOUND_ERROR } sound_state_t;
/* The same codec serves the music output and an opt-in, level-only input. */
typedef struct {
    bool active, failed;
    int rms_db, peak_db;
    unsigned clips;
} mic_stats_t;
void mic_stress_enable(bool enabled);
void mic_stress_toggle(void);
mic_stats_t mic_stress_stats(void);
esp_err_t audio_stress_start(i2c_master_bus_handle_t bus);
sound_state_t audio_stress_state(void);
void audio_stress_enable(bool enabled);
void audio_stress_toggle(void);
#endif
