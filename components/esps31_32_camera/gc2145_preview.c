// SPDX-License-Identifier: Apache-2.0
// Capture sequence adapted from doit-esp32s31-devkit/src/doit_s31_camera.cc.
// Full-range BT.601 conversion follows pxa_board_common/vision_yuyv.h.
#include "esps31_32_camera.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include "driver/gpio.h"
#include "esp_cache.h"
#include "esp_cam_sensor.h"
#include "esp_heap_caps.h"
#include "esp_sccb_i2c.h"
#include "esp_sccb_io_interface.h"
#include "touch_bus_window.h"
#include "gc2145.h"
#include "gc2145_types.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lcd_board.h"

enum {
    QVGA_WIDTH = 320,
    QVGA_HEIGHT = 240,
    DVP_XCLK = 10000000,
    UXGA_TABLE_XCLK = 20000000,
    DMA_ALIGNMENT = 128,
};
static esp_cam_ctlr_handle_t s_dvp;
static esp_cam_sensor_device_t *s_sensor;
static esp_sccb_io_handle_t s_sccb;
static uint8_t *s_dma, *s_issued;
static size_t s_frame_bytes;
static bool s_check_frame_end;
static _Atomic(uint8_t *) s_complete;
static StaticSemaphore_t s_done_storage;
static SemaphoreHandle_t s_done;

static const uint32_t s_frame_end_marker[] = {0xE15BC493, 0x7D268AF1, 0xB521D74C, 0x3E8946AD};

esp_cam_ctlr_dvp_config_t esps31_32_dvp_config(int width, int height,
                                                 int xclk_hz, bool byte_swap)
{
    esp_cam_ctlr_dvp_config_t cfg = {
        .ctlr_id = 0,
        .clk_src = CAM_CLK_SRC_DEFAULT,
        .h_res = width,
        .v_res = height,
        .input_data_color_type = CAM_CTLR_COLOR_RGB565,
        .output_data_color_type = CAM_CTLR_COLOR_RGB565,
        .cam_data_width = CAM_CTLR_DATA_WIDTH_8,
        .dma_burst_size = 64,
        .xclk_freq = xclk_hz,
        .bk_buffer_dis = 1, /* the app always supplies a buffer */
        .bit_swap_en = false,
        .byte_swap_en = byte_swap,
    };
    static const esp_cam_ctlr_dvp_pin_config_t s_pins = {
        .data_width = CAM_CTLR_DATA_WIDTH_8,
        .data_io = {
            CAM_PIN_D0, CAM_PIN_D1, CAM_PIN_D2, CAM_PIN_D3,
            CAM_PIN_D4, CAM_PIN_D5, CAM_PIN_D6, CAM_PIN_D7,
        },
        .vsync_io = CAM_PIN_VSYNC,
        .de_io = CAM_PIN_DE,
        .pclk_io = CAM_PIN_PCLK,
        .xclk_io = CAM_PIN_XCLK,
    };
    cfg.pin = &s_pins;
    return cfg;
}

/* Both previews use the same DVP pin map. The stress preview must never
 * enter the legacy path that recreates the shared I2C bus. */
static esp_err_t camera_open_dvp(int width, int height, int xclk, cam_ctlr_color_t color,
                                 esp_cam_ctlr_handle_t *out)
{
    esp_cam_ctlr_dvp_config_t cfg = esps31_32_dvp_config(width, height, xclk, false);
    cfg.input_data_color_type = color;
    cfg.output_data_color_type = color;
    esp_err_t err = esp_cam_new_dvp_ctlr(&cfg, out);
    if (err != ESP_OK) return err;
    /* Use the board's softer XCLK edge after each controller creation. */
    err = gpio_set_drive_capability(CAM_PIN_XCLK, GPIO_DRIVE_CAP_0);
    if (err != ESP_OK) {
        esp_cam_ctlr_del(*out);
        *out = NULL;
    }
    return err;
}

