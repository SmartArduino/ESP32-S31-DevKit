#include <string.h>
#include "lvgl.h"
#include "esp_heap_caps.h"
#include "sdkconfig.h"
#include "esp_log.h"
#include "vendor/qrcodegen.h"

#define SIDE 384
#define VERSION 10

void create_ui(bool touch_ready)
{
    static uint8_t scratch[qrcodegen_BUFFER_LEN_FOR_VERSION(VERSION)];
    static uint8_t qr[sizeof(scratch)];
    lv_obj_t *screen = lv_screen_active();
    lv_obj_t *title = lv_label_create(screen);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_24, 0);
    lv_label_set_text(title, "ESP32-S31-DevKit");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 100);
    if (!qrcodegen_encodeText(CONFIG_DEVKIT_QR_TEXT, scratch, qr, qrcodegen_Ecc_MEDIUM,
                              1, VERSION, qrcodegen_Mask_AUTO, true)) {
        lv_label_set_text(title, "QR text too long");
        return;
    }
    uint16_t *pixels = heap_caps_malloc(SIDE * SIDE * sizeof(*pixels), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!pixels) {
        lv_label_set_text(title, "PSRAM allocation failed");
        return;
    }
    memset(pixels, 0xff, SIDE * SIDE * sizeof(*pixels));
    // 每边至少留四个模块的白边，按整数像素绘制。
    int n = qrcodegen_getSize(qr);
    int scale = SIDE / (n + 8);
    int pad = (SIDE - n * scale) / 2;
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            if (!qrcodegen_getModule(qr, x, y)) continue;
            for (int row = 0; row < scale; ++row) {
                memset(pixels + (pad + y * scale + row) * SIDE + pad + x * scale, 0, scale * sizeof(*pixels));
            }
        }
    }
    lv_obj_t *canvas = lv_canvas_create(screen);
    lv_canvas_set_buffer(canvas, pixels, SIDE, SIDE, LV_COLOR_FORMAT_RGB565);
    lv_obj_center(canvas);
    ESP_LOGI("qr_display", "QR ready: %d modules, scale=%d", n, scale);
    lv_obj_t *tip = lv_label_create(screen);
    lv_label_set_text(tip, "Scan with your phone");
    lv_obj_align(tip, LV_ALIGN_BOTTOM_MID, 0, -100);
}
