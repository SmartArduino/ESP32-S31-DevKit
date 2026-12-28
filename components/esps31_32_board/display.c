#include "esps31_32_board.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "esp_rom_gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "hal/lcd_periph.h"
#include "sdkconfig.h"
#include "touch_bus_window.h"
#include <stdio.h>

static const char *TAG = "display";
static esp_lcd_panel_handle_t s_panel;
static StaticSemaphore_t s_handoff_storage;
static SemaphoreHandle_t s_handoff;
static uint16_t *s_buffers[2];
static uint16_t *s_front;
static bool s_backlight_on;
static unsigned s_startup_retries_left;

static const esp_lcd_rgb_panel_config_t s_rgb_config = {
    .clk_src = LCD_CLK_SRC_PLL160M,
    .data_width = 16,
    .in_color_format = LCD_COLOR_FMT_RGB565,
    .out_color_format = LCD_COLOR_FMT_RGB565,
    .num_fbs = 2,
    .dma_burst_size = 64,
    .hsync_gpio_num = LCD_PIN_HSYNC,
    .vsync_gpio_num = LCD_PIN_VSYNC,
    .de_gpio_num = LCD_PIN_DE,
    .pclk_gpio_num = LCD_PIN_PCLK,
    .disp_gpio_num = -1,
    .data_gpio_nums = {
        LCD_PIN_DATA0, LCD_PIN_DATA1, LCD_PIN_DATA2, LCD_PIN_DATA3,
        LCD_PIN_DATA4, LCD_PIN_DATA5, LCD_PIN_DATA6, LCD_PIN_DATA7,
        LCD_PIN_DATA8, LCD_PIN_DATA9, LCD_PIN_DATA10, LCD_PIN_DATA11,
        LCD_PIN_DATA12, LCD_PIN_DATA13, LCD_PIN_DATA14, LCD_PIN_DATA15,
    },
    .timings = {
        .pclk_hz = 28800000,
        .h_res = LCD_H_RES,
        .v_res = LCD_V_RES,
        .hsync_pulse_width = 5, .hsync_back_porch = 40, .hsync_front_porch = 40,
        .vsync_pulse_width = 5, .vsync_back_porch = 6, .vsync_front_porch = 159,
        .flags.pclk_active_neg = true,
    },
    .flags.fb_in_psram = true,
};

static bool IRAM_ATTR on_vsync(esp_lcd_panel_handle_t panel,
                              const esp_lcd_rgb_panel_event_data_t *event, void *context)
{
    touch_bus_window_on_vsync();
    return false;
}

static bool IRAM_ATTR on_handoff(esp_lcd_panel_handle_t panel,
                                const esp_lcd_rgb_panel_event_data_t *event, void *context)
{
    BaseType_t wake = pdFALSE;
    xSemaphoreGiveFromISR(s_handoff, &wake);
    return wake == pdTRUE;
}

esp_err_t esps31_32_display_backlight_init(void)
{
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 20000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    const ledc_channel_config_t channel = {
        .gpio_num = LCD_PIN_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "backlight timer");
    return ledc_channel_config(&channel);
}

esp_err_t esps31_32_display_backlight_enable(void)
{
    ESP_RETURN_ON_ERROR(ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 1023), TAG, "set backlight duty");
    ESP_RETURN_ON_ERROR(ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0), TAG, "enable backlight");
    puts("first RGB565 frame handed off, backlight on");
    return ESP_OK;
}

void esps31_32_display_set_color_route(esps31_32_rgb565_route_t route)
{
    /* Outputs are ordered as nominal B[4:0], G[5:0], R[4:0]. */
    static const uint8_t red_blue[] = {11, 12, 13, 14, 15, 5, 6, 7, 8, 9, 10, 0, 1, 2, 3, 4};
    /* Three-channel diagnosis uses the top five green bits and repeats red's MSB. */
    static const uint8_t cycle[] = {6, 7, 8, 9, 10, 15, 11, 12, 13, 14, 15, 0, 1, 2, 3, 4};
    const uint8_t *source = NULL;
    const char *name = "native565";
    switch (route) {
    case ESPS31_32_RGB565_SWAP_RB:
        source = red_blue;
        name = "red/blue exchange";
        break;
    case ESPS31_32_RGB565_CYCLE:
        source = cycle;
        name = "diagnostic remap (R->G, G->B, B->R)";
        break;
    case ESPS31_32_RGB565_NATIVE:
        break;
    }
    for (unsigned i = 0; i < s_rgb_config.data_width; ++i) {
        unsigned bit = source ? source[i] : i;
        esp_rom_gpio_connect_out_signal(s_rgb_config.data_gpio_nums[i],
                                       soc_lcd_rgb_signals[0].data_sigs[bit], false, false);
    }
    printf("LCD RGB565 route=%s\n", name);
}

esp_err_t esps31_32_display_configure_outputs(void)
{
    ESP_RETURN_ON_ERROR(gpio_set_drive_capability(LCD_PIN_PCLK, GPIO_DRIVE_CAP_0), TAG, "PCLK drive");
    for (unsigned i = 0; i < s_rgb_config.data_width; ++i) {
        ESP_RETURN_ON_ERROR(gpio_set_drive_capability(s_rgb_config.data_gpio_nums[i], GPIO_DRIVE_CAP_2),
                            TAG, "RGB data drive");
    }

#if CONFIG_ESPS31_32_RGB565_SWAP_RB
    esps31_32_display_set_color_route(ESPS31_32_RGB565_SWAP_RB);
#elif CONFIG_ESPS31_32_RGB565_CYCLE
    esps31_32_display_set_color_route(ESPS31_32_RGB565_CYCLE);
#else
    esps31_32_display_set_color_route(ESPS31_32_RGB565_NATIVE);
#endif
    return ESP_OK;
}

