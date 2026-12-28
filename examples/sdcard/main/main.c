#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "driver/gpio.h"
#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "esps31_32_board.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"

#define MOUNT_POINT "/sdcard"
#define TEST_BYTES (4 * 1024 * 1024)

static const char *TAG = "sdcard";
static uint32_t s_buffer[8192] __attribute__((aligned(64)));

static bool pattern(unsigned offset, bool verify)
{
    uint32_t word = 0x9e3779b9u ^ offset;
    for (unsigned i = 0; i < sizeof(s_buffer) / sizeof(s_buffer[0]); ++i) {
        word = word * 1664525u + 1013904223u;
        if (!verify) {
            s_buffer[i] = word;
        } else if (s_buffer[i] != word) {
            ESP_LOGE(TAG, "verification failed at byte %u", offset + i * (unsigned)sizeof(word));
            return false;
        }
    }
    return true;
}

static bool transfer(int fd, bool reading, double *speed)
{
    int64_t elapsed = 0;
    for (unsigned offset = 0; offset < TEST_BYTES; offset += sizeof(s_buffer)) {
        if (!reading) {
            pattern(offset, false);
        }
        int64_t start = esp_timer_get_time();
        ssize_t count = reading ? read(fd, s_buffer, sizeof(s_buffer)) : write(fd, s_buffer, sizeof(s_buffer));
        elapsed += esp_timer_get_time() - start;
        if (count != sizeof(s_buffer)) {
            ESP_LOGE(TAG, "%s failed at byte %u (count=%d)", reading ? "read" : "write", offset, (int)count);
            return false;
        }
        if (reading && !pattern(offset, true)) {
            return false;
        }
    }
    if (!reading) {
        int64_t start = esp_timer_get_time();
        if (fsync(fd) != 0) {
            ESP_LOGE(TAG, "fsync failed: %s", strerror(errno));
            return false;
        }
        elapsed += esp_timer_get_time() - start;
    }
    *speed = elapsed > 0 ? (double)TEST_BYTES / elapsed : 0.0;
    return true;
}

static bool test_file(void)
{
    char path[sizeof(MOUNT_POINT "/T0000000.TMP")];
    int fd = -1;
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        snprintf(path, sizeof(path), MOUNT_POINT "/T%07lX.TMP", (unsigned long)(esp_random() & 0xfffffff));
        fd = open(path, O_CREAT | O_EXCL | O_RDWR, 0600);
        if (fd >= 0 || errno != EEXIST) {
            break;
        }
    }
    if (fd < 0) {
        ESP_LOGE(TAG, "create test file failed: %s", strerror(errno));
        return false;
    }
    double write_speed, read_speed;
    bool ok = transfer(fd, false, &write_speed);
    if (ok && lseek(fd, 0, SEEK_SET) != 0) {
        ESP_LOGE(TAG, "seek failed: %s", strerror(errno));
        ok = false;
    }
    if (ok && transfer(fd, true, &read_speed)) {
        ESP_LOGI(TAG, "4 MiB verified. write %.2f MB/s, read %.2f MB/s", write_speed, read_speed);
    } else {
        ok = false;
    }
    if (close(fd) != 0) {
        ESP_LOGE(TAG, "close failed: %s", strerror(errno));
        ok = false;
    }
    if (unlink(path) != 0) {
        ESP_LOGE(TAG, "remove %s failed: %s", path, strerror(errno));
        ok = false;
    }
    return ok;
}

void app_main(void)
{
    ESP_ERROR_CHECK(gpio_set_level(SD_PWR_EN_IO, 1));
    ESP_ERROR_CHECK(gpio_set_direction(SD_PWR_EN_IO, GPIO_MODE_OUTPUT));
    ESP_ERROR_CHECK(gpio_set_level(SD_PWR_EN_IO, 0));
    vTaskDelay(pdMS_TO_TICKS(100));

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_0;
    host.max_freq_khz = SDMMC_FREQ_DEFAULT;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 4;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    const esp_vfs_fat_mount_config_t mount = {.format_if_mount_failed = false, .max_files = 1};
    sdmmc_card_t *card = NULL;
    esp_err_t err = esp_vfs_fat_sdmmc_mount(MOUNT_POINT, &host, &slot, &mount, &card);
    if (err == ESP_OK) {
        sdmmc_card_print_info(stdout, card);
        bool verified = test_file();
        err = esp_vfs_fat_sdcard_unmount(MOUNT_POINT, card);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "unmount failed: %s", esp_err_to_name(err));
            return;
        }
        ESP_LOGI(TAG, "%s. Card unmounted", verified ? "Test complete" : "Test failed");
    } else {
        ESP_LOGE(TAG, "mount failed: %s", esp_err_to_name(err));
    }
    ESP_ERROR_CHECK(gpio_set_level(SD_PWR_EN_IO, 1));
}
