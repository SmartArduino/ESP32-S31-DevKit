/* ESP32-S31 + ST7102. Based on doit-esp32s31-devkit long VFP and direct
 * PSRAM scanout. Move three lines from VBP to VFP for this panel. */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "sdkconfig.h"
#include "esp_heap_caps.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/uart.h"
#include "driver/uart_vfs.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_psram.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_rom_crc.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "soc/lcd_cam_struct.h"

#include "audio.h"
#include "camera.h"
#include "esps31_32_board.h"
#include "sd_test.h"
#include "wifi_ap.h"
#include "touch.h"
#include "touch_i2c_probe.h"
#include "touch_bus_window.h"
#include "ui_test.h"
#include "stress.h"
#include "stress_camera.h"

static const char *TAG = "lcd_demo";

/* ------------------------------------------------------------------ */
/* RGB timing                                                          */
/* ------------------------------------------------------------------ */
#define LCD_PCLK_HZ 28800000
#define LCD_HBP     40
#define LCD_HFP     40
#define LCD_HSW     5
#define LCD_VBP     6
#define LCD_VFP     159
#define LCD_VSW     5
_Static_assert(LCD_V_RES + LCD_VSW + LCD_VBP + LCD_VFP == 1024, "S31 line count");
_Static_assert(LCD_H_RES + LCD_HSW + LCD_HBP + LCD_HFP == 565, "S31 line clocks");

static esp_lcd_panel_handle_t s_panel;
static volatile uint32_t s_vsync_count;
static uint16_t *s_fb[2];   /* the two driver-allocated frame buffers */
static size_t s_fb_px;      /* pixels in one frame buffer */
static int s_fb_cur;        /* last frame buffer submitted to the driver */
static bool s_backlight_on;
static StaticSemaphore_t s_fb_complete_storage;
static SemaphoreHandle_t s_fb_complete;
#if CONFIG_LCD_TOUCH_I2C_SELFTEST
uint32_t touch_test_vsync_timestamp(void) { return touch_bus_window_stamp(); }
#endif
#if CONFIG_LCD_TOUCH_I2C_READ_VERIFY
static volatile uint32_t s_test_presented;
uint32_t touch_test_present_count(void) { return s_test_presented; }
#endif
#if CONFIG_LCD_TOUCH_STANDALONE
static i2c_master_bus_handle_t s_touch_test_bus;
#endif

#define RGB565(r, g, b) ((uint16_t)((((r) & 0x1F) << 11) | \
                                    (((g) & 0x3F) << 5) | \
                                    ((b) & 0x1F)))

/* ------------------------------------------------------------------ */
/* RGB panel                                                           */
/* ------------------------------------------------------------------ */
static bool IRAM_ATTR on_vsync(esp_lcd_panel_handle_t panel,
                     const esp_lcd_rgb_panel_event_data_t *edata,
                     void *user_ctx)
{
    (void)panel;
    (void)edata;
    (void)user_ctx;
    s_vsync_count++;
    touch_bus_window_on_vsync();
    return false;
}

static bool IRAM_ATTR on_frame_buffer_complete(esp_lcd_panel_handle_t panel,
                                               const esp_lcd_rgb_panel_event_data_t *event,
                                               void *context)
{
    (void)panel;
    (void)event;
    (void)context;
    BaseType_t wake = pdFALSE;
    if (s_fb_complete) {
        xSemaphoreGiveFromISR(s_fb_complete, &wake);
    }
    return wake == pdTRUE;
}

/* GPIOs in schematic order, from nominal B3 to R7. The driver reserves
 * all 16 pins and selects the GPIO matrix, including on a boot retry. */
static const gpio_num_t s_lcd_data[] = {
    LCD_PIN_DATA0, LCD_PIN_DATA1, LCD_PIN_DATA2, LCD_PIN_DATA3,
    LCD_PIN_DATA4, LCD_PIN_DATA5, LCD_PIN_DATA6, LCD_PIN_DATA7,
    LCD_PIN_DATA8, LCD_PIN_DATA9, LCD_PIN_DATA10, LCD_PIN_DATA11,
    LCD_PIN_DATA12, LCD_PIN_DATA13, LCD_PIN_DATA14, LCD_PIN_DATA15,
};

#if CONFIG_LCD_STRESS_TEST
/* The PCLK edge is already slowed. Set the data pads independently so
 * the same animation and timings can be compared without resetting TDDI. */
static esp_err_t lcd_data_drive(gpio_drive_cap_t drive)
{
    for (unsigned i = 0; i < sizeof(s_lcd_data) / sizeof(s_lcd_data[0]); ++i) {
        ESP_RETURN_ON_ERROR(gpio_set_drive_capability(s_lcd_data[i], drive), TAG, "RGB pad");
    }
    printf("LCD data_drive=%d\n", (int)drive);
    return ESP_OK;
}

#endif

