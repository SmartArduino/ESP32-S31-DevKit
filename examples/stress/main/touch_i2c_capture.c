#include "sdkconfig.h"
#if CONFIG_LCD_TOUCH_I2C_CAPTURE
#include "touch_i2c_probe.h"
#include <inttypes.h>
#include <stdio.h>
#include "driver/rmt_rx.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lcd_board.h"

typedef struct {
    TaskHandle_t task;
    uint32_t bit;
    size_t count;
    rmt_symbol_word_t symbols[64];
} capture_t;
static capture_t s_scl, s_sda;

static bool capture_done(rmt_channel_handle_t channel, const rmt_rx_done_event_data_t *event, void *ctx)
{
    (void)channel;
    capture_t *capture = ctx;
    capture->count = event->num_symbols;
    BaseType_t wake = pdFALSE;
    xTaskNotifyFromISR(capture->task, capture->bit, eSetBits, &wake);
    return wake == pdTRUE;
}

static void dump_capture(const char *line, const capture_t *capture, int64_t arm_us)
{
    printf("TP_WAVE line=%s arm_us=%" PRId64 " symbols=%u data=", line, arm_us, (unsigned)capture->count);
    for (size_t i = 0; i < capture->count; ++i) {
        rmt_symbol_word_t s = capture->symbols[i];
        printf("%u:%u,%u:%u;", s.level0, s.duration0, s.level1, s.duration1);
    }
    putchar('\n');
}

esp_err_t touch_i2c_capture(i2c_master_bus_handle_t bus)
{
    rmt_channel_handle_t scl = NULL, sda = NULL;
    i2c_master_dev_handle_t dev = NULL;
    const i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x55,
        .scl_speed_hz = 100000, .scl_wait_us = 10000,
    };
    esp_err_t err = i2c_master_bus_add_device(bus, &config, &dev);
    if (err != ESP_OK) return err;
    rmt_rx_channel_config_t rx = {
        .gpio_num = LCD_PIN_SPI_SCL, .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10000000, .mem_block_symbols = 48,
    };
    err = rmt_new_rx_channel(&rx, &scl);
    if (err != ESP_OK) goto cleanup;
    rx.gpio_num = LCD_PIN_SPI_SDA;
    err = rmt_new_rx_channel(&rx, &sda);
    if (err != ESP_OK) goto cleanup;
    s_scl.task = s_sda.task = xTaskGetCurrentTaskHandle();
    s_scl.bit = 1; s_sda.bit = 2;
    const rmt_rx_event_callbacks_t callbacks = {.on_recv_done = capture_done};
    if ((err = rmt_rx_register_event_callbacks(scl, &callbacks, &s_scl)) != ESP_OK) goto cleanup;
    if ((err = rmt_rx_register_event_callbacks(sda, &callbacks, &s_sda)) != ESP_OK) goto cleanup;
    if ((err = rmt_enable(scl)) != ESP_OK) goto cleanup;
    if ((err = rmt_enable(sda)) != ESP_OK) goto cleanup;
    const rmt_receive_config_t receive = {.signal_range_min_ns = 100, .signal_range_max_ns = 2000000};
    for (unsigned trial = 0; trial < 24; ++trial) {
        for (unsigned phase = 0; phase < 2; ++phase) {
            uint32_t bits;
            (void)xTaskNotifyWait(0, UINT32_MAX, &bits, 0);
            s_scl.count = s_sda.count = 0;
            int64_t scl_arm = esp_timer_get_time();
            if ((err = rmt_receive(scl, s_scl.symbols, sizeof(s_scl.symbols), &receive)) != ESP_OK) goto cleanup;
            int64_t sda_arm = esp_timer_get_time();
            if ((err = rmt_receive(sda, s_sda.symbols, sizeof(s_sda.symbols), &receive)) != ESP_OK) goto cleanup;
            int64_t started = esp_timer_get_time();
            uint8_t status = 0xA5;
            const uint8_t address[] = {0, 1};
            esp_err_t io = phase == 0 ? i2c_master_transmit(dev, address, 2, 25) :
                                       i2c_master_receive(dev, &status, 1, 25);
            int64_t elapsed = esp_timer_get_time() - started;
            uint32_t done = 0;
            while (done != 3) {
                if (!xTaskNotifyWait(0, UINT32_MAX, &bits, pdMS_TO_TICKS(100))) break;
                done |= bits & 3;
            }
            printf("TP_WAVE_BEGIN trial=%u phase=%s rc=%s code=0x%X elapsed_us=%" PRId64 " rx=0x%02X done=%lu tick_ns=100\n",
                   trial, phase == 0 ? "TX_REGISTER" : "RX_STATUS", esp_err_to_name(io),
                   (unsigned)io, elapsed, status, (unsigned long)done);
            dump_capture("SCL", &s_scl, scl_arm);
            dump_capture("SDA", &s_sda, sda_arm);
            puts("TP_WAVE_END");
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
cleanup:
    if (scl) { (void)rmt_disable(scl); (void)rmt_del_channel(scl); }
    if (sda) { (void)rmt_disable(sda); (void)rmt_del_channel(sda); }
    if (dev) (void)i2c_master_bus_rm_device(dev);
    return err;
}
#endif
