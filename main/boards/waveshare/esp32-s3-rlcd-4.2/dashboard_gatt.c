#include "dashboard_gatt.h"
#include "sdkconfig.h"

#if CONFIG_WAVESHARE_RLCD_DASHBOARD_BLE

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include "dashboard_protocol.h"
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
static struct ble_npl_callout refresh_callout;

enum { RX_SLOTS = 12, TX_SLOTS = 8, AGENT_MESSAGE_MAX = 384, ADV_PERIOD_MS = 1500 };
typedef enum { TX_ACK, TX_AI_STARTED } tx_kind_t;
typedef struct {
    uint32_t stream;
    tx_kind_t kind;
    uint8_t id;
    uint8_t status;
} tx_item_t;

static StaticQueue_t rx_storage, tx_storage;
static uint8_t rx_items[RX_SLOTS * sizeof(dashboard_frame_t)];
static uint8_t tx_items[TX_SLOTS * sizeof(tx_item_t)];
static QueueHandle_t rx_queue, tx_queue;
static atomic_bool drain_scheduled;
static _Atomic uint32_t rx_stream;
static _Atomic int32_t name_suffix = -1;
static atomic_uint online_handle = BLE_HS_CONN_HANDLE_NONE;
static atomic_bool agent_working;
static struct ble_npl_event tx_event;
static struct ble_npl_event refresh_event;

// Host task only.
static uint16_t connection = BLE_HS_CONN_HANDLE_NONE;
static uint16_t tx_handle;
static bool tx_subscribed;
static bool refresh_pending;
static bool discarding;
static uint8_t discarded_id;
static bool advertise_notifier;

int32_t dashboard_gatt_name_suffix(void) { return atomic_load(&name_suffix); }

bool dashboard_gatt_online(void) { return atomic_load(&online_handle) != BLE_HS_CONN_HANDLE_NONE; }

bool dashboard_gatt_agent_working(void) { return atomic_load(&agent_working); }

bool dashboard_gatt_read_rssi(int8_t* rssi) {
    const uint16_t handle = atomic_load(&online_handle);
    return handle != BLE_HS_CONN_HANDLE_NONE && ble_gap_conn_rssi(handle, rssi) == 0;
}

// pc/src/desk_bridge/ble.py, in NimBLE little-endian byte order.
#define DASH_UUID(id)                                                                            \
    BLE_UUID128_INIT(0x60, 0x4c, 0x0b, 0x1f, 0x8e, 0x3d, 0x2c, 0x9a, 0x5e, 0x4f, 0x7f, 0x6b, id, \
                     0x00, 0xa1, 0xd7)
static const ble_uuid128_t service_uuid = DASH_UUID(0x00);
static const ble_uuid128_t rx_uuid = DASH_UUID(0x01);
static const ble_uuid128_t tx_uuid = DASH_UUID(0x02);

// Nordic UART Service and RX used by the existing mm-notifier tray.
#define NOTIFIER_UUID(id)                                                                          \
    BLE_UUID128_INIT(0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, id,   \
                     0x00, 0x40, 0x6e)
static const ble_uuid128_t notifier_service_uuid = NOTIFIER_UUID(0x01);
static const ble_uuid128_t notifier_rx_uuid = NOTIFIER_UUID(0x02);

static void request_drain(void) {
    if (!atomic_exchange(&drain_scheduled, true)) {
        dashboard_schedule_drain();
    }
}

void dashboard_gatt_drain(void) {
    dashboard_frame_t frame;
    // Bound each main-loop turn even when a client writes continuously.
    for (unsigned i = 0; i < RX_SLOTS && xQueueReceive(rx_queue, &frame, 0) == pdTRUE; ++i) {
        if (frame.stream == atomic_load(&rx_stream)) {
            dashboard_protocol_receive(&frame);
        }
    }
    atomic_store(&drain_scheduled, false);
    if (uxQueueMessagesWaiting(rx_queue) != 0) {
        request_drain();
    }
}

