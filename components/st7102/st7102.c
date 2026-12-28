/*
 * ST7102 (Sitronix TDDI) panel init over 3-wire SPI9.
 *
 * Panel: 4.96" 480x854 TDDI, RGB565 video input + SPI control.
 * The board wires the panel for "RGB(video) + SPI9", i.e. IM[2:0] = 011.
 *
 * The 3-wire interface has no DC pin: every transfer is 9 bits, MSB first,
 * bit8 = D/C (0 = command, 1 = parameter), bits7..0 = data.  SDA is sampled
 * on the rising edge of SCL (ST7102 datasheet 5.5.1.1).
 *
 * Reset, command order and shared-bus handover follow the PXA board's
 * doit-esp32s31-devkit/src/doit_s31_panel.c (Apache-2.0, 2026 SmartArduino).
 * Keep this board-specific sequence intact for comparison on the same module.
 */

#include "st7102.h"

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_lcd_panel_commands.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/soc_caps.h"
#include <inttypes.h>
#include <stdio.h>

static st7102_pins_t s_pins;
static st7102_startup_t s_startup = {
    .reset_released_us = -1, .init_finished_us = -1, .bus_released_us = -1,
};

st7102_startup_t st7102_get_startup(void)
{
    return s_startup;
}

typedef struct {
    uint8_t cmd;
    uint8_t len;
    uint8_t data[48];
    uint16_t delay_ms;
} lcd_init_cmd_t;

static const lcd_init_cmd_t s_init_cmds[] = {
    /* Match the board reference: sleep in, display off, then vendor setup. */
    {0x10, 0, {0}, 5},
    {0x28, 0, {0}, 5},

    /* ------ Vendor settings (华星 r050hx_st7102_480x854 init table) ------- */
    {0x99, 3, {0x71, 0x02, 0xA2}, 0},   /* unlock */
    {0x99, 3, {0x71, 0x02, 0xA3}, 0},
    {0x99, 3, {0x71, 0x02, 0xA4}, 0},
    {0xA4, 1, {0x31}, 0},               /* vendor: 2-lane (no effect in RGB mode) */
    {0xB0, 7, {0x22, 0x6B, 0x1E, 0x75, 0x2F, 0x39, 0x43}, 0},
    {0xB7, 2, {0x7D, 0x7D}, 0},
    {0xBF, 2, {0x90, 0x90}, 0},
    {0xBA, 8, {0x72, 0x76, 0x52, 0xD6, 0xC0, 0x20, 0x00, 0x00}, 0},
    {0xD7, 6, {0x00, 0x0B, 0xC6, 0x19, 0xAB, 0xAB}, 0},
    {0xA3, 32, {0x51, 0x03, 0x88, 0x00, 0x44, 0x00, 0x00, 0x00,
                0x00, 0x04, 0x5C, 0xCF, 0x00, 0x1A, 0x00, 0x45,
                0x05, 0x00, 0x00, 0x00, 0x00, 0x46, 0x00, 0x00,
                0x02, 0x20, 0x52, 0x00, 0x00, 0x00, 0x00, 0xFF}, 0},
    {0xA7, 48, {0x19, 0x19, 0x00, 0x64, 0x40, 0x05, 0x14, 0x40,
                0x00, 0x04, 0x03, 0xCF, 0xCF, 0x00, 0x64, 0x40,
                0x23, 0x67, 0x01, 0x00, 0x02, 0x00, 0xCF, 0xCF,
                0x00, 0x64, 0x40, 0x4B, 0x5A, 0x00, 0x00, 0x02,
                0x01, 0xCF, 0xCF, 0x00, 0x24, 0x40, 0x69, 0x78,
                0x00, 0x00, 0x00, 0x00, 0xCF, 0xCF, 0x00, 0x44}, 0},
    {0xA6, 44, {0x30, 0x00, 0x24, 0x77, 0x36, 0x00, 0x37, 0x00,
                0x5C, 0xCF, 0x02, 0xE4, 0x99, 0x00, 0x0B, 0x00,
                0x0B, 0xCF, 0x5C, 0x02, 0xA4, 0x11, 0x00, 0x00,
                0x00, 0x00, 0x5C, 0xCF, 0x00, 0xAC, 0x11, 0x00,
                0x00, 0x00, 0x00, 0x5C, 0xCF, 0x00, 0x00, 0x06,
                0x00, 0x00, 0x00, 0x00}, 0},
    {0xA7, 48, {0x19, 0x19, 0x00, 0x64, 0x40, 0x05, 0x14, 0x40,
                0x00, 0x04, 0x03, 0x5C, 0xCF, 0x00, 0x64, 0x40,
                0x23, 0x67, 0x01, 0x00, 0x02, 0x00, 0x5C, 0xCF,
                0x00, 0x64, 0x40, 0x4B, 0x5A, 0x00, 0x00, 0x02,
                0x01, 0x5C, 0xCF, 0x00, 0x24, 0x40, 0x69, 0x78,
                0x00, 0x00, 0x00, 0x00, 0x5C, 0xCF, 0x00, 0x44}, 0},
    {0xAC, 37, {0x13, 0x10, 0x01, 0x00, 0x1C, 0x12, 0x02, 0x1B,
                0x18, 0x09, 0x19, 0x1A, 0x1B, 0x1B, 0x18, 0x1B,
                0x0B, 0x11, 0x00, 0x02, 0x1C, 0x0A, 0x02, 0x18,
                0x18, 0x08, 0x19, 0x1A, 0x1B, 0x1B, 0x18, 0x1B,
                0xFF, 0xFF, 0xFF, 0xFF, 0x00}, 0},
    {0xAD, 7, {0xCC, 0x40, 0x46, 0x11, 0x04, 0x5C, 0xCF}, 0},
    {0xE8, 14, {0x30, 0x07, 0x00, 0xEB, 0xEB, 0x9C, 0x00,
                0xE2, 0x04, 0x00, 0x00, 0x00, 0x00, 0xEF}, 0},
    {0xE9, 9, {0x3C, 0x7F, 0x08, 0x0C, 0x1A, 0x7A, 0x22, 0x1A, 0x33}, 0},
    {0x75, 2, {0x03, 0x04}, 0},
    {0xE7, 33, {0x8B, 0x3C, 0x00, 0x0C, 0xF0, 0x5D, 0x00, 0x5D,
                0x05, 0x5D, 0x00, 0x5D, 0x00, 0xFF, 0x00, 0x08,
                0x7B, 0x00, 0x00, 0xC8, 0x6A, 0x5A, 0x08, 0x1A,
                0x3C, 0x00, 0x91, 0x01, 0xCC, 0x01, 0x7F, 0xF0,
                0x22}, 0},
    {0xC8, 37, {0x00, 0x00, 0x15, 0x26, 0x44, 0x00, 0x78, 0x03,
                0xBE, 0x06, 0x11, 0x1C, 0x09, 0x8A, 0x03, 0x21,
                0xD4, 0x01, 0x11, 0x0F, 0x22, 0x4A, 0x0F, 0x8F,
                0x0A, 0x32, 0xF0, 0x0A, 0x41, 0x0D, 0xF3, 0x80,
                0x0D, 0xAE, 0xC5, 0x03, 0xC4}, 0},
    {0xC9, 37, {0x00, 0x00, 0x15, 0x26, 0x44, 0x00, 0x78, 0x03,
                0xBE, 0x06, 0x11, 0x1C, 0x09, 0x8A, 0x03, 0x21,
                0xD4, 0x01, 0x11, 0x0F, 0x22, 0x4A, 0x0F, 0x8F,
                0x0A, 0x32, 0xF0, 0x0A, 0x41, 0x0D, 0xF3, 0x80,
                0x0D, 0xAE, 0xC5, 0x03, 0xC4}, 0},

    /* Panel RGB888 mode. Only 16 upper colour lines are wired to the S31. */
    {0x3A, 1, {0x77}, 0},
    {0x11, 0, {0}, 150},
    {0x29, 0, {0}, 50},
};

