#include "stress.h"
#if CONFIG_LCD_STRESS_TEST
#include <stdatomic.h>
#include <stdlib.h>
#include <stdio.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "touch_bus_window.h"

enum { QUEUE_SIZE = 16, RAM_WORDS = 65536 };
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static stress_stats_t s_stats;
static touch_snapshot_t s_queue[QUEUE_SIZE];
static unsigned s_head, s_count;
static uint32_t s_contacts, s_ignore;
static int64_t s_last_report;
static stress_view_t s_view;
static atomic_int s_mode;
static volatile uint32_t s_result[2];
static int64_t s_start, s_tick;
static uint32_t s_idle[2], s_reports;

void stress_irq(uint32_t count)
{
    portENTER_CRITICAL(&s_lock);
    s_stats.irq += count;
    portEXIT_CRITICAL(&s_lock);
}

static atomic_int s_config_users;
void stress_config_busy(bool entering)
{
    atomic_fetch_add(&s_config_users, entering ? 1 : -1);
}

bool stress_config_active(void)
{
    return atomic_load(&s_config_users) > 0;
}

void stress_repeat(bool missed)
{
    portENTER_CRITICAL(&s_lock);
    ++s_stats.repeated;
    if (missed) ++s_stats.repeat_misses;
    portEXIT_CRITICAL(&s_lock);
}

void stress_report_result(bool retried, bool published, bool failed)
{
    portENTER_CRITICAL(&s_lock);
    if (retried) {
        ++s_stats.retries;
        if (published) ++s_stats.recovered;
    }
    if (failed) ++s_stats.failed_reports;
    portEXIT_CRITICAL(&s_lock);
}

void stress_health(uint8_t status, uint16_t scan)
{
    portENTER_CRITICAL(&s_lock);
    s_stats.status = status;
    if (!status) {
        if (s_stats.have_scan && s_stats.scan == scan) ++s_stats.scan_same;
        else s_stats.scan_same = 0;
        s_stats.scan = scan;
        s_stats.have_scan = true;
    }
    portEXIT_CRITICAL(&s_lock);
}

void stress_transfer(uint16_t reg, touch_io_stage_t stage, esp_err_t result, uint32_t elapsed, bool overrun)
{
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    if (stage == TOUCH_IO_NONE) {
        ++s_stats.window;
    } else if (result != ESP_OK) {
        if (stage == TOUCH_IO_ADDRESS) ++s_stats.tx;
        else ++s_stats.rx;
        if (result == ESP_ERR_TIMEOUT) ++s_stats.timeout;
        s_stats.last_bus_error = result;
        s_stats.last_reg = reg;
    } else {
        ++s_stats.ok;
        s_stats.last_ok_us = now;
    }
    if (elapsed > s_stats.max_io_us) s_stats.max_io_us = elapsed;
    if (overrun) ++s_stats.overrun;
    portEXIT_CRITICAL(&s_lock);
}

void stress_report(const touch_snapshot_t *sample, esp_err_t decode_error)
{
    portENTER_CRITICAL(&s_lock);
    if (decode_error != ESP_OK) ++s_stats.bad;
    if (decode_error == ESP_ERR_INVALID_CRC) ++s_stats.crc;
    if (sample) {
        uint32_t mask = 0;
        for (unsigned i = 0; i < sample->count; ++i) mask |= 1U << sample->points[i].id;
        /* CLEAR must not leave an unmatched UP when its finger lifts. */
        s_ignore &= mask;
        mask &= ~s_ignore;
        ++s_stats.reports;
        s_stats.downs += __builtin_popcount(mask & ~s_contacts);
        s_stats.ups += __builtin_popcount(s_contacts & ~mask);
        if (s_contacts && s_last_report) {
            uint32_t gap = (sample->sampled_us - s_last_report) / 1000;
            if (gap > s_stats.max_gap_ms) s_stats.max_gap_ms = gap;
            if (gap >= 100) ++s_stats.gaps;
        }
        s_last_report = sample->sampled_us;
        s_contacts = mask;
        if (s_count == QUEUE_SIZE) {
            s_head = (s_head + 1) % QUEUE_SIZE;
            --s_count;
            ++s_stats.dropped;
        }
        s_queue[(s_head + s_count++) % QUEUE_SIZE] = *sample;
    }
    portEXIT_CRITICAL(&s_lock);
}

bool stress_pop(touch_snapshot_t *sample)
{
    portENTER_CRITICAL(&s_lock);
    bool available = s_count != 0;
    if (available) {
        *sample = s_queue[s_head];
        s_head = (s_head + 1) % QUEUE_SIZE;
        --s_count;
    }
    portEXIT_CRITICAL(&s_lock);
    return available;
}

static void load_task(void *arg)
{
    volatile uint32_t *ram = arg;
    unsigned core = xPortGetCoreID();
    uint32_t x = core + 1, pos = 0;
    for (;;) {
        int mode = atomic_load(&s_mode);
        if (mode == LOAD_BASE) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        /* Bound the busy period, allow idle/WDT service, never mask IRQs.
         * RAM mode churns a private working set larger than the data cache. */
        int64_t until = esp_timer_get_time() + 9000;
        do {
            for (unsigned i = 0; i < 512; ++i) {
                x ^= x << 13;
                x ^= x >> 17;
                x ^= x << 5;
                if (mode == LOAD_RAM && ram && (i & 3) == 0) {
                    ram[pos] ^= x;
                    pos = (pos + 1) % RAM_WORDS;
                }
            }
            s_result[core] = x;
        } while (esp_timer_get_time() < until);
        vTaskDelay(1);
    }
}

