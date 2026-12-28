/* TF card stress test over SDMMC0. GPIO14 is active low; card detect is not routed. */
#include "sdkconfig.h"
#if CONFIG_LCD_STRESS_TEST
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/gpio.h"
#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

#include "sd_test.h"
#include "lcd_board.h"

static const char *TAG = "sd_test";
#define SD_MOUNT_POINT "/sdcard"
#define SD_BENCH_BYTES (4 * 1024 * 1024)

/* FatFs and SDMMC DMA work buffer in internal RAM. */
static uint8_t s_buf[32 * 1024] __attribute__((aligned(64)));

static esp_err_t sd_power_on(void)
{
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << SD_PWR_EN_IO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gpio_config failed: %s", esp_err_to_name(err));
        return err;
    }
    /* P-channel MOSFET: low gate = card rail on. */
    gpio_set_level(SD_PWR_EN_IO, 0);
    ESP_LOGI(TAG, "card power on (IO%d low)", SD_PWR_EN_IO);
    /* Let the rail and the card's own power-on reset settle. */
    vTaskDelay(pdMS_TO_TICKS(100));
    return ESP_OK;
}

static double mb_per_second(size_t bytes, int64_t us)
{
    return us > 0 ? (bytes / 1e6) / (us / 1e6) : 0.0;
}

#include <stdatomic.h>
#include "esp_random.h"

/* Separate from the legacy sector benchmark. Use only a new, bounded FAT
 * file and never format, truncate an existing file or access raw sectors. */
static atomic_bool s_requested;
static portMUX_TYPE s_sd_lock = portMUX_INITIALIZER_UNLOCKED;
static sd_stress_stats_t s_sd;

sd_stress_stats_t sd_stress_stats(void)
{
    portENTER_CRITICAL(&s_sd_lock);
    sd_stress_stats_t copy = s_sd;
    portEXIT_CRITICAL(&s_sd_lock);
    return copy;
}

static void publish_sd(sd_stress_stats_t *st, sd_phase_t phase)
{
    st->phase = phase;
    portENTER_CRITICAL(&s_sd_lock);
    s_sd = *st;
    portEXIT_CRITICAL(&s_sd_lock);
}

void sd_stress_enable(bool enabled) { atomic_store(&s_requested, enabled); }
void sd_stress_toggle(void) { sd_stress_enable(!atomic_load(&s_requested)); }

/* Each word depends on the pass and file position, including sector order. */
static bool sd_pattern(unsigned round, unsigned offset, bool verify)
{
    uint32_t value = (round + 1u) * 0x9e3779b9u ^ offset;
    for (unsigned i = 0; i < sizeof(s_buf); i += 4) {
        value = value * 1664525u + 1013904223u;
        if (verify) {
            uint32_t actual;
            memcpy(&actual, s_buf + i, 4);
            if (actual != value) {
                printf("SD verify error offset=%u expected=%08lx got=%08lx\n",
                       offset + i, (unsigned long)value, (unsigned long)actual);
                return false;
            }
        } else {
            memcpy(s_buf + i, &value, 4);
        }
    }
    return true;
}

static const char *sd_pass(int fd, sd_stress_stats_t *st, bool reading)
{
    if (lseek(fd, 0, SEEK_SET) != 0) return "SEEK";
    publish_sd(st, reading ? SD_READING : SD_WRITING);
    int64_t elapsed = 0;
    for (unsigned off = 0; off < SD_BENCH_BYTES; off += sizeof(s_buf)) {
        if (!atomic_load(&s_requested)) return NULL;
        if (!reading) sd_pattern(st->rounds, off, false);
        int64_t start = esp_timer_get_time();
        ssize_t n = reading ? read(fd, s_buf, sizeof(s_buf)) : write(fd, s_buf, sizeof(s_buf));
        elapsed += esp_timer_get_time() - start;
        if (n != sizeof(s_buf)) return reading ? "READ" : "WRITE";
        if (reading && !sd_pattern(st->rounds, off, true)) return "VERIFY";
    }
    if (!reading) {
        int64_t start = esp_timer_get_time();
        if (fsync(fd) != 0) return "SYNC";
        elapsed += esp_timer_get_time() - start;
        st->write_mbs = mb_per_second(SD_BENCH_BYTES, elapsed);
    } else {
        st->read_mbs = mb_per_second(SD_BENCH_BYTES, elapsed);
        ++st->rounds;
        printf("SD round=%u file_MiB=4 write_MBps=%.2f read_MBps=%.2f verify=OK\n",
               st->rounds, (double)st->write_mbs, (double)st->read_mbs);
    }
    return NULL;
}

