#include "dashboard_pages.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

#include "dashboard_icons.h"

namespace dashboard_pages {
namespace {

using namespace dashboard_graphics;
using enum dashboard_font::Size;
using dashboard_room::History;
using dashboard_room::Reading;

constexpr int kLeft = 12;
constexpr int kRight = 388;
constexpr int kWidth = kRight - kLeft;
constexpr int kAgentSpinnerX = 337;
constexpr int kAgentSpinnerY = 18;
constexpr int kAgentSpinnerRadius = 6;
constexpr TextStyle kRightAligned{.align = Align::Right};
constexpr TextStyle kCentered{.align = Align::Center};
constexpr std::string_view kNoData = "ยังไม่มีข้อมูล";
constexpr const char* kWeekdays[] = {"อาทิตย์", "จันทร์", "อังคาร", "พุธ", "พฤหัสบดี", "ศุกร์", "เสาร์"};
constexpr const char* kShortDays[] = {"อา.", "จ.", "อ.", "พ.", "พฤ.", "ศ.", "ส."};
constexpr const char* kShortMonths[] = {"ม.ค.", "ก.พ.", "มี.ค.", "เม.ย.", "พ.ค.", "มิ.ย.",
                                        "ก.ค.", "ส.ค.", "ก.ย.", "ต.ค.",  "พ.ย.", "ธ.ค."};
constexpr const char* kMonths[] = {"มกราคม",  "กุมภาพันธ์", "มีนาคม",  "เมษายน", "พฤษภาคม",  "มิถุนายน",
                                   "กรกฎาคม", "สิงหาคม",  "กันยายน", "ตุลาคม",  "พฤศจิกายน", "ธันวาคม"};

std::string Number(double value, const char* unit) {
    char text[40];
    std::snprintf(text, sizeof(text), "%.4g%s", std::round(value), unit);
    return text;
}

std::string Temperature(int tenths, const char* unit = "") {
    char text[16];
    std::snprintf(text, sizeof(text), "%.1f%s", tenths / 10.0, unit);
    return text;
}

std::string_view Comfort(const Reading& reading) {
    if (reading.temperature > 270) {
        return "ร้อน";
    }
    if (reading.temperature < 240) {
        return "หนาว";
    }
    if (reading.humidity > 600) {
        return "ชื้น";
    }
    if (reading.humidity < 400) {
        return "แห้ง";
    }
    return "สบาย";
}

void Header(const Canvas& canvas, std::string_view title, const SystemStatus& status,
            std::string_view detail = {}, int title_x = kLeft) {
    const bool agent_working = status.agent_frame >= 0;
    const int detail_right = agent_working ? 321 : 366;
    const int title_width = dashboard_font::Measure(title, Px18);
    int detail_width = std::min(200, dashboard_font::Measure(detail, Px16));
    if (agent_working && detail_right - detail_width - 8 < title_x + title_width) {
        detail_width = 0;
    }
    canvas.Text(title, Px18, title_x, 25, detail_right - title_x - 8 - detail_width);
    if (detail_width > 0) {
        canvas.Text(detail, Px16, detail_right, 25, detail_width, kRightAligned);
    }
    if (agent_working) {
        DrawAgentSpinner(canvas, status.agent_frame);
        canvas.Text("AI", Px16, 366, 24, 19, kRightAligned);
    }
    DrawBluetooth(canvas, 377, 8, status.online);
    canvas.Rect(kLeft, 32, kWidth, 2);
}

int LargeNumber(const Canvas& canvas, std::string_view text, int x, int baseline, int max_width,
                int scale, Align align = Align::Left) {
    const int width = dashboard_font::Measure(text, Px22);
    scale = std::clamp(max_width / std::max(1, width), 1, scale);
    const int used = dashboard_font::Fit(text, Px22, max_width / scale).width * scale;
    struct {
        const Canvas& canvas;
        int x;
        int baseline;
        int scale;
    } drawing{canvas, align == Align::Right ? x - used : x, baseline, scale};
    dashboard_font::Draw(
        text, Px22, 0, 0, max_width / scale,
        [](void* context, int px, int py) {
            const auto& d = *static_cast<decltype(drawing)*>(context);
            d.canvas.Rect(d.x + px * d.scale, d.baseline + py * d.scale, d.scale, d.scale);
        },
        &drawing);
    return used;
}

Icon WeatherIcon(std::string_view icon) {
    constexpr std::pair<std::string_view, Icon> icons[] = {
        {"sun", Icon::Sun},     {"partly", Icon::Partly}, {"rain", Icon::Rain},
        {"storm", Icon::Storm}, {"moon", Icon::Moon},     {"cloudFilled", Icon::CloudFilled},
    };
    for (const auto& [name, value] : icons) {
        if (name == icon) {
            return value;
        }
    }
    return Icon::Cloud;
}

int EventMinute(std::string_view time) {
    if (time.size() != 5 || time[2] != ':' ||
        time.find_first_not_of("0123456789", 3) != std::string_view::npos ||
        time.substr(0, 2).find_first_not_of("0123456789") != std::string_view::npos) {
        return -1;
    }
    const int hour = (time[0] - '0') * 10 + time[1] - '0';
    const int minute = (time[3] - '0') * 10 + time[4] - '0';
    return hour < 24 && minute < 60 ? hour * 60 + minute : -1;
}

struct Agenda {
    std::array<const dashboard_snapshot::Event*, 5> rows{};
    size_t count = 0;
};

bool IsAgendaDate(const dashboard_snapshot::Snapshot& snapshot, const std::tm* local,
                  int offset = 0) {
    if (snapshot.events_date.empty()) {
        return offset == 0;
    }
    if (!local) {
        return false;
    }
    auto day = *local;
    day.tm_mday += offset;
    timegm(&day);
    char date[16]{};
    std::strftime(date, sizeof(date), "%Y-%m-%d", &day);
    return snapshot.events_date == date;
}

Agenda Upcoming(const dashboard_snapshot::Snapshot& snapshot, const std::tm* local, int now) {
    Agenda agenda;
    if (!snapshot.events) {
        return agenda;
    }
    if (!IsAgendaDate(snapshot, local)) {
        if (snapshot.tomorrow && IsAgendaDate(snapshot, local, -1)) {
            const int start = EventMinute(snapshot.tomorrow->time);
            if (start < 0 || now < 0 || start >= now) {
                agenda.rows[0] = snapshot.tomorrow.get();
                agenda.count = 1;
            }
        }
        return agenda;
    }
    for (const auto& event : *snapshot.events) {
        const int start = EventMinute(event.time);
        if (now >= 0 && start >= 0 && start < now) {
            continue;
        }
        ++agenda.count;
        const auto row = std::find_if(agenda.rows.begin(), agenda.rows.end(), [&](auto* other) {
            return !other ||
                   (start >= 0 && (EventMinute(other->time) < 0 || event.time < other->time));
        });
        if (row != agenda.rows.end()) {
            std::move_backward(row, agenda.rows.end() - 1, agenda.rows.end());
            *row = &event;
        }
    }
    return agenda;
}

std::string RelativeTime(int minutes) {
    if (minutes < 0) {
        return {};
    }
    if (minutes == 0) {
        return "ตอนนี้";
    }
    if (minutes < 60) {
        return "อีก " + std::to_string(minutes) + " นาที";
    }
    return "อีก " + std::to_string(minutes / 60) + " ชม.";
}

// Reserve the text column and the padding of any inverse badge before drawing.
int RightLabel(const Canvas& canvas, std::string_view label, int y, int max_width, bool inverse,
               Ink ink = Ink::Black, int right = kRight) {
    if (label.empty()) {
        return right;
    }
    const int padding = inverse ? 5 : 0;
    const int width = dashboard_font::Fit(label, Px16, max_width - 2 * padding).width;
    if (inverse) {
        canvas.Rect(right - width - 2 * padding, y - 19, width + 2 * padding, 25);
    }
    canvas.Text(label, Px16, right - padding, y, width,
                {.ink = inverse ? Ink::White : ink, .align = Align::Right});
    return right - width - 2 * padding - 8;
}

void HomeClock(const Canvas& canvas, const std::tm* local) {
    char clock[8] = "--:--";
    if (local) {
        std::strftime(clock, sizeof(clock), "%H:%M", local);
    }
    LargeNumber(canvas, clock, 12, 132, 267, 5);
}

int MinutesUntil(const dashboard_snapshot::Event& event, int now) {
    const int start = EventMinute(event.time);
    return now >= 0 && start >= 0 ? start - now : -1;
}

void Home(const Canvas& canvas, const dashboard_snapshot::Snapshot& snapshot, const std::tm* local,
          int now, const SystemStatus& status, const std::optional<Reading>& room) {
    char date[96] = "รอซิงก์เวลาจาก PC";
    if (local) {
        std::snprintf(date, sizeof(date), "%s %d %s %d", kWeekdays[local->tm_wday], local->tm_mday,
                      kShortMonths[local->tm_mon], local->tm_year + 2443);
    }
    std::string detail;
    if (!status.online) {
        detail = "ออฟไลน์ " + std::to_string(status.offline_minutes) + " นาที";
    }
    Header(canvas, date, status, detail);
    HomeClock(canvas, local);
    if (const auto& weather = snapshot.weather) {
        DrawIcon(canvas, WeatherIcon(weather->icon), 344, 39, 44);
        LargeNumber(canvas, Number(weather->temperature, "°"), kRight, 132, 104, 3, Align::Right);
        canvas.Text(weather->condition, Px16, kRight, 157, 165, kRightAligned);
    } else {
        canvas.Text(kNoData, Px16, kRight, 157, 165, kRightAligned);
    }
    canvas.Rect(kLeft, 170, kWidth, 1);

    DrawIcon(canvas, Icon::Calendar, kLeft, 181, 22);
    canvas.Text("ถัดไป", Px16, 42, 198, 42);
    const auto* next = Upcoming(snapshot, local, now).rows.front();
    if (next) {
        const int minutes = MinutesUntil(*next, now);
        const int end =
            RightLabel(canvas, RelativeTime(minutes), 198, 106, minutes >= 0 && minutes <= 15);
        canvas.Text(next->time, EventMinute(next->time) < 0 ? Px16 : Px20, 88, 198, 60);
        canvas.Text(next->title, Px18, 156, 198, end - 156);
    } else {
        canvas.Text(snapshot.events ? "ไม่มีนัดหมายเหลือวันนี้" : kNoData, Px18, 88, 198, 300);
    }

    DrawIcon(canvas, Icon::Todo, kLeft, 215, 22);
    canvas.Text("งาน", Px16, 42, 232, 42);
    if (const auto& todos = snapshot.todos) {
        const auto open = std::count_if(todos->begin(), todos->end(),
                                        [](const auto& item) { return !item.done; });
        const auto urgent = std::count_if(todos->begin(), todos->end(), [](const auto& item) {
            return !item.done && item.urgent;
        });
        if (urgent) {
            RightLabel(canvas, "ด่วน " + std::to_string(urgent), 232, 106, true);
        }
        canvas.Text(open ? "ค้าง " + std::to_string(open) + " งาน" : "ไม่มีงานค้าง", Px18, 88, 232,
                    186);
    } else {
        canvas.Text(kNoData, Px18, 88, 232, 300);
    }

    DrawIcon(canvas, Icon::Thermometer, kLeft, 249, 22);
    canvas.Text("ห้อง", Px16, 42, 266, 42);
    if (room) {
        const int end = RightLabel(canvas, Comfort(*room), 266, 80, false);
        canvas.Text(
            Temperature(room->temperature, "°C") + " • " + Number(room->humidity / 10.0, "%"), Px18,
            88, 266, end - 88);
    } else {
        canvas.Text("--.-°C • --%", Px18, 88, 266, 300);
    }
}

void Weather(const Canvas& canvas, const dashboard_snapshot::Weather* weather, const SystemStatus& status) {
    Header(canvas, "สภาพอากาศ", status);
    if (!weather) {
        canvas.Text(kNoData, Px20, 200, 153, kWidth, kCentered);
        return;
    }
    const auto& w = *weather;
    DrawIcon(canvas, WeatherIcon(w.icon), 12, 44, 64);
    LargeNumber(canvas, Number(w.temperature, "°"), 88, 106, 110, 4);
    canvas.Text(w.condition, Px20, 206, 60, 182);
    canvas.Text("รู้สึกเหมือน " + Number(w.feels_like, "°"), Px16, 206, 80, 182);
    canvas.Text("ความชื้น " + Number(w.humidity, "%"), Px16, 206, 98, 182);
    canvas.Text("ลม " + Number(w.wind, " กม./ชม."), Px16, 206, 116, 182);
    canvas.Rect(kLeft, 124, kWidth, 1);
    canvas.Rect(kLeft, 213, kWidth, 1);

    if (w.hourly.empty()) {
        canvas.Text(kNoData, Px16, 200, 174, kWidth, kCentered);
    }
    for (size_t i = 0; i < std::min<size_t>(6, w.hourly.size()); ++i) {
        const auto& hour = w.hourly[i];
        const int center = 43 + i * 62;
        const double rain = std::clamp(hour.precipitation, 0.0, 100.0);
        canvas.Text(hour.time, Px16, center, 140, 60, kCentered);
        DrawIcon(canvas, WeatherIcon(hour.icon), center - 12, 144, 24);
        canvas.Text(Number(hour.temperature, "°"), Px16, center, 183, 60, kCentered);
        canvas.Frame(center - 18, 188, 36, 6);
        canvas.Rect(center - 17, 189, std::lround(34 * rain / 100), 4);
        canvas.Text(Number(rain, "%"), Px16, center, 208, 60, kCentered);
    }

    const size_t days = std::min<size_t>(3, w.daily.size());
    if (days == 0) {
        canvas.Text(kNoData, Px16, 200, 248, kWidth, kCentered);
        return;
    }
    double low = w.daily.front().low;
    double high = low;
    for (size_t i = 0; i < days; ++i) {
        const auto& d = w.daily[i];
        low = std::min({low, d.low, d.high});
        high = std::max({high, d.low, d.high});
    }
    // Halve before subtraction so even finite, extreme input cannot overflow.
    const auto position = [=](double value) {
        const double span = high / 2 - low / 2;
        return span > 0 ? static_cast<int>(std::lround(142 * ((value / 2 - low / 2) / span))) : 71;
    };
    for (size_t i = 0; i < days; ++i) {
        const auto& day = w.daily[i];
        const int y = 232 + i * 19;
        const int start = position(std::min(day.low, day.high));
        const int end = position(std::max(day.low, day.high));
        canvas.Text(day.day, Px16, kLeft, y, 80);
        DrawIcon(canvas, WeatherIcon(day.icon), 96, y - 16, 20);
        canvas.Text(Number(day.low, "°"), Px16, 180, y, 60, kRightAligned);
        canvas.Rect(190, y - 7, 146, 1);
        canvas.Rect(190 + start, y - 10, std::max(4, end - start), 6);
        canvas.Text(Number(day.high, "°"), Px16, kRight, y, 49, kRightAligned);
    }
}

void Calendar(const Canvas& canvas, const dashboard_snapshot::Snapshot& snapshot,
              const std::tm* local, int now, const SystemStatus& status) {
    char month[64] = {};
    if (local) {
        std::snprintf(month, sizeof(month), "%s %d", kMonths[local->tm_mon], local->tm_year + 2443);
    }
    Header(canvas, "ปฏิทิน", status, local ? month : "รอซิงก์เวลา");
    const int today = local ? (local->tm_wday + 6) % 7 : -1;
    const auto agenda = Upcoming(snapshot, local, now);
    const bool dated_today = IsAgendaDate(snapshot, local);
    const auto* tomorrow = dated_today ? snapshot.tomorrow.get() : nullptr;
    for (int i = 0; i < 7; ++i) {
        const int x = kLeft + i * 54;
        const bool active = i == today;
        const Ink ink = active ? Ink::White : Ink::Black;
        if (active) {
            canvas.Rect(x, 40, 50, 48);
        }
        const TextStyle centered{.ink = ink, .align = Align::Center};
        canvas.Text(kShortDays[(i + 1) % 7], Px16, x + 25, 57, 48, centered);
        if (local) {
            auto day = *local;
            day.tm_mday += i - today;
            // ESP-IDF's timegm normalizes month/year rollovers in-place.
            timegm(&day);
            canvas.Text(std::to_string(day.tm_mday), Px18, x + 25, 78, 48, centered);
        }
        if (active &&
            (agenda.count || (dated_today && snapshot.events && !snapshot.events->empty()))) {
            canvas.Rect(x + 22, 82, 6, 3, ink);
        }
    }
    canvas.Rect(kLeft, 94, kWidth, 1);

    if (agenda.count == 0) {
        canvas.Text(snapshot.events ? "ไม่มีนัดหมายเหลือวันนี้" : kNoData, Px20, 200, 150, kWidth,
                    kCentered);
    }
    const size_t visible = agenda.rows.size() - (tomorrow ? 1 : 0);
    for (size_t i = 0; i < std::min(agenda.count, visible); ++i) {
        const auto& event = *agenda.rows[i];
        const int y = 99 + i * 33;
        const bool first = i == 0;
        const Ink ink = first ? Ink::White : Ink::Black;
        if (first) {
            canvas.Rect(kLeft, y, kWidth, 32);
        }
        const int start = EventMinute(event.time);
        const auto relative = first && now >= 0 && start >= 0 ? RelativeTime(start - now) : "";
        const int end = RightLabel(canvas, relative.empty() ? event.duration : relative, y + 22,
                                   104, false, ink, 382);
        canvas.Text(event.time, start < 0 ? Px16 : Px20, 18, y + 22, 51, {.ink = ink});
        canvas.Rect(72, y + 5, 3, 23, ink);
        canvas.Text(event.title, Px18, 84, y + 22, end - 84, {.ink = ink});
    }
    if (agenda.count > visible) {
        canvas.Text("+ อีก " + std::to_string(agenda.count - visible) + " นัดหมาย", Px16, kRight,
                    tomorrow ? 249 : 277, kWidth, kRightAligned);
    }
    if (tomorrow) {
        canvas.Rect(kLeft, 257, kWidth, 1);
        canvas.Text("พรุ่งนี้", Px16, 18, 277, 51);
        canvas.Text(tomorrow->time, Px16, 76, 277, 50);
        canvas.Text(tomorrow->title, Px18, 133, 277, kRight - 133);
    }
}

void Todo(const Canvas& canvas, const std::vector<dashboard_snapshot::Todo>* todos,
          const SystemStatus& status) {
    if (!todos) {
        Header(canvas, "งาน", status);
        canvas.Text(kNoData, Px20, 200, 153, kWidth, kCentered);
        return;
    }
    const auto done =
        std::count_if(todos->begin(), todos->end(), [](const auto& item) { return item.done; });
    Header(canvas, "งาน", status,
           "ค้าง " + std::to_string(todos->size() - done) + " • เสร็จ " + std::to_string(done));
    const size_t filled = todos->empty() ? 0 : (10 * done + todos->size() / 2) / todos->size();
    for (size_t i = 0; i < 10; ++i) {
        const int x = kLeft + i * 38;
        if (i < filled) {
            canvas.Rect(x, 42, 34, 8);
        } else {
            canvas.Frame(x, 42, 34, 8);
        }
    }
    if (todos->empty()) {
        canvas.Text("ไม่มีงานในรายการ", Px20, 200, 153, kWidth, kCentered);
    }
    int row = 0;
    // Keep the incoming order within each group, without copying the snapshot.
    for (int group = 0; group < 3; ++group) {
        for (const auto& item : *todos) {
            const int item_group = item.done ? 2 : item.urgent ? 0 : 1;
            if (group != item_group) {
                continue;
            }
            const int y = 58 + row * 36;
            if (item.done) {
                canvas.Rect(kLeft, y + 8, 18, 18);
                canvas.Line(16, y + 17, 19, y + 21, 2, Ink::White);
                canvas.Line(19, y + 21, 26, y + 12, 2, Ink::White);
            } else {
                canvas.Frame(kLeft, y + 8, 18, 18, 2);
            }
            const int end = RightLabel(canvas, item.due, y + 23, 144, item.urgent && !item.done);
            canvas.Text(item.title, Px18, 40, y + 23, end - 40, {.dim = item.done});
            if (++row == 6) {
                return;
            }
        }
    }
}

void ComfortScale(const Canvas& canvas, int x, int width, int min, int max, int low, int high,
                  const char* unit, std::optional<int> value) {
    const auto pos = [=](int tenths) {
        return x + (width - 1) * (std::clamp(tenths, min * 10, max * 10) - min * 10) /
                       ((max - min) * 10);
    };
    canvas.Frame(x, 138, width, 10);
    canvas.Dither(pos(low * 10), 139, pos(high * 10) - pos(low * 10), 8, 8);
    if (value) {
        const int marker = pos(*value);
        canvas.Rect(marker - 4, 135, 9, 16, Ink::White);
        canvas.Rect(marker - 2, 136, 5, 14);
    }
    canvas.Text(Number(min, unit), Px16, x, 164, width);
    canvas.Text(Number(max, unit), Px16, x + width, 164, width, kRightAligned);
}

void RoomChart(const Canvas& canvas, const History* history, int y, bool temperature) {
    constexpr int x = 60;
    constexpr int height = 30;
    const int bottom = y + height - 1;
    canvas.Rect(56, y, 1, height);
    canvas.Rect(56, bottom, 333, 1);
    if (!history || !history->min) {
        canvas.Text("ยังไม่มีประวัติ", Px16, 222, y + 21, 320, kCentered);
        return;
    }
    const auto field = temperature ? &Reading::temperature : &Reading::humidity;
    const int min = (*history->min).*field;
    const int max = (*history->max).*field;
    const auto label = [temperature](int tenths) {
        return temperature ? Temperature(tenths, "°") : Number(tenths / 10.0, "%");
    };
    canvas.Text(label(max), Px16, kLeft, y + 11, 44);
    canvas.Text(label(min), Px16, kLeft, bottom, 44);

    std::optional<int> previous_y;
    for (int col = 0; col < History::kColumns; ++col) {
        const auto& reading = history->columns[col];
        if (!reading) {
            previous_y.reset();
            continue;
        }
        const int point = max == min
                              ? y + height / 2
                              : bottom - 2 - ((*reading).*field - min) * (height - 5) / (max - min);
        if (temperature) {
            canvas.Dither(x + col, point + 1, 1, bottom - point - 1, 4);
        }
        if (previous_y) {
            canvas.Line(x + col - 1, *previous_y, x + col, point, 2);
        } else {
            canvas.Rect(x + col, point, 2, 2);
        }
        previous_y = point;
    }
}

void Room(const Canvas& canvas, const dashboard_snapshot::Weather* weather, const SystemStatus& status,
          const std::optional<Reading>& room, const History* history) {
    Header(canvas, "สภาพห้อง", status, weather ? "ข้างนอก " + Number(weather->temperature, "°") : "");
    DrawIcon(canvas, Icon::Thermometer, 12, 42, 22);
    canvas.Text("อุณหภูมิ", Px16, 40, 59, 152);
    const int temperature_width =
        LargeNumber(canvas, room ? Temperature(room->temperature) : "--.-", 12, 116, 134, 3);
    canvas.Text("°C", Px22, 16 + temperature_width, 116, 44);
    canvas.Rect(204, 42, 1, 84);
    DrawIcon(canvas, Icon::Drop, 210, 42, 22);
    canvas.Text("ความชื้น", Px16, 238, 59, 150);
    const int humidity_width =
        LargeNumber(canvas, room ? Number(room->humidity / 10.0, "") : "--.-", 210, 116, 134, 3);
    canvas.Text("%", Px22, 214 + humidity_width, 116, 40);
    ComfortScale(canvas, 12, 186, 18, 35, 24, 27, "°",
                 room ? std::optional<int>(room->temperature) : std::nullopt);
    ComfortScale(canvas, 210, 178, 30, 80, 40, 60, "%",
                 room ? std::optional<int>(room->humidity) : std::nullopt);
    canvas.Rect(kLeft, 172, kWidth, 1);
    RoomChart(canvas, history, 178, true);
    RoomChart(canvas, history, 218, false);
    canvas.Text("24 ชม. ก่อน", Px16, 60, 268, 140);
    canvas.Text("ตอนนี้", Px16, kRight, 268, 140, kRightAligned);
}

constexpr std::string_view kWhitespace = " \t\r\n";

std::string_view NextLine(std::string_view& rest, dashboard_font::Size size, int width) {
    rest.remove_prefix(std::min(rest.find_first_not_of(kWhitespace), rest.size()));
    auto line = rest.substr(0, rest.find_first_of("\r\n"));
    const auto fitted = dashboard_font::Fit(line, size, width);
    if (fitted.ellipsis) {
        line = fitted.prefix;
        const auto space = line.find_last_of(" \t");
        if (space != std::string_view::npos) {
            line = line.substr(0, space);
        }
    }
    rest.remove_prefix(line.size());
    return line;
}

bool IsThai(std::string_view text) {
    return text.starts_with("\xe0\xb8") || text.starts_with("\xe0\xb9");
}

size_t RevealedBytes(std::string_view text, int64_t elapsed_ms) {
    auto rest = text;
    while (!rest.empty() && elapsed_ms >= 0) {
        rest.remove_prefix(std::min(rest.find_first_not_of(kWhitespace), rest.size()));
        const bool thai = IsThai(rest);
        dashboard_font::AdvanceCluster(rest);
        // Whitespace-delimited words are shown together. For unspaced Thai, reveal
        // typographic clusters without splitting a vowel or tone mark from its base.
        while (!thai && !rest.empty() && kWhitespace.find(rest.front()) == std::string_view::npos &&
               !IsThai(rest)) {
            dashboard_font::AdvanceCluster(rest);
        }
        elapsed_ms -= thai ? 75 : 225;
    }
    return text.size() - rest.size();
}

size_t RevealedReplyBytes(const dashboard_ai::View& ai) {
    if (ai.caption_count == 0 || ai.playback_ms == 0) {
        return 0;
    }
    size_t caption = 0;
    while (caption + 1 < ai.caption_count &&
           ai.captions[caption + 1].playback_ms <= ai.playback_ms) {
        ++caption;
    }
    const auto [offset, start] = ai.captions[caption];
    const auto end =
        caption + 1 < ai.caption_count ? ai.captions[caption + 1].offset : ai.reply.size();
    const std::string_view reply = ai.reply;
    return offset + RevealedBytes(reply.substr(offset, end - offset),
                                  static_cast<int64_t>(ai.playback_ms) - start);
}

struct QuestionBubble {
    static constexpr int kTop = 44;
    static constexpr int kTextWidth = kWidth - 24;
    std::array<std::string_view, 2> lines{};
    int count = 0;
    int width = 0;