static esp_err_t lcd_panel_create(uint32_t pclk_hz)
{
    esp_lcd_rgb_panel_config_t cfg = {
        .clk_src = LCD_CLK_SRC_PLL160M,
        /* The panel still receives its upper 5/6/5 colour bits on its
         * RGB888 pins. Route RGB565 directly instead of repacking it
         * into 24-bit DMA output slots and discarding eight bits. */
        .data_width = 16,
        .in_color_format = LCD_COLOR_FMT_RGB565,
        .out_color_format = LCD_COLOR_FMT_RGB565,
        /* Two frame buffers: the CPU draws into the back one while the RGB
         * DMA scans the front one, so a re-paint never shows up mid-frame. */
        .num_fbs = 2,
        .dma_burst_size = 64,
        .hsync_gpio_num = LCD_PIN_HSYNC,
        .vsync_gpio_num = LCD_PIN_VSYNC,
        .de_gpio_num = LCD_PIN_DE,
        .pclk_gpio_num = LCD_PIN_PCLK,
        .disp_gpio_num = -1, /* backlight is controlled through LP3321 EN */
        .timings = {
            .pclk_hz = pclk_hz,
            .h_res = LCD_H_RES,
            .v_res = LCD_V_RES,
            .hsync_pulse_width = LCD_HSW,
            .hsync_back_porch = LCD_HBP,
            .hsync_front_porch = LCD_HFP,
            .vsync_pulse_width = LCD_VSW,
            .vsync_back_porch = LCD_VBP,
            .vsync_front_porch = LCD_VFP,
            .flags = {
                .pclk_active_neg = true,
            },
        },
        .flags.fb_in_psram = true,
    };

    memcpy(cfg.data_gpio_nums, s_lcd_data, sizeof(s_lcd_data));
    ESP_RETURN_ON_ERROR(esp_lcd_new_rgb_panel(&cfg, &s_panel), TAG, "new rgb panel failed");
    /* IDF's RGB reset affects its peripheral/FIFO only; GPIO9 is not toggled. */
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "RGB peripheral reset failed");

    esp_lcd_rgb_panel_event_callbacks_t cbs = {
        .on_vsync = on_vsync,
        .on_frame_buf_complete = on_frame_buffer_complete,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_rgb_panel_register_event_callbacks(s_panel, &cbs, NULL),
                        TAG, "register rgb callbacks failed");

    ESP_RETURN_ON_ERROR(esps31_32_display_configure_outputs(), TAG, "RGB GPIOs");
    /* Starts the RGB DMA: the panel now receives a continuous pixel stream. */
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "panel init failed");

    /* Grab both frame buffers so the app can paint the back one directly. */
    ESP_RETURN_ON_ERROR(esp_lcd_rgb_panel_get_frame_buffer(s_panel, 2,
                                                           (void **)&s_fb[0],
                                                           (void **)&s_fb[1]),
                        TAG, "get frame buffers failed");
    s_fb_px = (size_t)LCD_H_RES * LCD_V_RES;
#if CONFIG_LCD_STRESS_TEST
    printf("LCD RGB565 wire=%u stride=%u conv=%u byte_swap=%u bit_reverse=%u swizzle=%u\n",
           (unsigned)LCD_CAM.lcd_misc.lcd_wire_mode, (unsigned)LCD_CAM.lcd_user.lcd_byte_mode,
           (unsigned)LCD_CAM.lcd_rgb_yuv.lcd_conv_enable, (unsigned)LCD_CAM.lcd_user.lcd_byte_order,
           (unsigned)LCD_CAM.lcd_user.lcd_bit_order, (unsigned)LCD_CAM.lcd_user.lcd_dout_byte_swizzle_enable);
#endif
    return ESP_OK;
}

/* ------------------------------------------------------------------ */
/* Drawing                                                             */
/* ------------------------------------------------------------------ */
/* Paint the whole frame into the back buffer, then hand that buffer to the
 * driver.  Because it is one of the panel's own frame buffers, the driver
 * only records it as the next frame; the swap happens at the next VSYNC, so
 * the change is always a clean whole-screen change (no tearing, no wipe). */
static esp_err_t lcd_present_and_wait(int index)
{
    /* Direct PSRAM scanout on S31 generates one GDMA link-switch event per
     * submission. Waiting for a second one would deadlock the producer. */
    (void)xSemaphoreTake(s_fb_complete, 0);
    esp_err_t err = esp_lcd_panel_draw_bitmap(s_panel, 0, 0, LCD_H_RES, LCD_V_RES, s_fb[index]);
    if (err != ESP_OK) {
        printf("LCD submit failed: %s\n", esp_err_to_name(err));
        return err;
    }
    while (xSemaphoreTake(s_fb_complete, pdMS_TO_TICKS(200)) != pdTRUE) {
#if CONFIG_LCD_STRESS_TEST
        stress_stall();
#endif
        printf("LCD DMA STALL buffer=%d vsync=%lu; waiting for handoff\n", index, (unsigned long)s_vsync_count);
    }
    s_fb_cur = index;
    if (!s_backlight_on) {
        ESP_RETURN_ON_ERROR(esps31_32_display_backlight_enable(), TAG, "first frame backlight");
        s_backlight_on = true;
    }
#if CONFIG_LCD_TOUCH_I2C_READ_VERIFY
    ++s_test_presented;
#endif
    return ESP_OK;
}

static void show_color(uint16_t color)
{
    int back = 1 - s_fb_cur;
    uint16_t *fb = s_fb[back];

    /* 32-bit stores into PSRAM: two pixels per write, ~4x faster than 16-bit. */
    uint32_t two_px = ((uint32_t)color << 16) | color;
    uint32_t *p = (uint32_t *)fb;
    for (size_t i = 0; i < s_fb_px / 2; i++) {
        p[i] = two_px;
    }

    ESP_ERROR_CHECK(lcd_present_and_wait(back));
}

/* Centre a camera frame on the panel (no scaling: centre-crop if it is wider,
 * black bars if it is narrower/shorter), then hand the buffer over for a
 * VSYNC-synchronised swap.  Sensors with big-endian RGB565 output (GC2145)
 * have their two bytes swapped here, two pixels at a time. */
