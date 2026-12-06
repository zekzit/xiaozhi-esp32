#pragma once

#include <esp_err.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Start once at board initialization, after app_main has initialized NVS.
esp_err_t dashboard_gatt_start(void);

// Safe to query from the display task. A negative suffix means GAP is not ready.
int32_t dashboard_gatt_name_suffix(void);
bool dashboard_gatt_online(void);
bool dashboard_gatt_agent_working(void);
bool dashboard_gatt_read_rssi(int8_t* rssi);

// Safe from the display task. Requests are ignored without a TX subscription.
void dashboard_gatt_request_refresh(void);

// Report an accepted AI session request to the current TX subscriber, if any.
void dashboard_gatt_report_ai_started(void);

#ifdef __cplusplus
}
#endif