static inline void scl_low(void) { gpio_set_level(s_pins.scl, 0); }
static inline void scl_high(void) { gpio_set_level(s_pins.scl, 1); }
static inline void sda_set(int level) { gpio_set_level(s_pins.sda, level); }

/* 9-bit transfer, MSB first: D/C bit, then D7..D0. */
static void spi_write_9bit(uint8_t dc, uint8_t value)
{
    scl_low();
    sda_set(dc);
    esp_rom_delay_us(3);
    scl_high();
    esp_rom_delay_us(3);

    for (int i = 7; i >= 0; i--) {
        scl_low();
        sda_set((value >> i) & 0x01);
        esp_rom_delay_us(3);
        scl_high();
        esp_rom_delay_us(3);
    }
}

/* The first SDO bit is already present after the command's last edge. */
static uint8_t spi_read_byte(void)
{
    uint8_t v = 0;
    for (int i = 0; i < 8; i++) {
        v = (uint8_t)((v << 1) | (gpio_get_level(s_pins.sdo) & 0x01));
        scl_low();
        esp_rom_delay_us(3);
        scl_high();
        esp_rom_delay_us(3);
    }
    return v;
}

esp_err_t st7102_read_reg(uint8_t cmd, uint8_t *buf, int len)
{
    if (!buf || len <= 0) return ESP_ERR_INVALID_ARG;
    if (s_startup.reset_released_us < 0 || s_startup.bus_released_us >= 0)
        return ESP_ERR_INVALID_STATE;
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << s_pins.sdo),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&io), "st7102", "sdo gpio config failed");

    gpio_set_level(s_pins.cs, 0);
    spi_write_9bit(0, cmd);
    sda_set(1); /* release SDA after the command, matching the board reference */
    for (int i = 0; i < len; i++) {
        buf[i] = spi_read_byte();
    }
    gpio_set_level(s_pins.cs, 1);
    return ESP_OK;
}

