#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esps31_32_board.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#ifndef CONFIG_ESPS31_WIFI_PASSWORD
#define CONFIG_ESPS31_WIFI_PASSWORD ""
#endif

#define MAX_SCAN_RECORDS 16
#define MAX_RETRIES 5

static const char *TAG = "wifi_sta";
static const char s_ssid[] = CONFIG_ESPS31_WIFI_SSID;
static const char s_password[] = CONFIG_ESPS31_WIFI_PASSWORD;
static unsigned s_retries;
static wifi_ap_record_t s_aps[MAX_SCAN_RECORDS];

static esp_err_t scan_networks(void)
{
    ESP_LOGI(TAG, "Scanning 2.4 GHz access points");
    esp_err_t err = esp_wifi_scan_start(NULL, true);
    if (err != ESP_OK) {
        return err;
    }

    uint16_t total = 0;
    uint16_t count = MAX_SCAN_RECORDS;
    err = esp_wifi_scan_get_ap_num(&total);
    if (err == ESP_OK) {
        err = esp_wifi_scan_get_ap_records(&count, s_aps);
    }
    if (err != ESP_OK) {
        esp_wifi_clear_ap_list();
        return err;
    }

    ESP_LOGI(TAG, "Scan complete: %u found, %u shown", total, count);
    for (unsigned i = 0; i < count; ++i) {
        const wifi_ap_record_t *ap = &s_aps[i];
        ESP_LOGI(TAG, "%2u  ch=%-2u  RSSI=%3d dBm  ssid=%.32s",
                 i + 1, ap->primary, ap->rssi, (const char *)ap->ssid);
    }
    return ESP_OK;
}

static void on_station_event(void *arg, esp_event_base_t base, int32_t id, void *event_data)
{
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = event_data;
        s_retries = 0;
        ESP_LOGI(TAG, "IPv4 address: " IPSTR, IP2STR(&event->ip_info.ip));
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *event = event_data;
        if (s_retries == MAX_RETRIES) {
            ESP_LOGW(TAG, "Retry limit reached (reason %u). Check SSID/password and reset.", event->reason);
            return;
        }
        ESP_LOGW(TAG, "Disconnected (reason %u), reconnecting %u/%u", event->reason, ++s_retries, MAX_RETRIES);
        esp_err_t err = esp_wifi_connect();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Reconnect could not start: %s", esp_err_to_name(err));
        }
    }
}

static esp_err_t connect_station(void)
{
    wifi_config_t config = {
        .sta = {
            .threshold.authmode = WIFI_AUTH_WPA2_PSK,
            .sae_pwe_h2e = WPA3_SAE_PWE_BOTH,
        },
    };
    if (sizeof(s_ssid) - 1 > sizeof(config.sta.ssid) ||
        sizeof(s_password) - 1 < 8 || sizeof(s_password) > sizeof(config.sta.password)) {
        ESP_LOGE(TAG, "Set an SSID up to 32 bytes and a passphrase of 8 to 63 bytes in menuconfig");
        return ESP_ERR_INVALID_ARG;
    }
    memcpy(config.sta.ssid, s_ssid, sizeof(s_ssid) - 1);
    memcpy(config.sta.password, s_password, sizeof(s_password) - 1);
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, on_station_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_station_event, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &config));
    ESP_LOGI(TAG, "Joining %s", s_ssid);
    return esp_wifi_connect();
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(esp_netif_create_default_wifi_sta() ? ESP_OK : ESP_ERR_NO_MEM);

    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&config));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_LOGI(TAG, "%s Wi-Fi STA ready", ESPS31_32_BOARD_NAME);
    ESP_ERROR_CHECK(scan_networks());

    if (s_ssid[0] != '\0') {
        esp_err_t err = connect_station();
        if (err == ESP_OK) {
            return;
        }
        ESP_LOGE(TAG, "Connection setup failed: %s", esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "Scan-only mode. Set the SSID and password in menuconfig to join an AP.");
    }
    ESP_ERROR_CHECK(esp_wifi_stop());
}