static void lcd_copy_frame(uint16_t *fb, const camera_frame_t *frame)
{
    const uint16_t *src = frame->buf;
    int w = frame->width;
    int h = frame->height;
    int cw = (w < LCD_H_RES) ? w : LCD_H_RES;
    int ch = (h < LCD_V_RES) ? h : LCD_V_RES;
    int sx = (w - cw) / 2;
    int sy = (h - ch) / 2;
    int dx = (LCD_H_RES - cw) / 2;
    int dy = (LCD_V_RES - ch) / 2;

    for (int row = 0; row < ch; row++) {
        const uint16_t *from = src + (size_t)(sy + row) * w + sx;
        uint16_t *to = &fb[(size_t)(dy + row) * LCD_H_RES + dx];
        if (!frame->byte_swap) {
            memcpy(to, from, (size_t)cw * sizeof(uint16_t));
        } else {
            /* Swap bytes WITHIN each pixel, never reverse adjacent pixels. */
            for (int col = 0; col < cw; ++col) {
                to[col] = __builtin_bswap16(from[col]);
            }
        }
    }
}

static void lcd_blit_frame(const camera_frame_t *frame)
{
    int back = 1 - s_fb_cur;
    lcd_copy_frame(s_fb[back], frame);
    ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(s_panel, 0, 0,
                                              LCD_H_RES, LCD_V_RES, s_fb[back]));
    s_fb_cur = back;
}

/* ------------------------------------------------------------------ */
/* Camera preview task                                                 */
/* ------------------------------------------------------------------ */
/* Coarse ASCII rendering of a frame plus per-channel means.  The panel is
 * the real output, but this makes the picture judgeable from the serial log:
 * blown highlights all show up as '@', a dark scene as blanks. */
static void log_frame_preview(const camera_frame_t *f, const char *when)
{
    enum { COLS = 60, ROWS = 20 };
    static const char ramp[] = " .:-=+*#%@";
    char line[COLS + 1];
    unsigned rsum = 0;
    unsigned gsum = 0;
    unsigned bsum = 0;
    unsigned n = 0;

    for (int row = 0; row < ROWS; row++) {
        int y = (int)(((int64_t)row * f->height + f->height / (2 * ROWS)) / ROWS);
        for (int col = 0; col < COLS; col++) {
            int x = (int)(((int64_t)col * f->width + f->width / (2 * COLS)) / COLS);
            uint16_t v = f->buf[(size_t)y * f->width + x];
            if (f->byte_swap) {
                v = (uint16_t)((v >> 8) | (v << 8));
            }
            unsigned r = (v >> 11) & 0x1F;
            unsigned g = (v >> 5) & 0x3F;
            unsigned b = v & 0x1F;
            rsum += r;
            gsum += g;
            bsum += b;
            n++;
            unsigned luma = (5 * (r * 255 / 31) + 9 * (g * 255 / 63) +
                             2 * (b * 255 / 31)) / 16;
            line[col] = ramp[luma * (sizeof(ramp) - 2) / 255];
        }
        line[COLS] = '\0';
        ESP_LOGI(TAG, "%s |%s|", when, line);
    }
    ESP_LOGI(TAG, "%s mean: R %u/31, G %u/63, B %u/31", when, rsum / n,
             gsum / n, bsum / n);
}

/* Mean luma of a frame, 0..255, from a coarse 16x16 grid. */
static unsigned frame_luma(const camera_frame_t *f)
{
    unsigned sum = 0;

    for (int row = 0; row < 16; row++) {
        int y = (row * f->height + f->height / 32) / 16;
        for (int col = 0; col < 16; col++) {
            int x = (col * f->width + f->width / 32) / 16;
            uint16_t v = f->buf[(size_t)y * f->width + x];
            if (f->byte_swap) {
                v = (uint16_t)((v >> 8) | (v << 8));
            }
            unsigned r = ((v >> 11) & 0x1F) * 255 / 31;
            unsigned g = ((v >> 5) & 0x3F) * 255 / 63;
            unsigned b = (v & 0x1F) * 255 / 31;
            sum += (5 * r + 9 * g + 2 * b) / 16;
        }
    }
    return sum / (16 * 16);
}

/* Software auto-exposure.  The GC2145's own AEC (page-0 0xB6) holds the
 * picture at about 81 % of full scale and clamps at 750 lines, so it is turned
 * off and the integration time is driven from the measured frame instead.
 * Short integration also means much less motion blur. */
#define AE_TARGET    115  /* mean luma, ~45 % of full scale */
#define AE_MIN_LINES 40
#define AE_MAX_LINES 1200 /* one frame is ~1500 lines at 15 fps */

static uint16_t s_exposure = 400;
static bool s_ae_on;

static void ae_step(const camera_frame_t *f)
{
    if (!s_ae_on) {
        return;
    }
    unsigned y = frame_luma(f);
    int32_t err = (int32_t)y - AE_TARGET;
    if (err < 10 && err > -10) {
        return; /* close enough; leave the picture alone */
    }

    /* Scale the integration time towards the target, but move at most 15 %
     * per step so a scene change does not make the picture pulse. */
    int32_t next = (int32_t)s_exposure * AE_TARGET / (int32_t)(y ? y : 1);
    int32_t limit = s_exposure * 3 / 20;
    if (next > s_exposure + limit) {
        next = s_exposure + limit;
    } else if (next < s_exposure - limit) {
        next = s_exposure - limit;
    }
    if (next < AE_MIN_LINES) {
        next = AE_MIN_LINES;
    } else if (next > AE_MAX_LINES) {
        next = AE_MAX_LINES;
    }
    if (next != s_exposure) {
        s_exposure = (uint16_t)next;
        camera_set_exposure(s_exposure);
        ESP_LOGI(TAG, "ae: luma %u -> exposure %u lines", y, s_exposure);
    }
}