static const char *sd_session(sd_stress_stats_t *st)
{
    publish_sd(st, SD_MOUNT);
    if (sd_power_on() != ESP_OK) return "POWER";
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_0;
    host.max_freq_khz = SDMMC_FREQ_DEFAULT;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 4;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    esp_vfs_fat_sdmmc_mount_config_t cfg = { .format_if_mount_failed = false, .max_files = 2 };
    sdmmc_card_t *card = NULL;
    esp_err_t err = esp_vfs_fat_sdmmc_mount(SD_MOUNT_POINT, &host, &slot, &cfg, &card);
    if (err != ESP_OK) {
        printf("SD mount failed rc=%s\n", esp_err_to_name(err));
        return "MOUNT";
    }
    const char *failure = NULL;
    uint64_t total, available;
    char path[40];
    int fd = -1;
    if (esp_vfs_fat_info(SD_MOUNT_POINT, &total, &available) != ESP_OK) failure = "SPACE";
    else if (available < SD_BENCH_BYTES + 65536) failure = "FULL";
    if (!failure && atomic_load(&s_requested)) {
        snprintf(path, sizeof(path), SD_MOUNT_POINT "/T%07lX.TMP", (unsigned long)(esp_random() & 0xfffffff));
        fd = open(path, O_CREAT | O_EXCL | O_RDWR, 0600);
        if (fd < 0) failure = "CREATE";
        else printf("SD temporary=%s slot=0 width=4 max_kHz=%d\n", path, host.max_freq_khz);
    }
    while (fd >= 0 && !failure && atomic_load(&s_requested)) {
        failure = sd_pass(fd, st, false);
        if (!failure && atomic_load(&s_requested)) failure = sd_pass(fd, st, true);
    }
    if (failure) printf("SD stage=%s errno=%d\n", failure, errno);
    publish_sd(st, SD_STOPPING);
    if (fd >= 0) {
        if (close(fd) && !failure) failure = "CLOSE";
        if (unlink(path)) {
            printf("SD cleanup failed path=%s errno=%d\n", path, errno);
            if (!failure) failure = "DELETE";
        }
    }
    if (esp_vfs_fat_sdcard_unmount(SD_MOUNT_POINT, card) != ESP_OK && !failure) failure = "UNMOUNT";
    return failure;
}

static void sd_worker(void *arg)
{
    sd_stress_stats_t st = {0};
    for (;;) {
        while (!atomic_load(&s_requested)) vTaskDelay(pdMS_TO_TICKS(40));
        st = (sd_stress_stats_t){.errors = st.errors};
        st.failure = sd_session(&st);
        if (st.failure) {
            ++st.errors;
            atomic_store(&s_requested, false);
        }
        publish_sd(&st, st.failure ? SD_FAILED : SD_IDLE);
        printf("SD stopped rounds=%u errors=%u result=%s\n", st.rounds, st.errors,
               st.failure ? st.failure : "OK");
    }
}

esp_err_t sd_stress_start(void)
{
    if (xTaskCreate(sd_worker, "sd_stress", 6144, NULL, 4, NULL) == pdPASS) return ESP_OK;
    sd_stress_stats_t failed = {.errors = 1, .failure = "TASK"};
    publish_sd(&failed, SD_FAILED);
    return ESP_ERR_NO_MEM;
}
#endif
