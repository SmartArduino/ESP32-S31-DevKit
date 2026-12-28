#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "touch.h"
#include "sdkconfig.h"

typedef struct {
    float vsync_hz;
    float ui_fps;
    float camera_fps;
    float compose_ms;
    bool camera_available;
    bool camera_enabled;
    touch_init_status_t touch_status;
} ui_test_metrics_t;

/* UI state is owned by the single display task. No per-frame allocation. */
void ui_test_init(void);
#if CONFIG_LCD_STRESS_TEST
/* Display task only. Change output order before rendering the next frame. */
void ui_test_set_pixel_fix(bool enabled);
void ui_test_set_edges(bool enabled);
bool ui_test_take_rate_toggle(void);
#endif
/* Identical immutable image for both framebuffers; does not change UI state. */
void ui_test_static_pattern(uint16_t *pixels, int width, int height);
void ui_test_render(uint16_t *pixels, int width, int height,
                    const touch_snapshot_t *touch,
                    const ui_test_metrics_t *metrics, int64_t now_us);
