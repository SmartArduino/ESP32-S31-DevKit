#pragma once
#include "sdkconfig.h"
#if CONFIG_LCD_STRESS_TEST
#include "touch.h"

typedef enum { LOAD_BASE, LOAD_CPU, LOAD_RAM, LOAD_CLEAR } load_mode_t;

typedef struct {
    uint32_t irq, reports, downs, ups, gaps, max_gap_ms, dropped, bad, crc;
    uint32_t retries, recovered, failed_reports, repeated, repeat_misses;
    uint32_t ok, tx, rx, timeout, window, overrun, max_io_us;
    int64_t last_ok_us;
    esp_err_t last_bus_error;
    uint16_t last_reg, scan;
    uint8_t status;
    bool have_scan;
    uint32_t scan_same;
} stress_stats_t;

typedef struct {
    load_mode_t mode;
    bool running, load_failed;
    unsigned cpu[2];
    uint32_t seconds, report_hz, vs_late, vs_max_us, stalls;
    stress_stats_t tp;
} stress_view_t;

void stress_start(void);
void stress_phase_mark(const char *device, const char *phase);
void stress_select(load_mode_t mode);
void stress_tick(int64_t now, float vsync, float fps, float compose_ms, const touch_snapshot_t *sample);
const stress_view_t *stress_view(void);
void stress_stall(void);

/* Single touch producer, single UI consumer. */
void stress_irq(uint32_t count);
void stress_repeat(bool missed);
void stress_report_result(bool retried, bool published, bool failed);
/* Suppress only idle status reads during a burst of peripheral setup. */
void stress_config_busy(bool entering);
bool stress_config_active(void);
void stress_health(uint8_t status, uint16_t scan);
void stress_transfer(uint16_t reg, touch_io_stage_t stage, esp_err_t result, uint32_t elapsed, bool overrun);
void stress_report(const touch_snapshot_t *sample, esp_err_t decode_error);
bool stress_pop(touch_snapshot_t *sample);
#endif
