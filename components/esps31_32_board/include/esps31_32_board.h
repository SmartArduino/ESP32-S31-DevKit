#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "driver/i2c_master.h"
#include "esp_err.h"
#include "lcd_board.h"

#define ESPS31_32_BOARD_NAME "ESPS31-32-DevKit"
#define ESPS31_32_LCD_PIXELS (LCD_H_RES * LCD_V_RES)
#define ESPS31_32_LCD_FRAME_BYTES (ESPS31_32_LCD_PIXELS * sizeof(uint16_t))
#define ESPS31_32_LCD_STARTUP_RETRIES 2U

/* If using the LCD, initialize it before assigning GPIO0/1 to I2C0.
 * Call once. The caller owns the I2C bus and its attached devices. */
esp_err_t esps31_32_i2c_open(i2c_master_bus_handle_t *bus);

/* Boot only, with RGB stopped and I2C0 released. Initialize retries_left to
 * ESPS31_32_LCD_STARTUP_RETRIES. A requested restart or a bad SPI9 readback
 * consumes the same budget. After the last attempt, leave SPI released. */
esp_err_t esps31_32_st7102_start(bool restart, unsigned *retries_left);

typedef enum {
    ESPS31_32_RGB565_NATIVE,
    ESPS31_32_RGB565_SWAP_RB,
    ESPS31_32_RGB565_CYCLE,
} esps31_32_rgb565_route_t;

/* Board settings for callers that own the RGB panel, such as stress. */
esp_err_t esps31_32_display_configure_outputs(void);
void esps31_32_display_set_color_route(esps31_32_rgb565_route_t route);
esp_err_t esps31_32_display_backlight_init(void);
esp_err_t esps31_32_display_backlight_enable(void);

/* Start SPI9 and RGB scanout with the backlight off. Render into back first. */
esp_err_t esps31_32_display_start(uint16_t **front, uint16_t **back);

/* Whether startup has a retry left and the first frame is still pending. */
bool esps31_32_display_can_retry_startup(void);
/* Boot only, before rendering and after deleting I2C0, with no touch task.
 * Frees the old buffers and returns new ones. */
esp_err_t esps31_32_display_retry_startup(uint16_t **front, uint16_t **back);

/* Submit the other driver-owned buffer and wait for the DMA to release the
 * previous one. The first successful handoff enables the backlight.
 * On error, stop rendering since ownership may be uncertain. */
esp_err_t esps31_32_display_present(uint16_t *frame);