static bool IRAM_ATTR next_buffer(esp_cam_ctlr_handle_t ctlr, esp_cam_ctlr_trans_t *tx, void *ctx)
{
    /* DVP queues another buffer before reporting completion. Never let DMA
     * reclaim the first good frame while the capture task wakes up. */
    uint8_t *next = s_issued == s_dma ? s_dma + s_frame_bytes : s_dma;
    if (next != atomic_load(&s_complete)) s_issued = next;
    tx->buffer = s_issued;
    tx->buflen = s_frame_bytes;
    return false;
}

static bool IRAM_ATTR frame_done(esp_cam_ctlr_handle_t ctlr, esp_cam_ctlr_trans_t *tx, void *ctx)
{
    if (tx->received_size != s_frame_bytes || atomic_load(&s_complete)) return false;
    atomic_store(&s_complete, tx->buffer);
    BaseType_t wake = pdFALSE;
    xSemaphoreGiveFromISR(s_done, &wake);
    return wake == pdTRUE;
}

/* GC2145 uses 8-bit address/data SCCB operations. The camera task
 * owns the original transport, including allocation and deletion. */
static esp_err_t cam_write(esp_sccb_io_t *self, const uint8_t *src, size_t len, int timeout)
{
    touch_bus_window_defer_control();
    return s_sccb->transmit_reg_a8v8(s_sccb, src, len, timeout);
}

static esp_err_t cam_read(esp_sccb_io_t *self, const uint8_t *src, size_t len,
                           uint8_t *dst, size_t count, int timeout)
{
    touch_bus_window_defer_control();
    return s_sccb->transmit_receive_reg_a8v8(s_sccb, src, len, dst, count, timeout);
}

/* esp_sccb_transmit_receive_reg_a8v8 also uses the two split
 * operations for STOP-separated register reads in this IDF component. */
static esp_err_t cam_address(esp_sccb_io_t *self, const uint8_t *src, size_t len, int timeout)
{
    touch_bus_window_defer_control();
    return s_sccb->transmit_v16(s_sccb, src, len, timeout);
}

static esp_err_t cam_receive(esp_sccb_io_t *self, uint8_t *dst, size_t len, int timeout)
{
    touch_bus_window_defer_control();
    return s_sccb->receive_v16(s_sccb, dst, len, timeout);
}

static esp_sccb_io_t s_timed_sccb = {
    .transmit_v16 = cam_address, .receive_v16 = cam_receive,
    .transmit_reg_a8v8 = cam_write, .transmit_receive_reg_a8v8 = cam_read,
};

/* The driver retains cur_format, including the register table. Keep
 * both live until release_camera() has deleted the sensor. */
static esp_cam_sensor_format_t s_format;
static gc2145_reginfo_t *s_regs;

