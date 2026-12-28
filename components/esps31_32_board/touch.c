/* Sitronix TDDI normal-report protocol, implemented for the board's I2C bus.
 * Protocol references: vendor sitronix_ts_i2c.c, sitronix_ts.c and
 * sitronix_ts_utility.c. No firmware upgrade or shared-display reset is used. */
#include "touch.h"

#include <stddef.h>
#include <stdatomic.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "sdkconfig.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_app_desc.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lcd_board.h"
#include "st7102.h"
#include "touch_i2c_probe.h"
#include "touch_bus_window.h"
#include "stress.h"
#include "freertos/idf_additions.h"

#define TP_ADDRESS       0x55
/* Hardware clock-stretch allowance, bounded by each 3 ms API deadline. */
#define TP_SCL_WAIT_US   1000
/* Leave margin on the TDDI's 1.25 us minimum SCL high and low periods. */
#define TP_BUS_HZ        375000
#define TP_TIMEOUT_MS    3
#define TP_TBUF_US       5
#define TP_REG_STATUS    0x0001
#define TP_REG_VERSION   0x0000
#define TP_REG_CONTROL   0x0002
#define TP_REG_SCAN      0x000A
#define TP_REG_GEOMETRY  0x0005
#define TP_REG_REPORT    0x0010
#define TP_REG_REVISION  0x000C
#define TP_REG_MISC      0x00F0
#define TP_REG_CHIP_ID   0x00F4
#define TP_REPORT_BYTES(n) (5U + 7U * (n))
#define TP_MAX_REPORT    TP_REPORT_BYTES(TOUCH_MAX_POINTS)

static const char *TAG = "touch";
static const char *VENDOR_TAG = "TP_VENDOR";
static i2c_master_dev_handle_t s_device;
static TaskHandle_t s_task;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static touch_snapshot_t s_snapshot;
static touch_init_status_t s_init_status = {.error = ESP_ERR_INVALID_STATE};
static touch_io_stage_t s_io_stage;
static bool s_trace_initialization;
static bool s_diagnostic_only;
static bool s_trace_force;
static uint32_t s_i2c_sequence, s_i2c_ok, s_address_errors, s_receive_errors;
static uint32_t s_vendor_cycle, s_control_writes;
static uint32_t s_window_errors;
#if CONFIG_LCD_TOUCH_I2C_READ_VERIFY
static bool s_read_verify_active;
#endif
#if CONFIG_LCD_TOUCH_I2C_TRACE
static int64_t s_trace_window_us;
static unsigned s_trace_logged, s_trace_suppressed;
#endif

typedef struct {
    int reset, cs, irq, sda, scl;
} touch_lines_t;

static touch_lines_t read_lines(void)
{
    return (touch_lines_t) {
        .reset = gpio_get_level(LCD_PIN_RST), .cs = gpio_get_level(LCD_PIN_SPI_CS),
        .irq = gpio_get_level(LCD_PIN_TP_INT),
        .sda = gpio_get_level(LCD_PIN_SPI_SDA), .scl = gpio_get_level(LCD_PIN_SPI_SCL),
    };
}

#if CONFIG_LCD_TOUCH_SIMPLE_LOG
static void print_register(uint16_t reg, const uint8_t *bytes, size_t count, esp_err_t err)
{
    printf("0x%04X:", reg);
    if (err == ESP_OK) {
        for (size_t i = 0; i < count; ++i) printf(" %02X", bytes[i]);
        putchar('\n');
    } else {
        puts(" ERR");
    }
}
#endif

/* All byte rows identify their transaction and register; UART lines from the
 * display task may interleave without making a dump ambiguous. */
#if CONFIG_LCD_TOUCH_I2C_TRACE
static void vendor_bytes(uint32_t sequence, const char *phase, uint16_t reg,
                         const uint8_t *bytes, size_t count, bool transport_ok)
{
    (void)sequence; (void)phase; (void)reg; (void)bytes; (void)count; (void)transport_ok;
#if CONFIG_LCD_TOUCH_I2C_TRACE_DATA
    for (size_t offset = 0; offset < count; offset += 16) {
        char hex[16 * 3 + 1];
        size_t n = count - offset > 16 ? 16 : count - offset;
        for (size_t i = 0; i < n; ++i)
            snprintf(hex + i * 3, sizeof(hex) - i * 3, "%02X ", bytes[offset + i]);
        hex[n * 3 - 1] = '\0';
        ESP_LOGI(VENDOR_TAG, "BYTES seq=%lu cycle=%lu phase=%s reg=0x%04X offset=%u transport_ok=%d data=[%s]",
                 (unsigned long)sequence, (unsigned long)s_vendor_cycle, phase, reg,
                 (unsigned)offset, transport_ok, hex);
    }
#endif
}
#endif

static void vendor_setup(st7102_startup_t startup)
{
    const esp_app_desc_t *app = esp_app_get_description();
    ESP_LOGI(VENDOR_TAG, "SESSION schema=2 host=ESP32-S31 panel=ST7102 panel_pixels=%ux%u reset_reason=%d",
             LCD_H_RES, LCD_V_RES, (int)esp_reset_reason());
    ESP_LOGI(VENDOR_TAG, "HOST_FW project=%s version=%s built=%s_%s elf_sha256=%02x%02x%02x%02x%02x%02x%02x%02x idf=%s",
             app->project_name, app->version, app->date, app->time,
             app->app_elf_sha256[0], app->app_elf_sha256[1], app->app_elf_sha256[2], app->app_elf_sha256[3],
             app->app_elf_sha256[4], app->app_elf_sha256[5], app->app_elf_sha256[6], app->app_elf_sha256[7], app->idf_ver);
    ESP_LOGI(VENDOR_TAG, "PINS SDA=GPIO%d SCL=GPIO%d INT=GPIO%d RESET=GPIO%d LCD_CS=GPIO%d reset_shared_with_lcd=1",
             LCD_PIN_SPI_SDA, LCD_PIN_SPI_SCL, LCD_PIN_TP_INT, LCD_PIN_RST, LCD_PIN_SPI_CS);
    ESP_LOGI(VENDOR_TAG, "BUS addr7=0x55 addr8_write=0xAA addr8_read=0xAB scl_hz=%u register_bits=16 register_order=MSB_FIRST",
             TP_BUS_HZ);
    ESP_LOGI(VENDOR_TAG, "SCHEDULING source=RGB_VSYNC window=VERTICAL_FRONT_PORCH hardware_i2c=1 software_i2c=0");
    ESP_LOGI(VENDOR_TAG, "READ_FORMAT START,AA,REG_H,REG_L,STOP;delay_us=%u;START,AB,DATA...,NACK,STOP repeated_start=0 timeout_ms_per_phase=%u scl_wait_us=%u ack_check=ON",
             TP_TBUF_US, TP_TIMEOUT_MS, TP_SCL_WAIT_US);
#if CONFIG_LCD_TOUCH_STANDALONE
    ESP_LOGI(VENDOR_TAG, "BUS_OWNER standalone=1 camera_audio_startup=0 internal_pullups=ON glitch_filter_cycles=%d",
             CONFIG_LCD_TOUCH_GLITCH_FILTER);
#else
    ESP_LOGI(VENDOR_TAG, "BUS_OWNER standalone=0 shared_camera_bus=1 pullups_and_filter=SEE_BUS_OWNER_CONFIG");
#endif
    ESP_LOGI(VENDOR_TAG, "RESET_TIMING released_us=%" PRId64 " lcd_spi_released_us=%" PRId64 " touch_reset_pulses=0",
             startup.reset_released_us, startup.bus_released_us);
    ESP_LOGI(VENDOR_TAG, "REGISTER_MAP FW_VERSION=0000 STATUS=0001 CONTROL=0002 GEOMETRY=0005..0008 MAX_CONTACTS=0009 SENSING_COUNTER=000A..000B FW_REVISION=000C..000F MISC=00F0 CHIP_ID=00F4 REPORT=0010");
    ESP_LOGI(VENDOR_TAG, "NOTES supply_voltage=NOT_MEASURED gpio=LOGIC_SNAPSHOTS_ONLY operator_touch_actions=NOT_RECORDED rx_transport_ok_does_not_validate_payload=1");
    ESP_LOGI(VENDOR_TAG, "NOTES ESP_ERR_INVALID_RESPONSE=SDK_NACK_OR_INVALID_RESPONSE nack_byte=UNKNOWN_FROM_API failed_rx=INVALID_PARTIAL prefill=A5 no_extra_retries_for_logging=1 counters=READS_EXCLUDING_PROBE_AND_WRITES");
    ESP_LOGI(VENDOR_TAG, "NOTES identity_changed_mask=BIT0_FW_BIT1_GEOMETRY_BIT2_MAX_CONTACTS_BIT3_REVISION identity_baseline=FIRST_RX_NOT_VERIFIED cycle_rc=STATUS_AND_SCAN_ONLY scan_decrease=WRAP_RESET_OR_BAD_READ_UNDETERMINED");
}

static void trace_read(uint32_t sequence, uint16_t reg, const uint8_t *address,
                       const uint8_t *bytes, size_t count, esp_err_t address_err,
                       esp_err_t receive_err, uint32_t address_us, uint32_t receive_us,
                       uint32_t total_us, int64_t started_us, touch_lines_t before, touch_lines_t after)
{
#if CONFIG_LCD_STRESS_TEST
    if (!s_trace_initialization) return; /* No UART traffic in the sampling loop. */
#endif
    (void)sequence; (void)reg; (void)address; (void)bytes; (void)count;
    (void)address_err; (void)receive_err; (void)address_us; (void)receive_us;
    (void)total_us; (void)started_us; (void)before; (void)after;
#if CONFIG_LCD_TOUCH_I2C_READ_VERIFY
    if (s_read_verify_active) return;
#endif
#if CONFIG_LCD_TOUCH_I2C_TRACE
    const int64_t now = esp_timer_get_time();
    if (now - s_trace_window_us >= 2000000) {
        if (s_trace_suppressed)
            ESP_LOGI(VENDOR_TAG, "TRACE_LIMIT omitted_successful_input_reads=%u window_ms=2000", s_trace_suppressed);
        s_trace_window_us = now;
        s_trace_logged = s_trace_suppressed = 0;
    }
    const bool receive_attempted = address_err == ESP_OK;
    const bool failed = address_err != ESP_OK || receive_err != ESP_OK;
    if (!s_trace_initialization && !s_trace_force && !failed &&
        CONFIG_LCD_TOUCH_I2C_TRACE_LIMIT && s_trace_logged >= CONFIG_LCD_TOUCH_I2C_TRACE_LIMIT) {
        ++s_trace_suppressed;
        return;
    }
    if (!s_trace_initialization && !s_trace_force && !failed) ++s_trace_logged;
#if CONFIG_LCD_TOUCH_SIMPLE_LOG
    print_register(reg, bytes, count, address_err == ESP_OK ? receive_err : address_err);
    return;
#endif
    ESP_LOGI(VENDOR_TAG, "XFER seq=%lu cycle=%lu context=%s t_us=%" PRId64 " op=REG_READ reg=0x%04X requested=%u tx_rc=%s(0x%X) rx_rc=%s rx_code=0x%X rx_attempted=%d tx_us=%lu rx_us=%lu total_us=%lu",
             (unsigned long)sequence, (unsigned long)s_vendor_cycle,
             s_trace_initialization ? "INIT" : (s_trace_force ? "HEALTH" : "INPUT"), started_us,
             reg, (unsigned)count, esp_err_to_name(address_err), (unsigned)address_err,
             receive_attempted ? esp_err_to_name(receive_err) : "NOT_ATTEMPTED",
             receive_attempted ? (unsigned)receive_err : 0U, receive_attempted,
             (unsigned long)address_us, (unsigned long)receive_us, (unsigned long)total_us);
    ESP_LOGI(VENDOR_TAG, "LINES seq=%lu cycle=%lu RESET=%d->%d CS=%d->%d INT=%d->%d SDA=%d->%d SCL=%d->%d",
             (unsigned long)sequence, (unsigned long)s_vendor_cycle,
             before.reset, after.reset, before.cs, after.cs, before.irq, after.irq,
             before.sda, after.sda, before.scl, after.scl);
    vendor_bytes(sequence, "TX_REQUEST", reg, address, 2, address_err == ESP_OK);
    if (receive_attempted) {
        vendor_bytes(sequence, receive_err == ESP_OK ? "RX" : "RX_INVALID_PARTIAL", reg, bytes, count, receive_err == ESP_OK);
    }
#endif
}

