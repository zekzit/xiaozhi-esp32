#pragma once

#include <cstdint>
#include <ctime>

#include "dashboard_ai.h"
#include "dashboard_canvas.h"
#include "dashboard_room.h"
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
    int utc_offset_minutes = 0;
    std::optional<time_t> last_sync;
    std::optional<int64_t> room_age_minutes;
    const dashboard_ai::View* ai = nullptr;
    int64_t uptime_ms = 0;
    size_t ai_page = 0;
    int agent_frame = -1;  // Negative when the PC activity badge is hidden.
};

bool HasMoreAiPages(const dashboard_ai::View& ai, size_t page);
void DrawAgentSpinner(const dashboard_graphics::Canvas& canvas, int frame);

void Draw(const dashboard_graphics::Canvas& canvas, Page page,
          const dashboard_snapshot::Snapshot& snapshot, std::optional<time_t> local_epoch,
          const SystemStatus& status,
          const std::optional<dashboard_room::Reading>& room = std::nullopt,
          const dashboard_room::History* room_history = nullptr);

}  // namespace dashboard_pages
