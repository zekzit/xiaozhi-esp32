#include "dashboard_gatt.h"
#include "sdkconfig.h"

#if CONFIG_WAVESHARE_RLCD_DASHBOARD_BLE

#include <stdio.h>
#include <string.h>

#include <esp_log.h>

#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

static const char* const TAG = "dashboard_ble";
static char device_name[sizeof("Desk-Dash-FFFF")];
static uint8_t addr_type;
static struct ble_npl_callout adv_retry;

// pc/src/desk_bridge/ble.py, in NimBLE little-endian byte order.
#define DASH_UUID(id)                                                                            \
    BLE_UUID128_INIT(0x60, 0x4c, 0x0b, 0x1f, 0x8e, 0x3d, 0x2c, 0x9a, 0x5e, 0x4f, 0x7f, 0x6b, id, \
                     0x00, 0xa1, 0xd7)
static const ble_uuid128_t service_uuid = DASH_UUID(0x00);
static const ble_uuid128_t rx_uuid = DASH_UUID(0x01);
static const ble_uuid128_t tx_uuid = DASH_UUID(0x02);

static int rx_write(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt* ctxt,
                    void* arg) {
    // Confirm delivery at the ATT layer. FW-6 will consume the frame bytes.
    ESP_LOGI(TAG, "RX write: %u bytes", (unsigned)OS_MBUF_PKTLEN(ctxt->om));
    return 0;
}

static int tx_access(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt* ctxt,
                     void* arg) {
    return BLE_ATT_ERR_READ_NOT_PERMITTED;
}

static const struct ble_gatt_chr_def characteristics[] = {
    {
        .uuid = &rx_uuid.u,
        .access_cb = rx_write,
        .flags = BLE_GATT_CHR_F_WRITE,
    },
    {
        .uuid = &tx_uuid.u,
        .access_cb = tx_access,
        .flags = BLE_GATT_CHR_F_NOTIFY,
    },
    {0},
};

static const struct ble_gatt_svc_def services[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &service_uuid.u,
        .characteristics = characteristics,
    },
    {0},
};

static void advertise(void);

static int gap_event(struct ble_gap_event* event, void* arg) {
    switch (event->type) {
        case BLE_GAP_EVENT_CONNECT:
            if (event->connect.status == 0) {
                ESP_LOGI(TAG, "Connected");
            } else {
                advertise();
            }
            break;
        case BLE_GAP_EVENT_DISCONNECT:
            ESP_LOGI(TAG, "Disconnected (reason %d)", event->disconnect.reason);
            advertise();
            break;
        case BLE_GAP_EVENT_ADV_COMPLETE:
            advertise();
            break;
        case BLE_GAP_EVENT_MTU:
            ESP_LOGI(TAG, "ATT MTU: %u", (unsigned)event->mtu.value);
            break;
    }
    return 0;
}

static void advertise(void) {
    if (!ble_hs_synced() || ble_gap_adv_active()) {
        return;
    }

    // Keep the UUID in the advertising packet and the full name in the scan response.
    const struct ble_hs_adv_fields adv = {
        .flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP,
        .uuids128 = &service_uuid,
        .num_uuids128 = 1,
        .uuids128_is_complete = 1,
    };
    const struct ble_hs_adv_fields scan_rsp = {
        .name = (const uint8_t*)device_name,
        .name_len = strlen(device_name),
        .name_is_complete = 1,
    };
    const struct ble_gap_adv_params params = {
        .conn_mode = BLE_GAP_CONN_MODE_UND,
        .disc_mode = BLE_GAP_DISC_MODE_GEN,
    };
    int rc = ble_gap_adv_set_fields(&adv);
    if (rc == 0) {
        rc = ble_gap_adv_rsp_set_fields(&scan_rsp);
    }
    if (rc == 0) {
        rc = ble_gap_adv_start(addr_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
    }
    if (rc == 0) {
        ble_npl_callout_stop(&adv_retry);
        ESP_LOGI(TAG, "Advertising as %s", device_name);
    } else {
        ESP_LOGW(TAG, "Advertising failed (%d); retrying", rc);
        ble_npl_callout_reset(&adv_retry, ble_npl_time_ms_to_ticks32(1000));
    }
}

static void retry_advertising(struct ble_npl_event* event) { advertise(); }

static void on_sync(void) {
    uint8_t address[6];
    int rc = ble_hs_util_ensure_addr(0);
    if (rc == 0) {
        rc = ble_hs_id_infer_auto(0, &addr_type);
    }
    if (rc == 0) {
        rc = ble_hs_id_copy_addr(addr_type, address, NULL);
    }
    if (rc != 0) {
        ESP_LOGE(TAG, "BLE address unavailable: %d", rc);
        return;
    }
    snprintf(device_name, sizeof(device_name), "Desk-Dash-%02X%02X", (unsigned)address[1],
             (unsigned)address[0]);
    rc = ble_svc_gap_device_name_set(device_name);
    if (rc != 0) {
        ESP_LOGE(TAG, "Could not set the GAP device name: %d", rc);
        return;
    }
    advertise();
}

static void on_reset(int reason) {
    ble_npl_callout_stop(&adv_retry);
    ESP_LOGW(TAG, "Host reset (reason %d)", reason);
}

static void host_task(void* arg) {
    nimble_port_run();
    nimble_port_freertos_deinit();
}

esp_err_t dashboard_gatt_start(void) {
    esp_err_t result = nimble_port_init();
    if (result != ESP_OK) {
        return result;
    }
    ble_svc_gap_init();
    ble_svc_gatt_init();
    int rc = ble_gatts_count_cfg(services);
    if (rc == 0) {
        rc = ble_gatts_add_svcs(services);
    }
    if (rc != 0) {
        ESP_LOGE(TAG, "GATT setup failed: %d", rc);
        nimble_port_deinit();
        return ESP_FAIL;
    }

    ble_npl_callout_init(&adv_retry, nimble_port_get_dflt_eventq(), retry_advertising, NULL);
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    nimble_port_freertos_init(host_task);
    return ESP_OK;
}

#endif