static esp_err_t set_quiet_format(const esp_cam_sensor_format_t *selected)
{
    if (!selected->regs || selected->regs_size <= 0) return ESP_ERR_INVALID_ARG;
    s_regs = heap_caps_calloc(selected->regs_size, sizeof(*s_regs), MALLOC_CAP_8BIT);
    if (!s_regs) return ESP_ERR_NO_MEM;
    memcpy(s_regs, selected->regs, selected->regs_size * sizeof(*s_regs));
    s_format = *selected;
    s_format.regs = s_regs;
    /* GC2145 CSP v1.0 pp. 23-24. Keep F2 (DVP pad enable) off
     * throughout setup, including both early stream-on writes. Use
     * minimum driver current on page 0 only. Page 2 also has a 0x24. */
    unsigned bank = 0;
    bool drive_set = false;
    uint8_t expected_sync = 0;
    for (int i = 0; i < s_format.regs_size; ++i) {
        gc2145_reginfo_t *r = &s_regs[i];
        if (r->reg == 0xfe) bank = r->val & 7;
        if (r->reg == 0xf2) r->val = 0;
        /* GC2145 CSP v1.0 pp. 27-28: gate PCLK in horizontal blanking and
         * keep VSYNC active high for the S31 DVP driver's inverted input. */
        if (bank == 0 && r->reg == 0x86) {
            r->val |= 0x09;
            expected_sync = r->val;
        }
        if (bank == 0 && r->reg == 0x24) {
            r->val = 0;
            drive_set = true;
        }
    }
    if (!drive_set || !expected_sync) return ESP_ERR_NOT_SUPPORTED;
    esp_err_t err = esp_cam_sensor_set_format(s_sensor, &s_format);
    if (err != ESP_OK) return err;
    esp_cam_sensor_reg_val_t page = {.regaddr = 0xfe, .value = 0};
    esp_cam_sensor_reg_val_t drive = {.regaddr = 0x24};
    esp_cam_sensor_reg_val_t sync = {.regaddr = 0x86};
    esp_cam_sensor_reg_val_t output = {.regaddr = 0xf2};
    err = esp_cam_sensor_ioctl(s_sensor, ESP_CAM_SENSOR_IOC_S_REG, &page);
    if (err == ESP_OK) err = esp_cam_sensor_ioctl(s_sensor, ESP_CAM_SENSOR_IOC_G_REG, &drive);
    if (err == ESP_OK) err = esp_cam_sensor_ioctl(s_sensor, ESP_CAM_SENSOR_IOC_G_REG, &sync);
    if (err == ESP_OK) err = esp_cam_sensor_ioctl(s_sensor, ESP_CAM_SENSOR_IOC_G_REG, &output);
    if (err != ESP_OK) return err;
    printf("CAM GC2145 P0:24 drive=0x%02X pre_stream=0x%02X sync=0x%02X\n",
           (unsigned)drive.value, (unsigned)output.value, (unsigned)sync.value);
    return !drive.value && !output.value && sync.value == expected_sync ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

static esp_err_t camera_open(i2c_master_bus_handle_t bus, int width, int height, int table_xclk,
                             esp_cam_sensor_output_format_t sensor_color, cam_ctlr_color_t dvp_color)
{
    if (!bus || s_dma) return ESP_ERR_INVALID_STATE;
    s_done = xSemaphoreCreateBinaryStatic(&s_done_storage);
    s_frame_bytes = (size_t)width * height * 2;
    s_check_frame_end = sensor_color == ESP_CAM_SENSOR_PIXFORMAT_RGB565_BE;
    s_dma = heap_caps_aligned_alloc(DMA_ALIGNMENT, 2 * s_frame_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_dma) return ESP_ERR_NO_MEM;
    /* The UXGA table is labelled 20 MHz. On this board its frames are complete at 10 MHz. */
    esp_err_t err = camera_open_dvp(width, height, DVP_XCLK, dvp_color, &s_dvp);
    if (err != ESP_OK) return err;
    vTaskDelay(pdMS_TO_TICKS(20));
    sccb_i2c_config_t cfg = {
        .device_address = GC2145_SCCB_ADDR, .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .scl_speed_hz = 100000,
    };
    err = sccb_new_i2c_io(bus, &cfg, &s_sccb);
    if (err != ESP_OK) return err;
    if (!s_sccb->transmit_reg_a8v8 || !s_sccb->transmit_receive_reg_a8v8 ||
        !s_sccb->transmit_v16 || !s_sccb->receive_v16) return ESP_ERR_NOT_SUPPORTED;
    esp_cam_sensor_config_t sensor = {
        .sccb_handle = &s_timed_sccb, .sensor_port = ESP_CAM_SENSOR_DVP, .xclk_freq_hz = DVP_XCLK,
        .xclk_pin = GPIO_NUM_NC, .reset_pin = GPIO_NUM_NC, .pwdn_pin = GPIO_NUM_NC,
    };
    s_sensor = gc2145_detect(&sensor);
    if (!s_sensor) return ESP_ERR_NOT_FOUND;
    esp_cam_sensor_format_array_t formats = {0};
    err = esp_cam_sensor_query_format(s_sensor, &formats);
    if (err != ESP_OK) return err;
    const esp_cam_sensor_format_t *selected = NULL;
    for (unsigned i = 0; i < formats.count; ++i) {
        const esp_cam_sensor_format_t *f = &formats.format_array[i];
        if (f->format == sensor_color && f->xclk == table_xclk && f->width == width && f->height == height) {
            selected = f;
            break;
        }
    }
    if (!selected) {
        printf("CAM GC2145 %dx%d DVP format table is unavailable (nominal XCLK=%d Hz)\n",
               width, height, table_xclk);
        return ESP_ERR_NOT_SUPPORTED;
    }
    err = set_quiet_format(selected);
    if (err != ESP_OK) return err;
    const esp_cam_ctlr_evt_cbs_t cbs = {.on_get_new_trans = next_buffer, .on_trans_finished = frame_done};
    err = esp_cam_ctlr_register_event_callbacks(s_dvp, &cbs, NULL);
    if (err != ESP_OK) return err;
    int on = 1;
    err = esp_cam_sensor_ioctl(s_sensor, ESP_CAM_SENSOR_IOC_S_STREAM, &on);
    if (err == ESP_OK) {
        printf("CAM GC2145 %s, board XCLK=%d Hz, %zu bytes/frame\n", selected->name, DVP_XCLK, s_frame_bytes);
    }
    return err;
}

esp_err_t esps31_32_camera_open(i2c_master_bus_handle_t bus)
{
    return camera_open(bus, QVGA_WIDTH, QVGA_HEIGHT, DVP_XCLK,
                       ESP_CAM_SENSOR_PIXFORMAT_YUV422_YUYV, CAM_CTLR_COLOR_YUV422_YUYV);
}

esp_err_t esps31_32_camera_open_uxga(i2c_master_bus_handle_t bus)
{
    return camera_open(bus, ESPS31_32_CAMERA_UXGA_WIDTH, ESPS31_32_CAMERA_UXGA_HEIGHT, UXGA_TABLE_XCLK,
                       ESP_CAM_SENSOR_PIXFORMAT_RGB565_BE, CAM_CTLR_COLOR_RGB565);
}

static inline int clip(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
static inline uint16_t rgb(int y, int r, int g, int b)
{
    return ((clip(y + r) >> 3) << 11) | ((clip(y + g) >> 2) << 5) | (clip(y + b) >> 3);
}

void esps31_32_camera_convert(const uint8_t *src, uint16_t *dst)
{
    /* 3:2 nearest neighbour expansion. One chroma pair per 3 output pixels. */
    for (int y = 0; y < QVGA_HEIGHT; ++y) {
        uint16_t *row = dst;
        for (int x = 0; x < QVGA_WIDTH; x += 2, src += 4) {
            int u = src[1] - 128, v = src[3] - 128;
            int r = (359 * v + 128) >> 8, g = (-88 * u - 183 * v + 128) >> 8;
            int b = (454 * u + 128) >> 8;
            uint16_t a = rgb(src[0], r, g, b);
            *dst++ = a;
            *dst++ = a;
            *dst++ = rgb(src[2], r, g, b);
        }
        if (!(y & 1)) {
            memcpy(dst, row, ESPS31_32_PREVIEW_WIDTH * sizeof(*dst));
            dst += ESPS31_32_PREVIEW_WIDTH;
        }
    }
}

void esps31_32_camera_render_fullscreen(const uint8_t *frame, uint16_t *back)
{
    /* Keep the original orientation and proportions. The camera image is
     * wider than the portrait LCD, so use its full height and crop both sides. */
    enum {
        CROP_WIDTH = ESPS31_32_CAMERA_UXGA_HEIGHT * LCD_H_RES / LCD_V_RES,
        CROP_LEFT = (ESPS31_32_CAMERA_UXGA_WIDTH - CROP_WIDTH) / 2,
    };
    _Static_assert(CROP_WIDTH <= ESPS31_32_CAMERA_UXGA_WIDTH, "preview crop fits the camera frame");

    uint16_t column_offsets[LCD_H_RES];
    for (unsigned x = 0; x < LCD_H_RES; ++x) {
        unsigned source_x = (2 * x + 1) * CROP_WIDTH / (2 * LCD_H_RES);
        column_offsets[x] = 2 * (CROP_LEFT + source_x);
    }
    for (unsigned y = 0; y < LCD_V_RES; ++y) {
        unsigned source_y = (2 * y + 1) * ESPS31_32_CAMERA_UXGA_HEIGHT / (2 * LCD_V_RES);
        const uint8_t *row = frame + 2 * source_y * ESPS31_32_CAMERA_UXGA_WIDTH;
        for (unsigned x = 0; x < LCD_H_RES; ++x) {
            const uint8_t *pixel = row + column_offsets[x];
            *back++ = ((uint16_t)pixel[0] << 8) | pixel[1];
        }
    }
}

esp_err_t esps31_32_camera_capture(const uint8_t **frame)
{
    if (s_check_frame_end) {
        /* The IDF DVP driver reports the configured size for RGB565 even
         * when DMA stops early. Mark the end of both buffers before capture. */
        for (unsigned i = 0; i < 2; ++i) {
            uint8_t *end = s_dma + (i + 1) * s_frame_bytes;
            memcpy(end - sizeof(s_frame_end_marker), s_frame_end_marker, sizeof(s_frame_end_marker));
            esp_err_t flush = esp_cache_msync(end - DMA_ALIGNMENT, DMA_ALIGNMENT, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
            if (flush != ESP_OK) return flush;
        }
    }
    s_issued = NULL;
    atomic_store(&s_complete, NULL);
    (void)xSemaphoreTake(s_done, 0);
    esp_err_t err = esp_cam_ctlr_enable(s_dvp);
    if (err != ESP_OK) return err;
    err = esp_cam_ctlr_start(s_dvp);
    if (err == ESP_OK) {
        bool ready = xSemaphoreTake(s_done, pdMS_TO_TICKS(500)) == pdTRUE;
        err = esp_cam_ctlr_stop(s_dvp);
        if (err != ESP_OK) return err;
        if (!ready) err = ESP_ERR_TIMEOUT;
    }
    esp_err_t disabled = esp_cam_ctlr_disable(s_dvp);
    if (disabled != ESP_OK) return disabled;
    if (err != ESP_OK) return err;
    const uint8_t *captured = atomic_load(&s_complete);
    err = esp_cache_msync((void *)captured, s_frame_bytes, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    if (err != ESP_OK) return err;
    if (s_check_frame_end) {
        uint32_t end[sizeof(s_frame_end_marker) / sizeof(s_frame_end_marker[0])];
        memcpy(end, captured + s_frame_bytes - sizeof(end), sizeof(end));
        for (unsigned i = 0; i < sizeof(end) / sizeof(end[0]); ++i) {
            if (end[i] == s_frame_end_marker[i]) return ESP_ERR_INVALID_SIZE;
        }
    }
    *frame = captured;
    return ESP_OK;
}

esp_err_t esps31_32_camera_close(void)
{
    /* The caller has already stopped acquisition. Tear down XCLK and the
     * camera's SCCB device only, never the shared master or LCD reset. */
    if (s_sensor) {
        int off = 0;
        esp_err_t stop = esp_cam_sensor_ioctl(s_sensor, ESP_CAM_SENSOR_IOC_S_STREAM, &off);
        if (stop != ESP_OK) printf("CAM stream-off rc=%s, stopping XCLK\n", esp_err_to_name(stop));
        esp_cam_sensor_del_dev(s_sensor);
        s_sensor = NULL;
    }
    heap_caps_free(s_regs);
    s_regs = NULL;
    s_format = (esp_cam_sensor_format_t){0};
    if (s_sccb) {
        esp_sccb_del_i2c_io(s_sccb);
        s_sccb = NULL;
    }
    if (s_dvp) {
        esp_err_t err = esp_cam_ctlr_del(s_dvp);
        if (err != ESP_OK) return err;
        s_dvp = NULL;
    }
    heap_caps_free(s_dma);
    s_dma = NULL;
    s_frame_bytes = 0;
    s_check_frame_end = false;
    return ESP_OK;
}

