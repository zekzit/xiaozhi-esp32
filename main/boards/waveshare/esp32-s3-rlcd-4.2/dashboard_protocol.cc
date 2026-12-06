#include "dashboard_protocol.h"
#include "sdkconfig.h"

#if CONFIG_WAVESHARE_RLCD_DASHBOARD_BLE

#include <cstddef>
#include <cstring>

#include <esp_log.h>
#include <cJSON.h>

#include "application.h"
#include "dashboard_clock.h"
#include "dashboard_snapshot.h"
#include "dashboard_wifi.h"

namespace {

constexpr char kTag[] = "dashboard_protocol";
constexpr unsigned kMaxDepth = 16;

struct Message {
    uint32_t stream = 0;
    uint8_t id = 0;
    bool active = false;
    bool too_big = false;
    size_t length = 0;
    char json[DASHBOARD_MESSAGE_MAX + 1];
};

Message message;

bool IsDigit(char c) { return c >= '0' && c <= '9'; }

// cJSON's number parser uses strtod(), which accepts spellings such as 01
// and 1. that are outside the JSON grammar.
bool ScanNumber(const char* json, size_t length, size_t& index) {
    size_t end = index;
    if (json[end] == '-') {
        ++end;
    }
    if (end == length || !IsDigit(json[end])) {
        return false;
    }
    if (json[end++] != '0') {
        while (end < length && IsDigit(json[end])) {
            ++end;
        }
    }
    if (end < length && json[end] == '.') {
        const size_t start = ++end;
        while (end < length && IsDigit(json[end])) {
            ++end;
        }
        if (end == start) {
            return false;
        }
    }
    if (end < length && (json[end] == 'e' || json[end] == 'E')) {
        ++end;
        if (end < length && (json[end] == '+' || json[end] == '-')) {
            ++end;
        }
        const size_t start = end;
        while (end < length && IsDigit(json[end])) {
            ++end;
        }
        if (end == start) {
            return false;
        }
    }
    if (end < length && std::strchr(" \t\r\n,]}", json[end]) == nullptr) {
        return false;
    }
    index = end - 1;
    return true;
}

// cJSON does not validate raw UTF-8. Also bound nesting before calling its
// recursive parser on the application task's stack.
bool CanParse(const char* json, size_t length, unsigned max_depth = kMaxDepth) {
    bool in_string = false;
    bool escaped = false;
    unsigned depth = 0;
    for (size_t i = 0; i < length; ++i) {
        const auto byte = static_cast<uint8_t>(json[i]);
        if (byte >= 0x80) {
            if (!in_string || escaped || byte < 0xC2 || byte > 0xF4) {
                return false;
            }
            const size_t tail = byte < 0xE0 ? 1 : byte < 0xF0 ? 2 : 3;
            if (length - i - 1 < tail) {
                return false;
            }
            const auto next = static_cast<uint8_t>(json[i + 1]);
            if ((byte == 0xE0 && next < 0xA0) || (byte == 0xED && next > 0x9F) ||
                (byte == 0xF0 && next < 0x90) || (byte == 0xF4 && next > 0x8F)) {
                return false;
            }
            for (size_t j = 0; j < tail; ++j) {
                if ((static_cast<uint8_t>(json[++i]) & 0xC0) != 0x80) {
                    return false;
                }
            }
            continue;
        }
        if (byte < 0x20 && (in_string || (byte != '\t' && byte != '\r' && byte != '\n'))) {
            return false;
        }
        if (in_string) {
            if (escaped) {
                // cJSON exposes decoded strings as NUL-terminated C strings.
                if (byte == 'u' && length - i >= 5 && memcmp(json + i, "u0000", 5) == 0) {
                    return false;
                }
                escaped = false;
            } else if (byte == '\\') {
                escaped = true;
            } else if (byte == '"') {
                in_string = false;
            }
        } else if (byte == '"') {
            in_string = true;
        } else if (byte == '{' || byte == '[') {
            if (++depth > max_depth) {
                return false;
            }
        } else if (byte == '}' || byte == ']') {
            if (depth == 0) {
                return false;
            }
            --depth;
        } else if ((byte == '-' || IsDigit(byte)) && !ScanNumber(json, length, i)) {
            return false;
        }
    }
    return depth == 0 && !in_string;
}

std::optional<dashboard_ack_status_t> ParseEnvelope(Message& completed) {
    if (!CanParse(completed.json, completed.length)) {
        return DASHBOARD_ACK_BAD_JSON;
    }
    completed.json[completed.length] = '\0';
    const char* end = nullptr;
    cJSON* root = cJSON_ParseWithLengthOpts(completed.json, completed.length + 1, &end, true);
    const bool object = cJSON_IsObject(root) && end == completed.json + completed.length;
    const cJSON* type = nullptr;
    const cJSON* data = nullptr;
    bool duplicate_type = false;
    bool duplicate_data = false;
    if (object) {
        const cJSON* member;
        cJSON_ArrayForEach (member, root) {
            if (std::strcmp(member->string, "type") == 0) {
                duplicate_type |= type != nullptr;
                type = member;
            } else if (std::strcmp(member->string, "data") == 0) {
                duplicate_data |= data != nullptr;
                data = member;
            }
        }
    }
    std::optional<dashboard_ack_status_t> status = DASHBOARD_ACK_BAD_JSON;
    if (object && !duplicate_type && !duplicate_data && cJSON_IsString(type)) {
        if (std::strcmp(type->valuestring, "time_sync") == 0) {
            status = dashboard_clock::ApplyTimeSync(data);
        } else if (std::strcmp(type->valuestring, "wifi") == 0) {
            status = dashboard_wifi::Provision(data, completed.stream, completed.id);
        } else {
            status = dashboard_snapshot::Apply(type->valuestring, data,
                                               {completed.json, completed.length}, completed.stream,
                                               completed.id);
        }
    }
    cJSON_Delete(root);
    return status;
}

}  // namespace