static uint32_t idle_time(unsigned core)
{
    TaskStatus_t info;
    vTaskGetInfo(xTaskGetIdleTaskHandleForCore(core), &info, pdFALSE, eInvalid);
    return info.ulRunTimeCounter;
}

void stress_phase_mark(const char *device, const char *phase)
{
    portENTER_CRITICAL(&s_lock);
    stress_stats_t t = s_stats;
    portEXIT_CRITICAL(&s_lock);
    printf("%s phase=%s time_ms=%lld tp_ok=%u tx=%u rx=%u timeout=%u bad=%u win=%u over=%u\n",
           device, phase, (long long)(esp_timer_get_time() / 1000), (unsigned)t.ok, (unsigned)t.tx,
           (unsigned)t.rx, (unsigned)t.timeout, (unsigned)t.bad, (unsigned)t.window, (unsigned)t.overrun);
}

void stress_start(void)
{
    for (unsigned i = 0; i < CONFIG_FREERTOS_NUMBER_OF_CORES; ++i) {
        void *ram = heap_caps_calloc(RAM_WORDS, sizeof(uint32_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!ram) s_view.load_failed = true;
        if (xTaskCreatePinnedToCore(load_task, "lcd_load", 3072, ram, 2, NULL, i) != pdPASS) {
            free(ram);
            s_view.load_failed = true;
        }
        s_idle[i] = idle_time(i);
    }
    s_start = s_tick = esp_timer_get_time();
    s_view.running = true;
    stress_select(LOAD_RAM);
}

void stress_select(load_mode_t mode)
{
    if (mode == LOAD_CLEAR) {
        portENTER_CRITICAL(&s_lock);
        s_stats = (stress_stats_t){.last_ok_us = s_stats.last_ok_us};
        s_ignore |= s_contacts;
        s_contacts = 0;
        s_last_report = 0;
        portEXIT_CRITICAL(&s_lock);
        touch_bus_window_stats(NULL, NULL, true);
        s_view.stalls = s_reports = 0;
        s_start = esp_timer_get_time();
        puts("STRESS CLEAR");
        return;
    }
    s_view.mode = mode;
    atomic_store(&s_mode, mode);
    printf("STRESS mode=%s load_failed=%d\n",
           mode == LOAD_RAM ? "CPU+RAM" : mode == LOAD_CPU ? "CPU" : "BASE", s_view.load_failed);
}

const stress_view_t *stress_view(void) { return &s_view; }
void stress_stall(void) { ++s_view.stalls; }

void stress_tick(int64_t now, float vsync, float fps, float compose_ms, const touch_snapshot_t *sample)
{
    portENTER_CRITICAL(&s_lock);
    s_view.tp = s_stats;
    portEXIT_CRITICAL(&s_lock);
    touch_bus_window_stats(&s_view.vs_late, &s_view.vs_max_us, false);
    s_view.seconds = (now - s_start) / 1000000;
    int64_t dt = now - s_tick;
    if (dt < 1000000) return;
    for (unsigned i = 0; i < CONFIG_FREERTOS_NUMBER_OF_CORES; ++i) {
        uint32_t idle = idle_time(i), delta = idle - s_idle[i];
        s_idle[i] = idle;
        s_view.cpu[i] = delta >= dt ? 0 : 100 - delta * 100ULL / dt;
    }
    const stress_stats_t *t = &s_view.tp;
    s_view.report_hz = ((t->reports - s_reports) * 1000000ULL + dt / 2) / dt;
    s_reports = t->reports;
    s_tick = now;
    printf("STRESS t=%u mode=%d cpu=%u/%u vs=%.2f fps=%.2f draw_ms=%.2f vs_late=%u max_us=%u stall=%u "
           "ready=%d points=%u irq=%u reports=%u hz=%u down=%u up=%u gaps=%u max_gap_ms=%u qdrop=%u bad=%u crc=%u "
           "i2c_ok=%u tx=%u rx=%u timeout=%u window=%u over=%u max_io_us=%u last_err=0x%x reg=0x%x ok_age_ms=%lld status=0x%x scan=%d same=%u retry=%u recovered=%u failed_reports=%u repeat=%u repeat_miss=%u\n",
           (unsigned)s_view.seconds, s_view.mode, s_view.cpu[0], s_view.cpu[1], vsync, fps, compose_ms,
           (unsigned)s_view.vs_late, (unsigned)s_view.vs_max_us, (unsigned)s_view.stalls,
           sample->ready, sample->count, (unsigned)t->irq, (unsigned)t->reports, (unsigned)s_view.report_hz,
           (unsigned)t->downs, (unsigned)t->ups, (unsigned)t->gaps, (unsigned)t->max_gap_ms,
           (unsigned)t->dropped, (unsigned)t->bad, (unsigned)t->crc, (unsigned)t->ok, (unsigned)t->tx, (unsigned)t->rx,
           (unsigned)t->timeout, (unsigned)t->window, (unsigned)t->overrun, (unsigned)t->max_io_us,
           (unsigned)t->last_bus_error, t->last_reg, (long long)(t->last_ok_us ? (now - t->last_ok_us) / 1000 : -1),
           t->status, t->have_scan ? (int)t->scan : -1, (unsigned)t->scan_same,
           (unsigned)t->retries, (unsigned)t->recovered, (unsigned)t->failed_reports,
           (unsigned)t->repeated, (unsigned)t->repeat_misses);
}
#endif
