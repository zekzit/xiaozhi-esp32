#pragma once

#include <ctime>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dashboard_protocol.h"

struct cJSON;

namespace dashboard_snapshot {

struct Hour {
    std::string time;
    std::string icon;
    double temperature;
    double precipitation;
};

struct Day {
    std::string day;
    std::string icon;
    double low;
    double high;
};

struct Weather {
    double temperature;
    double feels_like;
    std::string condition;
    std::string icon;
    double humidity;
    double wind;
    std::vector<Hour> hourly;
    std::vector<Day> daily;
};

struct Event {
    std::string time;
    std::string title;
    std::string duration;
};

struct Todo {
    std::string title;
    std::string due;
    bool urgent;
    bool done;
};

// Each source arrives on its own schedule. A null pointer means that source
// has never been received; an empty list is a valid update.
struct Snapshot {
    std::shared_ptr<const Weather> weather;
    std::shared_ptr<const std::vector<Event>> events;
    std::string events_date;  // ISO date; empty for snapshots from older senders.
    std::shared_ptr<const Event> tomorrow;
    std::shared_ptr<const std::vector<Todo>> todos;
    std::optional<time_t> weather_updated;
    std::optional<time_t> events_updated;
    std::optional<time_t> todos_updated;

    bool operator==(const Snapshot&) const = default;
};

void Initialize();
Snapshot Latest();

// No status means the storage task will ACK after committing the update.
std::optional<dashboard_ack_status_t> Apply(std::string_view type, const cJSON* data,
                                            std::string_view json, uint32_t stream, uint8_t id);

}  // namespace dashboard_snapshot