static int notify_tx(const void* data, uint16_t length) {
    struct os_mbuf* buffer = ble_hs_mbuf_from_flat(data, length);
    return buffer == NULL ? BLE_HS_ENOMEM : ble_gatts_notify_custom(connection, tx_handle, buffer);
}

static void send_ack(uint8_t id, uint8_t status) {
    if (!tx_subscribed) {
        return;
    }
    const uint8_t bytes[] = {DASHBOARD_ACK, id, status};
    const int rc = notify_tx(bytes, sizeof(bytes));
    if (rc != 0) {
        ESP_LOGW(TAG, "TX ACK failed (%d)", rc);
    }
}

static void send_refresh(struct ble_npl_event* event) {
    if (!refresh_pending) {
        return;
    }
    // Unframed JSON notification. Keep it within the default ATT MTU's 20-byte payload.
    static const char message[] = "{\"type\":\"refresh\"}";
    const int rc = notify_tx(message, sizeof(message) - 1);
    if (rc == 0) {
        refresh_pending = false;
        ESP_LOGI(TAG, "Requested snapshot");
    } else {
        ESP_LOGW(TAG, "TX refresh failed (%d); retrying", rc);
        ble_npl_callout_reset(&refresh_callout, ble_npl_time_ms_to_ticks32(250));
    }
}

static void request_manual_refresh(struct ble_npl_event* event) {
    if (!tx_subscribed || refresh_pending) {
        return;
    }
    refresh_pending = true;
    send_refresh(event);
}

void dashboard_gatt_request_refresh(void) {
    if (dashboard_gatt_online()) {
        ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &refresh_event);
    }
}

static void send_ai_started(void) {
    if (!tx_subscribed) {
        return;
    }
    // Like refresh, this is unframed JSON that fits the minimum ATT MTU.
    static const char message[] = "{\"type\":\"ai\"}";
    const int rc = notify_tx(message, sizeof(message) - 1);
    if (rc != 0) {
        ESP_LOGW(TAG, "TX AI event failed (%d)", rc);
    }
}

static void send_pending_tx(struct ble_npl_event* event) {
    tx_item_t item;
    for (unsigned i = 0; i < TX_SLOTS && xQueueReceive(tx_queue, &item, 0) == pdTRUE; ++i) {
        if (item.stream != atomic_load(&rx_stream)) {
            continue;
        }
        if (item.kind == TX_ACK) {
            send_ack(item.id, item.status);
        } else {
            send_ai_started();
        }
    }
    if (uxQueueMessagesWaiting(tx_queue) != 0) {
        ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &tx_event);
    }
}

static void queue_tx(const tx_item_t* item) {
    if (xQueueSend(tx_queue, item, 0) == pdTRUE) {
        ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &tx_event);
    } else {
        ESP_LOGW(TAG, "TX queue full");
    }
}

void dashboard_gatt_ack(uint32_t stream, uint8_t id, dashboard_ack_status_t status) {
    const tx_item_t item = {.stream = stream, .kind = TX_ACK, .id = id, .status = status};
    queue_tx(&item);
}

void dashboard_gatt_report_ai_started(void) {
    const tx_item_t item = {.stream = atomic_load(&rx_stream), .kind = TX_AI_STARTED};
    if (dashboard_gatt_online()) {
        queue_tx(&item);
    }
}

static void retire_stream(void) {
    atomic_fetch_add(&rx_stream, 1);
    xQueueReset(rx_queue);
    discarding = false;
}

static void close_link(void) {
    atomic_store(&online_handle, BLE_HS_CONN_HANDLE_NONE);
    atomic_store(&agent_working, false);
    connection = BLE_HS_CONN_HANDLE_NONE;
    tx_subscribed = false;
    refresh_pending = false;
    ble_npl_callout_stop(&refresh_callout);
    retire_stream();
}

