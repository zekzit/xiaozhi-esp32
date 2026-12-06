#include "sdkconfig.h"

#if CONFIG_WAVESHARE_RLCD_DASHBOARD_BLE

#include "dashboard_snapshot.h"

#include <cmath>
#include <cstring>
#include <mutex>
#include <utility>

#include <esp_log.h>
#include <cJSON.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <nvs.h>
#include <nvs_flash.h>

#include "dashboard_clock.h"

namespace dashboard_snapshot {
namespace {

constexpr char kTag[] = "dashboard_snapshot";
constexpr char kPartition[] = "dash_cache";
constexpr char kNamespace[] = "snapshot_v1";
enum class Source { Weather, Events, Todos };

// Legacy blobs contain only JSON. New blobs append a NUL separator and the
// UTC epoch (0 when unknown) so data and timestamp are committed together.
constexpr size_t kTimestampTrailerSize = 1 + sizeof(int64_t);

struct Section {
    Source source;
    const char* key;
    std::optional<time_t> Snapshot::*updated_at;
    std::string saved;
    std::optional<time_t> saved_at;
};

Section sections[] = {
    {Source::Weather, "weather", &Snapshot::weather_updated, {}, {}},
    {Source::Events, "events", &Snapshot::events_updated, {}, {}},
    {Source::Todos, "todos", &Snapshot::todos_updated, {}, {}},
};

struct Update {
    Section& section;
    Snapshot snapshot;
    std::string json;
    std::optional<time_t> received_at;
    uint32_t stream;
    uint8_t id;
};

std::mutex snapshot_mutex;
Snapshot latest;
QueueHandle_t updates = nullptr;

const cJSON* Field(const cJSON* object, std::string_view key) {
    if (!cJSON_IsObject(object)) {
        return nullptr;
    }
    const cJSON* match = nullptr;
    const cJSON* field;
    cJSON_ArrayForEach (field, object) {
        if (key == field->string) {
            if (match != nullptr) {
                return nullptr;
            }
            match = field;
        }
    }
    return match;
}

bool Read(const cJSON* object, const char* key, std::string& value) {
    const auto* field = Field(object, key);
    if (!cJSON_IsString(field)) {
        return false;
    }
    value = field->valuestring;
    return true;
}

bool Read(const cJSON* object, const char* key, double& value) {
    const auto* field = Field(object, key);
    if (!cJSON_IsNumber(field) || !std::isfinite(field->valuedouble)) {
        return false;
    }
    value = field->valuedouble;
    return true;
}

bool Read(const cJSON* object, const char* key, bool& value) {
    const auto* field = Field(object, key);
    if (!cJSON_IsBool(field)) {
        return false;
    }
    value = cJSON_IsTrue(field);
    return true;
}

bool Decode(const cJSON* entry, Hour& hour) {
    return Read(entry, "t", hour.time) && Read(entry, "icon", hour.icon) &&
           Read(entry, "temp", hour.temperature) && Read(entry, "pop", hour.precipitation);
}

bool Decode(const cJSON* entry, Day& day) {
    return Read(entry, "day", day.day) && Read(entry, "icon", day.icon) &&
           Read(entry, "lo", day.low) && Read(entry, "hi", day.high);
}

bool Decode(const cJSON* entry, Event& event) {
    return Read(entry, "t", event.time) && Read(entry, "title", event.title) &&
           Read(entry, "dur", event.duration);
}

bool Decode(const cJSON* entry, Todo& todo) {
    return Read(entry, "title", todo.title) && Read(entry, "due", todo.due) &&
           Read(entry, "urgent", todo.urgent) && Read(entry, "done", todo.done);
}

template <typename Entry>
bool ReadList(const cJSON* object, const char* key, std::vector<Entry>& entries) {
    const auto* list = Field(object, key);
    if (!cJSON_IsArray(list)) {
        return false;
    }
    entries.reserve(cJSON_GetArraySize(list));
    const cJSON* item;
    cJSON_ArrayForEach (item, list) {
        Entry entry{};
        if (!Decode(item, entry)) {
            return false;
        }
        entries.push_back(std::move(entry));
    }
    return true;
}

bool Decode(Source source, const cJSON* data, Snapshot& snapshot) {
    switch (source) {
        case Source::Weather: {
            auto weather = std::make_shared<Weather>();
            if (!Read(data, "temp", weather->temperature) ||
                !Read(data, "feels", weather->feels_like) ||
                !Read(data, "cond", weather->condition) || !Read(data, "icon", weather->icon) ||
                !Read(data, "hum", weather->humidity) || !Read(data, "wind", weather->wind) ||
                !ReadList(data, "hourly", weather->hourly) || weather->hourly.size() > 6 ||
                !ReadList(data, "daily", weather->daily) || weather->daily.size() > 3) {
                return false;
            }
            snapshot.weather = std::move(weather);
            return true;
        }
        case Source::Events: {
            auto events = std::make_shared<std::vector<Event>>();
            if (!ReadList(data, "items", *events)) {
                return false;
            }
            if (const auto* date = Field(data, "date")) {
                if (!cJSON_IsString(date) || std::strlen(date->valuestring) != 10) {
                    return false;
                }
                snapshot.events_date = date->valuestring;
            }
            if (const auto* next = Field(data, "tomorrow")) {
                auto event = std::make_shared<Event>();
                if (snapshot.events_date.empty() || !Decode(next, *event)) {
                    return false;
                }
                snapshot.tomorrow = std::move(event);
            }
            snapshot.events = std::move(events);
            return true;
        }
        case Source::Todos: {
            auto todos = std::make_shared<std::vector<Todo>>();
            if (!ReadList(data, "items", *todos)) {
                return false;
            }
            snapshot.todos = std::move(todos);
            return true;
        }
    }
    return false;
}

void Publish(Snapshot snapshot, const Section& section) {
    const std::lock_guard lock(snapshot_mutex);
    if (snapshot.weather) {
        latest.weather = std::move(snapshot.weather);
    }
    if (snapshot.events) {
        latest.events = std::move(snapshot.events);
        latest.events_date = std::move(snapshot.events_date);
        latest.tomorrow = std::move(snapshot.tomorrow);
    }
    if (snapshot.todos) {
        latest.todos = std::move(snapshot.todos);
    }
    latest.*section.updated_at = section.saved_at;
}

void Restore(nvs_handle_t handle, Section& section) {
    size_t length = 0;
    auto err = nvs_get_blob(handle, section.key, nullptr, &length);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return;
    }
    if (err != ESP_OK || length == 0 || length > DASHBOARD_MESSAGE_MAX + kTimestampTrailerSize) {
        ESP_LOGW(kTag, "Cannot read cached %s (%s, %u bytes)", section.key, esp_err_to_name(err),
                 static_cast<unsigned>(length));
        return;
    }
    std::string json(length, '\0');
    err = nvs_get_blob(handle, section.key, json.data(), &length);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "Cannot read cached %s: %s", section.key, esp_err_to_name(err));
        return;
    }

    std::optional<time_t> received_at;
    const auto separator = json.find('\0');
    if (separator != std::string::npos) {
        if (json.size() - separator != kTimestampTrailerSize) {
            ESP_LOGW(kTag, "Ignoring invalid timestamp trailer for %s", section.key);
            return;
        }
        int64_t epoch;
        std::memcpy(&epoch, json.data() + separator + 1, sizeof(epoch));
        if (epoch > 0) {
            received_at = static_cast<time_t>(epoch);
        }
        json.resize(separator);
    }
    if (json.size() > DASHBOARD_MESSAGE_MAX) {
        return;
    }

    // Entries originate from the size/depth-limited BLE envelope parser.
    const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(
        cJSON_ParseWithLengthOpts(json.c_str(), json.size() + 1, nullptr, true), cJSON_Delete);
    const auto* type = Field(root.get(), "type");
    Snapshot snapshot;
    if (!cJSON_IsString(type) || std::string_view(type->valuestring) != section.key ||
        !Decode(section.source, Field(root.get(), "data"), snapshot)) {
        ESP_LOGW(kTag, "Ignoring invalid cached %s", section.key);
        return;
    }
    section.saved = std::move(json);
    section.saved_at = received_at;
    Publish(std::move(snapshot), section);
    ESP_LOGI(kTag, "Restored %s from NVS (UTC %lld)", section.key,
             static_cast<long long>(received_at.value_or(0)));
}