    explicit QuestionBubble(std::string_view question) {
        while (!question.empty() && count < static_cast<int>(lines.size())) {
            const auto rest = question;
            auto line = NextLine(question, Px20, kTextWidth);
            if (count + 1 == static_cast<int>(lines.size()) && !question.empty()) {
                line = rest.substr(0, rest.find_first_of("\r\n"));
            }
            if (!line.empty()) {
                lines[count++] = line;
                width = std::max(width, dashboard_font::Fit(line, Px20, kTextWidth).width);
            }
        }
    }

    int Bottom() const { return kTop + (count == 0 ? 0 : count * 28 + 12); }
    int AnswerBaseline() const { return Bottom() + 32; }
    size_t AnswerLinesPerPage() const { return (252 - AnswerBaseline()) / 30 + 1; }

    void Draw(const Canvas& canvas) const {
        if (count == 0) {
            return;
        }
        const int x = kRight - width - 24;
        canvas.RoundedRect(x, kTop, width + 24, Bottom() - kTop, 8);
        for (int i = 0; i < count; ++i) {
            canvas.Text(lines[i], Px20, x + 12, kTop + 27 + i * 28, width, {.ink = Ink::White});
        }
    }
};

size_t AnswerLineCount(std::string_view reply) {
    size_t count = 0;
    while (!NextLine(reply, Px20, kWidth).empty()) {
        ++count;
    }
    return count;
}

void AiAnswer(const Canvas& canvas, const dashboard_ai::View& ai, const QuestionBubble& bubble,
              size_t page) {
    const bool speaking = ai.phase == dashboard_ai::Phase::Speaking;
    const auto bytes = speaking ? RevealedReplyBytes(ai) : ai.reply.size();
    const auto per_page = bubble.AnswerLinesPerPage();
    const std::string_view reply = ai.reply;
    auto rest = reply;
    size_t first = page * per_page;
    if (speaking) {
        // Follow the last line whose text has started appearing.
        size_t index = 0;
        for (;;) {
            const auto line = NextLine(rest, Px20, kWidth);
            if (line.empty() || static_cast<size_t>(line.data() - reply.data()) >= bytes) {
                break;
            }
            first = index++ / per_page * per_page;
        }
        rest = reply;
    }
    for (size_t i = 0; i < first; ++i) {
        NextLine(rest, Px20, kWidth);
    }
    for (size_t i = 0; i < per_page; ++i) {
        const auto line = NextLine(rest, Px20, kWidth);
        if (line.empty()) {
            break;
        }
        const size_t offset = line.data() - reply.data();
        if (offset >= bytes) {
            break;
        }
        canvas.Text(line.substr(0, bytes - offset), Px20, kLeft, bubble.AnswerBaseline() + i * 30,
                    kWidth);
    }
    std::string_view hint = speaking ? "กด KEY เพื่อข้าม" : "กด KEY ค้างเพื่อถามใหม่";
    char page_hint[72];
    if (!speaking) {
        const auto pages = (AnswerLineCount(reply) + per_page - 1) / per_page;
        if (page + 1 < pages) {
            std::snprintf(page_hint, sizeof(page_hint), "กด KEY เพื่ออ่านต่อ (%u/%u)",
                          static_cast<unsigned>(page + 1), static_cast<unsigned>(pages));
            hint = page_hint;
        }
    }
    canvas.Text(hint, Px16, 200, 272, kWidth, kCentered);
}

void Ai(const Canvas& canvas, const SystemStatus& status) {
    using dashboard_ai::Phase;
    const dashboard_ai::View empty;
    const auto& ai = status.ai ? *status.ai : empty;
    const double t = (status.uptime_ms % 60'000) / 1000.0;
    const double level = std::sqrt(ai.level / 100.0);
    if (ai.phase == Phase::Listening || ai.phase == Phase::Speaking) {
        const bool listening = ai.phase == Phase::Listening;
        if (listening) {
            DrawIcon(canvas, Icon::Mic, 12, 10, 18);
        } else {
            for (int i = 0; i < 5; ++i) {
                const int h = 4 + std::lround(12 * level * std::abs(std::sin(i * 1.3 + t * 10)));
                canvas.Rect(12 + i * 7, 18 - h / 2, 4, h);
            }
        }
        Header(canvas, listening ? "กำลังฟัง..." : "กำลังตอบ", status, {}, listening ? 36 : 54);
    } else {
        Header(canvas, ai.phase == Phase::Thinking ? "กำลังคิด..." : "ผู้ช่วย AI", status);
    }

    switch (ai.phase) {
        case Phase::Idle: {
            DrawIcon(canvas, Icon::Mic, 164, 52, 72);
            canvas.Text("กดปุ่ม KEY ค้างแล้วพูด", Px20, 200, 166, kWidth, kCentered);
            const auto detail = status.wifi == "ยังไม่ได้ตั้งค่า" || status.wifi == "เชื่อมต่อไม่ได้"
                                    ? status.wifi
                                    : "ถามเรื่องเวลา อากาศ นัดหมาย หรืองานได้";
            canvas.Text(detail, Px16, 200, 192, kWidth, kCentered);
            canvas.Rect(60, 212, 280, 1);
            canvas.Text("ลองถามว่า", Px16, 200, 234, kWidth, kCentered);
            canvas.Text("“วันนี้ฝนจะตกไหม”", Px20, 200, 260, kWidth, kCentered);
            break;
        }
        case Phase::Listening: {
            for (int i = 0; i < 32; ++i) {
                const double envelope = std::abs(std::sin(i * 0.55 + t * 5)) *
                                        (0.55 + 0.45 * std::sin(i * 1.7 + t * 9));
                const int h = 4 + std::lround(52 * envelope * level);
                canvas.Rect(40 + i * 10, 96 - h / 2, 6, h);
            }
            const auto elapsed = status.uptime_ms - ai.transcript_at_ms;
            auto text =
                std::string_view(ai.transcript).substr(0, RevealedBytes(ai.transcript, elapsed));
            std::array<std::string_view, 2> lines{};
            while (!text.empty()) {
                const auto line = NextLine(text, Px22, 360);
                if (!line.empty()) {
                    lines = {lines[1], line};
                }
            }
            canvas.Text(lines[0].empty() ? lines[1] : lines[0], Px22, 200, 186, 360, kCentered);
            if (!lines[0].empty()) {
                canvas.Text(lines[1], Px22, 200, 218, 360, kCentered);
            }
            canvas.Text("กด KEY เพื่อส่ง · กดค้างเพื่อยกเลิก", Px16, 200, 272, kWidth, kCentered);
            break;
        }
        case Phase::Connecting:
        case Phase::Thinking: {
            const QuestionBubble bubble(ai.transcript);
            bubble.Draw(canvas);
            const int cy = (bubble.Bottom() + 250) / 2;
            const double angle = std::fmod(t * 4.2, 6.283185307);
            canvas.Ring(200, cy, 22, 2);
            canvas.Arc(200, cy, 22, angle, angle + 1.6, 6);
            if (ai.phase == Phase::Connecting) {
                canvas.Text(status.wifi, Px16, 200, 208, kWidth, kCentered);
            }
            canvas.Text("กด KEY เพื่อยกเลิก", Px16, 200, 272, kWidth, kCentered);
            break;
        }
        case Phase::Speaking:
        case Phase::Done: {
            const QuestionBubble bubble(ai.transcript);
            bubble.Draw(canvas);
            AiAnswer(canvas, ai, bubble, status.ai_page);
            break;
        }
        case Phase::Pairing:
            canvas.Text("ใช้รหัสนี้ที่ xiaozhi.me แล้วเริ่มใหม่", Px20, 200, 150, kWidth, kCentered);
            canvas.Text(ai.pairing, Px22, 200, 192, kWidth, kCentered);
            break;
        case Phase::Failed:
            canvas.Text("เชื่อมต่อผู้ช่วยไม่ได้ · ลองใหม่", Px20, 200, 150, kWidth, kCentered);
            break;
    }
}

std::string UpdateTime(std::optional<time_t> utc, bool clock_valid, int offset_minutes,
                       std::string_view missing) {
    if (!utc) {
        return std::string(missing);
    }
    const time_t epoch = *utc + offset_minutes * 60;
    std::tm updated{};
    if (gmtime_r(&epoch, &updated) == nullptr) {
        return "ไม่ทราบเวลา";
    }
    char text[40];
    std::snprintf(text, sizeof(text), "%02d/%02d/%04d %02d:%02d%s", updated.tm_mday,
                  updated.tm_mon + 1, updated.tm_year + 2443, updated.tm_hour, updated.tm_min,
                  clock_valid ? "" : " UTC");
    return text;
}

void Status(const Canvas& canvas, const dashboard_snapshot::Snapshot& snapshot, bool clock_valid,
            const SystemStatus& status, bool room_readable) {
    Header(canvas, "สถานะระบบ", status, "อัปเดตล่าสุด");
    std::string link = status.online ? "เชื่อมต่อ PC" : "รอเชื่อมต่อ PC";
    if (status.rssi) {
        link += " • " + std::to_string(*status.rssi) + " dBm";
    }
    const int offset = status.utc_offset_minutes;
    const auto synced = UpdateTime(status.last_sync, clock_valid, offset,
                                   clock_valid ? "ไม่ทราบเวลาซิงก์" : "รอซิงก์จาก PC");
    const auto weather = UpdateTime(snapshot.weather_updated, clock_valid, offset,
                                    snapshot.weather ? "ไม่ทราบเวลา" : kNoData);
    const auto events = UpdateTime(snapshot.events_updated, clock_valid, offset,
                                   snapshot.events ? "ไม่ทราบเวลา" : kNoData);
    const auto todos = UpdateTime(snapshot.todos_updated, clock_valid, offset,
                                  snapshot.todos ? "ไม่ทราบเวลา" : kNoData);
    std::string room = "ยังไม่มีข้อมูล";
    if (status.room_age_minutes) {
        room = room_readable ? "อัปเดต " : "อ่านไม่ได้ • ล่าสุด ";
        room += *status.room_age_minutes == 0 ? "< 1" : std::to_string(*status.room_age_minutes);
        room += " นาที";
    }
    const std::pair<std::string_view, std::string_view> rows[] = {
        {"Bluetooth", link},
        {"อุปกรณ์", status.device.empty() ? "—" : status.device},
        {"เวลา PC + RTC", synced},
        {"สภาพอากาศ", weather},
        {"ปฏิทิน", events},
        {"งาน", todos},
        {"สภาพห้อง", room},
        {"Wi-Fi", status.wifi},
        {"เฟิร์มแวร์", status.version},
    };
    for (size_t i = 0; i < std::size(rows); ++i) {
        const int y = 51 + i * 22;
        canvas.Text(rows[i].first, Px16, kLeft, y, 146);
        canvas.Text(rows[i].second, Px16, kRight, y, 220, kRightAligned);
    }
    canvas.RoundedFrame(kLeft, 234, kWidth, 44, 4, 2);
    canvas.Text("KEY สั้น: หน้าถัดไป • KEY ค้าง: ผู้ช่วย AI", Px16, 200, 252, 360, kCentered);
    canvas.Text("BOOT สั้น: หน้าหลัก • BOOT ค้าง: รีเฟรช", Px16, 200, 271, 360, kCentered);
}

}  // namespace

bool HasMoreAiPages(const dashboard_ai::View& ai, size_t page) {
    return AnswerLineCount(ai.reply) > (page + 1) * QuestionBubble(ai.transcript).AnswerLinesPerPage();
}

void DrawAgentSpinner(const Canvas& canvas, int frame) {
    constexpr double kPi = 3.141592653589793;
    const double angle = frame * kPi / 4 - kPi / 2;
    canvas.Rect(kAgentSpinnerX - 7, kAgentSpinnerY - 7, 16, 16, Ink::White);
    canvas.Arc(kAgentSpinnerX, kAgentSpinnerY, kAgentSpinnerRadius, angle, angle + 1.35 * kPi, 2);
}

void Draw(const Canvas& canvas, Page page, const dashboard_snapshot::Snapshot& snapshot,
          std::optional<time_t> local_epoch, const SystemStatus& status,
          const std::optional<Reading>& room, const History* room_history) {
    std::tm wall_time{};
    const auto* local = local_epoch ? gmtime_r(&*local_epoch, &wall_time) : nullptr;
    const int now = local ? local->tm_hour * 60 + local->tm_min : -1;
    canvas.Clear();
    switch (page) {
        case Page::Home:
            Home(canvas, snapshot, local, now, status, room);
            break;
        case Page::Weather:
            Weather(canvas, snapshot.weather.get(), status);
            break;
        case Page::Calendar:
            Calendar(canvas, snapshot, local, now, status);
            break;
        case Page::Todo:
            Todo(canvas, snapshot.todos.get(), status);
            break;
        case Page::Room:
            Room(canvas, snapshot.weather.get(), status, room, room_history);
            break;
        case Page::Ai:
            Ai(canvas, status);
            break;
        case Page::Status:
            Status(canvas, snapshot, local != nullptr, status, room.has_value());
            return;
    }
    DrawPageDots(canvas, static_cast<int>(page), static_cast<int>(Page::Status));
}

}  // namespace dashboard_pages