static int rx_write(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt* ctxt,
                    void* arg) {
    const uint16_t length = OS_MBUF_PKTLEN(ctxt->om);
    if (length < DASHBOARD_HEADER_SIZE || length > DASHBOARD_FRAME_MAX) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }
    dashboard_frame_t frame = {.stream = atomic_load(&rx_stream), .size = length};
    if (ble_hs_mbuf_to_flat(ctxt->om, frame.bytes, length, NULL) != 0 ||
        frame.bytes[0] != DASHBOARD_SOF) {
        return BLE_ATT_ERR_UNLIKELY;
    }

    const uint8_t id = frame.bytes[1];
    const uint8_t flags = frame.bytes[2];
    if (discarding) {
        if (id == discarded_id && (flags & DASHBOARD_FIRST) == 0) {
            discarding = (flags & DASHBOARD_LAST) == 0;
            return 0;
        }
        discarding = false;
    }
    if (xQueueSend(rx_queue, &frame, 0) != pdTRUE) {
        // Losing a frame invalidates the in-progress message and any queued prefix.
        retire_stream();
        discarded_id = id;
        discarding = (flags & DASHBOARD_LAST) == 0;
        send_ack(id, DASHBOARD_ACK_BUSY);
        return 0;
    }
    request_drain();
    return 0;
}

static int tx_access(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt* ctxt,
                     void* arg) {
    return BLE_ATT_ERR_READ_NOT_PERMITTED;
}

static int notifier_write(uint16_t conn_handle, uint16_t attr_handle,
                          struct ble_gatt_access_ctxt* ctxt, void* arg) {
    const uint16_t length = OS_MBUF_PKTLEN(ctxt->om);
    if (conn_handle != connection || length == 0 || length > AGENT_MESSAGE_MAX) {
        // The tray also sends notifications and presence; ignore data the badge cannot use.
        return 0;
    }
    char json[AGENT_MESSAGE_MAX + 1];
    if (ble_hs_mbuf_to_flat(ctxt->om, json, length, NULL) != 0) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    json[length] = '\0';
    const int state = dashboard_protocol_read_agent_state(json, length);
    if (state >= 0) {
        atomic_store(&agent_working, state != 0);
    }
    return 0;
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
        .val_handle = &tx_handle,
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
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &notifier_service_uuid.u,
        .characteristics = (const struct ble_gatt_chr_def[]) {
            {
                .uuid = &notifier_rx_uuid.u,
                .access_cb = notifier_write,
                .flags = BLE_GATT_CHR_F_WRITE,
            },
            {0},
        },
    },
    {0},
};

static void advertise(void);

static uint16_t log_supervision_timeout(uint16_t handle) {
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(handle, &desc) != 0) {
        return 0;
    }
    ESP_LOGI(TAG, "Link supervision timeout: %u ms", desc.supervision_timeout * 10u);
    return desc.supervision_timeout;
}

