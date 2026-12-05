#pragma once

#include <cstdint>
#include <ctime>

#include "dashboard_canvas.h"
#include "dashboard_snapshot.h"

namespace dashboard_pages {

enum class Page { Home, Weather, Calendar, Todo, Room, Ai, Status };

struct SystemStatus {
    bool online = false;
    std::string_view device;
    std::string_view version;
    std::optional<int> rssi;
    std::string_view wifi = "ปิด";
    int64_t offline_minutes = 0;
};

void Draw(const dashboard_graphics::Canvas& canvas, Page page,
          const dashboard_snapshot::Snapshot& snapshot, std::optional<time_t> local_epoch,
          const SystemStatus& status);

}  // namespace dashboard_pages
