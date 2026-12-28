#pragma once

#include "esp_err.h"
#include "sdkconfig.h"
#if CONFIG_LCD_STRESS_TEST
#include <stdbool.h>
typedef enum { SD_IDLE, SD_MOUNT, SD_WRITING, SD_READING, SD_STOPPING, SD_FAILED } sd_phase_t;
typedef struct {
    sd_phase_t phase;
    unsigned rounds, errors;
    float write_mbs, read_mbs;
    const char *failure;
} sd_stress_stats_t;

esp_err_t sd_stress_start(void);
void sd_stress_enable(bool enabled);
void sd_stress_toggle(void);
sd_stress_stats_t sd_stress_stats(void);
#endif
