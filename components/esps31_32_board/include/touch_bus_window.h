#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_attr.h"
#include "esp_err.h"

/* Schedule hardware I2C within the measured RGB vertical blank. Never drives
 * GPIO, changes a peripheral clock, disables IRQs or generates I2C signalling. */
esp_err_t touch_bus_window_init(uint32_t pclk_hz, uint32_t clocks_per_line,
                                uint32_t total_lines, uint32_t front_porch_lines);
esp_err_t touch_bus_window_set_timing(uint32_t pclk_hz, uint32_t clocks_per_line,
                                      uint32_t total_lines, uint32_t front_porch_lines);
void touch_bus_window_on_vsync(void);
uint32_t touch_bus_window_stamp(void);
uint32_t touch_bus_window_frame_count(void);
esp_err_t touch_bus_window_wait(size_t read_bytes, uint32_t scl_hz);
void touch_bus_window_stats(uint32_t *late, uint32_t *max_us, bool reset);
uint32_t touch_bus_cost(size_t bytes, uint32_t hz, bool receive_only);
void touch_bus_window_defer_control(void);
bool touch_bus_window_fits(uint32_t cost_us);