static int gap_event(struct ble_gap_event* event, void* arg) {
    switch (event->type) {
        case BLE_GAP_EVENT_CONNECT:
            if (event->connect.status == 0) {
                close_link();
                connection = event->connect.conn_handle;
                ESP_LOGI(TAG, "Connected");
                // Leave time to redraw within 10 seconds after sudden radio loss.
                if (log_supervision_timeout(connection) > 800) {
                    const struct ble_gap_upd_params params = {
                        .itvl_min = 24,              // 30 ms
                        .itvl_max = 40,              // 50 ms
                        .supervision_timeout = 800,  // 8 seconds
                    };
                    const int rc = ble_gap_update_params(connection, &params);
                    if (rc != 0) {
                        ESP_LOGW(TAG, "Could not request shorter supervision timeout (%d)", rc);
                    }
                }
                // A second client on the same PC can discover and reuse this physical link.
                advertise();
            } else {
                advertise();
            }
            break;
        case BLE_GAP_EVENT_DISCONNECT:
            close_link();
            ESP_LOGI(TAG, "Disconnected (reason %d)", event->disconnect.reason);
            // If the scannable advertisement is still active, its completion
            // will start a connectable one now that the link has closed.
            advertise();
            break;
        case BLE_GAP_EVENT_SUBSCRIBE:
            if (event->subscribe.conn_handle == connection &&
                event->subscribe.attr_handle == tx_handle &&
                tx_subscribed != event->subscribe.cur_notify) {
                tx_subscribed = event->subscribe.cur_notify;
                atomic_store(&online_handle, tx_subscribed ? connection : BLE_HS_CONN_HANDLE_NONE);
                refresh_pending = tx_subscribed;
                if (tx_subscribed) {
                    // The first subscription after boot or reconnect can now receive TX.
                    ble_npl_callout_reset(&refresh_callout, 1);
                } else {
                    ble_npl_callout_stop(&refresh_callout);
                }
            }
            break;
        case BLE_GAP_EVENT_ADV_COMPLETE:
            advertise();
            break;
        case BLE_GAP_EVENT_MTU:
            ESP_LOGI(TAG, "ATT MTU: %u", (unsigned)event->mtu.value);
            break;
        case BLE_GAP_EVENT_CONN_UPDATE:
            if (event->conn_update.status == 0) {
                log_supervision_timeout(event->conn_update.conn_handle);
            } else {
                ESP_LOGW(TAG, "Connection parameter update failed (%d)", event->conn_update.status);
            }
            break;
    }
    return 0;
}

static void advertise(void) {
    if (!ble_hs_synced() || ble_gap_adv_active()) {
        return;
    }

    // Two 128-bit UUIDs cannot fit in a legacy advertisement. Alternate them and
    // keep the full Desk-Dash name in the scan response for both scans.
    const struct ble_hs_adv_fields adv = {
        .flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP,
        .uuids128 = advertise_notifier ? &notifier_service_uuid : &service_uuid,
        .num_uuids128 = 1,
        .uuids128_is_complete = 1,
    };
    const struct ble_hs_adv_fields scan_rsp = {
        .name = (const uint8_t*)device_name,
        .name_len = strlen(device_name),
        .name_is_complete = 1,
    };
    const bool connected = connection != BLE_HS_CONN_HANDLE_NONE;
    const struct ble_gap_adv_params params = {
        .conn_mode = connected ? BLE_GAP_CONN_MODE_NON : BLE_GAP_CONN_MODE_UND,
        .disc_mode = BLE_GAP_DISC_MODE_GEN,
    };
    int rc = ble_gap_adv_set_fields(&adv);
    if (rc == 0) {
        rc = ble_gap_adv_rsp_set_fields(&scan_rsp);
    }
    if (rc == 0) {
        rc = ble_gap_adv_start(addr_type, NULL, ADV_PERIOD_MS, &params, gap_event, NULL);
    }
    if (rc == 0) {
        ble_npl_callout_stop(&adv_retry);
        advertise_notifier = !advertise_notifier;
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
    atomic_store(&name_suffix, ((unsigned)address[1] << 8) | address[0]);
    ESP_LOGI(TAG, "Advertising as %s", device_name);
    advertise();
}

static void on_reset(int reason) {
    ble_npl_callout_stop(&adv_retry);
    close_link();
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

    rx_queue = xQueueCreateStatic(RX_SLOTS, sizeof(dashboard_frame_t), rx_items, &rx_storage);
    tx_queue = xQueueCreateStatic(TX_SLOTS, sizeof(tx_item_t), tx_items, &tx_storage);
    ble_npl_event_init(&tx_event, send_pending_tx, NULL);
    ble_npl_event_init(&refresh_event, request_manual_refresh, NULL);
    ble_npl_callout_init(&adv_retry, nimble_port_get_dflt_eventq(), retry_advertising, NULL);
    ble_npl_callout_init(&refresh_callout, nimble_port_get_dflt_eventq(), send_refresh, NULL);
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    nimble_port_freertos_init(host_task);
    return ESP_OK;
}

#endif
