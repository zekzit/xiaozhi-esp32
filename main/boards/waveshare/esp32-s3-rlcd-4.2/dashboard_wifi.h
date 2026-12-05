#pragma once

#include <cstdint>
#include <optional>

#include "dashboard_protocol.h"

struct cJSON;

namespace dashboard_wifi {

enum class State { Off, Connecting, Connected, MissingCredentials, Failed };

void Initialize();
void Toggle();
void Stop();
State CurrentState();
std::optional<dashboard_ack_status_t> Provision(const cJSON* data, uint32_t stream, uint8_t id);

}  // namespace dashboard_wifi
