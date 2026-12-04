#pragma once

#include <esp_err.h>

#ifdef __cplusplus
extern "C" {
#endif

// Start once at board initialization, after app_main has initialized NVS.
esp_err_t dashboard_gatt_start(void);

#ifdef __cplusplus
}
#endif
