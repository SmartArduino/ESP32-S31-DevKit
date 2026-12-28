#include "sdkconfig.h"

#if CONFIG_LCD_TOUCH_I2C_SELFTEST
#include "touch_i2c_probe.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lcd_board.h"

typedef struct {
    const char *name;
    uint32_t hz, gap_us;
    bool combined;
} profile_t;

typedef struct {
    unsigned tx_errors, rx_errors, combined_errors;
    unsigned status_ok, normal, other_status, info_ok, info_bad;
    esp_err_t first_error;
} stats_t;

static int s_phase_us = -1;

static void wait_phase(void)
{
    if (s_phase_us < 0) return;
    const int64_t deadline = esp_timer_get_time() + 25000;
    while (esp_timer_get_time() < deadline) {
        uint32_t age = (uint32_t)esp_timer_get_time() - touch_test_vsync_timestamp();
        if (age >= (uint32_t)s_phase_us && age < (uint32_t)s_phase_us + 250) return;
        esp_rom_delay_us(10);
    }
}

static esp_err_t probe_read(i2c_master_dev_handle_t dev, const profile_t *profile,
                            uint16_t reg, uint8_t *data, size_t count, stats_t *stats)
{
    const uint8_t address[] = {reg >> 8, reg & 0xFF};
    memset(data, 0xA5, count);
    esp_err_t err;
    if (profile->combined) {
        err = i2c_master_transmit_receive(dev, address, 2, data, count, 25);
        if (err != ESP_OK) ++stats->combined_errors;
    } else {
        err = i2c_master_transmit(dev, address, 2, 25);
        esp_rom_delay_us(profile->gap_us);
        if (err != ESP_OK) ++stats->tx_errors;
        else {
            err = i2c_master_receive(dev, data, count, 25);
            if (err != ESP_OK) ++stats->rx_errors;
        }
    }
    esp_rom_delay_us(5);
    if (err != ESP_OK && stats->first_error == ESP_OK) stats->first_error = err;
    return err;
}

esp_err_t touch_i2c_probe(i2c_master_bus_handle_t bus, bool all_profiles)
{
#if CONFIG_LCD_TOUCH_I2C_CAPTURE
    return touch_i2c_capture(bus);
#endif
    static const profile_t profiles[] = {
        {"stop400_5", 400000, 5, false},
        {"stop50_5", 50000, 5, false},
        {"stop25_5", 25000, 5, false},
        {"stop100_100", 100000, 100, false},
        {"stop100_1000", 100000, 1000, false},
        {"combined100", 100000, 0, true},
        {"combined50", 50000, 0, true},
        {"stop100_5_again", 100000, 5, false},
    };
    enum { TRIALS = 160 };
    puts("TP_TEST_BEGIN read_only=1 reset_pulses=0 retries=0");
    for (unsigned i = 0; i < sizeof(profiles) / sizeof(profiles[0]); ++i) {
        if (i > 0 && !all_profiles) break;
        const profile_t *profile = &profiles[i];
        i2c_master_dev_handle_t dev = NULL;
        const i2c_device_config_t config = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x55,
            .scl_speed_hz = profile->hz, .scl_wait_us = 10000,
        };
        esp_err_t err = i2c_master_bus_add_device(bus, &config, &dev);
        if (err != ESP_OK) return err;
        stats_t stats = {0};
        const int64_t start = esp_timer_get_time();
        for (unsigned trial = 0; trial < TRIALS; ++trial) {
            wait_phase();
            uint8_t status;
            err = probe_read(dev, profile, 1, &status, 1, &stats);
            if (err == ESP_OK) {
                ++stats.status_ok;
                if (status == 0) {
                    ++stats.normal;
                    uint8_t info[16];
                    if (probe_read(dev, profile, 0, info, sizeof(info), &stats) == ESP_OK) {
                        ++stats.info_ok;
                        unsigned w = ((info[5] & 0x3F) << 8) | info[6];
                        unsigned h = ((info[7] & 0x3F) << 8) | info[8];
                        if (info[1] != 0 || w != LCD_H_RES || h != LCD_V_RES || info[9] != 5)
                            ++stats.info_bad;
                    }
                } else ++stats.other_status;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        err = i2c_master_bus_rm_device(dev);
        if (err != ESP_OK) return err;
        printf("TP_TEST profile=%s hz=%lu gap_us=%lu trials=%u status_ok=%u normal=%u other=%u info_ok=%u info_bad=%u tx_err=%u rx_err=%u combined_err=%u first_error=%s elapsed_ms=%" PRId64 "\n",
               profile->name, (unsigned long)profile->hz, (unsigned long)profile->gap_us,
               TRIALS, stats.status_ok, stats.normal, stats.other_status, stats.info_ok,
               stats.info_bad, stats.tx_errors, stats.rx_errors, stats.combined_errors, esp_err_to_name(stats.first_error),
               (esp_timer_get_time() - start) / 1000);
    }
    puts("TP_TEST_END");
    return ESP_OK;
}

esp_err_t touch_i2c_phase_probe(i2c_master_bus_handle_t bus)
{
    for (int phase = 14500; phase <= 14500; phase += 2000) {
        s_phase_us = phase;
        printf("TP_PHASE us=%d\n", phase);
        esp_err_t err = touch_i2c_probe(bus, false);
        if (err != ESP_OK) { s_phase_us = -1; return err; }
    }
    s_phase_us = -1;
    return ESP_OK;
}

#endif
