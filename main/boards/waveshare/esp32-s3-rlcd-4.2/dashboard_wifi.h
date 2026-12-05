#pragma once

#include <cstdint>
#include <optional>

#include "dashboard_protocol.h"

struct cJSON;

namespace dashboard_wifi {

enum class State { Off, Connecting, Connected, MissingCredentials, Failed };

void Initialize();
// Called by the conversation task. Returns after the Wi-Fi worker accepts the request.
bool Start();
void Stop();
State CurrentState();
std::optional<dashboard_ack_status_t> Provision(const cJSON* data, uint32_t stream, uint8_t id);

}  // namespace dashboard_wifi