static void publish_init_status(bool probed, bool acked, esp_err_t error,
                                uint16_t failed_register)
{
    portENTER_CRITICAL(&s_lock);
    s_init_status.probe_attempted = probed;
    s_init_status.address_acked = acked;
    s_init_status.error = error;
    s_init_status.failed_register = failed_register;
    s_init_status.failed_stage = error == ESP_OK ? TOUCH_IO_NONE : s_io_stage;
    portEXIT_CRITICAL(&s_lock);
}

static uint16_t s_raw_width;
static uint16_t s_raw_height;
static uint8_t s_max_points;
static uint8_t s_chip_id;
static bool s_checksum;
static bool s_identity_trusted;
/* Only initialization, then the single touch task, may use read_register(). */
static const char *s_transfer_stage = "none";
static bool s_wait_status_valid;
static uint8_t s_wait_status;

static const char *device_state_name(uint8_t status)
{
    static const char *const names[] = {"Normal", "Init", "Error", "SmartWakeup", "Idle", "PowerDown", "PreSmartWakeup", "Proximity", "TRGTProximity"};
    return (status & 0x0F) < sizeof(names) / sizeof(names[0]) ? names[status & 0x0F] : "Reserved";
}

static const char *io_stage_name(touch_io_stage_t stage)
{
    switch (stage) {
    case TOUCH_IO_ADDRESS: return "TX_PHASE";
    case TOUCH_IO_RECEIVE: return "RX_PHASE";
    case TOUCH_IO_COMPLETE: return "VERIFY_DATA";
    default: return "NONE";
    }
}

static void vendor_init_result(void)
{
    touch_init_status_t status;
    touch_get_init_status(&status);
    ESP_LOGI(VENDOR_TAG, "INIT_RESULT rc=%s(0x%X) probe_attempted=%d probe_ack=%d identity_trusted=%d stop_reg=0x%04X stop_phase=%s first_transfer_error_present=%d first_rc=%s first_reg=0x%04X first_phase=%s first_duration_us=%lu control_writes=%lu",
             esp_err_to_name(status.error), (unsigned)status.error,
             status.probe_attempted, status.address_acked, status.identity_trusted,
             status.failed_register, io_stage_name(status.failed_stage),
             status.first_transfer_error != ESP_OK, esp_err_to_name(status.first_transfer_error),
             status.first_failed_register, io_stage_name(status.first_failed_stage),
             (unsigned long)status.first_failure_us, (unsigned long)s_control_writes);
}

/* Protocol A p15/p16: only exact no-error sleep states may be considered.
 * Control bit0 is RESET, bit1 PowerDown, bit5 ProximityEnable. Reserved=0. */
static bool can_clear_powerdown(uint8_t status, uint8_t control)
{
    return (status == 0x03 || status == 0x05 || status == 0x06) &&
           (control & 0x02) && (control & (uint8_t)~0x22U) == 0;
}

typedef enum {
    STATUS_TRANSFER_FAILED,
    STATUS_NORMAL,
    STATUS_INIT,
    STATUS_OTHER,
} status_kind_t;

static status_kind_t classify_status(esp_err_t transfer_err, uint8_t status)
{
    if (transfer_err != ESP_OK) return STATUS_TRANSFER_FAILED;
    if (status == 0) return STATUS_NORMAL;
    return status == 1 ? STATUS_INIT : STATUS_OTHER;
}

static bool can_retry_transfer(esp_err_t err, unsigned attempt)
{
    return attempt >= 1 && attempt < 3 &&
           (err == ESP_ERR_TIMEOUT || err == ESP_ERR_INVALID_RESPONSE || err == ESP_FAIL);
}

/* Protocol A 6.8 / vendor get_misc_info(): only bit4 describes checksum
 * support. Reserved read-only bits have no specified value; FF is not itself
 * an identity failure. Every actual report still needs its checksum to pass. */
static bool supports_coordinate_checksum(uint8_t misc)
{
    return (misc & 0x10U) != 0;
}

static uint8_t packet_checksum(uint8_t checksum, const uint8_t *bytes, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        checksum = (uint8_t)(checksum + bytes[i]);
        checksum = (uint8_t)((checksum << 1) | (checksum >> 7));
    }
    return checksum;
}

/* Pure decoder, also exercised by the startup self-test below. */
static esp_err_t decode_report(const uint8_t *packet, size_t length,
                               uint8_t max_points, uint16_t raw_width,
                               uint16_t raw_height, bool checksum_enabled,
                               touch_snapshot_t *result)
{
    if (!packet || !result || !max_points || max_points > TOUCH_MAX_POINTS ||
        raw_width < 2 || raw_height < 2 || length != TP_REPORT_BYTES(max_points)) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(result, 0, sizeof(*result));
    /* The controller asks for a chip reset. Do NOT reset the shared LCD here. */
    if (packet[0] & 0x80) {
        return ESP_ERR_INVALID_STATE;
    }
    /* A proximity-raw event has an additional, unsupported checksum extent. */
    if (packet[0] & 0x04) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (checksum_enabled) {
        uint8_t checksum = packet_checksum(0x5A, packet, 4);
        if (packet[0] & 0x08) {
            checksum = packet_checksum(checksum, packet + 4, 7U * max_points);
        }
        if (checksum != packet[length - 1]) {
            return ESP_ERR_INVALID_CRC;
        }
    }

    if (!(packet[0] & 0x08)) {
        return ESP_OK; /* Non-coordinate event, NOT a contact-state update. */
    }
    result->valid = true;
    for (uint8_t id = 0; id < max_points; ++id) {
        const uint8_t *point = packet + 4 + 7U * id;
        if (!(point[0] & 0x80)) {
            continue;
        }
        uint16_t raw_x = ((uint16_t)(point[0] & 0x3F) << 8) | point[1];
        uint16_t raw_y = ((uint16_t)(point[2] & 0x3F) << 8) | point[3];
        if (raw_x >= raw_width || raw_y >= raw_height) {
            result->valid = false;
            result->count = 0;
            return ESP_ERR_INVALID_RESPONSE;
        }
        uint32_t x = raw_x;
        uint32_t y = raw_y;
        uint32_t width = raw_width;
        uint32_t height = raw_height;
#if CONFIG_LCD_TOUCH_SWAP_XY
        x = raw_y;
        y = raw_x;
        width = raw_height;
        height = raw_width;
#endif
        x = x * (LCD_H_RES - 1U) / (width - 1U);
        y = y * (LCD_V_RES - 1U) / (height - 1U);
#if CONFIG_LCD_TOUCH_MIRROR_X
        x = LCD_H_RES - 1U - x;
#endif
#if CONFIG_LCD_TOUCH_MIRROR_Y
        y = LCD_V_RES - 1U - y;
#endif
        result->points[result->count++] = (touch_point_t) {
            .id = id, .x = x, .y = y, .raw_x = raw_x, .raw_y = raw_y,
        };
    }
    return ESP_OK;
}

static void test_point(uint8_t *point, uint16_t x, uint16_t y)
{
    point[0] = 0x80 | ((x >> 8) & 0x3F);
    point[1] = x;
    point[2] = (y >> 8) & 0x3F;
    point[3] = y;
}

static bool report_pending(int irq_level)
{
    /* A notification is only a wakeup hint; an old edge cannot create data. */
    return irq_level == 0;
}

static bool snapshot_is_fresh(const touch_snapshot_t *sample, int64_t now)
{
    return sample->ready && sample->valid && now >= sample->sampled_us &&
           now - sample->sampled_us <= 200000;
}

/* No new input sequence or timestamp on errors or non-coordinate events. */
static bool apply_report(touch_snapshot_t *current, const touch_snapshot_t *sample,
                          esp_err_t err, int64_t sampled_us)
{
    if (err != ESP_OK) {
        ++current->errors;
        current->valid = false;
        current->count = 0;
        current->last_error = err;
        current->transfer_error = false; /* caller sets this for actual bus failures */
        return false;
    }
    if (!sample->valid) {
        return false;
    }
    uint32_t sequence = current->sample_seq + 1;
    uint32_t errors = current->errors;
    *current = *sample;
    current->ready = true;
    current->sample_seq = sequence;
    current->errors = errors;
    current->sampled_us = sampled_us;
    return true;
}

