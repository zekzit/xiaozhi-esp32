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

// Local wall time expressed as a shifted epoch, for display only.
std::optional<time_t> LocalEpoch();

}  // namespace dashboard_clock
