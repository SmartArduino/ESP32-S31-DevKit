/* Timing policy adapted from doit-esp32s31-devkit/doit_s31_touch.h
 * and doit_s31_board.cc (Apache-2.0). One touch task, one window per scan. */
#include "touch_bus_window.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_stamp_us, s_period_us, s_frame_count, s_late, s_max_us;
static uint32_t s_nominal_us, s_blank_us, s_used_frame, s_end_us;
static uint32_t s_interval_us;
static esp_timer_handle_t s_timer;
static StaticSemaphore_t s_storage;
static SemaphoreHandle_t s_ready;

static void wake_sampler(void *arg)
{
    xSemaphoreGive((SemaphoreHandle_t)arg);
}

esp_err_t touch_bus_window_set_timing(uint32_t pclk_hz, uint32_t clocks_per_line,
                                      uint32_t total_lines, uint32_t front_porch_lines)
{
    if (!pclk_hz || !clocks_per_line || !total_lines || !front_porch_lines ||
        front_porch_lines >= total_lines) return ESP_ERR_INVALID_ARG;
    uint32_t period = ((uint64_t)clocks_per_line * total_lines * 1000000ULL + pclk_hz / 2) / pclk_hz;
    uint32_t blank = (uint64_t)period * front_porch_lines / total_lines;
    portENTER_CRITICAL(&s_lock);
    s_nominal_us = period;
    s_blank_us = blank;
    portEXIT_CRITICAL(&s_lock);
    return ESP_OK;
}

esp_err_t touch_bus_window_init(uint32_t pclk_hz, uint32_t clocks_per_line,
                                uint32_t total_lines, uint32_t front_porch_lines)
{
    esp_err_t err = touch_bus_window_set_timing(pclk_hz, clocks_per_line, total_lines, front_porch_lines);
    if (err != ESP_OK) return err;
    s_ready = xSemaphoreCreateBinaryStatic(&s_storage);
    const esp_timer_create_args_t args = {
        .callback = wake_sampler, .arg = s_ready, .name = "touch_vfp",
    };
    if (esp_timer_create(&args, &s_timer) != ESP_OK) s_timer = NULL;
    return ESP_OK;
}

void IRAM_ATTR touch_bus_window_on_vsync(void)
{
    uint32_t now = (uint32_t)esp_timer_get_time();
    portENTER_CRITICAL_ISR(&s_lock);
    if (s_frame_count) {
        s_period_us = now - s_stamp_us;
        /* The clock request takes effect at VSYNC. Judge the completed
         * interval against the clock active when it started. */
        if (s_period_us > s_interval_us + 2000) ++s_late;
        if (s_period_us > s_max_us) s_max_us = s_period_us;
    }
    s_interval_us = s_nominal_us;
    s_stamp_us = now;
    ++s_frame_count;
    portEXIT_CRITICAL_ISR(&s_lock);
}

void touch_bus_window_stats(uint32_t *late, uint32_t *max_us, bool reset)
{
    portENTER_CRITICAL(&s_lock);
    if (late) *late = s_late;
    if (max_us) *max_us = s_max_us;
    if (reset) s_late = s_max_us = 0;
    portEXIT_CRITICAL(&s_lock);
}

uint32_t touch_bus_window_stamp(void)
{
    portENTER_CRITICAL(&s_lock);
    uint32_t stamp = s_stamp_us;
    portEXIT_CRITICAL(&s_lock);
    return stamp;
}

uint32_t touch_bus_window_frame_count(void)
{
    portENTER_CRITICAL(&s_lock);
    uint32_t count = s_frame_count;
    portEXIT_CRITICAL(&s_lock);
    return count;
}

/* Called by the camera and codec workers before taking the I2C driver
 * lock. Keep new 100 kHz register operations out of the touch VFP.
 * Leave 1 ms for an in-flight register and never depend on RGB for
 * forward progress when the panel is stopped. */
void touch_bus_window_defer_control(void)
{
    int64_t deadline = esp_timer_get_time() + 6000;
    do {
        portENTER_CRITICAL(&s_lock);
        uint32_t stamp = s_stamp_us, period = s_nominal_us, blank = s_blank_us;
        portEXIT_CRITICAL(&s_lock);
        uint32_t age = (uint32_t)esp_timer_get_time() - stamp;
        if (!period || age + blank + 1000 < period || age > period + 1000) return;
        vTaskDelay(1);
    } while (esp_timer_get_time() < deadline);
}

bool touch_bus_window_fits(uint32_t cost_us)
{
    return (int32_t)(s_end_us - (uint32_t)esp_timer_get_time()) >= (int32_t)cost_us;
}

uint32_t touch_bus_cost(size_t bytes, uint32_t hz, bool receive_only)
{
    return ((bytes + (receive_only ? 1 : 4)) * 9 * 1000000ULL + hz - 1) / hz +
           (receive_only ? 125 : 250);
}

esp_err_t touch_bus_window_wait(size_t read_bytes, uint32_t scl_hz)
{
    if (!scl_hz || read_bytes > 75) return ESP_ERR_INVALID_ARG;
    const uint32_t budget = touch_bus_cost(read_bytes, scl_hz, false);
    const int64_t deadline = esp_timer_get_time() + 100000;
    while (esp_timer_get_time() < deadline) {
        portENTER_CRITICAL(&s_lock);
        uint32_t frame = s_frame_count, stamp = s_stamp_us, period = s_period_us;
        uint32_t nominal = s_nominal_us, blank = s_blank_us;
        portEXIT_CRITICAL(&s_lock);
        /* A clock change is latched by the driver at VSYNC. Wait until
         * measured timing agrees with the new profile before doing I/O. */
        if (!nominal) return ESP_ERR_INVALID_STATE;
        if (blank < 200 + 150 + budget) return ESP_ERR_NOT_SUPPORTED;
        uint32_t extra = blank - 200 - 150 - budget;
        uint32_t lead = 200 + (extra > 150 ? extra - 150 : 0);
        if (read_bytes == 40 && lead > 400) lead = 400;
        uint32_t start = nominal - blank + (lead < 900 ? lead : 900);
        uint32_t end = nominal - 150;
        /* A delayed VSYNC ISR must not stretch the predicted blank. */
        if (frame == s_used_frame || period + 1000 < nominal || period > nominal + 1000) {
            vTaskDelay(1);
            continue;
        }
        uint32_t age = (uint32_t)esp_timer_get_time() - stamp;
        if (age >= start && age <= end - budget) {
            s_used_frame = frame;
            s_end_us = stamp + end;
            return ESP_OK;
        }
        if (age >= start) {
            vTaskDelay(1);
            continue;
        }
        uint32_t wait = start - age;
        if (wait >= 50 && s_timer && esp_timer_start_once(s_timer, wait) == ESP_OK) {
            if (xSemaphoreTake(s_ready, pdMS_TO_TICKS(35)) != pdTRUE) esp_timer_stop(s_timer);
        } else if (wait > 1500) {
            vTaskDelay(pdMS_TO_TICKS((wait - 500) / 1000));
        } else {
            esp_rom_delay_us(wait < 50 ? wait : 50);
        }
    }
    return ESP_ERR_TIMEOUT;
}