#if CONFIG_LCD_STRESS_TEST
static bool s_fast_refresh;
static void set_refresh(bool fast)
{
    if (fast == s_fast_refresh) return;
    uint32_t clocks = LCD_H_RES + LCD_HSW + LCD_HBP + LCD_HFP;
    uint32_t lines = LCD_V_RES + LCD_VSW + LCD_VBP + LCD_VFP;
    uint32_t hz = fast ? clocks * lines * 60U : LCD_PCLK_HZ;
    esp_err_t err = esp_lcd_rgb_panel_set_pclk(s_panel, hz);
    if (err == ESP_OK) {
        ESP_ERROR_CHECK(touch_bus_window_set_timing(hz, clocks, lines, LCD_VFP));
        s_fast_refresh = fast;
    }
    printf("LCD refresh target=%u pclk_hz=%lu rc=%s\n", fast ? 60 : 50,
           (unsigned long)hz, esp_err_to_name(err));
}
#endif

#if CONFIG_LCD_STRESS_TEST && CONFIG_ESP_CONSOLE_UART
/* A physical touch fault should not strand either test load in the ON state.
 * Commands are explicit and idempotent. Ignore unrecognised or long lines. */
static void stress_controls_poll(void)
{
    static char line[12];
    static unsigned n;
    uint8_t input[32];
    if (!uart_is_driver_installed(CONFIG_ESP_CONSOLE_UART_NUM)) return;
    int bytes = uart_read_bytes(CONFIG_ESP_CONSOLE_UART_NUM, input, sizeof(input), 0);
    for (int i = 0; i < bytes; ++i) {
        if (input[i] != '\r' && input[i] != '\n') {
            if (n < sizeof(line)) line[n++] = input[i];
            continue;
        }
        if (n && n < sizeof(line)) {
            line[n] = 0;
            if (!strcmp(line, "sd on") || !strcmp(line, "sd off")) {
                sd_stress_enable(!strcmp(line, "sd on"));
                printf("CONTROL %s\n", line);
            }
            if (!strcmp(line, "drv 1") || !strcmp(line, "drv 2")) {
                lcd_data_drive(line[4] == '1' ? GPIO_DRIVE_CAP_1 : GPIO_DRIVE_CAP_2);
            }
            if (!strcmp(line, "tp check")) touch_request_check();
            if (!strcmp(line, "hz 50") || !strcmp(line, "hz 60")) set_refresh(line[3] == '6');
            if (!strcmp(line, "map std")) esps31_32_display_set_color_route(ESPS31_32_RGB565_NATIVE);
            if (!strcmp(line, "map rb")) esps31_32_display_set_color_route(ESPS31_32_RGB565_SWAP_RB);
            if (!strcmp(line, "map alt")) esps31_32_display_set_color_route(ESPS31_32_RGB565_CYCLE);
            if (!strcmp(line, "edge on") || !strcmp(line, "edge off")) {
                ui_test_set_edges(!strcmp(line, "edge on"));
            }
            if (!strcmp(line, "pix fix") || !strcmp(line, "pix raw")) {
                ui_test_set_pixel_fix(!strcmp(line, "pix fix"));
            }
#if CONFIG_LCD_STRESS_CAMERA
            if (!strcmp(line, "cam on") || !strcmp(line, "cam off")) {
                stress_camera_enable(!strcmp(line, "cam on"));
                printf("CONTROL %s\n", line);
            }
#endif
#if CONFIG_LCD_STRESS_AUDIO
            if (!strcmp(line, "mic on") || !strcmp(line, "mic off")) {
                mic_stress_enable(!strcmp(line, "mic on"));
                printf("CONTROL %s\n", line);
            }
            if (!strcmp(line, "snd on") || !strcmp(line, "snd off")) {
                audio_stress_enable(!strcmp(line, "snd on"));
                printf("CONTROL %s\n", line);
            }
#endif
        }
        n = 0;
    }
}
#endif

