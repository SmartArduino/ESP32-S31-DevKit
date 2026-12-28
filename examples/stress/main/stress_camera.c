// SPDX-License-Identifier: Apache-2.0
#include "stress_camera.h"
#if CONFIG_LCD_STRESS_CAMERA
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include "esps31_32_camera.h"
#include "stress.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

enum { PIXELS = PREVIEW_WIDTH * PREVIEW_HEIGHT };
static SemaphoreHandle_t s_lock;
static uint16_t *s_rgb, *s_front;
static preview_status_t s_status;
/* -1 schedules the automatic start. An explicit request overrides it. */
static atomic_int s_requested = -1;

void stress_camera_enable(bool enabled) { atomic_store(&s_requested, enabled); }
void stress_camera_toggle(void) { stress_camera_enable(atomic_load(&s_requested) == 0); }

static void set_phase(preview_phase_t phase, esp_err_t err)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.phase = phase;
    s_status.error = err;
    s_front = NULL;
    xSemaphoreGive(s_lock);
}

static void camera_worker(void *arg)
{
    int64_t due = esp_timer_get_time() + 3000000;
    unsigned total = 0, failures = 0, config_failures = 0;
    for (;;) {
        while (atomic_load(&s_requested) < 0 && esp_timer_get_time() < due)
            vTaskDelay(pdMS_TO_TICKS(25));
        if (atomic_load(&s_requested) == 0) {
            config_failures = 0;
            set_phase(CAM_OFF, ESP_OK);
            while (!atomic_load(&s_requested)) vTaskDelay(pdMS_TO_TICKS(25));
        }
        set_phase(CAM_CONFIG, ESP_OK);
        stress_phase_mark("CAM", "CONFIG_BEGIN");
        stress_config_busy(true);
        esp_err_t err = esps31_32_camera_open(arg);
        stress_config_busy(false);
        if (err != ESP_OK) {
            ++config_failures;
            printf("CAM config attempt=%u/3 rc=%s (0x%x)\n", config_failures,
                   esp_err_to_name(err), (unsigned)err);
            stress_phase_mark("CAM", "CONFIG_FAILED");
        } else {
            config_failures = 0;
            stress_phase_mark("CAM", "CONFIG_DONE");
            uint16_t *back = s_rgb;
            int64_t last = esp_timer_get_time();
            unsigned previous = total;
            bool first = true;
            while (atomic_load(&s_requested)) {
                const uint8_t *frame;
                err = esps31_32_camera_capture(&frame);
                if (err == ESP_OK) esps31_32_camera_convert(frame, back);
                int64_t now = esp_timer_get_time();
                xSemaphoreTake(s_lock, portMAX_DELAY);
                s_status.error = err;
                if (err == ESP_OK) {
                    s_front = back;
                    back = back == s_rgb ? s_rgb + PIXELS : s_rgb;
                    s_status.frames = ++total;
                    s_status.last_frame_us = now;
                    s_status.phase = CAM_LIVE;
                } else {
                    s_status.errors = ++failures;
                }
                xSemaphoreGive(s_lock);
                if (first && err == ESP_OK) {
                    stress_phase_mark("CAM", "FIRST_FRAME");
                    first = false;
                }
                if (now - last >= 1000000) {
                    printf("CAM frames=%u fps=%.2f errors=%u rc=%s\n", total,
                           (total - previous) * 1000000.0 / (now - last), failures, esp_err_to_name(err));
                    last = now;
                    previous = total;
                }
                if (err != ESP_OK && err != ESP_ERR_TIMEOUT) break;
            }
        }
        set_phase(CAM_CONFIG, ESP_OK);
        stress_phase_mark("CAM", "STOP_BEGIN");
        esp_err_t released = esps31_32_camera_close();
        if (released != ESP_OK) {
            set_phase(CAM_FAILED, released);
            printf("CAM controller release failed rc=%s\n", esp_err_to_name(released));
            vTaskDelete(NULL);
            return;
        }
        stress_phase_mark("CAM", "STOP_DONE");
        if (err != ESP_OK && atomic_load(&s_requested)) {
            /* Recreate only the camera after a failed SCCB setup. Leave
             * the shared I2C master and touch error counters untouched. */
            if (config_failures && config_failures < 3) {
                for (unsigned i = 0; i < 10 * config_failures && atomic_load(&s_requested); ++i)
                    vTaskDelay(pdMS_TO_TICKS(25));
                continue;
            }
            config_failures = 0;
            printf("CAM stopped rc=%s\n", esp_err_to_name(err));
            atomic_store(&s_requested, 0);
            set_phase(CAM_FAILED, err);
            while (!atomic_load(&s_requested)) vTaskDelay(pdMS_TO_TICKS(25));
        }
    }
}

esp_err_t stress_camera_start(i2c_master_bus_handle_t bus)
{
    if (!bus) return ESP_ERR_INVALID_STATE;
    s_lock = xSemaphoreCreateMutex();
    s_rgb = heap_caps_malloc(2 * PIXELS * sizeof(*s_rgb), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_lock && s_rgb &&
        xTaskCreatePinnedToCore(camera_worker, "gc2145", 6144, bus, 5, NULL, 1) == pdPASS)
        return ESP_OK;
    if (s_lock) vSemaphoreDelete(s_lock);
    s_lock = NULL;
    free(s_rgb);
    s_rgb = NULL;
    s_status.phase = CAM_FAILED;
    s_status.error = ESP_ERR_NO_MEM;
    return ESP_ERR_NO_MEM;
}

preview_status_t stress_camera_draw(uint16_t *destination, int64_t now, bool fix_order)
{
    if (!s_lock) return (preview_status_t){.phase = CAM_FAILED, .error = ESP_ERR_INVALID_STATE};
    xSemaphoreTake(s_lock, portMAX_DELAY);
    preview_status_t status = s_status;
    if (status.phase == CAM_LIVE && now - status.last_frame_us < 1000000) {
        if (fix_order) {
            /* Reverse each group in the existing preview copy, preserving
             * RGB565 byte order and keeping the camera buffers unmodified. */
            _Static_assert(PREVIEW_WIDTH % 4 == 0, "complete pixel groups");
            for (int i = 0; i < PIXELS; i += 4) {
                uint32_t a, b;
                memcpy(&a, s_front + i, 4);
                memcpy(&b, s_front + i + 2, 4);
                a = (a << 16) | (a >> 16);
                b = (b << 16) | (b >> 16);
                memcpy(destination + i, &b, 4);
                memcpy(destination + i + 2, &a, 4);
            }
        } else {
            memcpy(destination, s_front, PIXELS * sizeof(*destination));
        }
    }
    xSemaphoreGive(s_lock);
    return status;
}
#endif
