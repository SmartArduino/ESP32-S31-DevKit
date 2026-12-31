#pragma once
#include <stdbool.h>
#include <math.h>
#include "vendor/cJSON.h"

static bool parse_reading(const char *line, int *value)
{
    cJSON *root = cJSON_ParseWithOpts(line, NULL, true);
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, "value");
    bool valid = cJSON_IsNumber(item) && isfinite(item->valuedouble)
                 && item->valuedouble >= 0 && item->valuedouble <= 100
                 && item->valuedouble == item->valueint;
    if (valid) *value = item->valueint;
    cJSON_Delete(root);
    return valid;
}
