#pragma once

#include <driver/i2c_master.h>
#include <ctime>
#include <optional>

#include "dashboard_protocol.h"

struct cJSON;

namespace dashboard_clock {

// Initialize and apply messages on the application task.
void Initialize(i2c_master_bus_handle_t bus);
dashboard_ack_status_t ApplyTimeSync(const cJSON* data);

struct State {
    std::optional<time_t> utc;
    int offset_minutes = 0;
    std::optional<time_t> last_sync;
};

State Read();

}  // namespace dashboard_clock
