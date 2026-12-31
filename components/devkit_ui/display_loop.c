#include "esp_check.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esps31_32_board.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "sdkconfig.h"
#include "touch.h"

void create_ui(bool touch_ready);
static const char *TAG = "devkit_ui";


static esp_err_t init_touch(uint16_t **front, uint16_t **back)
{
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(100));
        i2c_master_bus_handle_t bus;
        esp_err_t err = esps31_32_i2c_open(&bus);
        if (err != ESP_OK) return err;
        err = touch_init_checked(bus, esps31_32_display_can_retry_startup());
        if (err != ESP_ERR_NOT_FINISHED) return err;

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
    while (true) {
        lv_timer_handler();
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}
