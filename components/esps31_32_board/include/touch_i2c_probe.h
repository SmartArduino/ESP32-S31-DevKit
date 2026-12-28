#pragma once
#include <stdbool.h>

#include "driver/i2c_master.h"

/* Optional boot-only transport comparison. Owns only temporary I2C handles;
 * never changes GPIO modes, shared reset, LCD, TP registers or TP firmware. */
esp_err_t touch_i2c_probe(i2c_master_bus_handle_t bus, bool all_profiles);
esp_err_t touch_i2c_capture(i2c_master_bus_handle_t bus);
esp_err_t touch_i2c_phase_probe(i2c_master_bus_handle_t bus);
uint32_t touch_test_vsync_timestamp(void);
uint32_t touch_test_present_count(void);
