#include "esp_log.h"
#include "esp_timer.h"
#include "esps31_32_board.h"
#include "esps31_32_camera.h"

static const char *TAG = "camera_example";

void app_main(void)
{
    uint16_t *front, *back;
    ESP_ERROR_CHECK(esps31_32_display_start(&front, &back));
    i2c_master_bus_handle_t bus;
    ESP_ERROR_CHECK(esps31_32_i2c_open(&bus));
    esp_err_t err = esps31_32_camera_open_uxga(bus);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "%s GC2145 %dx%d RGB565 -> %dx%d fullscreen", ESPS31_32_BOARD_NAME,
                 ESPS31_32_CAMERA_UXGA_WIDTH, ESPS31_32_CAMERA_UXGA_HEIGHT, LCD_H_RES, LCD_V_RES);
        unsigned frames = 0, timeouts = 0, short_frames = 0;
        int64_t last_log = esp_timer_get_time();
        for (;;) {
            const uint8_t *frame;
            err = esps31_32_camera_capture(&frame);
            if (err == ESP_OK) {
                esps31_32_camera_render_fullscreen(frame, back);
                err = esps31_32_display_present(back);
                if (err != ESP_OK) break;
                uint16_t *released = front;
                front = back;
                back = released;
                ++frames;
            } else if (err == ESP_ERR_TIMEOUT) {
                ++timeouts;
            } else if (err == ESP_ERR_INVALID_SIZE) {
                ++short_frames;
            } else {
                break;
            }
            int64_t now = esp_timer_get_time();
            if (now - last_log >= 1000000) {
                ESP_LOGI(TAG, "preview %.1f fps, capture timeouts=%u, short frames=%u",
                         frames * 1000000.0 / (now - last_log), timeouts, short_frames);
                frames = timeouts = short_frames = 0;
                last_log = now;
            }
        }
    }
    ESP_LOGE(TAG, "preview stopped: %s", esp_err_to_name(err));
    esp_err_t close_err = esps31_32_camera_close();
    if (close_err != ESP_OK) {
        ESP_LOGE(TAG, "camera close failed: %s", esp_err_to_name(close_err));
    } else {
        ESP_ERROR_CHECK(i2c_del_master_bus(bus));
    }
}