static bool decoder_self_test(void)
{
    /* A failed read must never turn a stale zero into Normal. Valid Init/Error
     * states are not transport errors and cannot enter transport retries. */
    if (classify_status(ESP_ERR_INVALID_RESPONSE, 0) != STATUS_TRANSFER_FAILED ||
        classify_status(ESP_ERR_TIMEOUT, 1) != STATUS_TRANSFER_FAILED ||
        classify_status(ESP_OK, 0) != STATUS_NORMAL ||
        classify_status(ESP_OK, 1) != STATUS_INIT ||
        classify_status(ESP_OK, 0x10) != STATUS_OTHER ||
        classify_status(ESP_OK, 0xFF) != STATUS_OTHER ||
        !can_retry_transfer(ESP_ERR_INVALID_RESPONSE, 1) ||
        !can_retry_transfer(ESP_ERR_TIMEOUT, 2) ||
        can_retry_transfer(ESP_ERR_TIMEOUT, 3) ||
        can_retry_transfer(ESP_ERR_INVALID_STATE, 1) ||
        can_retry_transfer(ESP_OK, 1) ||
        !supports_coordinate_checksum(0x10) || !supports_coordinate_checksum(0xB0) ||
        !supports_coordinate_checksum(0xFF) || supports_coordinate_checksum(0x00) ||
        supports_coordinate_checksum(0x80) || supports_coordinate_checksum(0x20) ||
        !can_clear_powerdown(0x03, 0x02) || !can_clear_powerdown(0x05, 0x22) ||
        can_clear_powerdown(0x13, 0x02) || can_clear_powerdown(0x01, 0x02) ||
        can_clear_powerdown(0x03, 0xFF) || can_clear_powerdown(0x03, 0x03) ||
        can_clear_powerdown(0x03, 0x06) || can_clear_powerdown(0x03, 0x00)) {
        return false;
    }
    uint8_t packet[TP_REPORT_BYTES(2)] = {0};
    touch_snapshot_t sample;
    if (decode_report(packet, sizeof(packet), 2, 480, 854, false, &sample) != ESP_OK ||
        sample.count != 0 || sample.valid) {
        return false;
    }
    /* Independent known checksum: four zero header bytes rotate 0x5A to 0xA5. */
    packet[sizeof(packet) - 1] = 0xA5;
    if (decode_report(packet, sizeof(packet), 2, 480, 854, true, &sample) != ESP_OK) {
        return false;
    }
    packet[sizeof(packet) - 1] ^= 1;
    if (decode_report(packet, sizeof(packet), 2, 480, 854, true, &sample) != ESP_ERR_INVALID_CRC) {
        return false;
    }
    packet[0] = 0x08;
    test_point(packet + 4, 0, 0);
    if (decode_report(packet, sizeof(packet), 2, 480, 854, false, &sample) != ESP_OK ||
        sample.count != 1 || sample.points[0].id != 0) {
        return false;
    }
    test_point(packet + 11, 479, 853);
    if (decode_report(packet, sizeof(packet), 2, 480, 854, false, &sample) != ESP_OK ||
        sample.count != 2 || sample.points[1].raw_x != 479 || sample.points[1].raw_y != 853 ||
        sample.points[1].x >= LCD_H_RES || sample.points[1].y >= LCD_V_RES) {
        return false;
    }
    /* Exercise all four raw corners, including configured orientation mapping. */
    const uint16_t corners[4][2] = {{0, 0}, {479, 0}, {0, 853}, {479, 853}};
    packet[11] = 0;
    for (unsigned i = 0; i < 4; ++i) {
        test_point(packet + 4, corners[i][0], corners[i][1]);
        if (decode_report(packet, sizeof(packet), 2, 480, 854, false, &sample) != ESP_OK ||
            sample.count != 1) {
            return false;
        }
        uint16_t expected_x = corners[i][0] ? LCD_H_RES - 1 : 0;
        uint16_t expected_y = corners[i][1] ? LCD_V_RES - 1 : 0;
#if CONFIG_LCD_TOUCH_SWAP_XY
        expected_x = corners[i][1] ? LCD_H_RES - 1 : 0;
        expected_y = corners[i][0] ? LCD_V_RES - 1 : 0;
#endif
#if CONFIG_LCD_TOUCH_MIRROR_X
        expected_x = LCD_H_RES - 1 - expected_x;
#endif
#if CONFIG_LCD_TOUCH_MIRROR_Y
        expected_y = LCD_V_RES - 1 - expected_y;
#endif
        if (sample.points[0].x != expected_x || sample.points[0].y != expected_y) {
            return false;
        }
    }
    test_point(packet + 4, 480, 0);
    if (decode_report(packet, sizeof(packet), 2, 480, 854, false, &sample) == ESP_OK ||
        decode_report(packet, sizeof(packet) - 1, 2, 480, 854, false, &sample) == ESP_OK) {
        return false;
    }
    /* Independently calculated vector: header 08, point 80 01 00 02,
     * remaining bytes zero => checksum D9 for two supported contacts. */
    memset(packet, 0, sizeof(packet));
    packet[0] = 0x08;
    test_point(packet + 4, 1, 2);
    packet[sizeof(packet) - 1] = 0xD9;
    if (decode_report(packet, sizeof(packet), 2, 480, 854, true, &sample) != ESP_OK ||
        !sample.valid || sample.count != 1) {
        return false;
    }
    touch_snapshot_t current = {0};
    if (!apply_report(&current, &sample, ESP_OK, 1000) ||
        current.sample_seq != 1 || !snapshot_is_fresh(&current, 201000) ||
        snapshot_is_fresh(&current, 201001) || report_pending(1) || !report_pending(0)) {
        return false;
    }
    packet[0] = 0;
    packet[sizeof(packet) - 1] = 0xA5;
    if (decode_report(packet, sizeof(packet), 2, 480, 854, true, &sample) != ESP_OK ||
        sample.valid || apply_report(&current, &sample, ESP_OK, 2000) ||
        current.sample_seq != 1 || current.sampled_us != 1000 || current.count != 1 ||
        apply_report(&current, &sample, ESP_ERR_INVALID_CRC, 3000) ||
        current.valid || current.sample_seq != 1 || current.sampled_us != 1000 ||
        current.errors != 1) {
        return false;
    }
    /* Only a coordinate report with zero valid contacts is a release. */
    memset(packet, 0, sizeof(packet));
    packet[0] = 0x08;
    uint8_t checksum = packet_checksum(0x5A, packet, 4);
    packet[sizeof(packet) - 1] = packet_checksum(checksum, packet + 4, 14);
    if (decode_report(packet, sizeof(packet), 2, 480, 854, true, &sample) != ESP_OK ||
        !sample.valid || sample.count || !apply_report(&current, &sample, ESP_OK, 4000) ||
        current.sample_seq != 2 || current.sampled_us != 4000 || current.errors != 1) {
        return false;
    }
    packet[0] = 0x80;
    if (decode_report(packet, sizeof(packet), 2, 480, 854, true, &sample) != ESP_ERR_INVALID_STATE) {
        return false;
    }
    packet[0] = 0x0C;
    return decode_report(packet, sizeof(packet), 2, 480, 854, true, &sample) == ESP_ERR_NOT_SUPPORTED;
}

static esp_err_t read_register_timed(uint16_t address, uint8_t *bytes, size_t count,
                                     bool reuse_window, bool receive_only)
{
    const uint8_t reg[2] = {address >> 8, address & 0xFF};
    if (!bytes || !count) return ESP_ERR_INVALID_ARG;
    memset(bytes, 0xA5, count);
    esp_err_t window = reuse_window ? ESP_OK : touch_bus_window_wait(count, TP_BUS_HZ);
    if (window == ESP_OK && !touch_bus_window_fits(touch_bus_cost(count, TP_BUS_HZ, receive_only)))
        window = ESP_ERR_TIMEOUT;
    if (window != ESP_OK) {
#if CONFIG_LCD_STRESS_TEST
        stress_transfer(address, TOUCH_IO_NONE, window, 0, false);
#endif
        ++s_window_errors;
        s_transfer_stage = "blank-window";
        s_io_stage = TOUCH_IO_NONE;
#if CONFIG_LCD_TOUCH_SIMPLE_LOG && !CONFIG_LCD_STRESS_TEST
        print_register(address, bytes, count, window);
#endif
        ESP_LOGW(TAG, "no safe RGB blanking window for reg=%04X len=%u: %s",
                 address, (unsigned)count, esp_err_to_name(window));
        return window;
    }
    const uint32_t sequence = ++s_i2c_sequence;
    const touch_lines_t before = read_lines();
    const int64_t started_us = esp_timer_get_time();
    /* A STOP separates address selection and data. No other touch-register
     * caller may interleave these two transactions. */
    s_transfer_stage = "address";
    s_io_stage = TOUCH_IO_ADDRESS;
    /* Protocol A 5.3.2: a subsequent read starts at the selected address.
     * Only the sole touch task may reuse a checked report selection. */
    const esp_err_t address_err = receive_only ? ESP_OK :
        i2c_master_transmit(s_device, reg, sizeof(reg), TP_TIMEOUT_MS);
    esp_err_t receive_err = ESP_ERR_INVALID_STATE;
    esp_err_t err = address_err;
    const uint32_t address_us = (uint32_t)(esp_timer_get_time() - started_us);
    uint32_t receive_us = 0;
    if (!receive_only) esp_rom_delay_us(TP_TBUF_US);
    if (err == ESP_OK && !touch_bus_window_fits(touch_bus_cost(count, TP_BUS_HZ, true))) {
        ++s_window_errors;
        s_transfer_stage = "late receive";
        s_io_stage = TOUCH_IO_NONE;
#if CONFIG_LCD_STRESS_TEST
        stress_transfer(address, TOUCH_IO_NONE, ESP_ERR_TIMEOUT, address_us, !touch_bus_window_fits(0));
#endif
        return ESP_ERR_TIMEOUT;
    }
    if (err == ESP_OK) {
        s_transfer_stage = "receive";
        s_io_stage = TOUCH_IO_RECEIVE;
        const int64_t receive_started_us = esp_timer_get_time();
        receive_err = i2c_master_receive(s_device, bytes, count, TP_TIMEOUT_MS);
        receive_us = (uint32_t)(esp_timer_get_time() - receive_started_us);
        err = receive_err;
        esp_rom_delay_us(TP_TBUF_US);
        if (err == ESP_OK) {
            s_transfer_stage = "complete";
            s_io_stage = TOUCH_IO_COMPLETE;
        }
    }
    const uint32_t elapsed_us = (uint32_t)(esp_timer_get_time() - started_us);
#if CONFIG_LCD_STRESS_TEST
    stress_transfer(address, s_io_stage, err, elapsed_us, !touch_bus_window_fits(0));
#endif
    const touch_lines_t after = read_lines();
    if (address_err != ESP_OK) ++s_address_errors;
    else if (receive_err != ESP_OK) ++s_receive_errors;
    else ++s_i2c_ok;
    portENTER_CRITICAL(&s_lock);
    if (err == ESP_OK && address == TP_REG_STATUS && count == 1) {
        s_init_status.status_valid = true;
        s_init_status.status = bytes[0];
    }
    if (err == ESP_OK && address == TP_REG_MISC && count == 1) {
        s_init_status.capabilities_read = true;
        s_init_status.capabilities = bytes[0];
    }
    if (s_trace_initialization && err != ESP_OK && s_init_status.first_transfer_error == ESP_OK) {
        s_init_status.first_transfer_error = err;
        s_init_status.first_failed_register = address;
        s_init_status.first_failed_stage = s_io_stage;
        s_init_status.first_failure_us = elapsed_us;
    }
    portEXIT_CRITICAL(&s_lock);
    /* All UART formatting follows both bus phases and their timing samples. */
    trace_read(sequence, address, reg, bytes, count, address_err, receive_err,
               address_us, receive_us, elapsed_us, started_us, before, after);
    return err;
}

static esp_err_t read_register(uint16_t address, uint8_t *bytes, size_t count)
{
    return read_register_timed(address, bytes, count, false, false);
}

/* Protocol A p9 Repeated Register Read: receive-only transactions restart at
 * the previously selected register. This diagnostic only reads status.
 * Called only on an initialization transport failure, before any sampler exists. */