static void delay_at_least_ms(uint16_t ms)
{
    /* Round up and account for the current tick being partially elapsed. */
    TickType_t ticks = (ms * (uint32_t)configTICK_RATE_HZ + 999) / 1000;
    vTaskDelay(ticks + 1);
}

static void lcd_send_cmd(const lcd_init_cmd_t *c)
{
    gpio_set_level(s_pins.cs, 0);
    spi_write_9bit(0, c->cmd);
    for (uint8_t i = 0; i < c->len; i++) {
        spi_write_9bit(1, c->data[i]);
    }
    gpio_set_level(s_pins.cs, 1);

    if (c->delay_ms) {
        delay_at_least_ms(c->delay_ms);
    }
}

esp_err_t st7102_reset(const st7102_pins_t *pins)
{
    if (s_startup.reset_released_us >= 0) return ESP_ERR_INVALID_STATE;
    ESP_RETURN_ON_FALSE(pins && GPIO_IS_VALID_OUTPUT_GPIO(pins->reset) &&
                        GPIO_IS_VALID_OUTPUT_GPIO(pins->cs) && GPIO_IS_VALID_OUTPUT_GPIO(pins->sda) &&
                        GPIO_IS_VALID_OUTPUT_GPIO(pins->scl) && GPIO_IS_VALID_GPIO(pins->sdo),
                        ESP_ERR_INVALID_ARG, "st7102", "invalid panel GPIOs");
    s_pins = *pins;
    /* Hold CS inactive before driving either the reset or shared bus pins. */
    const gpio_config_t cs = {
        .pin_bit_mask = 1ULL << s_pins.cs,
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_set_level(s_pins.cs, 1), "st7102", "CS preload failed");
    ESP_RETURN_ON_ERROR(gpio_config(&cs), "st7102", "CS gpio config failed");
    const gpio_config_t serial = {
        .pin_bit_mask = (1ULL << s_pins.sda) |
                        (1ULL << s_pins.scl),
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    sda_set(1);
    scl_high();
    ESP_RETURN_ON_ERROR(gpio_config(&serial), "st7102", "serial gpio config failed");

    const gpio_config_t reset = {
        .pin_bit_mask = 1ULL << s_pins.reset,
        .mode = GPIO_MODE_INPUT_OUTPUT,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_set_level(s_pins.reset, 1), "st7102", "reset preload failed");
    ESP_RETURN_ON_ERROR(gpio_config(&reset), "st7102", "reset gpio config failed");
    /* Reference waveform: H100 -> L100 -> H120 ms. */
    delay_at_least_ms(100);
    const int initial = gpio_get_level(s_pins.reset);
    const int64_t low_start = esp_timer_get_time();
    ESP_RETURN_ON_ERROR(gpio_set_level(s_pins.reset, 0), "st7102", "reset assert failed");
    delay_at_least_ms(100);
    const int asserted = gpio_get_level(s_pins.reset);
    ESP_RETURN_ON_ERROR(gpio_set_level(s_pins.reset, 1), "st7102", "reset release failed");
    s_startup.reset_released_us = esp_timer_get_time();
    ESP_LOGI("st7102", "shared LCD/TP RESET IO%d released at %" PRId64 " us, readback=%d; wait 120ms",
             s_pins.reset, s_startup.reset_released_us, gpio_get_level(s_pins.reset));
    delay_at_least_ms(120);
    printf("LCD RESET gpio=%d levels=%d/%d/%d low_us=%" PRId64 " settle_us=%" PRId64
           " cs=%d sda=%d scl=%d\n", s_pins.reset, initial, asserted, gpio_get_level(s_pins.reset),
           s_startup.reset_released_us - low_start, esp_timer_get_time() - s_startup.reset_released_us,
           gpio_get_level(s_pins.cs), gpio_get_level(s_pins.sda), gpio_get_level(s_pins.scl));
    ESP_RETURN_ON_FALSE(initial == 1 && asserted == 0 && gpio_get_level(s_pins.reset) == 1,
                        ESP_ERR_INVALID_STATE, "st7102", "shared reset readback mismatch");
    return ESP_OK;
}

esp_err_t st7102_init(void)
{
    if (s_startup.reset_released_us < 0 || s_startup.init_finished_us >= 0 ||
        s_startup.bus_released_us >= 0 || gpio_get_level(s_pins.reset) != 1)
        return ESP_ERR_INVALID_STATE;
    for (size_t i = 0; i < sizeof(s_init_cmds) / sizeof(s_init_cmds[0]); i++) {
        lcd_send_cmd(&s_init_cmds[i]);
    }
    /* Match the reference's one-byte readback; never print LCD registers as TP. */
    ESP_RETURN_ON_ERROR(st7102_read_reg(LCD_CMD_RDDPM, &s_startup.lcd_power, 1), "st7102", "power readback");
    ESP_RETURN_ON_ERROR(st7102_read_reg(0x0C, &s_startup.lcd_color, 1), "st7102", "color readback");
    ESP_RETURN_ON_ERROR(st7102_read_reg(0x0B, &s_startup.lcd_madctl, 1), "st7102", "MADCTL readback");
    /* ST7102 v0.22 §§6.2.6, 6.2.14: 0x94 is awake with the display on
     * but NORON clear. Explicitly exit all-pixel mode before starting RGB.
     * Keep the reference table untouched on the normal 0x9C path. */
    if (s_startup.lcd_power == 0x94 && s_startup.lcd_color == 0x77) {
        const lcd_init_cmd_t normal = {.cmd = LCD_CMD_NORON, .delay_ms = 25};
        lcd_send_cmd(&normal);
        ESP_RETURN_ON_ERROR(st7102_read_reg(LCD_CMD_RDDPM, &s_startup.lcd_power, 1),
                            "st7102", "normal mode readback");
        printf("LCD NORON 0x13 power=0x94->0x%02X\n", s_startup.lcd_power);
    }
    s_startup.init_finished_us = esp_timer_get_time();
    printf("LCD SPI9 power=0x%02X color=0x%02X MADCTL=0x%02X rst=%d cs=%d sda=%d scl=%d\n",
           s_startup.lcd_power, s_startup.lcd_color, s_startup.lcd_madctl, gpio_get_level(s_pins.reset),
           gpio_get_level(s_pins.cs), gpio_get_level(s_pins.sda), gpio_get_level(s_pins.scl));
    if (s_startup.lcd_power == 0 || s_startup.lcd_power == 0xFF) {
        ESP_LOGW("st7102", "panel readback unavailable; check SPI9 wiring and interface straps");
    }
    return ESP_OK;
}

esp_err_t st7102_bus_release(void)
{
    if (s_startup.init_finished_us < 0 || s_startup.bus_released_us >= 0)
        return ESP_ERR_INVALID_STATE;
    /* SPI edges can look like an I2C START to TP. Finish the shared bus in the
     * same way as the board reference, before any I2C master exists. */
    ESP_RETURN_ON_ERROR(gpio_set_level(s_pins.cs, 1), "st7102", "CS release failed");
    sda_set(1);
    for (unsigned i = 0; i < 9; ++i) {
        scl_low(); esp_rom_delay_us(5);
        scl_high(); esp_rom_delay_us(5);
    }
    scl_low(); sda_set(0); esp_rom_delay_us(5);
    scl_high(); esp_rom_delay_us(5); sda_set(1); /* STOP */
    ESP_RETURN_ON_ERROR(gpio_reset_pin(s_pins.sda), "st7102",
                        "release sda failed");
    ESP_RETURN_ON_ERROR(gpio_reset_pin(s_pins.scl), "st7102",
                        "release scl failed");
#if SOC_GPIO_SUPPORT_PIN_HYS_FILTER
    /* Enable Schmitt inputs after SPI releases the pins and before IDF
     * routes the I2C open-drain signals. Repeat on a panel boot retry. */
    const gpio_config_t bus_inputs = {
        .pin_bit_mask = (1ULL << s_pins.sda) | (1ULL << s_pins.scl),
        .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE,
        .hys_ctrl_mode = GPIO_HYS_SOFT_ENABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&bus_inputs), "st7102", "I2C input hysteresis");
#endif
    s_startup.bus_released_us = esp_timer_get_time();
    ESP_LOGI("st7102", "LCD init SPI released at %" PRId64 " us; IO%d/IO%d ready for touch I2C",
             s_startup.bus_released_us, s_pins.sda, s_pins.scl);
    return ESP_OK;
}

esp_err_t st7102_retry_startup(void)
{
    /* The caller has stopped RGB and released I2C0. No workers are active. */
    if (s_startup.bus_released_us < 0) return ESP_ERR_INVALID_STATE;
    s_startup = (st7102_startup_t){
        .reset_released_us = -1, .init_finished_us = -1, .bus_released_us = -1,
    };
    ESP_RETURN_ON_ERROR(st7102_reset(&s_pins), "st7102", "retry reset");
    ESP_RETURN_ON_ERROR(st7102_init(), "st7102", "retry commands");
    return st7102_bus_release();
}
