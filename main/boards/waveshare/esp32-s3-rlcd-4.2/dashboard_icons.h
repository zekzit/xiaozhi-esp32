#pragma once

#include "dashboard_canvas.h"

namespace dashboard_graphics {

enum class Icon {
    Sun,
    Cloud,
    CloudFilled,
    Partly,
    Rain,
    Storm,
    Moon,
    Thermometer,
    Drop,
    Calendar,
    Todo,
    Mic
};

void DrawIcon(const Canvas& canvas, Icon icon, int x, int y, int size);
void DrawBluetooth(const Canvas& canvas, int x, int y, bool online = true);
void DrawPageDots(const Canvas& canvas, int active, int count = 6, int y = 289);

}  // namespace dashboard_graphics
