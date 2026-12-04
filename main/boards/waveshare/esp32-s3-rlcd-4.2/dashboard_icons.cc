#include "dashboard_icons.h"

#include <algorithm>
#include <cmath>

namespace dashboard_graphics {
namespace {

constexpr double kPi = 3.14159265358979323846;

int Round(double value) { return static_cast<int>(std::floor(value + 0.5)); }

void SunRays(const Canvas& canvas, int x, int y, int inner, int outer, int stroke) {
    for (int i = 0; i < 8; ++i) {
        const double angle = i * kPi / 4;
        const double dx = std::cos(angle);
        const double dy = std::sin(angle);
        canvas.Line(x + dx * inner, y + dy * inner, x + dx * outer, y + dy * outer, stroke);
    }
}

void Sun(const Canvas& canvas, int x, int y, int size) {
    const int cx = Round(x + size / 2.0);
    const int cy = Round(y + size / 2.0);
    const int r = std::max(3, Round(size * 0.23));
    const int stroke = size >= 40 ? 3 : 2;
    canvas.Ring(cx, cy, r, stroke);
    SunRays(canvas, cx, cy, r + std::max(3, Round(size * 0.12)), Round(size * 0.47), stroke);
}

void Cloud(const Canvas& canvas, int x, int y, int width, bool filled = false) {
    auto layer = [&](int grow, Ink ink) {
        canvas.Disc(Round(x + 0.27 * width), Round(y + 0.36 * width), Round(0.20 * width) + grow,
                    ink);
        canvas.Disc(Round(x + 0.50 * width), Round(y + 0.25 * width), Round(0.27 * width) + grow,
                    ink);
        canvas.Disc(Round(x + 0.74 * width), Round(y + 0.37 * width), Round(0.21 * width) + grow,
                    ink);
        canvas.RoundedRect(Round(x + 0.07 * width) - grow, Round(y + 0.36 * width) - grow,
                           Round(0.88 * width) + 2 * grow, Round(0.22 * width) + 2 * grow,
                           Round(0.10 * width), ink);
    };
    if (!filled) {
        layer(2, Ink::Black);
    }
    layer(0, filled ? Ink::Black : Ink::White);
}

void Partly(const Canvas& canvas, int x, int y, int size) {
    const int cx = Round(x + size * 0.36);
    const int cy = Round(y + size * 0.36);
    const int r = std::max(4, Round(size * 0.2));
    const int stroke = size >= 40 ? 3 : 2;
    const int inner = r + (size >= 40 ? 5 : 3);
    canvas.Ring(cx, cy, r, stroke);
    SunRays(canvas, cx, cy, inner, inner + std::max(2, Round(size * 0.09)), stroke);
    const int width = Round(size * 0.74);
    Cloud(canvas, x + size - width, y + size - Round(0.58 * width), width);
}

void RainOrStorm(const Canvas& canvas, int x, int y, int size, bool storm) {
    const int width = Round(size * 0.84);
    const int cloud_y = y + Round(size * 0.02);
    Cloud(canvas, x + Round((size - width) / 2.0), cloud_y, width);
    const int bottom = cloud_y + Round(0.58 * width);
    const int stroke = size >= 40 ? 3 : 2;
    if (storm) {
        const int cx = Round(x + size / 2.0);
        const int top = bottom + 1;
        const int height = Round(size * 0.14);
        canvas.Line(cx + 3, top, cx - 3, top + height, stroke);
        canvas.Line(cx - 3, top + height, cx + 3, top + height, stroke);
        canvas.Line(cx + 3, top + height, cx - 2, top + height * 2, stroke);
        return;
    }
    const int top = bottom + Round(size * 0.1);
    const int length = Round(size * 0.17);
    const int slant = Round(length / 3.0);
    const bool small = size < 30;
    const int drops = small ? 2 : 3;
    const double spacing = width * (small ? 0.3 : 0.22);
    for (int i = 0; i < drops; ++i) {
        const double offset = small ? (i == 0 ? -0.6 : 0.6) : i - 1;
        const int rx = Round(x + size / 2.0 + offset * spacing);
        canvas.Line(rx + slant, top, rx - slant, top + length, stroke);
    }
}

void Moon(const Canvas& canvas, int x, int y, int size) {
    const int cx = Round(x + size / 2.0);
    const int cy = Round(y + size / 2.0);
    const int r = Round(size * 0.34);
    canvas.Disc(cx, cy, r);
    canvas.Disc(cx + Round(r * 0.5), cy - Round(r * 0.35), Round(r * 0.85), Ink::White);
}

void Thermometer(const Canvas& canvas, int x, int y, int size) {
    const int cx = Round(x + size / 2.0);
    const int tube = std::max(7, Round(size * 0.32));
    const int top = y + 1;
    const int bottom = y + Round(size * 0.62);
    const int radius = Round(size * 0.27);
    const int bulb_y = y + size - radius - 1;
    canvas.RoundedRect(cx - tube / 2, top, tube, bottom - top + 2, tube / 2);
    canvas.Disc(cx, bulb_y, radius);
    canvas.RoundedRect(cx - tube / 2 + 2, top + 2, tube - 4, bottom - top, (tube - 4) / 2,
                       Ink::White);
    canvas.Disc(cx, bulb_y, radius - 2, Ink::White);
    const int fill_y = y + Round(size * 0.22);
    canvas.Rect(cx - 1, fill_y, 2, bulb_y - fill_y);
    canvas.Disc(cx, bulb_y, std::max(1, radius - 3));
}

void Drop(const Canvas& canvas, int x, int y, int size) {
    const int cx = Round(x + size / 2.0);
    const int r = Round(size * 0.30);
    const int cy = y + size - r - 1;
    canvas.Disc(cx, cy, r);
    const int base = cy - Round(r * 0.3);
    canvas.Triangle(cx, y + 1, cx - r + 1, base, cx + r - 1, base);
}

void Calendar(const Canvas& canvas, int x, int y, int size) {
    const int header = Round(size * 0.27);
    const int tab = Round(size * 0.28);
    canvas.RoundedFrame(x + 1, y + 3, size - 2, size - 4, 2, 2);
    canvas.Rect(x + 1, y + 3, size - 2, header);
    canvas.Rect(x + tab, y, 2, 6);
    canvas.Rect(x + size - tab - 2, y, 2, 6);
    for (int row = 0; row < 2; ++row) {
        for (int col = 0; col < 3; ++col) {
            canvas.Rect(x + 5 + col * Round((size - 12) / 2.0), y + header + 5 + row * 4, 2, 2);
        }
    }
}

void Todo(const Canvas& canvas, int x, int y, int size) {
    canvas.RoundedFrame(x + 1, y + 1, size - 2, size - 2, 3, 2);
    canvas.Line(x + size * 0.27, y + size * 0.52, x + size * 0.43, y + size * 0.70, 3);
    canvas.Line(x + size * 0.43, y + size * 0.70, x + size * 0.76, y + size * 0.30, 3);
}

void Mic(const Canvas& canvas, int x, int y, int size) {
    const int cx = Round(x + size / 2.0);
    const int stroke = std::max(2, Round(size / 14.0));
    const int width = Round(size * 0.34);
    const int height = Round(size * 0.52);
    const int top = y + Round(size * 0.04);
    canvas.RoundedRect(cx - width / 2, top, width, height, width / 2);
    const int radius = Round(size * (size < 30 ? 0.38 : 0.30));
    const int center = top + Round(height * 0.62);
    canvas.Arc(cx, center, radius, 0, kPi, stroke);
    const int foot = y + size - stroke - 1;
    canvas.Rect(cx - stroke / 2, center + radius, stroke, foot - center - radius);
    canvas.Rect(cx - Round(size * 0.18), foot, Round(size * 0.36), stroke);
}

}  // namespace

void DrawIcon(const Canvas& canvas, Icon icon, int x, int y, int size) {
    if (size <= 0) {
        return;
    }
    switch (icon) {
        case Icon::Sun:
            Sun(canvas, x, y, size);
            break;
        case Icon::Cloud:
            Cloud(canvas, x, y, size);
            break;
        case Icon::CloudFilled:
            Cloud(canvas, x, y, size, true);
            break;
        case Icon::Partly:
            Partly(canvas, x, y, size);
            break;
        case Icon::Rain:
            RainOrStorm(canvas, x, y, size, false);
            break;
        case Icon::Storm:
            RainOrStorm(canvas, x, y, size, true);
            break;
        case Icon::Moon:
            Moon(canvas, x, y, size);
            break;
        case Icon::Thermometer:
            Thermometer(canvas, x, y, size);
            break;
        case Icon::Drop:
            Drop(canvas, x, y, size);
            break;
        case Icon::Calendar:
            Calendar(canvas, x, y, size);
            break;
        case Icon::Todo:
            Todo(canvas, x, y, size);
            break;
        case Icon::Mic:
            Mic(canvas, x, y, size);
            break;
    }
}

void DrawBluetooth(const Canvas& canvas, int x, int y, bool online) {
    const int cx = x + 5;
    canvas.Line(cx, y, cx, y + 18, 2);
    canvas.Line(x, y + 4, x + 10, y + 13, 2);
    canvas.Line(x + 10, y + 13, cx, y + 18, 2);
    canvas.Line(cx, y, x + 10, y + 4, 2);
    canvas.Line(x + 10, y + 4, x, y + 13, 2);
    if (!online) {
        for (int row = y; row < y + 20; ++row) {
            for (int col = x - 1; col <= x + 11; ++col) {
                if (((col + row) & 1) != 0) {
                    canvas.Pixel(col, row, Ink::White);
                }
            }
        }
    }
}

void DrawPageDots(const Canvas& canvas, int active, int count, int y) {
    constexpr int gap = 14;
    const int left = Round(canvas.Width() / 2.0 - (count - 1) * gap / 2.0);
    for (int i = 0; i < count; ++i) {
        const int cx = left + i * gap;
        if (i == active) {
            canvas.Disc(cx, y, 3);
        } else {
            canvas.Ring(cx, y, 2);
        }
    }
}

}  // namespace dashboard_graphics