esp_err_t Save(const Update& update) {
    nvs_handle_t handle;
    auto err = nvs_open_from_partition(kPartition, kNamespace, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }
    std::string record = update.json;
    record.push_back('\0');
    const int64_t epoch = update.received_at.value_or(0);
    record.append(reinterpret_cast<const char*>(&epoch), sizeof(epoch));
    err = nvs_set_blob(handle, update.section.key, record.data(), record.size());
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

void StoreUpdates(void*) {
    for (;;) {
        Update* pending;
        if (xQueueReceive(updates, &pending, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        std::unique_ptr<Update> update(pending);
        auto& section = update->section;
        const bool changed = update->json != section.saved;
        // An identical payload still confirms that the source was refreshed.
        if (changed || update->received_at != section.saved_at) {
            const auto err = Save(*update);
            if (err != ESP_OK) {
                ESP_LOGW(kTag, "Cannot save %s: %s", section.key, esp_err_to_name(err));
                dashboard_gatt_ack(update->stream, update->id, DASHBOARD_ACK_BUSY);
                continue;
            }
            section.saved = std::move(update->json);
            section.saved_at = update->received_at;
            Publish(changed ? std::move(update->snapshot) : Snapshot{}, section);
            ESP_LOGI(kTag, "Saved %s to NVS (UTC %lld)", section.key,
                     static_cast<long long>(section.saved_at.value_or(0)));
        }
        dashboard_gatt_ack(update->stream, update->id, DASHBOARD_ACK_OK);
    }
}

}  // namespace

void Initialize() {
    const auto init = nvs_flash_init_partition(kPartition);
    if (init != ESP_OK) {
        ESP_LOGW(kTag, "Cache partition unavailable: %s", esp_err_to_name(init));
        return;
    }

    nvs_handle_t handle;
    const auto err = nvs_open_from_partition(kPartition, kNamespace, NVS_READONLY, &handle);
    if (err == ESP_OK) {
        for (auto& section : sections) {
            Restore(handle, section);
        }
        nvs_close(handle);
    } else if (err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(kTag, "Cache unavailable: %s", esp_err_to_name(err));
    }

    updates = xQueueCreate(1, sizeof(Update*));
    if (updates == nullptr || xTaskCreate(StoreUpdates, "dashboard_nvs", 4096, nullptr,
                                          tskIDLE_PRIORITY + 1, nullptr) != pdPASS) {
        if (updates != nullptr) {
            vQueueDelete(updates);
            updates = nullptr;
        }
        ESP_LOGE(kTag, "Cannot start cache writer");
    }
}

Snapshot Latest() {
    const std::lock_guard lock(snapshot_mutex);
    return latest;
}

std::optional<dashboard_ack_status_t> Apply(std::string_view name, const cJSON* data,
                                            std::string_view json, uint32_t stream, uint8_t id) {
    if (name == "hello") {
        double version;
        std::string host;
        return Read(data, "ver", version) && version > 0 && std::trunc(version) == version &&
                       Read(data, "host", host)
                   ? DASHBOARD_ACK_OK
                   : DASHBOARD_ACK_BAD_JSON;
    }
    for (auto& section : sections) {
        if (name != section.key) {
            continue;
        }
        Snapshot snapshot;
        if (!Decode(section.source, data, snapshot)) {
            return DASHBOARD_ACK_BAD_JSON;
        }
        if (updates == nullptr) {
            return DASHBOARD_ACK_BUSY;
        }
        const auto received_at = dashboard_clock::Read().utc;
        auto update = std::make_unique<Update>(
            Update{section, std::move(snapshot), std::string(json), received_at, stream, id});
        auto* pending = update.release();
        if (xQueueSend(updates, &pending, 0) != pdTRUE) {
            delete pending;
            return DASHBOARD_ACK_BUSY;
        }
        return std::nullopt;
    }

    // Keep forward-compatible ACK behavior for unrecognized message types.
    return DASHBOARD_ACK_OK;
}

}  // namespace dashboard_snapshot

#endif
