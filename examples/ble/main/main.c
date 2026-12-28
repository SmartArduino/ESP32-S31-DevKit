#include <stdint.h>
#include <string.h>

#include "esp_log.h"
#include "esps31_32_board.h"
#include "host/ble_hs.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs_flash.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

static const char *TAG = "ble_gatt";
static const char s_name[] = ESPS31_32_BOARD_NAME " BLE";

/* NimBLE initializes 128-bit UUIDs in little-endian byte order. */
static const ble_uuid128_t s_service_uuid = BLE_UUID128_INIT(
    0xd1, 0x4c, 0xf4, 0x17, 0xd4, 0x48, 0xad, 0x86, 0x74, 0x43, 0xfb, 0xc3, 0x01, 0x00, 0x31, 0x32);
static const ble_uuid128_t s_value_uuid = BLE_UUID128_INIT(
    0xd1, 0x4c, 0xf4, 0x17, 0xd4, 0x48, 0xad, 0x86, 0x74, 0x43, 0xfb, 0xc3, 0x02, 0x00, 0x31, 0x32);

/* Accessed only by the NimBLE host task. */
static uint8_t s_value[64] = "ready";
static uint16_t s_value_len = sizeof("ready") - 1;
static uint8_t s_own_addr_type;

static int access_value(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    switch (ctxt->op) {
    case BLE_GATT_ACCESS_OP_READ_CHR:
        return os_mbuf_append(ctxt->om, s_value, s_value_len) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    case BLE_GATT_ACCESS_OP_WRITE_CHR: {
        uint16_t length = OS_MBUF_PKTLEN(ctxt->om);
        if (length > sizeof(s_value)) {
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        uint8_t value[sizeof(s_value)];
        if (ble_hs_mbuf_to_flat(ctxt->om, value, sizeof(value), NULL) != 0) {
            return BLE_ATT_ERR_UNLIKELY;
        }
        memcpy(s_value, value, length);
        s_value_len = length;
        ESP_LOGI(TAG, "GATT write: %u bytes", length);
        return 0;
    }
    default:
        return BLE_ATT_ERR_UNLIKELY;
    }
}

static const struct ble_gatt_svc_def s_services[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &s_service_uuid.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid = &s_value_uuid.u,
                .access_cb = access_value,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE,
            },
            {0},
        },
    },
    {0},
};

static int on_gap_event(struct ble_gap_event *event, void *arg);

static void advertise(void)
{
    const struct ble_hs_adv_fields adv = {
        .flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP,
        .uuids128 = &s_service_uuid,
        .num_uuids128 = 1,
        .uuids128_is_complete = 1,
    };
    /* Put the full device name in the scan response to fit legacy advertising. */
    const struct ble_hs_adv_fields rsp = {
        .name = (const uint8_t *)s_name,
        .name_len = sizeof(s_name) - 1,
        .name_is_complete = 1,
    };
    const struct ble_gap_adv_params params = {
        .conn_mode = BLE_GAP_CONN_MODE_UND,
        .disc_mode = BLE_GAP_DISC_MODE_GEN,
    };
    int rc = ble_gap_adv_set_fields(&adv);
    if (rc == 0) {
        rc = ble_gap_adv_rsp_set_fields(&rsp);
    }
    if (rc == 0) {
        rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER, &params, on_gap_event, NULL);
    }
    if (rc != 0) {
        ESP_LOGE(TAG, "Advertising failed: %d", rc);
    } else {
        ESP_LOGI(TAG, "Advertising as %s", s_name);
    }
}

static int on_gap_event(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            ESP_LOGI(TAG, "BLE client connected, handle=%u", event->connect.conn_handle);
        } else {
            advertise();
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "BLE client disconnected, reason=%d", event->disconnect.reason);
        advertise();
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        advertise();
        break;
    default:
        break;
    }
    return 0;
}

static void on_sync(void)
{
    int rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "BLE address selection failed: %d", rc);
        return;
    }
    advertise();
}

static void host_task(void *arg)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(nimble_port_init());
    ble_svc_gap_init();
    ble_svc_gatt_init();
    int rc = ble_svc_gap_device_name_set(s_name);
    if (rc == 0) {
        rc = ble_gatts_count_cfg(s_services);
    }
    if (rc == 0) {
        rc = ble_gatts_add_svcs(s_services);
    }
    if (rc != 0) {
        ESP_LOGE(TAG, "GATT setup failed: %d", rc);
        ESP_ERROR_CHECK(nimble_port_deinit());
        return;
    }
    ble_hs_cfg.sync_cb = on_sync;
    nimble_port_freertos_init(host_task);
}