static esp_err_t start_rgb(uint16_t **front, uint16_t **back)
{
    esp_err_t ret;
    ESP_RETURN_ON_ERROR(esp_lcd_new_rgb_panel(&s_rgb_config, &s_panel), TAG, "allocate RGB panel");
    ESP_GOTO_ON_ERROR(esp_lcd_panel_reset(s_panel), fail, TAG, "reset RGB peripheral");
    const esp_lcd_rgb_panel_event_callbacks_t callbacks = {
        .on_vsync = on_vsync,
        .on_frame_buf_complete = on_handoff,
    };
    ESP_GOTO_ON_ERROR(esp_lcd_rgb_panel_register_event_callbacks(s_panel, &callbacks, NULL), fail, TAG, "RGB callbacks");
    ESP_GOTO_ON_ERROR(esps31_32_display_configure_outputs(), fail, TAG, "RGB GPIOs");

    ESP_GOTO_ON_ERROR(esp_lcd_rgb_panel_get_frame_buffer(s_panel, 2, (void **)&s_buffers[0],
                      (void **)&s_buffers[1]), fail, TAG, "RGB frame buffers");
    /* The driver allocates and synchronizes zero-initialized frame buffers. */
    ESP_GOTO_ON_ERROR(esp_lcd_panel_init(s_panel), fail, TAG, "start RGB scanout");
    s_front = *front = s_buffers[0];
    *back = s_buffers[1];
    return ESP_OK;

fail:
    esp_lcd_panel_del(s_panel);
    s_panel = NULL;
    s_buffers[0] = s_buffers[1] = NULL;
    return ret;
}

esp_err_t esps31_32_display_start(uint16_t **front, uint16_t **back)
{
    ESP_RETURN_ON_FALSE(front && back && front != back, ESP_ERR_INVALID_ARG, TAG, "frame buffers");
    ESP_RETURN_ON_FALSE(!s_panel, ESP_ERR_INVALID_STATE, TAG, "RGB panel already started");
    ESP_RETURN_ON_ERROR(esps31_32_display_backlight_init(), TAG, "backlight PWM");
    s_startup_retries_left = ESPS31_32_LCD_STARTUP_RETRIES;
    ESP_RETURN_ON_ERROR(esps31_32_st7102_start(false, &s_startup_retries_left), TAG, "start ST7102");

    const esp_lcd_rgb_timing_t *timing = &s_rgb_config.timings;
    const uint32_t clocks_per_line = timing->h_res + timing->hsync_pulse_width +
                                     timing->hsync_back_porch + timing->hsync_front_porch;
    const uint32_t lines_per_frame = timing->v_res + timing->vsync_pulse_width +
                                      timing->vsync_back_porch + timing->vsync_front_porch;
    ESP_RETURN_ON_ERROR(touch_bus_window_init(timing->pclk_hz, clocks_per_line, lines_per_frame,
                        timing->vsync_front_porch), TAG, "vertical blanking timer");
    s_handoff = xSemaphoreCreateBinaryStatic(&s_handoff_storage);
    return start_rgb(front, back);
}

bool esps31_32_display_can_retry_startup(void)
{
    return s_panel && !s_backlight_on && s_startup_retries_left > 0;
}

esp_err_t esps31_32_display_retry_startup(uint16_t **front, uint16_t **back)
{
    ESP_RETURN_ON_FALSE(front && back && front != back, ESP_ERR_INVALID_ARG, TAG, "frame buffers");
    ESP_RETURN_ON_FALSE(esps31_32_display_can_retry_startup(), ESP_ERR_INVALID_STATE, TAG, "RGB boot retry unavailable");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_del(s_panel), TAG, "stop RGB before shared reset");
    s_panel = NULL;
    s_front = *front = *back = NULL;
    s_buffers[0] = s_buffers[1] = NULL;
    (void)xSemaphoreTake(s_handoff, 0);
    ESP_RETURN_ON_ERROR(esps31_32_st7102_start(true, &s_startup_retries_left), TAG, "restart ST7102");
    return start_rgb(front, back);
}

esp_err_t esps31_32_display_present(uint16_t *frame)
{
    ESP_RETURN_ON_FALSE(s_front && frame != s_front && (frame == s_buffers[0] || frame == s_buffers[1]),
                        ESP_ERR_INVALID_ARG, TAG, "invalid RGB back buffer");
    (void)xSemaphoreTake(s_handoff, 0);
    ESP_RETURN_ON_ERROR(esp_lcd_panel_draw_bitmap(s_panel, 0, 0, LCD_H_RES, LCD_V_RES, frame),
                        TAG, "submit RGB frame");
    ESP_RETURN_ON_FALSE(xSemaphoreTake(s_handoff, pdMS_TO_TICKS(200)) == pdTRUE,
                        ESP_ERR_TIMEOUT, TAG, "RGB DMA handoff timeout");
    s_front = frame;
    if (!s_backlight_on) {
        ESP_RETURN_ON_ERROR(esps31_32_display_backlight_enable(), TAG, "first frame backlight");
        s_backlight_on = true;
    }
    return ESP_OK;
}
