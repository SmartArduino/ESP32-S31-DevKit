#pragma once

#include "esp_err.h"

/* Call from app_main only. Starts a WPA2 hotspot without waiting for clients.
 * Repeated calls after a successful start are harmless. NVS is never erased. */
esp_err_t wifi_ap_start(void);
