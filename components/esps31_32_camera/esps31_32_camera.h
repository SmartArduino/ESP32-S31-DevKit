#pragma once

#include "driver/i2c_master.h"
#include "esp_cam_ctlr_dvp.h"

#define ESPS31_32_PREVIEW_WIDTH 480
#define ESPS31_32_PREVIEW_HEIGHT 360
#define ESPS31_32_CAMERA_UXGA_WIDTH 1600
#define ESPS31_32_CAMERA_UXGA_HEIGHT 1200

/* GC2145, 320x240 YUYV over DVP. Call from one task. The bus is borrowed.
 * Close with the same task after a failed open before retrying. */
esp_err_t esps31_32_camera_open(i2c_master_bus_handle_t bus);
/* GC2145, 1600x1200 RGB565 over DVP. The same task and bus rules apply. */
esp_err_t esps31_32_camera_open_uxga(i2c_master_bus_handle_t bus);
esp_err_t esps31_32_camera_close(void);

/* On success the captured data is valid until the next capture or close.
 * The byte order is YUYV or RGB565 big-endian, according to the open mode.
 * ESP_ERR_INVALID_SIZE means a short UXGA frame was discarded. */
esp_err_t esps31_32_camera_capture(const uint8_t **frame);
/* Scale a QVGA YUYV frame to ESPS31_32_PREVIEW_WIDTH x ESPS31_32_PREVIEW_HEIGHT. */
void esps31_32_camera_convert(const uint8_t *frame, uint16_t *preview);
/* Crop and scale a UXGA frame directly into a full LCD RGB565 back buffer. */
void esps31_32_camera_render_fullscreen(const uint8_t *frame, uint16_t *back);

/* Board DVP GPIO and DMA configuration, also used by the legacy RGB565 path. */
esp_cam_ctlr_dvp_config_t esps31_32_dvp_config(int width, int height, int xclk_hz, bool byte_swap);
