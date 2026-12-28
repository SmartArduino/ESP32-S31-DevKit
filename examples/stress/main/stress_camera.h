#pragma once
#include "sdkconfig.h"
#if CONFIG_LCD_STRESS_CAMERA
#include "driver/i2c_master.h"

#include "esps31_32_camera.h"

enum { PREVIEW_WIDTH = ESPS31_32_PREVIEW_WIDTH, PREVIEW_HEIGHT = ESPS31_32_PREVIEW_HEIGHT };
typedef enum { CAM_WAIT, CAM_CONFIG, CAM_LIVE, CAM_FAILED, CAM_OFF } preview_phase_t;
typedef struct {
    preview_phase_t phase;
    uint32_t frames, errors;
    int64_t last_frame_us;
    esp_err_t error;
} preview_status_t;

void stress_camera_enable(bool enabled);
void stress_camera_toggle(void);
esp_err_t stress_camera_start(i2c_master_bus_handle_t bus);
/* Copies only a complete, fresh image; destination is 480 x 360 RGB565. */
preview_status_t stress_camera_draw(uint16_t *destination, int64_t now, bool fix_order);
#endif
