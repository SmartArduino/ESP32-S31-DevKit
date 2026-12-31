#include <unistd.h>
#include <fcntl.h>
#include "esp_log.h"
#include "lvgl.h"
#include "reading.h"

static lv_obj_t *number, *bar, *status;

static void receive(lv_timer_t *timer)
{
    static char line[128];
    static size_t used;
    static bool discard;
    char buf[64];
    // 限制单次读取量，避免持续串口输入阻塞刷新。
    ssize_t count = read(STDIN_FILENO, buf, sizeof(buf));
    for (ssize_t i = 0; i < count; ++i) {
        char c = buf[i];
        if (c != '\r' && c != '\n') {
            if (!c || used >= sizeof(line) - 1) discard = true;
            else if (!discard) line[used++] = c;
            continue;
        }
        if (!used && !discard) continue;
        line[used] = 0;
        int value;
        if (!discard && parse_reading(line, &value)) {
            lv_label_set_text_fmt(number, "%d %%", value);
            lv_bar_set_value(bar, value, LV_ANIM_OFF);
            lv_label_set_text(status, "Updated");
            ESP_LOGI("json_panel", "Applied value=%d", value);
        } else {
            ESP_LOGW("json_panel", "Invalid input discarded");
            lv_label_set_text(status, "Invalid input: expected integer 0-100");
        }
        used = 0;
        discard = false;
    }
}

void create_ui(bool touch_ready)
{
    lv_obj_t *screen = lv_screen_active();
    lv_obj_t *title = lv_label_create(screen);
    lv_label_set_text(title, "ESP32-S31  /  UART JSON");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 120);
    number = lv_label_create(screen);
    lv_obj_set_style_text_font(number, &lv_font_montserrat_24, 0);
    lv_label_set_text(number, "-- %");
    lv_obj_align(number, LV_ALIGN_CENTER, 0, -65);
    bar = lv_bar_create(screen);
    lv_obj_set_size(bar, 360, 32);
    lv_obj_center(bar);
    status = lv_label_create(screen);
    lv_label_set_text(status, "Send: {\"value\":75}");
    lv_obj_align(status, LV_ALIGN_CENTER, 0, 80);
    if (fcntl(STDIN_FILENO, F_SETFL, O_NONBLOCK) < 0) {
        lv_label_set_text(status, "UART unavailable");
        return;
    }
    lv_timer_create(receive, 20, NULL);
}
