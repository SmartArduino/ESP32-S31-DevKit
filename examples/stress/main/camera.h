#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "driver/i2c_master.h"
#include "esp_err.h"
#include "esp_cam_ctlr.h"

/* One captured frame, RGB565, row-major, top-left first. */
typedef struct {
    const uint16_t *buf;
    int width;
    int height;
    bool byte_swap; /* pixels arrive high byte first; swap before display */
    uint32_t seq;   /* increments once per captured frame */
} camera_frame_t;

/*
 * Bring up the DVP camera on the JP1 connector (OV5640 / OV2640 auto-detect)
 * and start continuous capture into PSRAM.
 */
esp_err_t camera_init(void);

/* Block until a new frame is complete.  Returns false on timeout. */
bool camera_wait_frame(camera_frame_t *frame, uint32_t timeout_ms);

/* Write one register on one of the sensor's register pages (GC2145 only).
 * Page 0xFE selects the page; used for the exposure registers 0x03/0x04. */
esp_err_t camera_write_reg(uint8_t page, uint8_t reg, uint8_t val);

/* Read one register back (same page addressing as camera_write_reg). */
esp_err_t camera_read_reg(uint8_t page, uint8_t reg, uint8_t *val);

/* Set the integration time in lines (GC2145 page-0 registers 0x03/0x04).
 * Only effective while auto-exposure is off, see camera_set_aec(). */
esp_err_t camera_set_exposure(uint16_t lines);

/* Turn the sensor's auto-exposure (page-0 reg 0xB6 bit0) on or off.  The
 * format table leaves it on, and it holds the picture at ~81 % of full scale
 * no matter what the AE target says, so the app switches it off and drives
 * camera_set_exposure() from the measured frame instead. */
esp_err_t camera_set_aec(bool enable);

/* The SCCB I2C master bus (IO0/IO1).  The ES8311 audio codec shares it and
 * answers at 0x18.  Only valid after camera_init() returned ESP_OK: the
 * bring-up rebuilds the bus when a probe wedges it, so the handle is not
 * stable before then. */
i2c_master_bus_handle_t camera_i2c_bus(void);