#if CONFIG_LCD_TOUCH_TEST_UI
static esp_err_t run_ui_preview(bool camera_available)
{
    const size_t bytes = s_fb_px * sizeof(uint16_t);
    uint16_t *base = NULL;
    if (camera_available) {
        base = heap_caps_calloc(1, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!base) {
            ESP_LOGE(TAG, "no PSRAM for UI camera cache");
            return ESP_ERR_NO_MEM;
        }
    }
    ui_test_init();
    if (camera_available) {
        esp_err_t aec_err = camera_set_aec(false);
        esp_err_t exposure_err = camera_set_exposure(s_exposure);
        s_ae_on = aec_err == ESP_OK && exposure_err == ESP_OK;
        if (!s_ae_on) {
            ESP_LOGW(TAG, "manual exposure unavailable; continuing UI/camera");
        }
    }
    ESP_LOGI(TAG, "touch UI: %u-byte PSRAM camera cache, internal free %u, Wi-Fi unchanged",
             base ? (unsigned)bytes : 0U,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    ESP_LOGI(TAG, "VSYNC counts scan periods; UI FPS counts completed new frames; CAM counts capture sequence");

#if CONFIG_LCD_STRESS_TEST
    stress_start();
#endif
    uint32_t camera_seq = 0;
    uint32_t last_camera_seq = 0;
    uint32_t last_vsync = s_vsync_count;
    uint32_t presented = 0;
    uint32_t composed = 0;
    int64_t compose_us = 0;
    int64_t last_metrics_us = esp_timer_get_time();
    int64_t last_camera_us = 0;
    ui_test_metrics_t metrics = {0};
#if !CONFIG_LCD_TOUCH_STANDALONE
    metrics.camera_enabled = true;
#endif

    while (true) {
        int64_t begin = esp_timer_get_time();
        camera_frame_t frame;
        if (camera_available && camera_wait_frame(&frame, 0)) {
            /* Consume/copy a completed camera buffer now, before DMA reuses it.
             * Between captures only our private base cache is read. */
            lcd_copy_frame(base, &frame);
            camera_seq = frame.seq;
            last_camera_us = begin;
            if (frame.seq % 5 == 0) {
                ae_step(&frame);
            }
        }
        metrics.camera_available = camera_available && last_camera_us &&
                                   begin - last_camera_us < 2000000;
        touch_snapshot_t sample;
        touch_get_snapshot(&sample);
        touch_get_init_status(&metrics.touch_status);
#if CONFIG_LCD_STRESS_TEST
#if CONFIG_ESP_CONSOLE_UART
        stress_controls_poll();
#endif
        stress_tick(begin, metrics.vsync_hz, metrics.ui_fps, metrics.compose_ms, &sample);
#endif
        int back = 1 - s_fb_cur;
        if (base) {
            memcpy(s_fb[back], base, bytes);
        }
#if !CONFIG_LCD_STRESS_TEST
        else {
            memset(s_fb[back], 0, bytes);
        }
#endif
        ui_test_render(s_fb[back], LCD_H_RES, LCD_V_RES, &sample, &metrics, begin);
#if CONFIG_LCD_STRESS_TEST
        if (ui_test_take_rate_toggle()) set_refresh(!s_fast_refresh);
#endif
        compose_us += esp_timer_get_time() - begin;
        ++composed;

        esp_err_t err = lcd_present_and_wait(back);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "UI present failed: %s; stop rendering rather than reuse an uncertain buffer", esp_err_to_name(err));
            free(base);
            return err;
        }
        
        ++presented;

        int64_t now = esp_timer_get_time();
        if (now - last_metrics_us >= 1000000) {
            double seconds = (double)(now - last_metrics_us) / 1000000.0;
            uint32_t vsync = s_vsync_count;
            metrics.vsync_hz = (float)((vsync - last_vsync) / seconds);
            metrics.ui_fps = (float)(presented / seconds);
            metrics.camera_fps = (float)((camera_seq - last_camera_seq) / seconds);
            metrics.compose_ms = composed ? (float)((double)compose_us / composed / 1000.0) : 0;
            if (metrics.camera_enabled) {
                ESP_LOGI(TAG, "screen: VSYNC %.1f Hz, UI %.1f FPS, CAM %.1f FPS, compose %.2f ms, touches=%u, TP errors=%lu",
                         (double)metrics.vsync_hz, (double)metrics.ui_fps,
                         (double)metrics.camera_fps, (double)metrics.compose_ms,
                         sample.count, (unsigned long)sample.errors);
            } else {
                const touch_init_status_t *tp = &metrics.touch_status;
                ESP_LOGI(TAG, "standalone: VSYNC %.1f Hz, UI %.1f FPS, compose %.2f ms, I2C 0x55 %s, init=%s reg=0x%04X, touches=%u, TP errors=%lu",
                         (double)metrics.vsync_hz, (double)metrics.ui_fps,
                         (double)metrics.compose_ms,
                         !tp->probe_attempted ? "NOT PROBED" :
                         tp->address_acked ? "ACK" : "NO ACK",
                         esp_err_to_name(tp->error), tp->failed_register,
                         sample.count, (unsigned long)sample.errors);
            }
            last_vsync = vsync;
            last_camera_seq = camera_seq;
            last_metrics_us = now;
            presented = 0;
            composed = 0;
            compose_us = 0;
        }
    }
}

static void standalone_ui_task(void *arg)
{
    (void)arg;
    esp_err_t err = run_ui_preview(false);
    ESP_LOGE(TAG, "UI unavailable: %s", esp_err_to_name(err));
    vTaskDelete(NULL);
}
#endif

static void camera_preview_task(void *arg)
{
    (void)arg;
#if CONFIG_LCD_TOUCH_TEST_UI
    esp_err_t ui_err = run_ui_preview(true);
    ESP_LOGW(TAG, "UI unavailable (%s); using original camera preview", esp_err_to_name(ui_err));
#endif
    uint32_t last_seq = 0;
    int64_t last_us = esp_timer_get_time();
    uint32_t previews = 0;

    /* The format table leaves the sensor's AEC on, which is what overexposes
     * the picture; take over the exposure. */
    ESP_ERROR_CHECK(camera_set_aec(false));
    ESP_ERROR_CHECK(camera_set_exposure(s_exposure));
    s_ae_on = true;
    ESP_LOGI(TAG, "AEC off, exposure %u lines, target luma %d", s_exposure,
             AE_TARGET);

    while (true) {
        camera_frame_t frame;
        if (!camera_wait_frame(&frame, 2000)) {
            ESP_LOGW(TAG, "no camera frame");
            continue;
        }

        /* The exposure registers latch at a frame boundary, so nudge them a
         * few frames apart rather than on every frame. */
        if (frame.seq % 5 == 0) {
            ae_step(&frame);
        }

        if (!previews && frame.seq == 20) {
            log_frame_preview(&frame, "startup");
            previews = 1;
        }

        lcd_blit_frame(&frame);

        if (frame.seq - last_seq >= 30) {
            int64_t now = esp_timer_get_time();
            ESP_LOGI(TAG, "camera %ux%u, %.1f fps, exposure %u lines, luma %u",
                     frame.width, frame.height,
                     (double)(frame.seq - last_seq) * 1000000.0 /
                         (double)(now - last_us),
                     s_exposure, frame_luma(&frame));
            last_seq = frame.seq;
            last_us = now;
        }
    }
}

