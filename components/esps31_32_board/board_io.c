#include "esps31_32_board.h"
#include "esp_check.h"
#include "st7102.h"
#include <stdio.h>

static const char *TAG = "board_io";

esp_err_t esps31_32_st7102_start(bool restart, unsigned *retries_left)
{
    static const st7102_pins_t pins = {
        .reset = LCD_PIN_RST,
        .cs = LCD_PIN_SPI_CS,
        .sda = LCD_PIN_SPI_SDA,
        .scl = LCD_PIN_SPI_SCL,
        .sdo = LCD_PIN_SPI_SDO,
    };
    ESP_RETURN_ON_FALSE(retries_left && *retries_left <= ESPS31_32_LCD_STARTUP_RETRIES,
                        ESP_ERR_INVALID_ARG, TAG, "LCD retry budget");
    if (restart) {
        ESP_RETURN_ON_FALSE(*retries_left, ESP_ERR_INVALID_STATE, TAG, "LCD retry budget exhausted");
        --*retries_left;
        ESP_RETURN_ON_ERROR(st7102_retry_startup(), TAG, "restart ST7102");
    } else {
        ESP_RETURN_ON_ERROR(st7102_reset(&pins), TAG, "ST7102 shared reset");
        ESP_RETURN_ON_ERROR(st7102_init(), TAG, "ST7102 SPI9 init");
        ESP_RETURN_ON_ERROR(st7102_bus_release(), TAG, "release SPI pins for I2C");
    }

    while (true) {
        const st7102_startup_t lcd = st7102_get_startup();
        if (lcd.lcd_power == 0x9C && lcd.lcd_color == 0x77) return ESP_OK;
        if (!*retries_left) {
            printf("LCD SPI9 retry budget exhausted, power=0x%02X color=0x%02X; continuing RGB startup\n",
                   lcd.lcd_power, lcd.lcd_color);
            return ESP_OK;
        }
        --*retries_left;
        printf("LCD RETRY %u/%u: SPI9 power=0x%02X color=0x%02X\n",
               ESPS31_32_LCD_STARTUP_RETRIES - *retries_left, ESPS31_32_LCD_STARTUP_RETRIES,
               lcd.lcd_power, lcd.lcd_color);
        ESP_RETURN_ON_ERROR(st7102_retry_startup(), TAG, "retry ST7102 readback");
    }
}

esp_err_t esps31_32_i2c_open(i2c_master_bus_handle_t *bus)
{
    const i2c_master_bus_config_t config = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = I2C_NUM_0,
        .sda_io_num = LCD_PIN_SPI_SDA,
        .scl_io_num = LCD_PIN_SPI_SCL,
        .intr_priority = 2,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    return i2c_new_master_bus(&config, bus);
}
