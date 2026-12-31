#include "esp_check.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esps31_32_board.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lv_demos.h"
#include "lvgl.h"
#include "sdkconfig.h"
#include "touch.h"

static const char *TAG = "lcd_lvgl";
static unsigned s_clicks;

static esp_err_t init_touch(uint16_t **front, uint16_t **back)
{
    while (true) {
        /* Let RGB and the touch blanking scheduler settle after each reset. */
        vTaskDelay(pdMS_TO_TICKS(100));
        i2c_master_bus_handle_t bus;
        esp_err_t err = esps31_32_i2c_open(&bus);
        if (err != ESP_OK) return err;
        err = touch_init_checked(bus, esps31_32_display_can_retry_startup());
        if (err != ESP_ERR_NOT_FINISHED) return err;

        /* The touch driver detached its device and started no worker. */
        ESP_RETURN_ON_ERROR(i2c_del_master_bus(bus), TAG, "release I2C0 before shared reset");
        ESP_LOGW(TAG, "LCD RETRY: three successful zero scan reads");
        ESP_ERROR_CHECK(esps31_32_display_retry_startup(front, back));
    }
}

static uint32_t ticks_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    ESP_ERROR_CHECK(esps31_32_display_present((uint16_t *)pixels));
    lv_display_flush_ready(display);
}

static void read_touch(lv_indev_t *input, lv_indev_data_t *data)
{
    touch_snapshot_t sample;
    touch_get_snapshot(&sample);
    data->state = LV_INDEV_STATE_RELEASED;
    if (sample.valid && sample.count > 0) {
        data->point.x = sample.points[0].x;
        data->point.y = sample.points[0].y;
        data->state = LV_INDEV_STATE_PRESSED;
    }
}

static void on_click(lv_event_t *event)
{
    lv_obj_t *label = lv_event_get_user_data(event);
    lv_label_set_text_fmt(label, "Touches: %u", ++s_clicks);
    ESP_LOGI(TAG, "Button clicks: %u", s_clicks);
}

#if LV_USE_DEMO_BENCHMARK && LV_USE_PERF_MONITOR
static void start_benchmark(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "Starting LVGL %d.%d.%d Benchmark on ESP-IDF %s", LVGL_VERSION_MAJOR,
             LVGL_VERSION_MINOR, LVGL_VERSION_PATCH, esp_get_idf_version());
    ESP_LOGI(TAG, "%dx%d RGB565, two full-screen PSRAM framebuffers, CPU %d MHz, LVGL refresh period %d ms",
             LCD_H_RES, LCD_V_RES, CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, LV_DEF_REFR_PERIOD);
    lv_demo_benchmark();
}

static void on_benchmark_click(lv_event_t *event)
{
    /* The demo replaces the contents of the active screen, including this button. */
    if (lv_async_call(start_benchmark, NULL) == LV_RESULT_OK) {
        lv_obj_add_state(lv_event_get_current_target(event), LV_STATE_DISABLED);
    } else {
        ESP_LOGE(TAG, "Unable to schedule the LVGL benchmark");
    }
}
#endif

static void create_ui(bool touch_ready)
{
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_flex_flow(screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(screen, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(screen, 22, 0);

    lv_obj_t *title = lv_label_create(screen);
    lv_label_set_text(title, ESPS31_32_BOARD_NAME " RGB LCD");
    lv_obj_t *status = lv_label_create(screen);
    lv_label_set_text(status, touch_ready ? "Tap the button or drag the slider" : "Touch unavailable. Check JP4.");

    static const struct {
        const char *label;
        uint32_t rgb;
        uint32_t text;
    } colors[] = {
        {"RED",   0xFF0000, 0x000000},
        {"GREEN", 0x00FF00, 0x000000},
        {"BLUE",  0x0000FF, 0xFFFFFF},
    };
    lv_obj_t *strip = lv_obj_create(screen);
    lv_obj_remove_style_all(strip);
    lv_obj_set_size(strip, 280, 42);
    lv_obj_set_flex_flow(strip, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(strip, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(strip, LV_OBJ_FLAG_SCROLLABLE);
    for (unsigned i = 0; i < sizeof(colors) / sizeof(colors[0]); ++i) {
        lv_obj_t *swatch = lv_obj_create(strip);
        lv_obj_remove_style_all(swatch);
        lv_obj_set_size(swatch, 88, 42);
        lv_obj_set_style_bg_color(swatch, lv_color_hex(colors[i].rgb), 0);
        lv_obj_set_style_bg_opa(swatch, LV_OPA_COVER, 0);
        lv_obj_remove_flag(swatch, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t *label = lv_label_create(swatch);
        lv_label_set_text_static(label, colors[i].label);
        lv_obj_set_style_text_color(label, lv_color_hex(colors[i].text), 0);
        lv_obj_center(label);
    }

    lv_obj_t *button = lv_button_create(screen);
    lv_obj_set_size(button, 200, 56);
    lv_obj_t *count = lv_label_create(button);
    lv_label_set_text(count, "Touches: 0");
    lv_obj_center(count);
    lv_obj_add_event_cb(button, on_click, LV_EVENT_CLICKED, count);

    lv_obj_t *slider = lv_slider_create(screen);
    lv_obj_set_width(slider, 280);
    lv_slider_set_value(slider, 50, LV_ANIM_OFF);

#if LV_USE_DEMO_BENCHMARK && LV_USE_PERF_MONITOR
    lv_obj_t *benchmark_button = lv_button_create(screen);
    lv_obj_set_size(benchmark_button, 220, 56);
    lv_obj_t *benchmark_label = lv_label_create(benchmark_button);
    lv_label_set_text(benchmark_label, "Run LVGL Benchmark");
    lv_obj_center(benchmark_label);
    lv_obj_add_event_cb(benchmark_button, on_benchmark_click, LV_EVENT_CLICKED, NULL);
#endif
}

void app_main(void)
{
    uint16_t *front, *back;
    ESP_ERROR_CHECK(esps31_32_display_start(&front, &back));

    esp_err_t touch_err = init_touch(&front, &back);
    touch_init_status_t status;
    touch_get_init_status(&status);
    bool touch_ready = touch_err == ESP_OK && status.identity_trusted;
    if (!touch_ready) {
        ESP_LOGW(TAG, "ST7102 touch init: %s (reg=0x%04X)", esp_err_to_name(touch_err == ESP_OK ? status.error : touch_err), status.failed_register);
    }

    lv_init();
    lv_tick_set_cb(ticks_ms);
    lv_display_t *display = lv_display_create(LCD_H_RES, LCD_V_RES);
    ESP_ERROR_CHECK(display ? ESP_OK : ESP_ERR_NO_MEM);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    /* LVGL starts rendering into the first buffer, which is not being scanned. */
    lv_display_set_buffers(display, back, front, ESPS31_32_LCD_FRAME_BYTES, LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(display, flush);
    if (touch_ready) {
        lv_indev_t *input = lv_indev_create();
        ESP_ERROR_CHECK(input ? ESP_OK : ESP_ERR_NO_MEM);
        lv_indev_set_type(input, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(input, read_touch);
    }
    create_ui(touch_ready);
    ESP_LOGI(TAG, "Touch ready: %s", touch_ready ? "yes" : "no");
    ESP_LOGI(TAG, "%s LVGL ready (%dx%d)", ESPS31_32_BOARD_NAME, LCD_H_RES, LCD_V_RES);
#if CONFIG_ESPS31_32_LVGL_BENCHMARK_ON_BOOT
    start_benchmark(NULL);
#endif
    while (true) {
        lv_timer_handler();
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}