/* ------------------------------------------------------------------ */
/* app_main                                                            */
/* ------------------------------------------------------------------ */
void app_main(void)
{
#if CONFIG_LCD_STRESS_TEST && CONFIG_ESP_CONSOLE_UART
    /* Buffer periodic telemetry so the render loop need not wait for TX. */
    if (uart_driver_install(CONFIG_ESP_CONSOLE_UART_NUM, 1024, 4096, 0, NULL, 0) == ESP_OK)
        uart_vfs_dev_use_driver(CONFIG_ESP_CONSOLE_UART_NUM);
#endif
#if CONFIG_LCD_TOUCH_SIMPLE_LOG
    esp_log_level_set("*", ESP_LOG_NONE);
#endif
    ESP_LOGI(TAG, "%s RGB LCD demo, panel %dx%d", ESPS31_32_BOARD_NAME, LCD_H_RES, LCD_V_RES);

    if (!esp_psram_is_initialized()) {
        ESP_LOGE(TAG, "PSRAM not initialized; the RGB frame buffer needs PSRAM");
    } else {
        ESP_LOGI(TAG, "PSRAM: %u bytes", (unsigned)esp_psram_get_size());
    }

#if CONFIG_LCD_STRESS_TEST
    printf("LCD BOOT reset_reason=%d\n", (int)esp_reset_reason());
#endif
    ESP_ERROR_CHECK(esps31_32_display_backlight_init());
    unsigned retries_left = ESPS31_32_LCD_STARTUP_RETRIES;
    ESP_ERROR_CHECK(esps31_32_st7102_start(false, &retries_left));

#if CONFIG_LCD_TOUCH_I2C_SELFTEST
    const i2c_master_bus_config_t probe_config = {
        .clk_source = I2C_CLK_SRC_DEFAULT, .i2c_port = I2C_NUM_1,
        .sda_io_num = LCD_PIN_SPI_SDA, .scl_io_num = LCD_PIN_SPI_SCL,
        .glitch_ignore_cnt = CONFIG_LCD_TOUCH_GLITCH_FILTER,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t probe_bus;
    ESP_ERROR_CHECK(i2c_new_master_bus(&probe_config, &probe_bus));
    puts("TP_TEST_CONTEXT BEFORE_RGB");
    ESP_ERROR_CHECK(touch_i2c_probe(probe_bus, false));
    ESP_ERROR_CHECK(i2c_del_master_bus(probe_bus));
#endif

    /* The VFP timer and completion semaphore live across boot retries. */
    ESP_ERROR_CHECK(touch_bus_window_init(LCD_PCLK_HZ, LCD_H_RES + LCD_HSW + LCD_HBP + LCD_HFP,
                    LCD_V_RES + LCD_VSW + LCD_VBP + LCD_VFP, LCD_VFP));
    s_fb_complete = xSemaphoreCreateBinaryStatic(&s_fb_complete_storage);
    ESP_ERROR_CHECK(s_fb_complete ? ESP_OK : ESP_ERR_NO_MEM);
    /* Then start the RGB pixel stream. */
    ESP_ERROR_CHECK(lcd_panel_create(LCD_PCLK_HZ));
    vTaskDelay(pdMS_TO_TICKS(100));
#if CONFIG_LCD_STRESS_TEST
    printf("LCD PLL160M PCLK=%d neg H=%d/%d/%d V=%d/%d/%d PCLK_DRV=0 DMA=PSRAM CPU=%dMHz PSRAM=%dMHz\n",
           LCD_PCLK_HZ, LCD_HSW, LCD_HBP, LCD_HFP, LCD_VSW, LCD_VBP, LCD_VFP,
           CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, CONFIG_SPIRAM_SPEED);
#endif
#if CONFIG_LCD_TOUCH_STANDALONE
    ESP_LOGI(TAG, "standalone LCD/touch: SD/RF startup skipped; one shared RESET IO%d", LCD_PIN_RST);
    ESP_LOGI(TAG, "Wi-Fi disabled: radio driver not initialized, hotspot off");
#if CONFIG_LCD_STATIC_GHOST_DIAG
    /* Render only the retired back buffer, switch, then render the other.
     * Once both match, no task writes either image during the observation. */
    for (unsigned image = 0; image < 2; ++image) {
        int back = 1 - s_fb_cur;
        ui_test_static_pattern(s_fb[back], LCD_H_RES, LCD_V_RES);
        ESP_ERROR_CHECK(lcd_present_and_wait(back));
    }
    ESP_ERROR_CHECK(memcmp(s_fb[0], s_fb[1], s_fb_px * sizeof(uint16_t)) == 0 ? ESP_OK : ESP_FAIL);
#if CONFIG_LCD_STATIC_HOLD_ONLY
    const uint32_t image_bytes = (uint32_t)(s_fb_px * sizeof(uint16_t));
    const uint32_t expected_crc = esp_rom_crc32_le(0, (const uint8_t *)s_fb[0], image_bytes);
    uint32_t baseline_vsync = s_vsync_count;
    int64_t baseline_time = esp_timer_get_time();
    ESP_LOGI(TAG, "STATIC_HOLD_START: both source frames identical, CRC32=%08" PRIx32 "; NO TP I2C, NO UI task, NO redraw; PCLK=28.8MHz", expected_crc);
    ESP_LOGI(TAG, "Display diagnostic only: touch intentionally NOT initialized. Static picture stays until different firmware/config.");
    while (true) {
        /* Sparse read-only RAM checks, no framebuffer writes. A matching CRC
         * verifies CPU source data only, not display scanout or optical output. */
        vTaskDelay(pdMS_TO_TICKS(15000));
        uint32_t crc0 = esp_rom_crc32_le(0, (const uint8_t *)s_fb[0], image_bytes);
        uint32_t crc1 = esp_rom_crc32_le(0, (const uint8_t *)s_fb[1], image_bytes);
        bool unchanged = crc0 == expected_crc && crc1 == expected_crc;
        int64_t now = esp_timer_get_time();
        uint32_t vsync = s_vsync_count;
        ESP_LOGI(TAG, "STATIC_HOLD: source=%s CRC0=%08" PRIx32 " CRC1=%08" PRIx32 ", VSYNC=%.2fHz; no TP/UI redraw",
                 unchanged ? "UNCHANGED" : "MUTATED", crc0, crc1,
                 (double)(vsync - baseline_vsync) * 1000000.0 / (now - baseline_time));
        baseline_vsync = vsync;
        baseline_time = now;
        if (!unchanged) ESP_LOGE(TAG, "static source changed unexpectedly; do not claim panel fault or ghosting fixed");
    }
#endif
    ESP_LOGI(TAG, "STATIC_STAGE_A: identical immutable frames, NO CPU redraw, no TP I2C for 10 seconds; PCLK=28.8MHz");
    vTaskDelay(pdMS_TO_TICKS(10000));
    ESP_LOGI(TAG, "STATIC_STAGE_B: same frozen image; start TP status/identity diagnosis, no independent shared RESET");
#endif
    /* LCD reset above is also TP reset. Never reset TP independently here. */
    /* Start all peripheral tasks only after the shared bus is stable. */
    i2c_master_bus_config_t touch_bus_config = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .sda_io_num = LCD_PIN_SPI_SDA,
        .scl_io_num = LCD_PIN_SPI_SCL,
        .i2c_port = I2C_NUM_0,
        .intr_priority = 2,
        .glitch_ignore_cnt = CONFIG_LCD_TOUCH_GLITCH_FILTER,
        .flags.enable_internal_pullup = true,
    };
    ESP_LOGI(TAG, "standalone TP bus: filter=%d cycles, reads in RGB blanking, one I2C0",
             CONFIG_LCD_TOUCH_GLITCH_FILTER);
    esp_err_t bus_err = i2c_new_master_bus(&touch_bus_config, &s_touch_test_bus);
    if (bus_err != ESP_OK) {
        ESP_LOGE(TAG, "standalone touch bus unavailable: %s", esp_err_to_name(bus_err));
    }
    esp_err_t touch_err = bus_err;
#if CONFIG_LCD_STATIC_GHOST_DIAG
    if (touch_err == ESP_OK) touch_err = touch_init(s_touch_test_bus);
#else
    if (touch_err == ESP_OK) touch_err = touch_init_checked(s_touch_test_bus, retries_left > 0);
    while (touch_err == ESP_ERR_NOT_FINISHED) {
        printf("LCD RETRY: three successful zero scan reads; stopping RGB at VSYNC=%lu\n",
               (unsigned long)s_vsync_count);
        touch_err = i2c_del_master_bus(s_touch_test_bus);
        if (touch_err != ESP_OK) break;
        s_touch_test_bus = NULL;
        /* SPI setup and shared reset must run with RGB pins idle, exactly
         * like a cold boot. Deleting the panel also frees both framebuffers. */
        ESP_ERROR_CHECK(esp_lcd_panel_del(s_panel));
        s_panel = NULL;
        s_fb[0] = s_fb[1] = NULL;
        s_fb_cur = 0;
        (void)xSemaphoreTake(s_fb_complete, 0);
        ESP_ERROR_CHECK(esps31_32_st7102_start(true, &retries_left));
        ESP_ERROR_CHECK(lcd_panel_create(LCD_PCLK_HZ));
        vTaskDelay(pdMS_TO_TICKS(100));
        touch_bus_window_stats(NULL, NULL, true);
        printf("LCD RETRY RGB ready vsync=%lu\n", (unsigned long)s_vsync_count);
        touch_err = i2c_new_master_bus(&touch_bus_config, &s_touch_test_bus);
        if (touch_err != ESP_OK) break;
        touch_err = touch_init_checked(s_touch_test_bus, retries_left > 0);
    }

    /* Submit a status page after startup retries, before starting the other peripherals. */
    ui_test_init();
    touch_snapshot_t startup_touch = {0};
    ui_test_metrics_t startup_metrics = {0};
    touch_get_init_status(&startup_metrics.touch_status);
    if (touch_err != ESP_OK) startup_metrics.touch_status.error = touch_err;
    int startup_back = 1 - s_fb_cur;
    ui_test_render(s_fb[startup_back], LCD_H_RES, LCD_V_RES, &startup_touch,
                   &startup_metrics, esp_timer_get_time());
    ESP_ERROR_CHECK(lcd_present_and_wait(startup_back));
    printf("LCD UI first_frame vsync=%lu rst=%d cs=%d\n", (unsigned long)s_vsync_count,
           gpio_get_level(LCD_PIN_RST), gpio_get_level(LCD_PIN_SPI_CS));
#endif
#if CONFIG_LCD_STRESS_TEST
    touch_init_status_t init;
    touch_get_init_status(&init);
    printf("STRESS TP init=%s ack=%u reg=0x%04X stage=%u status=0x%02X\n",
           esp_err_to_name(touch_err), init.address_acked, init.failed_register, init.failed_stage, init.status);
#endif
    if (touch_err != ESP_OK) {
        ESP_LOGW(TAG, "touch not ready: %s; UI will show initialization diagnostics",
                 esp_err_to_name(touch_err));
    }
#if CONFIG_LCD_STATIC_GHOST_DIAG
    ESP_LOGI(TAG, "STATIC_STAGE_B: TP init completed (%s); same frozen image, no CPU redraw for 10 seconds", esp_err_to_name(touch_err));
    vTaskDelay(pdMS_TO_TICKS(10000));
    ESP_LOGI(TAG, "STATIC_STAGE_C: resume COUNT/+1 redraw with GDMA handoff");
#endif
#if CONFIG_LCD_STRESS_CAMERA
    esp_err_t preview_err = stress_camera_start(s_touch_test_bus);
    printf("CAM GC2145 YUYV 320x240 XCLK=10MHz shared I2C0 SCCB=100kHz start=%s\n",
           esp_err_to_name(preview_err));
#endif
#if CONFIG_LCD_STRESS_AUDIO
    esp_err_t sound_err = audio_stress_start(s_touch_test_bus);
    printf("AUDIO ES8311 addr=0x18 shared I2C0 100kHz I2S0 16kHz task=%s\n", esp_err_to_name(sound_err));
#endif
#if CONFIG_LCD_STRESS_TEST
    printf("SD test idle task=%s\n", esp_err_to_name(sd_stress_start()));
#endif
    if (xTaskCreate(standalone_ui_task, "touch_test", 8192, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "could not create standalone touch UI task");
    }
    return; /* Never fall through to camera/audio/RF or SD startup. */
#endif

#if CONFIG_LCD_WIFI_AP_ENABLED
    /* Optional hotspot. Keep the Wi-Fi radio off unless explicitly enabled. */
    esp_err_t wifi_err = wifi_ap_start();
    if (wifi_err != ESP_OK) {
        ESP_LOGW(TAG, "Wi-Fi hotspot unavailable: %s; continuing", esp_err_to_name(wifi_err));
    }
#else
    ESP_LOGI(TAG, "Wi-Fi disabled: radio driver not initialized, hotspot off");
#endif

    /* Camera preview; if no sensor answers, fall back to the colour cycle. */
    if (camera_init() == ESP_OK) {
#if CONFIG_LCD_TOUCH_TEST_UI
        /* The camera no longer rebuilds this shared I2C bus after init. */
        esp_err_t touch_err = touch_init(camera_i2c_bus());
        if (touch_err != ESP_OK) {
            ESP_LOGW(TAG, "touch unavailable: %s; animation will still run", esp_err_to_name(touch_err));
        }
#endif
        if (xTaskCreate(camera_preview_task, "cam_preview", 8192, NULL, 5, NULL) != pdPASS) {
            ESP_LOGE(TAG, "could not create camera/UI task");
        }

        /* Greeting through the on-board speaker (ES8311 + NS4150).  The
         * codec shares the camera's I2C bus, hence the call order; a
         * missing codec must not keep the picture off the screen. */
        if (audio_init(camera_i2c_bus()) == ESP_OK) {
            audio_play_hello();
            /* After the greeting, pass the microphone straight through to
             * the speaker so talking into the mic is heard live. */
            if (audio_loopback_start() != ESP_OK) {
                ESP_LOGW(TAG, "mic loopback unavailable");
            }
        } else {
            ESP_LOGW(TAG, "audio unavailable, continuing without the greeting");
        }

        vTaskDelay(portMAX_DELAY);
        return;
    }
#if CONFIG_LCD_TOUCH_TEST_UI
    ESP_LOGE(TAG, "camera init failed; running animation without camera/touch");
    if (xTaskCreate(standalone_ui_task, "screen_test", 8192, NULL, 5, NULL) == pdPASS) {
        vTaskDelay(portMAX_DELAY);
        return;
    }
#endif
    ESP_LOGE(TAG, "camera/UI unavailable, falling back to the colour cycle");

    /* Cycle solid colours every 500 ms: red -> green -> blue -> white. */
    static const struct {
        const char *name;
        uint16_t color;
    } seq[] = {
        {"RED", RGB565(31, 0, 0)},
        {"GREEN", RGB565(0, 63, 0)},
        {"BLUE", RGB565(0, 0, 31)},
        {"WHITE", RGB565(31, 63, 31)},
    };
    const int seq_len = sizeof(seq) / sizeof(seq[0]);
    const TickType_t period = pdMS_TO_TICKS(500);

    TickType_t last_wake = xTaskGetTickCount();
    uint32_t last_vsync = s_vsync_count;
    int64_t last_us = esp_timer_get_time();
    int idx = 0;
    int cycles = 0;

    while (true) {
        ESP_LOGI(TAG, "solid %s", seq[idx].name);
        show_color(seq[idx].color);
        idx = (idx + 1) % seq_len;

        if (++cycles >= seq_len) {
            cycles = 0;
            int64_t now_us = esp_timer_get_time();
            uint32_t now_vs = s_vsync_count;
            int64_t dt_us = now_us - last_us;
            if (dt_us > 0) {
                ESP_LOGI(TAG, "vsync %" PRIu32 " in %" PRId64 " ms -> %.1f Hz",
                         now_vs - last_vsync, dt_us / 1000,
                         (double)(now_vs - last_vsync) * 1000000.0 / (double)dt_us);
            }
            last_us = now_us;
            last_vsync = now_vs;
        }
        /* Period is measured from the previous wake-up, so the ~10 ms spent
         * filling the buffer does not stretch the 500 ms rhythm. */
        vTaskDelayUntil(&last_wake, period);
    }
}