static void diagnose_repeated_status(void)
{
    touch_init_status_t original;
    touch_get_init_status(&original);
    uint8_t status = 0xFF;
    esp_err_t err = read_register(TP_REG_STATUS, &status, 1);
    ESP_LOGI(TAG, "readonly repeated-status setup: %s status=%02X; original failure retained",
             esp_err_to_name(err), status);
    if (err == ESP_OK) {
        for (unsigned i = 0; i < 8; ++i) {
            vTaskDelay(pdMS_TO_TICKS(10));
            err = touch_bus_window_wait(1, TP_BUS_HZ);
            if (err != ESP_OK) break;
            const int64_t start = esp_timer_get_time();
            const uint32_t sequence = ++s_i2c_sequence;
            status = 0xA5;
            err = i2c_master_receive(s_device, &status, 1, TP_TIMEOUT_MS);
            esp_rom_delay_us(TP_TBUF_US);
            const int64_t elapsed = esp_timer_get_time() - start;
            if (err == ESP_OK) ++s_i2c_ok;
            else ++s_receive_errors;
#if CONFIG_LCD_TOUCH_SIMPLE_LOG
            print_register(TP_REG_STATUS, &status, 1, err);
#endif
            ESP_LOGI(VENDOR_TAG, "REPEAT_RX seq=%lu cycle=0 attempt=%u/8 t_us=%" PRId64 " addr7=0x55 reg=0x0001 rc=%s(0x%X) transport_ok=%d raw=0x%02X total_us=%" PRId64 " RESET=%d CS=%d INT=%d SDA=%d SCL=%d",
                     (unsigned long)sequence, i + 1, start, esp_err_to_name(err), (unsigned)err, err == ESP_OK, status, elapsed,
                     gpio_get_level(LCD_PIN_RST), gpio_get_level(LCD_PIN_SPI_CS),
                     gpio_get_level(LCD_PIN_TP_INT), gpio_get_level(LCD_PIN_SPI_SDA), gpio_get_level(LCD_PIN_SPI_SCL));
            if (err != ESP_OK) break; /* bounded observation, no recovery writes */
        }
    }
    portENTER_CRITICAL(&s_lock);
    s_init_status = original;
    portEXIT_CRITICAL(&s_lock);
}

static esp_err_t read_normal_status(uint8_t *status)
{
    esp_err_t err = read_register(TP_REG_STATUS, status, 1);
    if (err != ESP_OK) {
        return err;
    }
    /* Normal=0 and NoError=0; Init and all other states block other reads. */
    return classify_status(ESP_OK, *status) == STATUS_NORMAL ? ESP_OK : ESP_ERR_INVALID_STATE;
}

static esp_err_t wait_normal(void)
{
    const int64_t deadline = esp_timer_get_time() + 1000000;
    unsigned previous = 0x100; /* Log even a first successful read of FF. */
    esp_err_t err;
    s_wait_status_valid = false;
    do {
        uint8_t status = 0xFF;
        err = read_register(TP_REG_STATUS, &status, 1);
        s_wait_status_valid = err == ESP_OK;
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "status transfer failed (%s): %s", s_transfer_stage, esp_err_to_name(err));
        } else {
            s_wait_status = status;
            if (status != previous) {
                ESP_LOGI(TAG, "status raw=0x%02X device=%u (%s) error=%u IRQ=%d RESET=%d", status, status & 0x0F,
                         device_state_name(status), status >> 4, gpio_get_level(LCD_PIN_TP_INT), gpio_get_level(LCD_PIN_RST));
                previous = status;
            }
            if (status == 0) {
                return ESP_OK;
            }
            err = ESP_ERR_INVALID_STATE;
            if (status != 0x01 && status != 0x03 && status != 0x05 && status != 0x06) {
                break; /* Error/reserved state: never probe control or guess a reset. */
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    } while (esp_timer_get_time() < deadline);
    publish_init_status(true, true, err, TP_REG_STATUS);
    return err;
}

