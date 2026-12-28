#include <inttypes.h>
#include <stdatomic.h>
#include <unistd.h>

#include "esp_bt.h"
#include "esp_bt_device.h"
#include "esp_bt_main.h"
#include "esp_gap_bt_api.h"
#include "esp_log.h"
#include "esp_spp_api.h"
#include "esps31_32_board.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

static const char *TAG = "bt_spp";
static const char s_name[] = ESPS31_32_BOARD_NAME " SPP";
static atomic_bool s_active;

static void set_discoverable(bool enabled)
{
    esp_err_t err = esp_bt_gap_set_scan_mode(enabled ? ESP_BT_CONNECTABLE : ESP_BT_NON_CONNECTABLE,
                                            enabled ? ESP_BT_GENERAL_DISCOVERABLE : ESP_BT_NON_DISCOVERABLE);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Set scan mode failed: %s", esp_err_to_name(err));
    }
}

static void echo_task(void *param)
{
    int fd = (int)(intptr_t)param;
    uint8_t buffer[256];
    for (;;) {
        /* The ESP-IDF SPP VFS returns zero while the link has no data queued. */
        ssize_t received = read(fd, buffer, sizeof(buffer));
        if (received < 0) {
            break;
        }
        if (received == 0) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }

        ssize_t sent = 0;
        while (sent < received) {
            ssize_t count = write(fd, buffer + sent, received - sent);
            if (count <= 0) {
                break;
            }
            sent += count;
        }
        if (sent != received) {
            ESP_LOGW(TAG, "Echo stopped after %d of %d bytes", (int)sent, (int)received);
            close(fd);
            break;
        }
        ESP_LOGI(TAG, "Echoed %d bytes", (int)sent);
        vTaskDelay(pdMS_TO_TICKS(1));
    }

    atomic_store(&s_active, false);
    set_discoverable(true);
    vTaskDelete(NULL);
}

static void on_spp_event(esp_spp_cb_event_t event, esp_spp_cb_param_t *param)
{
    switch (event) {
    case ESP_SPP_INIT_EVT:
        if (param->init.status == ESP_SPP_SUCCESS) {
            ESP_ERROR_CHECK_WITHOUT_ABORT(esp_spp_vfs_register());
        } else {
            ESP_LOGE(TAG, "SPP initialization failed: %d", param->init.status);
        }
        break;
    case ESP_SPP_VFS_REGISTER_EVT:
        if (param->vfs_register.status == ESP_SPP_SUCCESS) {
            ESP_ERROR_CHECK_WITHOUT_ABORT(esp_spp_start_srv(ESP_SPP_SEC_AUTHENTICATE | ESP_SPP_SEC_ENCRYPT,
                                                           ESP_SPP_ROLE_SLAVE, 0, "ESPS31-Echo"));
        } else {
            ESP_LOGE(TAG, "SPP VFS registration failed: %d", param->vfs_register.status);
        }
        break;
    case ESP_SPP_START_EVT:
        if (param->start.status == ESP_SPP_SUCCESS) {
            set_discoverable(true);
            ESP_LOGI(TAG, "Discoverable as %s, RFCOMM channel=%u", s_name, param->start.scn);
        } else {
            ESP_LOGE(TAG, "SPP server start failed: %d", param->start.status);
        }
        break;
    case ESP_SPP_SRV_OPEN_EVT:
        if (param->srv_open.status != ESP_SPP_SUCCESS) {
            ESP_LOGW(TAG, "SPP open failed: %d", param->srv_open.status);
            break;
        }
        if (atomic_exchange(&s_active, true)) {
            ESP_ERROR_CHECK_WITHOUT_ABORT(esp_spp_disconnect(param->srv_open.handle));
            break;
        }
        set_discoverable(false);
        ESP_LOGI(TAG, "SPP client connected, handle=%" PRIu32, param->srv_open.handle);
        if (xTaskCreate(echo_task, "spp_echo", 4096, (void *)(intptr_t)param->srv_open.fd, 4, NULL) != pdPASS) {
            ESP_LOGE(TAG, "Could not start echo task");
            ESP_ERROR_CHECK_WITHOUT_ABORT(esp_spp_disconnect(param->srv_open.handle));
            atomic_store(&s_active, false);
            set_discoverable(true);
        }
        break;
    case ESP_SPP_CLOSE_EVT:
        ESP_LOGI(TAG, "SPP client disconnected, handle=%" PRIu32, param->close.handle);
        break;
    default:
        break;
    }
}

static void on_gap_event(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param)
{
    switch (event) {
    case ESP_BT_GAP_CFM_REQ_EVT:
        /* Headless SSP Just Works. The board provides no numeric comparison UI. */
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_bt_gap_ssp_confirm_reply(param->cfm_req.bda, true));
        break;
    case ESP_BT_GAP_PIN_REQ_EVT:
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_bt_gap_pin_reply(param->pin_req.bda, false, 0, NULL));
        break;
    case ESP_BT_GAP_AUTH_CMPL_EVT:
        if (param->auth_cmpl.stat == ESP_BT_STATUS_SUCCESS) {
            ESP_LOGI(TAG, "Pairing complete. Open an SPP/RFCOMM connection in the client to start echo.");
        } else {
            ESP_LOGW(TAG, "Pairing failed, status=%d", param->auth_cmpl.stat);
        }
        break;
    default:
        break;
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    esp_bt_controller_config_t controller = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_bt_controller_init(&controller));
    ESP_ERROR_CHECK(esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT));

    esp_bluedroid_config_t host = BT_BLUEDROID_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_bluedroid_init_with_cfg(&host));
    ESP_ERROR_CHECK(esp_bluedroid_enable());
    const uint8_t *address = esp_bt_dev_get_address();
    if (address != NULL) {
        ESP_LOGI(TAG, "Bluetooth address: " ESP_BD_ADDR_STR, ESP_BD_ADDR_HEX(address));
    }
    ESP_ERROR_CHECK(esp_bt_gap_register_callback(on_gap_event));
    ESP_ERROR_CHECK(esp_bt_gap_set_device_name(s_name));
    esp_bt_io_cap_t io_cap = ESP_BT_IO_CAP_NONE;
    ESP_ERROR_CHECK(esp_bt_gap_set_security_param(ESP_BT_SP_IOCAP_MODE, &io_cap, sizeof(io_cap)));
    ESP_ERROR_CHECK(esp_spp_register_callback(on_spp_event));
    esp_spp_cfg_t spp = BT_SPP_DEFAULT_CONFIG();
    ESP_ERROR_CHECK(esp_spp_enhanced_init(&spp));
}
