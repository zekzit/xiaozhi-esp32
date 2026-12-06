#pragma once

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Wire constants from pc/src/desk_bridge/protocol.py.
enum {
    DASHBOARD_SOF = 0xA5,
    DASHBOARD_ACK = 0xAC,
    DASHBOARD_FIRST = 0x01,
    DASHBOARD_LAST = 0x02,
    DASHBOARD_HEADER_SIZE = 4,
    DASHBOARD_FRAME_MAX = DASHBOARD_HEADER_SIZE + 255,
    DASHBOARD_MESSAGE_MAX = 4096,
};

typedef enum {
    DASHBOARD_ACK_OK = 0,
    DASHBOARD_ACK_BAD_JSON = 1,
    DASHBOARD_ACK_TOO_BIG = 2,
    DASHBOARD_ACK_BUSY = 3,
} dashboard_ack_status_t;

typedef struct {
    uint32_t stream;
    uint16_t size;
    uint8_t bytes[DASHBOARD_FRAME_MAX];
} dashboard_frame_t;

// Host task -> app main loop. Only one drain is scheduled at a time.
void dashboard_schedule_drain(void);
void dashboard_gatt_drain(void);
void dashboard_protocol_receive(const dashboard_frame_t* frame);

// Legacy mm-notifier payload. Returns 1 = working, 0 = inactive, -1 = ignored.
int dashboard_protocol_read_agent_state(const char* json, size_t length);

// App main loop -> host task. ACKs for retired streams are dropped.
void dashboard_gatt_ack(uint32_t stream, uint8_t id, dashboard_ack_status_t status);

#ifdef __cplusplus
}
#endif