void dashboard_schedule_drain(void) { Application::GetInstance().Schedule(dashboard_gatt_drain); }

int dashboard_protocol_read_agent_state(const char* json, size_t length) {
    // This parser runs on the BLE host task. The legacy envelope is two levels deep.
    if (!CanParse(json, length, 4)) {
        return -1;
    }
    cJSON* root = cJSON_ParseWithLengthOpts(json, length + 1, nullptr, true);
    const auto* type = cJSON_GetObjectItemCaseSensitive(root, "type");
    const auto* data = cJSON_GetObjectItemCaseSensitive(root, "data");
    const auto* state = cJSON_GetObjectItemCaseSensitive(data, "state");
    int result = -1;
    if (cJSON_IsString(type) && std::strcmp(type->valuestring, "agent_state") == 0 &&
        cJSON_IsString(state)) {
        if (std::strcmp(state->valuestring, "working") == 0) {
            result = 1;
        } else if (std::strcmp(state->valuestring, "idle") == 0 ||
                   std::strcmp(state->valuestring, "awaiting_permission") == 0) {
            result = 0;
        }
    }
    cJSON_Delete(root);
    return result;
}

void dashboard_protocol_receive(const dashboard_frame_t* frame) {
    if (message.stream != frame->stream) {
        message.stream = frame->stream;
        message.active = false;
    }
    const uint8_t id = frame->bytes[1];
    const uint8_t flags = frame->bytes[2];
    const unsigned length = frame->bytes[3];
    if ((flags & ~(DASHBOARD_FIRST | DASHBOARD_LAST)) != 0 ||
        frame->size != DASHBOARD_HEADER_SIZE + length) {
        if (message.active && message.id == id) {
            message.active = false;
        }
        dashboard_gatt_ack(frame->stream, id, DASHBOARD_ACK_BAD_JSON);
        return;
    }
    if ((flags & DASHBOARD_FIRST) != 0) {
        message.id = id;
        message.length = 0;
        message.too_big = false;
        message.active = true;
    } else if (!message.active || message.id != id) {
        dashboard_gatt_ack(frame->stream, id, DASHBOARD_ACK_BAD_JSON);
        return;
    }

    if (length > DASHBOARD_MESSAGE_MAX - message.length) {
        message.too_big = true;
    }
    if (!message.too_big) {
        memcpy(message.json + message.length, frame->bytes + DASHBOARD_HEADER_SIZE, length);
        message.length += length;
    }
    if ((flags & DASHBOARD_LAST) != 0) {
        const auto status =
            message.too_big ? std::optional{DASHBOARD_ACK_TOO_BIG} : ParseEnvelope(message);
        message.active = false;
        if (status == DASHBOARD_ACK_OK) {
            ESP_LOGI(kTag, "Accepted JSON: %u bytes (id %u)", static_cast<unsigned>(message.length),
                     static_cast<unsigned>(id));
        }
        if (status) {
            dashboard_gatt_ack(frame->stream, id, *status);
        }
    }
}

#endif
