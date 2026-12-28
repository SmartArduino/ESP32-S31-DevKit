/* SoftAP integration based on ESP-IDF's public-domain Wi-Fi softAP example. */
#include "wifi_ap.h"

#include <stdbool.h>
#include <string.h>

#include "sdkconfig.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "nvs_flash.h"

static const char *TAG = "wifi_ap";
static bool s_started;

static void wifi_ap_event_handler(void *arg, esp_event_base_t base,
                                  int32_t id, void *data)
{
    esp_netif_t *netif = arg;

    if (base == WIFI_EVENT) {
        switch (id) {
        case WIFI_EVENT_AP_START: {
            esp_netif_ip_info_t info;
            esp_err_t err = esp_netif_get_ip_info(netif, &info);
            ESP_LOGI(TAG, "Hotspot ready: SSID=%s, channel=%d, max clients=%d",
                     CONFIG_LCD_WIFI_AP_SSID, CONFIG_LCD_WIFI_AP_CHANNEL,
                     CONFIG_LCD_WIFI_AP_MAX_CONNECTIONS);
            if (err == ESP_OK) {
                ESP_LOGI(TAG, "AP IP: " IPSTR ", netmask: " IPSTR,
                         IP2STR(&info.ip), IP2STR(&info.netmask));
            } else {
                ESP_LOGW(TAG, "Cannot read AP IP: %s", esp_err_to_name(err));
            }
            ESP_LOGI(TAG, "Local hotspot only; no Internet forwarding");
            break;
        }
        case WIFI_EVENT_AP_STOP:
            ESP_LOGI(TAG, "Hotspot stopped");
            break;
        case WIFI_EVENT_AP_STACONNECTED: {
            const wifi_event_ap_staconnected_t *event = data;
            ESP_LOGI(TAG, "Client " MACSTR " joined, AID=%d",
                     MAC2STR(event->mac), event->aid);
            break;
        }
        case WIFI_EVENT_AP_STADISCONNECTED: {
            const wifi_event_ap_stadisconnected_t *event = data;
            ESP_LOGI(TAG, "Client " MACSTR " left, AID=%d, reason=%d",
                     MAC2STR(event->mac), event->aid, event->reason);
            break;
        }
        default:
            break;
        }
    } else if (base == IP_EVENT && id == IP_EVENT_ASSIGNED_IP_TO_CLIENT) {
        const ip_event_assigned_ip_to_client_t *event = data;
        if (event->esp_netif == netif) {
            ESP_LOGI(TAG, "DHCP: client " MACSTR " assigned " IPSTR,
                     MAC2STR(event->mac), IP2STR(&event->ip));
        }
    }
}

esp_err_t wifi_ap_start(void)
{
    if (s_started) {
        return ESP_OK;
    }

    const char *ssid = CONFIG_LCD_WIFI_AP_SSID;
    const char *password = CONFIG_LCD_WIFI_AP_PASSWORD;
    const size_t ssid_len = strlen(ssid);
    const size_t password_len = strlen(password);
    if (ssid_len == 0 || ssid_len > 32 || password_len < 8 || password_len > 63) {
        ESP_LOGE(TAG, "Invalid hotspot config: SSID must be 1..32 bytes, password 8..63 bytes");
        return ESP_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < password_len; ++i) {
        if ((unsigned char)password[i] < 0x20 || (unsigned char)password[i] > 0x7e) {
            ESP_LOGE(TAG, "Hotspot password must contain printable ASCII only");
            return ESP_ERR_INVALID_ARG;
        }
    }

    esp_err_t ret = nvs_flash_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "NVS init failed: %s; existing NVS has NOT been erased",
                 esp_err_to_name(ret));
        return ret;
    }
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "network stack init failed");

    bool own_event_loop = false;
    bool wifi_initialized = false;
    esp_netif_t *netif = NULL;
    esp_event_handler_instance_t wifi_events = NULL;
    esp_event_handler_instance_t ip_events = NULL;

    ret = esp_event_loop_create_default();
    if (ret == ESP_OK) {
        own_event_loop = true;
    } else if (ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "event loop init failed: %s", esp_err_to_name(ret));
        return ret;
    }

    /* Equivalent to esp_netif_create_default_wifi_ap(), but check each step
     * instead of letting that helper's asserts abort the LCD application. */
    esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_WIFI_AP();
    netif = esp_netif_new(&netif_cfg);
    if (!netif) {
        ret = ESP_ERR_NO_MEM;
        ESP_LOGE(TAG, "AP network interface allocation failed");
        goto fail;
    }
    ESP_GOTO_ON_ERROR(esp_netif_attach_wifi_ap(netif), fail, TAG, "AP attach failed");
    ESP_GOTO_ON_ERROR(esp_wifi_set_default_wifi_ap_handlers(), fail, TAG,
                      "default AP handlers failed");

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_GOTO_ON_ERROR(esp_wifi_init(&init_cfg), fail, TAG, "Wi-Fi driver init failed");
    wifi_initialized = true;
    ESP_GOTO_ON_ERROR(esp_event_handler_instance_register(
                          WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_ap_event_handler,
                          netif, &wifi_events), fail, TAG, "Wi-Fi events failed");
    ESP_GOTO_ON_ERROR(esp_event_handler_instance_register(
                          IP_EVENT, IP_EVENT_ASSIGNED_IP_TO_CLIENT, wifi_ap_event_handler,
                          netif, &ip_events), fail, TAG, "DHCP events failed");

    wifi_config_t config = {
        .ap = {
            .channel = CONFIG_LCD_WIFI_AP_CHANNEL,
            .max_connection = CONFIG_LCD_WIFI_AP_MAX_CONNECTIONS,
            .authmode = WIFI_AUTH_WPA2_PSK,
            .pmf_cfg = {.required = false},
        },
    };
    memcpy(config.ap.ssid, ssid, ssid_len);
    config.ap.ssid_len = ssid_len;
    memcpy(config.ap.password, password, password_len);

    /* Hotspot configuration comes from this project, not stale NVS settings. */
    ESP_GOTO_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), fail, TAG,
                      "Wi-Fi storage config failed");
    ESP_GOTO_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_AP), fail, TAG, "AP mode failed");
    ESP_GOTO_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &config), fail, TAG,
                      "AP config failed");
    ESP_GOTO_ON_ERROR(esp_wifi_start(), fail, TAG, "AP start failed");
    s_started = true;
    return ESP_OK;

fail:
    /* Never tear down a pre-existing event loop or the shared TCP/IP stack. */
    if (wifi_initialized) {
        esp_wifi_stop();
    }
    if (ip_events) {
        esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_ASSIGNED_IP_TO_CLIENT,
                                              ip_events);
    }
    if (wifi_events) {
        esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_events);
    }
    if (wifi_initialized) {
        esp_wifi_deinit();
    }
    if (netif) {
        esp_netif_destroy_default_wifi(netif);
    }
    if (own_event_loop) {
        esp_event_loop_delete_default();
    }
    return ret;
}
