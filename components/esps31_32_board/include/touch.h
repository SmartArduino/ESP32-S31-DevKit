#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "driver/i2c_master.h"
#include "esp_err.h"

#define TOUCH_MAX_POINTS 10

typedef struct {
    uint8_t id;
    uint16_t x;
    uint16_t y;
    uint16_t raw_x;
    uint16_t raw_y;
} touch_point_t;

typedef struct {
    bool ready;
    bool valid;
    uint8_t count;
    uint8_t chip_id;
    uint16_t raw_width;
    uint16_t raw_height;
    uint32_t sample_seq; /* increments only for trusted coordinate updates */
    uint32_t errors;
    int64_t sampled_us;
    esp_err_t last_error;
    bool transfer_error; /* distinguishes an I2C NACK from invalid decoded data */
    touch_point_t points[TOUCH_MAX_POINTS];
} touch_snapshot_t;

typedef enum {
    TOUCH_IO_NONE,
    TOUCH_IO_ADDRESS,
    TOUCH_IO_RECEIVE,
    TOUCH_IO_COMPLETE,
} touch_io_stage_t;

typedef struct {
    bool probe_attempted;
    bool address_acked;
    esp_err_t error;
    uint16_t failed_register; /* final stopping register, not a recovered retry */
    touch_io_stage_t failed_stage;
    bool status_valid;
    uint8_t status; /* last successfully received status, not proof of current health */
    bool capabilities_read;
    uint8_t capabilities;
    bool identity_trusted;
    esp_err_t first_transfer_error; /* retained even when a later retry succeeds */
    uint16_t first_failed_register;
    touch_io_stage_t first_failed_stage;
    uint32_t first_failure_us;
} touch_init_status_t;

/* Caller owns a stable I2C bus for the lifetime of the touch task. In camera
 * mode attach only after camera_init has finished rebuilding that bus.
 * Never resets IO9: that signal also resets the display. ESP_OK means the
 * sampler started; consult init status for diagnostic-only/untrusted identity. */
esp_err_t touch_init(i2c_master_bus_handle_t bus);
/* With retry enabled, ESP_ERR_NOT_FINISHED indicates confirmed zero scan
 * counts. No touch task is active and the device has been detached. */
esp_err_t touch_init_checked(i2c_master_bus_handle_t bus, bool retry_zero_scan);

/* Thread-safe copy; invalid/stale samples never expose pressed contacts. */
void touch_get_snapshot(touch_snapshot_t *snapshot);

/* Initialization diagnostics remain available even when no sampler starts. */
void touch_get_init_status(touch_init_status_t *status);

/* Queue a bounded, read-only identity check on the touch owner task. */
void touch_request_check(void);
