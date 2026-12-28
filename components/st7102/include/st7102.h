#pragma once

#include <stdint.h>
#include "driver/gpio.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    gpio_num_t reset;
    gpio_num_t cs;
    gpio_num_t sda;
    gpio_num_t scl;
    gpio_num_t sdo;
} st7102_pins_t;

/* Bind the pins of one panel and pulse the shared LCD/touch reset at boot:
 * high 100 ms, low 100 ms, high 120 ms. The pin configuration is copied. */
esp_err_t st7102_reset(const st7102_pins_t *pins);

/* Send the vendor SPI9 sequence for the ST7102 480x854 panel: SLPIN/DISPOFF,
 * vendor registers, RGB888, SLPOUT/150 ms, DISPON/50 ms.
 * Must be called before the RGB peripheral starts streaming. */
esp_err_t st7102_init(void);

/* Diagnostic only: send `cmd` and shift `len` bytes back in from the panel's
 * SDO line, before bus release. Floating readback is not valid identity. */
esp_err_t st7102_read_reg(uint8_t cmd, uint8_t *buf, int len);

/* CS high, nine open-drain clocks + STOP, then release SDA/SCL as inputs.
 * Call once after initialization, before creating the shared I2C master. */
esp_err_t st7102_bus_release(void);
/* Boot only, after stopping RGB and deleting the shared I2C bus. Runs the
 * reset, vendor init and bus handover again with the saved pin configuration. */
esp_err_t st7102_retry_startup(void);

/* Boot-only timestamps, microseconds since boot. -1 means not completed.
 * Read-only diagnostics: never resets/reconfigures the panel or touch. */
typedef struct {
    int64_t reset_released_us;
    int64_t init_finished_us;
    int64_t bus_released_us;
    uint8_t lcd_power, lcd_color, lcd_madctl;
} st7102_startup_t;
st7102_startup_t st7102_get_startup(void);

#ifdef __cplusplus
}
#endif
