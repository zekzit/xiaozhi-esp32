#pragma once

#include <array>
#include <cstdint>
#include <optional>

#include "sdkconfig.h"
#if CONFIG_WAVESHARE_RLCD_DASHBOARD_BLE
#include <driver/i2c_master.h>
#endif

namespace dashboard_room {

struct Reading {
    int16_t temperature;  // Tenths of a degree Celsius, after calibration.
    int16_t humidity;     // Tenths of a percent RH.
    bool operator==(const Reading&) const = default;
};

struct Sample {
    std::optional<Reading> reading;
    uint32_t revision = 0;
    std::optional<int64_t> last_success_ms;
};

struct History {
    static constexpr int kColumns = 329;
    std::array<std::optional<Reading>, kColumns> columns;
    std::optional<Reading> min;
    std::optional<Reading> max;
};

#if CONFIG_WAVESHARE_RLCD_DASHBOARD_BLE
void Start(i2c_master_bus_handle_t bus);
Sample Latest();
Sample ReadHistory(History& result);
#endif

}  // namespace dashboard_room