#if CONFIG_LCD_TOUCH_WAKE_FROM_POWERDOWN
static esp_err_t wake_from_powerdown_once(void)
{
    if (!s_wait_status_valid) return ESP_ERR_INVALID_STATE;
    uint8_t expected_status = s_wait_status;
    uint8_t expected_control = 0;
    for (unsigned i = 0; i < 3; ++i) {
        uint8_t status = 0xFF, control = 0xFF;
        esp_err_t err = read_register(TP_REG_STATUS, &status, 1);
        if (err != ESP_OK) {
            publish_init_status(true, true, err, TP_REG_STATUS);
            return err;
        }
        if (status != expected_status || (status != 0x03 && status != 0x05 && status != 0x06)) {
            ESP_LOGW(TAG, "wake blocked: status changed to 0x%02X; no writes", status);
            return ESP_ERR_INVALID_STATE;
        }
        err = read_register(TP_REG_CONTROL, &control, 1);
        if (err != ESP_OK) {
            publish_init_status(true, true, err, TP_REG_CONTROL);
            return err;
        }
        ESP_LOGI(TAG, "wake preflight %u/3: status=0x%02X %s, CONTROL[0002]=0x%02X; shared RESET stays high",
                 i + 1, status, device_state_name(status), control);
        if (!can_clear_powerdown(status, control) || (i > 0 && control != expected_control)) {
            ESP_LOGW(TAG, "wake blocked: PowerDown not set, reset/reserved bits set or unstable control; no writes");
            publish_init_status(true, true, ESP_ERR_INVALID_STATE, TP_REG_CONTROL);
            return ESP_ERR_INVALID_STATE;
        }
        expected_control = control;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    /* Protocol A p16 mandates reserved=0. Keep only defined ProximityEnable;
     * bit0 RESET=0, bit1 PowerDown=0. Exactly ONE write, no write retries. */
    uint8_t bytes[] = {0x00, 0x02, (uint8_t)(expected_control & 0x20)};
    ESP_LOGI(TAG, "documented wake ONCE: CONTROL 0x%02X -> 0x%02X; clear bit1 only, never RESET", expected_control, bytes[2]);
    s_transfer_stage = "wake write";
    s_io_stage = TOUCH_IO_ADDRESS;
    esp_err_t window = touch_bus_window_wait(sizeof(bytes), TP_BUS_HZ);
    if (window != ESP_OK) {
        s_io_stage = TOUCH_IO_NONE;
        publish_init_status(true, true, window, TP_REG_CONTROL);
        return window;
    }
    const touch_lines_t before = read_lines();
    const int64_t write_started_us = esp_timer_get_time();
    ++s_control_writes;
    esp_err_t err = i2c_master_transmit(s_device, bytes, sizeof(bytes), TP_TIMEOUT_MS);
    esp_rom_delay_us(TP_TBUF_US);
    const uint32_t write_elapsed_us = (uint32_t)(esp_timer_get_time() - write_started_us);
    const touch_lines_t after = read_lines();
    ESP_LOGI(VENDOR_TAG, "CONTROL_WRITE cycle=0 reason=CLEAR_POWERDOWN_BIT_ONCE t_us=%" PRId64 " addr7=0x55 reg=0x0002 TX=[%02X %02X %02X] rc=%s(0x%X) total_us=%lu RESET=%d->%d CS=%d->%d INT=%d->%d SDA=%d->%d SCL=%d->%d",
             write_started_us, bytes[0], bytes[1], bytes[2], esp_err_to_name(err), (unsigned)err, (unsigned long)write_elapsed_us,
             before.reset, after.reset, before.cs, after.cs, before.irq, after.irq,
             before.sda, after.sda, before.scl, after.scl);
    if (err != ESP_OK) {
        portENTER_CRITICAL(&s_lock);
        if (s_init_status.first_transfer_error == ESP_OK) {
            s_init_status.first_transfer_error = err;
            s_init_status.first_failed_register = TP_REG_CONTROL;
            s_init_status.first_failed_stage = TOUCH_IO_ADDRESS;
            s_init_status.first_failure_us = write_elapsed_us;
        }
        portEXIT_CRITICAL(&s_lock);
        publish_init_status(true, true, err, TP_REG_CONTROL);
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
    /* Only status is polled during reinitialization. No identity is accessed
     * until the device returns Normal; then verify control readback. */
    err = wait_normal();
    if (err != ESP_OK) return err;
    uint8_t readback = 0xFF;
    err = read_register(TP_REG_CONTROL, &readback, 1);
    if (err == ESP_OK && readback != bytes[2]) err = ESP_ERR_INVALID_RESPONSE;
    if (err != ESP_OK) {
        publish_init_status(true, true, err, TP_REG_CONTROL);
        return err;
    }
    ESP_LOGI(TAG, "documented wake confirmed: Normal and CONTROL=0x%02X; no shared reset", readback);
    return ESP_OK;
}
#endif

#if CONFIG_LCD_STRESS_TEST
static atomic_bool s_check_requested;
static uint8_t s_identity[16];

void touch_request_check(void)
{
    atomic_store(&s_check_requested, true);
}

/* Match the board's paired identity reads. Bytes 10..11 are the live scan
 * counter. Discard an inconsistent group without resetting the shared panel. */
static esp_err_t read_board_identity(uint8_t *geometry, uint8_t *revision, uint8_t *misc)
{
    esp_err_t err = ESP_ERR_INVALID_RESPONSE;
    uint16_t reg = TP_REG_VERSION;
    for (unsigned attempt = 1; attempt <= 3; ++attempt) {
        uint8_t info[2][16], chip[2], caps[2];
        const uint16_t regs[] = {TP_REG_VERSION, TP_REG_VERSION, TP_REG_CHIP_ID,
                                 TP_REG_MISC, TP_REG_CHIP_ID, TP_REG_MISC};
        uint8_t *const dst[] = {info[0], info[1], chip, caps, chip + 1, caps + 1};
        for (unsigned i = 0; i < sizeof(regs) / sizeof(regs[0]); ++i) {
            reg = regs[i];
            err = read_register(reg, dst[i], i < 2 ? 16 : 1);
            if (err != ESP_OK) break;
            if (i < 2 && info[i][1] != 0) {
                reg = TP_REG_STATUS;
                err = ESP_ERR_INVALID_STATE;
                break;
            }
            if (i == 1 && (memcmp(info[0], info[1], 10) || memcmp(info[0] + 12, info[1] + 12, 4))) {
                err = ESP_ERR_INVALID_RESPONSE;
                break;
            }
        }
        if (err == ESP_OK) {
            if (!chip[0] || chip[0] == 0xff || chip[0] != chip[1]) reg = TP_REG_CHIP_ID;
            else if (!supports_coordinate_checksum(caps[0]) || caps[0] != caps[1]) reg = TP_REG_MISC;
            else if (!info[0][9] || info[0][9] > TOUCH_MAX_POINTS) reg = 9;
            else if ((((info[0][5] & 63) << 8) | info[0][6]) != LCD_H_RES ||
                     (((info[0][7] & 63) << 8) | info[0][8]) != LCD_V_RES) reg = TP_REG_GEOMETRY;
            else {
                memcpy(s_identity, info[0], sizeof(s_identity));
                memcpy(geometry, info[0] + 5, 4);
                memcpy(revision, info[0] + 12, 4);
                s_max_points = info[0][9];
                s_chip_id = chip[0];
                *misc = caps[0];
                return ESP_OK;
            }
            err = ESP_ERR_INVALID_RESPONSE;
        }
        printf("STRESS identity group=%u reg=0x%04X rc=%s stage=%u\n",
               attempt, reg, esp_err_to_name(err), s_io_stage);
    }
    publish_init_status(true, true, err, reg);
    return err;
}
#else
/* Bounded retries without resetting the shared bus. Check status each time. */
static esp_err_t read_identity(const char *stage, uint16_t address,
                               uint8_t *bytes, size_t count)
{
    esp_err_t err = ESP_FAIL;
    for (unsigned attempt = 1; attempt <= 3; ++attempt) {
        uint8_t status = 0xFF;
        err = read_register(TP_REG_STATUS, &status, 1);
        status_kind_t kind = classify_status(err, status);
        if (kind == STATUS_TRANSFER_FAILED) {
            bool retry = can_retry_transfer(err, attempt);
            ESP_LOGW(TAG, "%s status read: reg=0x%04X attempt=%u/3 %s (%s), SDA=%d SCL=%d IRQ=%d; retry=%d, no shared reset",
                     stage, TP_REG_STATUS, attempt, esp_err_to_name(err), s_transfer_stage,
                     gpio_get_level(LCD_PIN_SPI_SDA), gpio_get_level(LCD_PIN_SPI_SCL),
                     gpio_get_level(LCD_PIN_TP_INT), retry);
            if (retry) {
                vTaskDelay(pdMS_TO_TICKS(100));
                continue; /* A fresh Normal read is mandatory before identity. */
            }
            publish_init_status(true, true, err, TP_REG_STATUS);
            return err;
        }
        if (kind != STATUS_NORMAL) {
            ESP_LOGW(TAG, "%s blocked by valid status=0x%02X device=%u error=%u IRQ=%d; not a transport retry",
                     stage, status, status & 0x0F, status >> 4, gpio_get_level(LCD_PIN_TP_INT));
            publish_init_status(true, true, ESP_ERR_INVALID_STATE, TP_REG_STATUS);
            return ESP_ERR_INVALID_STATE;
        }
        memset(bytes, 0, count);
        err = read_register(address, bytes, count);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "%s: addr=0x%02X reg=0x%04X len=%u attempt=%u OK",
                     stage, TP_ADDRESS, address, (unsigned)count, attempt);
            ESP_LOG_BUFFER_HEX_LEVEL(TAG, bytes, count, ESP_LOG_INFO);
            return ESP_OK;
        }
        ESP_LOGW(TAG, "%s: addr=0x%02X reg=0x%04X len=%u attempt=%u/3: %s (%s); SDA=%d SCL=%d",
                 stage, TP_ADDRESS, address, (unsigned)count, attempt,
                 esp_err_to_name(err), s_transfer_stage, gpio_get_level(LCD_PIN_SPI_SDA),
                 gpio_get_level(LCD_PIN_SPI_SCL));
        if (!can_retry_transfer(err, attempt)) break;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    publish_init_status(true, true, err, address);
    return err;
}

static esp_err_t verify_identity(const uint8_t *geometry, const uint8_t *revision,
                                  uint8_t misc)
{
    const struct {
        uint16_t address;
        size_t length;
        const uint8_t *expected;
        const char *name;
    } fields[] = {
        {TP_REG_GEOMETRY, 4, geometry, "resolution repeat"},
        {0x0009, 1, &s_max_points, "contacts repeat"},
        {TP_REG_CHIP_ID, 1, &s_chip_id, "ID repeat"},
        {TP_REG_MISC, 1, &misc, "capabilities repeat"},
        {TP_REG_REVISION, 4, revision, "revision repeat"},
    };
    for (unsigned round = 0; round < 2; ++round) {
        for (unsigned i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
            uint8_t bytes[4];
            esp_err_t err = read_identity(fields[i].name, fields[i].address, bytes, fields[i].length);
            if (err != ESP_OK) {
                return err;
            }
            if (memcmp(bytes, fields[i].expected, fields[i].length)) {
                ESP_LOGE(TAG, "identity inconsistent: reg=0x%04X round=%u", fields[i].address, round + 1);
                publish_init_status(true, true, ESP_ERR_INVALID_RESPONSE, fields[i].address);
                return ESP_ERR_INVALID_RESPONSE;
            }
        }
    }
    ESP_LOGI(TAG, "fixed identity fields consistent over three interleaved passes; F0=0x%02X", misc);
    return ESP_OK;
}

#endif

static esp_err_t read_scan(uint16_t *counter)
{
    uint8_t status = 0xFF;
    esp_err_t err = read_normal_status(&status);
    if (err != ESP_OK) {
        return err;
    }
    uint8_t bytes[2];
    err = read_register(TP_REG_SCAN, bytes, sizeof(bytes));
    if (err == ESP_OK) {
        *counter = ((uint16_t)bytes[0] << 8) | bytes[1];
        ESP_LOGI(TAG, "scan raw=%02X %02X value=%u", bytes[0], bytes[1], *counter);
    }
    return err;
}

static void IRAM_ATTR touch_irq(void *arg)
{
    (void)arg;
    BaseType_t wake = pdFALSE;
    if (s_task) {
        vTaskNotifyGiveFromISR(s_task, &wake);
    }
    if (wake) {
        portYIELD_FROM_ISR();
    }
}

static void publish_snapshot(const touch_snapshot_t *sample)
{
    portENTER_CRITICAL(&s_lock);
    s_snapshot = *sample;
    portEXIT_CRITICAL(&s_lock);
}

#if CONFIG_LCD_TOUCH_I2C_READ_VERIFY
static void verify_hardware_reads(void)
{
    unsigned calls = 0, failed = 0, other_status = 0, info_bad = 0;
    bool have_baseline = false;
    uint8_t baseline[16];
    uint32_t tx_before = s_address_errors, rx_before = s_receive_errors;
    uint32_t window_before = s_window_errors;
    uint32_t frames_before = touch_bus_window_frame_count();
    uint32_t presented_before = touch_test_present_count();
    int64_t started = esp_timer_get_time();
    s_read_verify_active = true;
    puts("TP_VERIFY_BEGIN hardware_i2c=1 retries=0 ui_running=1");
    for (unsigned i = 0; i < 1000; ++i) {
        uint8_t status;
        ++calls;
        if (read_register(TP_REG_STATUS, &status, 1) != ESP_OK) ++failed;
        else if (status != 0) ++other_status;
        else {
            uint8_t info[16];
            ++calls;
            if (read_register(TP_REG_VERSION, info, sizeof(info)) != ESP_OK) ++failed;
            else {
                unsigned w = ((info[5] & 0x3F) << 8) | info[6];
                unsigned h = ((info[7] & 0x3F) << 8) | info[8];
                bool bad = info[1] != 0 || w != LCD_H_RES || h != LCD_V_RES || info[9] != 5;
                if (have_baseline)
                    bad |= info[0] != baseline[0] || memcmp(info + 12, baseline + 12, 4) != 0;
                if (bad) ++info_bad;
                else if (!have_baseline) { memcpy(baseline, info, sizeof(info)); have_baseline = true; }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    s_read_verify_active = false;
    printf("TP_VERIFY_END calls=%u failed=%u non_normal=%u info_bad=%u tx_errors=%lu rx_errors=%lu window_errors=%lu vsyncs=%lu ui_frames=%lu elapsed_ms=%" PRId64 "\n",
           calls, failed, other_status, info_bad,
           (unsigned long)(s_address_errors - tx_before), (unsigned long)(s_receive_errors - rx_before),
           (unsigned long)(s_window_errors - window_before),
           (unsigned long)(touch_bus_window_frame_count() - frames_before),
           (unsigned long)(touch_test_present_count() - presented_before),
           (esp_timer_get_time() - started) / 1000);
}
#endif

typedef struct {
    uint32_t sequence;
    bool have_previous;
    uint16_t previous;
    unsigned unchanged_intervals;
    int64_t previous_us;
    uint32_t scan_ok, scan_failed, scan_skipped;
    uint32_t same_intervals, increasing_intervals, decreasing_intervals;
    bool have_identity;
    uint8_t identity_baseline[16];
} scan_monitor_t;

/* One I2C owner calls this in both input and diagnostic-only modes. */
static esp_err_t sample_health_body(scan_monitor_t *monitor)
{
    uint8_t status = 0xFF;
    esp_err_t err = read_register(TP_REG_STATUS, &status, 1);
    touch_lines_t lines = read_lines();
    ESP_LOGI(VENDOR_TAG, "HEALTH cycle=%lu mode=%s status_rc=%s status_transport_ok=%d RESET=%d CS=%d INT=%d SDA=%d SCL=%d read_ok=%lu tx_errors=%lu rx_errors=%lu",
             (unsigned long)monitor->sequence, s_diagnostic_only ? "DIAGNOSTIC_ONLY" : "INPUT",
             esp_err_to_name(err), err == ESP_OK, lines.reset, lines.cs, lines.irq, lines.sda, lines.scl,
             (unsigned long)s_i2c_ok, (unsigned long)s_address_errors, (unsigned long)s_receive_errors);
    if (err == ESP_OK)
        ESP_LOGI(VENDOR_TAG, "STATUS cycle=%lu reg=0x0001 raw=0x%02X state=%s error_nibble=0x%X normal=%d",
                 (unsigned long)monitor->sequence, status, device_state_name(status), status >> 4, status == 0);
    if (err != ESP_OK || status != 0) {
        ++monitor->scan_skipped;
        if (err == ESP_OK)
            ESP_LOGW(VENDOR_TAG, "SCAN cycle=%lu result=SKIPPED reason=STATUS_NOT_NORMAL status=0x%02X counter=NA delta=NA",
                     (unsigned long)monitor->sequence, status);
        else
            ESP_LOGW(VENDOR_TAG, "SCAN cycle=%lu result=SKIPPED reason=STATUS_TRANSFER_FAILED phase=%s counter=NA delta=NA",
                     (unsigned long)monitor->sequence, s_transfer_stage);
        monitor->have_previous = false;
        monitor->unchanged_intervals = 0;
        return err == ESP_OK ? ESP_ERR_INVALID_STATE : err;
    }

    uint8_t bytes[2];
    err = read_register(TP_REG_SCAN, bytes, sizeof(bytes));
    const int64_t sampled_us = esp_timer_get_time();
    if (err == ESP_OK) {
        ++monitor->scan_ok;
        const uint16_t scan = ((uint16_t)bytes[0] << 8) | bytes[1];
        if (monitor->have_previous) {
            const uint16_t delta = (uint16_t)(scan - monitor->previous);
            if (scan == monitor->previous) ++monitor->same_intervals;
            else if (scan > monitor->previous) ++monitor->increasing_intervals;
            else ++monitor->decreasing_intervals;
            monitor->unchanged_intervals = delta ? 0 : monitor->unchanged_intervals + 1;
            ESP_LOGI(VENDOR_TAG, "SCAN cycle=%lu result=RX_OK reg0A=0x%02X reg0B=0x%02X counter=0x%04X value=%u previous=0x%04X delta16=%u signed_change=%d interval_ms=%" PRId64 " unchanged=%u trend=%s decrease_cause=UNDETERMINED",
                     (unsigned long)monitor->sequence, bytes[0], bytes[1], scan, scan,
                     monitor->previous, delta, (int)scan - (int)monitor->previous,
                     (sampled_us - monitor->previous_us) / 1000,
                     monitor->unchanged_intervals, scan == monitor->previous ? "SAME" :
                     (scan > monitor->previous ? "INCREASED" : "DECREASED"));
        } else {
            ESP_LOGI(VENDOR_TAG, "SCAN cycle=%lu result=RX_OK reg0A=0x%02X reg0B=0x%02X counter=0x%04X value=%u delta=NA trend=BASELINE",
                     (unsigned long)monitor->sequence, bytes[0], bytes[1], scan, scan);
        }
        monitor->previous = scan;
        monitor->previous_us = sampled_us;
        monitor->have_previous = true;
    } else {
        ++monitor->scan_failed;
        ESP_LOGW(VENDOR_TAG, "SCAN cycle=%lu result=TRANSFER_FAILED rc=%s phase=%s counter=NA delta=NA buffer=DISCARDED",
                 (unsigned long)monitor->sequence, esp_err_to_name(err), s_transfer_stage);
        monitor->have_previous = false;
        monitor->unchanged_intervals = 0;
        return err;
    }

    /* Independent raw identity snapshot: no upgrade, no bank switching and no
     * report-page reads that would acknowledge an unread touch interrupt. */
    uint8_t info[16];
    const esp_err_t info_err = read_register(TP_REG_VERSION, info, sizeof(info));
    if (info_err == ESP_OK) {
        unsigned changed = 0;
        if (monitor->have_identity) {
            if (info[0] != monitor->identity_baseline[0]) changed |= 1;
            if (memcmp(info + 5, monitor->identity_baseline + 5, 4)) changed |= 2;
            if (info[9] != monitor->identity_baseline[9]) changed |= 4;
            if (memcmp(info + 12, monitor->identity_baseline + 12, 4)) changed |= 8;
        }
        ESP_LOGI(VENDOR_TAG, "IDENTITY cycle=%lu result=RX_OK fw_version=0x%02X status=0x%02X control=0x%02X geometry=%ux%u max_contacts=%u fw_revision=[%02X %02X %02X %02X] compare_first_rx=%s changed_mask=0x%X payload_validated=0",
                 (unsigned long)monitor->sequence, info[0], info[1], info[2],
                 ((info[5] & 0x3F) << 8) | info[6], ((info[7] & 0x3F) << 8) | info[8],
                 info[9], info[12], info[13], info[14], info[15],
                 !monitor->have_identity ? "BASELINE" : (changed ? "CHANGED" : "SAME"), changed);
        if (!monitor->have_identity) {
            memcpy(monitor->identity_baseline, info, sizeof(info));
            monitor->have_identity = true;
        }
    } else {
        ESP_LOGW(VENDOR_TAG, "IDENTITY cycle=%lu result=TRANSFER_FAILED rc=%s buffer=DISCARDED",
                 (unsigned long)monitor->sequence, esp_err_to_name(info_err));
    }
    uint8_t value;
    if (read_register(TP_REG_MISC, &value, 1) == ESP_OK)
        ESP_LOGI(VENDOR_TAG, "MISC cycle=%lu reg=0x00F0 raw=0x%02X bit4_checksum=%d bit7=%d bit5=%d payload_validated=0",
                 (unsigned long)monitor->sequence, value, !!(value & 0x10), !!(value & 0x80), !!(value & 0x20));
    if (read_register(TP_REG_CHIP_ID, &value, 1) == ESP_OK)
        ESP_LOGI(VENDOR_TAG, "CHIP_ID cycle=%lu reg=0x00F4 raw=0x%02X payload_validated=0",
                 (unsigned long)monitor->sequence, value);
    return ESP_OK;
}

static esp_err_t sample_health(scan_monitor_t *monitor)
{
    ++monitor->sequence;
    s_vendor_cycle = monitor->sequence;
    const int64_t start = esp_timer_get_time();
    ESP_LOGI(VENDOR_TAG, "CYCLE_BEGIN cycle=%lu t_us=%" PRId64 " nominal_period_ms=2000",
             (unsigned long)monitor->sequence, start);
    s_trace_force = true;
    const esp_err_t err = sample_health_body(monitor);
    s_trace_force = false;
    ESP_LOGI(VENDOR_TAG, "CYCLE_END cycle=%lu rc=%s elapsed_us=%" PRId64 " reads=%lu read_ok=%lu tx_errors=%lu rx_errors=%lu scan_ok=%lu scan_failed=%lu scan_skipped=%lu same_intervals=%lu increasing_intervals=%lu decreasing_intervals=%lu control_writes=%lu touch_reset_pulses=0",
             (unsigned long)monitor->sequence, esp_err_to_name(err), esp_timer_get_time() - start,
             (unsigned long)s_i2c_sequence, (unsigned long)s_i2c_ok,
             (unsigned long)s_address_errors, (unsigned long)s_receive_errors,
             (unsigned long)monitor->scan_ok, (unsigned long)monitor->scan_failed, (unsigned long)monitor->scan_skipped,
             (unsigned long)monitor->same_intervals, (unsigned long)monitor->increasing_intervals,
             (unsigned long)monitor->decreasing_intervals, (unsigned long)s_control_writes);
    s_vendor_cycle = 0;
#if CONFIG_LCD_TOUCH_SIMPLE_LOG && !CONFIG_LCD_STRESS_TEST
    putchar('\n');
#endif
    return err;
}

#if CONFIG_LCD_TOUCH_DIAGNOSTICS_ON_INIT_FAILURE
static void touch_diagnostic_task(void *arg)
{
    (void)arg;
    scan_monitor_t monitor = {0};
    TickType_t wake_tick = xTaskGetTickCount();
#if CONFIG_LCD_TOUCH_I2C_READ_VERIFY
    verify_hardware_reads();
    wake_tick = xTaskGetTickCount();
#endif
    ESP_LOGW(TAG, "read-only diagnostics every 2000ms; original init failure retained; no input publication, no shared reset");
    while (true) {
        (void)sample_health(&monitor);
        xTaskDelayUntil(&wake_tick, pdMS_TO_TICKS(2000));
    }
}
#endif

static void touch_task(void *arg)
{
    (void)arg;
    uint8_t packet[TP_MAX_REPORT];
    const size_t length = TP_REPORT_BYTES(s_max_points);
    touch_snapshot_t current = {
        .ready = true, .chip_id = s_chip_id,
        .raw_width = s_raw_width, .raw_height = s_raw_height,
    };
    uint32_t notifications_total = 0, transfers = 0, transfer_errors = 0, decode_errors = 0;
    int64_t last_health = 0, last_log = 0, last_position_log = 0;
#if CONFIG_LCD_STRESS_TEST
    int64_t selected_at = 0, last_fault_log = 0;
    unsigned repeat_failures = 0;
    unsigned check_left = 0, check_errors = 0, check_bad = 0;
    printf("TP report scl=%d repeated_read=1 fallback=addressed\n", TP_BUS_HZ);
#else
    scan_monitor_t monitor = {0};
#endif
    uint8_t last_count = 0;
    unsigned diagnostic_packets = 0;
    int64_t last_packet_log = 0;
    publish_snapshot(&current);

#if CONFIG_LCD_TOUCH_I2C_READ_VERIFY
    verify_hardware_reads();
#endif

    while (true) {
#if CONFIG_LCD_STRESS_TEST
        /* The latched INT level remains authoritative even when edges coalesce.
         * After Normal was checked at init, use one VFP for the entire report.
         * Keep idle health checks to one read and defer them to pending input. */
        bool pending = report_pending(gpio_get_level(LCD_PIN_TP_INT));
        uint32_t edges = ulTaskNotifyTake(pdTRUE, (pending || (check_left && !stress_config_active())) ? 0 : pdMS_TO_TICKS(5));
        notifications_total += edges;
        if (edges) stress_irq(edges);
        int64_t now = esp_timer_get_time();
        bool have_window = false;
        if (atomic_exchange(&s_check_requested, false) && !check_left) {
            check_left = 1000;
            check_errors = check_bad = 0;
            puts("TP check start n=1000 idle_only=1");
        }
        if (!report_pending(gpio_get_level(LCD_PIN_TP_INT))) {
            if ((!check_left && now - last_health < 1000000) || stress_config_active()) continue;
            /* A user can touch while the idle query is waiting for VFP.
             * Reserve enough time for a full report, then check INT again. */
            esp_err_t window = touch_bus_window_wait(length, TP_BUS_HZ);
            if (window != ESP_OK) {
                stress_transfer(TP_REG_STATUS, TOUCH_IO_NONE, window, 0, false);
                continue;
            }
            have_window = true;
            now = esp_timer_get_time();
            if (!report_pending(gpio_get_level(LCD_PIN_TP_INT))) {
                if (stress_config_active()) continue;
                last_health = now;
                selected_at = 0;
                uint8_t info[16];
                if (check_left) {
                    /* Stop before 0x0010. This never consumes a report. */
                    esp_err_t rc = read_register_timed(TP_REG_VERSION, info, 16, true, false);
                    if (rc != ESP_OK) ++check_errors;
                    else if (memcmp(info, s_identity, 10) || memcmp(info + 12, s_identity + 12, 4)) {
                        if (++check_bad <= 3) {
                            unsigned ff = 0;
                            while (ff < 16 && info[15 - ff] == 0xff) ++ff;
                            printf("TP check mismatch ff_tail=%u status=0x%02x\n", ff, info[1]);
                        }
                    } else {
                        stress_health(info[1], ((uint16_t)info[10] << 8) | info[11]);
                    }
                    if (--check_left % 250 == 0)
                        printf("TP check n=%u io_err=%u mismatches=%u\n", 1000 - check_left, check_errors, check_bad);
                    continue;
                }
                esp_err_t health = read_register_timed(TP_REG_STATUS, info, 11, true, false);
                if (health != ESP_OK) {
                    printf("TP status rc=0x%x stage=%u\n", (unsigned)health, (unsigned)s_io_stage);
                    if (!report_pending(gpio_get_level(LCD_PIN_TP_INT)) &&
                        touch_bus_window_fits(touch_bus_cost(11, TP_BUS_HZ, false) + 50)) {
                        health = read_register_timed(TP_REG_STATUS, info, 11, true, false);
                    }
                }
                if (health == ESP_OK) {
                    /* Do not display a bogus scan count from a truncated
                     * transfer. The geometry and contact count are fixed. */
                    if (memcmp(info + 4, s_identity + 5, 5)) {
                        health = ESP_ERR_INVALID_RESPONSE;
                        puts("TP status geometry mismatch");
                    } else {
                        stress_health(info[0], ((uint16_t)info[9] << 8) | info[10]);
                        if (info[0] != 0) health = ESP_ERR_INVALID_STATE;
                    }
                }
                if (health != ESP_OK) {
                    apply_report(&current, NULL, health, now);
                    current.transfer_error = s_io_stage == TOUCH_IO_ADDRESS || s_io_stage == TOUCH_IO_RECEIVE;
                    publish_snapshot(&current);
                }
                continue;
            }
        }
        esp_err_t err;
#else
        notifications_total += ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(20));
        int64_t now = esp_timer_get_time();
        if (now - last_health >= 2000000) {
            last_health = now;
            ESP_LOGI(TAG, "input health notifications=%lu reads=%lu published=%lu transfer_errors=%lu decode_errors=%lu",
                     (unsigned long)notifications_total, (unsigned long)transfers,
                     (unsigned long)current.sample_seq, (unsigned long)transfer_errors,
                     (unsigned long)decode_errors);
            const esp_err_t health = sample_health(&monitor);
            if (health != ESP_OK) {
                apply_report(&current, NULL, health, now);
                current.transfer_error = s_io_stage == TOUCH_IO_ADDRESS || s_io_stage == TOUCH_IO_RECEIVE;
                publish_snapshot(&current);
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }
        }

        /* Notifications may be stale. Only an actual low IRQ permits a read. */
        if (!report_pending(gpio_get_level(LCD_PIN_TP_INT))) {
            continue;
        }
        uint8_t status = 0xFF;
        esp_err_t err = read_normal_status(&status);
        if (err != ESP_OK) {
            apply_report(&current, NULL, err, now);
            current.transfer_error = s_io_stage == TOUCH_IO_ADDRESS || s_io_stage == TOUCH_IO_RECEIVE;
            publish_snapshot(&current);
            if (now - last_log >= 1000000 || current.errors == 1) {
                ESP_LOGW(TAG, "report blocked: Normal status not confirmed: %s (%s)",
                         esp_err_to_name(err), s_transfer_stage);
                last_log = now;
            }
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
#endif
        const int irq_before = gpio_get_level(LCD_PIN_TP_INT);
        if (!report_pending(irq_before)) continue;

        touch_snapshot_t sample = {
            .chip_id = s_chip_id, .raw_width = s_raw_width, .raw_height = s_raw_height,
        };
        esp_err_t transfer_err;
        int64_t sampled_us;
        int irq_after;
#if !CONFIG_LCD_STRESS_TEST
        const bool have_window = false;
#endif
        bool retry = false, receive_only = false;
#if CONFIG_LCD_STRESS_TEST
        /* Invalidate eagerly. Only a verified coordinate report can re-arm
         * the fast path. A retried read always sets the address explicitly. */
        receive_only = selected_at && now - selected_at < 100000 && repeat_failures < 2;
        selected_at = 0;
        const bool repeated = receive_only;
        esp_err_t first_error = ESP_OK;
        uint8_t first_header = 0, first_check = 0, first_expected = 0;
        unsigned ff_tail = 0;
        int first_irq = -1;
        touch_io_stage_t first_stage = TOUCH_IO_NONE;
#endif
        for (;;) {
            transfer_err = read_register_timed(TP_REG_REPORT, packet, length, retry || have_window, receive_only);
            sampled_us = esp_timer_get_time();
            irq_after = gpio_get_level(LCD_PIN_TP_INT);
            ++transfers;
            err = transfer_err;
            if (transfer_err == ESP_OK) {
                err = decode_report(packet, length, s_max_points, s_raw_width,
                                    s_raw_height, s_checksum, &sample);
            }
#if CONFIG_LCD_STRESS_TEST
            if (!retry && err != ESP_OK) {
                first_error = err;
                first_stage = s_io_stage;
                first_irq = irq_after;
                if (transfer_err == ESP_OK) {
                    first_header = packet[0];
                    first_check = packet[length - 1];
                    first_expected = packet_checksum(0x5A, packet, (packet[0] & 8) ? length - 1 : 4);
                    while (ff_tail < length && packet[length - 1 - ff_tail] == 0xff) ++ff_tail;
                }
            }
            /* A complete report read can release INT even on a bad checksum.
             * Only retry a still-pending report, in this same blank, once.
             * The normal budget check runs again immediately before I/O. */
            bool retryable = (transfer_err != ESP_OK && s_io_stage != TOUCH_IO_NONE) ||
                             err == ESP_ERR_INVALID_CRC || ff_tail == length;
            if (!retry && retryable && report_pending(irq_after) &&
                touch_bus_window_fits(touch_bus_cost(length, TP_BUS_HZ, false) + 50)) {
                if (transfer_err == ESP_OK) stress_report(NULL, err);
                retry = true;
                receive_only = false;
                continue;
            }
#endif
            break;
        }
        if (transfer_err == ESP_OK) {
            /* decode_report clears its output; restore metadata, not validity. */
            sample.chip_id = s_chip_id;
            sample.raw_width = s_raw_width;
            sample.raw_height = s_raw_height;
            if (diagnostic_packets < 12 &&
                (!diagnostic_packets || now - last_packet_log >= 250000)) {
                uint8_t expected = packet_checksum(0x5A, packet, 4);
                if (packet[0] & 0x08) {
                    expected = packet_checksum(expected, packet + 4, 7U * s_max_points);
                }
                ESP_LOGI(TAG, "raw report %u/12: len=%u header=0x%02X coord=%d prox_raw=%d checksum=%d expected=0x%02X received=0x%02X IRQ=%d->%d decode=%s trusted=%d",
                         diagnostic_packets + 1, (unsigned)length, packet[0],
                         !!(packet[0] & 0x08), !!(packet[0] & 0x04), s_checksum,
                         expected, packet[length - 1], irq_before, irq_after,
                         esp_err_to_name(err), s_identity_trusted);
                ESP_LOG_BUFFER_HEX_LEVEL(TAG, packet, length, ESP_LOG_INFO);
                ++diagnostic_packets;
                last_packet_log = now;
            }
            if (!s_identity_trusted && err == ESP_OK) {
                err = ESP_ERR_INVALID_STATE; /* Diagnostic-only, never count. */
            }
            if (err != ESP_OK) ++decode_errors;
        } else {
            ++transfer_errors;
        }
        bool published = apply_report(&current, &sample, err, sampled_us);
        if (err != ESP_OK) current.transfer_error = s_io_stage == TOUCH_IO_ADDRESS || s_io_stage == TOUCH_IO_RECEIVE;
#if CONFIG_LCD_STRESS_TEST
        if (repeated) {
            /* Two consecutive failed receive-only attempts disable pointer
             * reuse until reboot. Partial reads never become touch events. */
            if (first_error != ESP_OK || !published) ++repeat_failures;
            else repeat_failures = 0;
            stress_repeat(first_error != ESP_OK || !published);
            if (repeat_failures == 2) puts("TP repeated_read=0 fallback=addressed");
        }
        if (published) {
            selected_at = sampled_us;
            last_health = sampled_us; /* Suppress status reads between movement samples. */
        }
        if (first_error != ESP_OK && (!last_fault_log || sampled_us - last_fault_log >= 250000)) {
            last_fault_log = sampled_us;
            printf("TP fault mode=%s stage=%u rc=0x%x irq_after=%d header=%02x calc=%02x got=%02x ff_tail=%u retry=%d published=%d final=0x%x\n",
                   repeated ? "repeat" : "addr", (unsigned)first_stage, (unsigned)first_error,
                   first_irq, first_header, first_expected, first_check, ff_tail, retry, published, (unsigned)err);
        }
        if (retry || err != ESP_OK) stress_report_result(retry, published, err != ESP_OK);
        stress_report(published ? &current : NULL, transfer_err == ESP_OK ? err : ESP_OK);
#endif
        publish_snapshot(&current);
        if (err != ESP_OK) {
            if (now - last_log >= 1000000 || current.errors == 1) {
                ESP_LOGW(TAG, "report %s failed: %s (%s), errors=%lu IRQ=%d->%d; no shared reset",
                         transfer_err == ESP_OK ? "decode/trust" : "transfer",
                         esp_err_to_name(err), s_transfer_stage, (unsigned long)current.errors,
                         irq_before, irq_after);
                last_log = now;
            }
            /* A failed retry must also wait for the next VFP. */
#if CONFIG_LCD_STRESS_TEST
            vTaskDelay(1);
#else
            vTaskDelay(pdMS_TO_TICKS(100));
#endif
        }
        if (published && (current.count != last_count ||
            (current.count && now - last_position_log >= 250000))) {
            if (current.count) {
                const touch_point_t *p = &current.points[0];
                ESP_LOGI(TAG, "points=%u, ID=%u, raw=%u,%u, screen=%u,%u seq=%lu",
                         current.count, p->id, p->raw_x, p->raw_y, p->x, p->y,
                         (unsigned long)current.sample_seq);
            } else {
                ESP_LOGI(TAG, "all contacts released (coordinate report)");
            }
            last_position_log = now;
            last_count = current.count;
        }
    }
}

esp_err_t touch_init(i2c_master_bus_handle_t bus)
{
    return touch_init_checked(bus, false);
}

esp_err_t touch_init_checked(i2c_master_bus_handle_t bus, bool retry_zero_scan)
{
    if (s_task) {
        touch_init_status_t status;
        touch_get_init_status(&status);
        return s_diagnostic_only ? status.error : ESP_OK;
    }
    portENTER_CRITICAL(&s_lock);
    memset(&s_init_status, 0, sizeof(s_init_status));
    memset(&s_snapshot, 0, sizeof(s_snapshot));
    portEXIT_CRITICAL(&s_lock);
    s_io_stage = TOUCH_IO_NONE;
    s_trace_initialization = true;
    s_diagnostic_only = false;
    s_trace_force = false;
    s_i2c_sequence = s_i2c_ok = s_address_errors = s_receive_errors = 0;
    s_vendor_cycle = s_control_writes = 0;
    s_window_errors = 0;
#if CONFIG_LCD_TOUCH_I2C_TRACE
    s_trace_window_us = 0;
    s_trace_logged = s_trace_suppressed = 0;
#endif
    s_identity_trusted = false;
    publish_init_status(false, false, ESP_ERR_INVALID_STATE, 0);
    if (!decoder_self_test()) {
        publish_init_status(false, false, ESP_FAIL, 0);
        ESP_LOGE(TAG, "report decoder self-test FAILED");
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "decoder/publication self-test PASS: contacts, corners, release, bounds, checksum, non-coordinate events, IRQ gating, stale/error handling, status/transport retry classification, safe PowerDown mask");
    if (!bus) {
        ESP_LOGW(TAG, "no stable shared I2C bus; touch unavailable");
        return ESP_ERR_INVALID_STATE;
    }
    gpio_config_t irq_input = {
        .pin_bit_mask = 1ULL << LCD_PIN_TP_INT,
#if SOC_GPIO_SUPPORT_PIN_HYS_FILTER
        .hys_ctrl_mode = GPIO_HYS_SOFT_ENABLE,
#endif
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&irq_input);
    if (err != ESP_OK) {
        publish_init_status(false, false, err, 0);
        return err;
    }
    st7102_startup_t startup = st7102_get_startup();
    vendor_setup(startup);
    int64_t probe_us = esp_timer_get_time();
    ESP_LOGI(TAG, "shared-reset lifecycle: RESET IO%d=%d released=%" PRId64 " us, SPI released=%" PRId64 " us; probe at=%" PRId64 " us; since reset=%" PRId64 " us, since SPI=%" PRId64 " us; IRQ IO%d=%d",
             LCD_PIN_RST, gpio_get_level(LCD_PIN_RST), startup.reset_released_us,
             startup.bus_released_us, probe_us,
             startup.reset_released_us < 0 ? (int64_t)-1 : probe_us - startup.reset_released_us,
             startup.bus_released_us < 0 ? (int64_t)-1 : probe_us - startup.bus_released_us,
             LCD_PIN_TP_INT, gpio_get_level(LCD_PIN_TP_INT));
    if (startup.reset_released_us < 0 || startup.init_finished_us < startup.reset_released_us ||
        startup.bus_released_us < startup.init_finished_us ||
        gpio_get_level(LCD_PIN_RST) != 1 || gpio_get_level(LCD_PIN_SPI_CS) != 1) {
        ESP_LOGE(TAG, "LCD/TP initialization incomplete or RESET/CS not high; no I2C probe, no extra reset");
        publish_init_status(false, false, ESP_ERR_INVALID_STATE, 0);
        return ESP_ERR_INVALID_STATE;
    }
    ESP_LOGI(TAG, "initializing on shared bus: addr=0x%02X, SDA IO%d=%d, SCL IO%d=%d",
             TP_ADDRESS, LCD_PIN_SPI_SDA, gpio_get_level(LCD_PIN_SPI_SDA),
             LCD_PIN_SPI_SCL, gpio_get_level(LCD_PIN_SPI_SCL));
#if CONFIG_LCD_TOUCH_I2C_SELFTEST
    puts("TP_TEST_CONTEXT RGB_RUNNING");
    esp_err_t probe_err = touch_i2c_phase_probe(bus);
    if (probe_err != ESP_OK) return probe_err;
#endif
    i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = TP_ADDRESS,
        .scl_speed_hz = TP_BUS_HZ,
        .scl_wait_us = TP_SCL_WAIT_US,
    };
    err = i2c_master_bus_add_device(bus, &config, &s_device);
    if (err != ESP_OK) {
        publish_init_status(false, false, err, 0);
        return err;
    }
    uint8_t geometry[4] = {0};
    uint8_t misc = 0;
    uint8_t revision[4] = {0};
    bool own_isr_service = false;
    bool irq_added = false;
    const touch_lines_t probe_before = read_lines();
    const int64_t probe_start = esp_timer_get_time();
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        err = touch_bus_window_wait(0, TP_BUS_HZ);
        if (err == ESP_OK) err = i2c_master_probe(bus, TP_ADDRESS, 30);
        if (err == ESP_OK) break;
    }
    const uint32_t probe_elapsed = (uint32_t)(esp_timer_get_time() - probe_start);
    const touch_lines_t probe_after = read_lines();
    ESP_LOGI(VENDOR_TAG, "PROBE t_us=%" PRId64 " addr7=0x%02X rc=%s(0x%X) timeout_ms=30 total_us=%lu RESET=%d->%d CS=%d->%d INT=%d->%d SDA=%d->%d SCL=%d->%d",
             probe_start, TP_ADDRESS, esp_err_to_name(err), (unsigned)err, (unsigned long)probe_elapsed,
             probe_before.reset, probe_after.reset, probe_before.cs, probe_after.cs,
             probe_before.irq, probe_after.irq, probe_before.sda, probe_after.sda, probe_before.scl, probe_after.scl);
    publish_init_status(true, err == ESP_OK,
                        err == ESP_OK ? ESP_ERR_INVALID_STATE : err, 0);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "no touch response at 0x%02X: %s", TP_ADDRESS, esp_err_to_name(err));
        goto fail;
    }
    ESP_LOGI(TAG, "I2C address 0x%02X ACK (7-bit); verifying identity next", TP_ADDRESS);
    ESP_LOGI(TAG, "Protocol A STOP-separated read: 16-bit register, %uHz in RGB blanking, tBUF=5us, SCL wait=%uus; ACK checking ON; no shared reset", (unsigned)TP_BUS_HZ, (unsigned)TP_SCL_WAIT_US);
    err = wait_normal();
#if CONFIG_LCD_TOUCH_WAKE_FROM_POWERDOWN
    if (err == ESP_ERR_INVALID_STATE && s_wait_status_valid &&
        (s_wait_status == 0x03 || s_wait_status == 0x05 || s_wait_status == 0x06)) {
        err = wake_from_powerdown_once();
    }
#endif
    if (err != ESP_OK) goto fail;
    /* An ACK alone does not prove identity or a usable report stream. */
#if CONFIG_LCD_STRESS_TEST
    err = read_board_identity(geometry, revision, &misc);
#else
    err = read_identity("resolution", TP_REG_GEOMETRY, geometry, sizeof(geometry));
    if (err != ESP_OK) goto fail;
    err = read_identity("max contacts", 0x0009, &s_max_points, 1);
    if (err != ESP_OK) goto fail;
    err = read_identity("chip ID", TP_REG_CHIP_ID, &s_chip_id, 1);
    if (err != ESP_OK) goto fail;
    err = read_identity("capabilities", TP_REG_MISC, &misc, 1);
    if (err != ESP_OK) goto fail;
    err = read_identity("firmware revision", TP_REG_REVISION, revision, sizeof(revision));
    if (err != ESP_OK) goto fail;
    err = verify_identity(geometry, revision, misc);
#endif
    if (err != ESP_OK) goto fail;
    s_raw_width = ((uint16_t)(geometry[0] & 0x3F) << 8) | geometry[1];
    s_raw_height = ((uint16_t)(geometry[2] & 0x3F) << 8) | geometry[3];
    /* Identity fields have passed repeated readbacks. Follow
     * the vendor's F0 bit mask instead of rejecting an entire read-only byte.
     * No coordinate bypass: checksum, status, IRQ and bounds checks stay ON. */
    s_checksum = true;
    s_identity_trusted = supports_coordinate_checksum(misc);
    if (!s_identity_trusted) {
        ESP_LOGW(TAG, "F0=0x%02X: checksum support bit4 absent; no sampler or input publication", misc);
        err = ESP_ERR_INVALID_STATE;
        publish_init_status(true, true, err, TP_REG_MISC);
        goto fail;
    }
    if (misc == 0xFF) {
        ESP_LOGW(TAG, "F0=FF repeated consistently: reserved RO bits ignored per vendor mask; bit4=1; every report still requires a valid checksum");
    }
    if (s_chip_id == 0 || s_chip_id == 0xFF || s_raw_width < 2 || s_raw_height < 2 ||
        !s_max_points || s_max_points > TOUCH_MAX_POINTS) {
        ESP_LOGE(TAG, "unsupported identity: ID=%02X, geometry=%ux%u, contacts=%u",
                 s_chip_id, s_raw_width, s_raw_height, s_max_points);
        err = ESP_ERR_INVALID_RESPONSE;
        uint16_t failed = (s_chip_id == 0 || s_chip_id == 0xFF) ? TP_REG_CHIP_ID :
                          ((s_raw_width < 2 || s_raw_height < 2) ? TP_REG_GEOMETRY : 0x0009);
        publish_init_status(true, true, err, failed);
        goto fail;
    }

    portENTER_CRITICAL(&s_lock);
    s_init_status.identity_trusted = true;
    portEXIT_CRITICAL(&s_lock);

    /* Independent scan activity observation; a stationary counter is logged,
     * not diagnosed as damage. read_scan() checks Normal before each read. */
    uint16_t scan_before = 0, scan_after = 0;
    esp_err_t scan_first = read_scan(&scan_before);
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_err_t scan_second = read_scan(&scan_after);
    if (scan_first == ESP_OK && scan_second == ESP_OK) {
        printf("LCD SCAN before=%u after=%u\n", scan_before, scan_after);
        if (!scan_before && !scan_after) {
            /* Only repeat a full boot on three successful zero reads with
             * normal status and validated identity, never on a bus error. */
            uint16_t confirm = 0;
            vTaskDelay(pdMS_TO_TICKS(180));
            esp_err_t check = read_scan(&confirm);
            printf("LCD SCAN confirm=%u rc=%s retry_allowed=%d\n",
                   confirm, esp_err_to_name(check), retry_zero_scan);
            if (check == ESP_OK && !confirm && retry_zero_scan) {
                err = i2c_master_bus_rm_device(s_device);
                if (err != ESP_OK) return err;
                s_device = NULL;
                s_trace_initialization = false;
                return ESP_ERR_NOT_FINISHED;
            }
        }
        ESP_LOGI(TAG, "startup scan delta=%u over ~100ms", (uint16_t)(scan_after - scan_before));
    } else {
        ESP_LOGW(TAG, "startup scan checks: first=%s second=%s; runtime status checks remain enabled",
                 esp_err_to_name(scan_first), esp_err_to_name(scan_second));
    }

    s_trace_initialization = false;
    /* Input was configured before probe; arm edges only when sampling starts. */
    err = gpio_set_intr_type(LCD_PIN_TP_INT, GPIO_INTR_NEGEDGE);
    if (err != ESP_OK) goto fail;
    err = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    if (err == ESP_OK) {
        own_isr_service = true;
    } else if (err != ESP_ERR_INVALID_STATE) {
        goto fail;
    }
    err = gpio_isr_handler_add(LCD_PIN_TP_INT, touch_irq, NULL);
    if (err != ESP_OK) goto fail;
    irq_added = true;
    if (xTaskCreatePinnedToCoreWithCaps(touch_task, "touch", 6144, NULL, 7, &s_task,
                                        xPortGetCoreID(), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) != pdPASS) {
        err = ESP_ERR_NO_MEM;
        goto fail;
    }
    publish_init_status(true, true, s_identity_trusted ? ESP_OK : ESP_ERR_INVALID_RESPONSE,
                        s_identity_trusted ? 0 : TP_REG_MISC);
    vendor_init_result();
    ESP_LOGI(TAG, "sampler ready (trusted=%d): I2C=0x%02X, ID=0x%02X, FW=%02X.%02X.%02X.%02X, %ux%u, %u contacts, checksum=%d, IRQ IO%d=%d",
             s_identity_trusted,
             TP_ADDRESS, s_chip_id, revision[0], revision[1], revision[2], revision[3],
             s_raw_width, s_raw_height, s_max_points, s_checksum,
             LCD_PIN_TP_INT, gpio_get_level(LCD_PIN_TP_INT));
    return ESP_OK;

fail:
    gpio_intr_disable(LCD_PIN_TP_INT);
    portENTER_CRITICAL(&s_lock);
    s_init_status.error = err;
    /* Resource failures may not have passed through read_identity(). */
    if (!s_init_status.failed_register) s_init_status.failed_stage = s_io_stage;
    s_init_status.identity_trusted = false;
    portEXIT_CRITICAL(&s_lock);
    touch_init_status_t failure;
    touch_get_init_status(&failure);
    vendor_init_result();
    ESP_LOGW(TAG, "init stop reg=%04X phase=%u error=%s; first transfer failure reg=%04X phase=%u error=%s time=%luus",
             failure.failed_register, (unsigned)failure.failed_stage, esp_err_to_name(err),
             failure.first_failed_register, (unsigned)failure.first_failed_stage,
             esp_err_to_name(failure.first_transfer_error), (unsigned long)failure.first_failure_us);
    if ((failure.failed_stage == TOUCH_IO_ADDRESS || failure.failed_stage == TOUCH_IO_RECEIVE) &&
        (err == ESP_ERR_INVALID_RESPONSE || err == ESP_ERR_TIMEOUT)) {
        diagnose_repeated_status();
    }
    s_trace_initialization = false;
    if (irq_added) {
        gpio_isr_handler_remove(LCD_PIN_TP_INT);
    }
    if (own_isr_service) {
        gpio_uninstall_isr_service();
    }
    ESP_LOGW(TAG, "initialization failed: %s; display reset untouched", esp_err_to_name(err));
#if CONFIG_LCD_TOUCH_DIAGNOSTICS_ON_INIT_FAILURE
    s_diagnostic_only = true;
    if (xTaskCreate(touch_diagnostic_task, "touch_diag", 6144, NULL, 6, &s_task) == pdPASS) {
        /* Ownership moves from initialization to this single read-only task.
         * The original failure and unready snapshot remain visible to the UI. */
        return err;
    }
    s_diagnostic_only = false;
    ESP_LOGE(TAG, "could not start read-only touch diagnostics");
#endif
    i2c_master_bus_rm_device(s_device);
    s_device = NULL;
    return err;
}

void touch_get_init_status(touch_init_status_t *status)
{
    if (!status) {
        return;
    }
    portENTER_CRITICAL(&s_lock);
    *status = s_init_status;
    portEXIT_CRITICAL(&s_lock);
}

void touch_get_snapshot(touch_snapshot_t *snapshot)
{
    if (!snapshot) {
        return;
    }
    portENTER_CRITICAL(&s_lock);
    *snapshot = s_snapshot;
    portEXIT_CRITICAL(&s_lock);
    if (!snapshot_is_fresh(snapshot, esp_timer_get_time())) {
        snapshot->valid = false;
        snapshot->count = 0;
    }
}
