#include "dashboard_canvas.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace dashboard_graphics {
namespace {

// Match Math.round(), including negative half-pixels at the edge of the screen.
int Round(double value) { return static_cast<int>(std::floor(value + 0.5)); }

Ink Invert(Ink ink) { return ink == Ink::Black ? Ink::White : Ink::Black; }

int ClipEnd(int start, int length, int limit) {
    return static_cast<int>(
        std::min<int64_t>(static_cast<int64_t>(start) + std::max(length, 0), limit));
}

}  // namespace

void Canvas::Clear(Ink ink) const { Rect(0, 0, width_, height_, ink); }

void Canvas::Pixel(int x, int y, Ink ink) const {
    if (x >= 0 && x < width_ && y >= 0 && y < height_) {
        paint_(context_, x, y, 1, 1, ink);
    }
}

void Canvas::Rect(int x, int y, int w, int h, Ink ink) const {
    const int left = std::max(x, 0);
    const int top = std::max(y, 0);
    const int right = ClipEnd(x, w, width_);
    const int bottom = ClipEnd(y, h, height_);
    if (left < right && top < bottom) {
        paint_(context_, left, top, right - left, bottom - top, ink);
    }
}

void Canvas::Frame(int x, int y, int w, int h, int t, Ink ink) const {
    if (w <= 0 || h <= 0 || t <= 0) {
        return;
    }
    t = std::min({t, w, h});
    Rect(x, y, w, t, ink);
    Rect(x, y + h - t, w, t, ink);
    Rect(x, y, t, h, ink);
    Rect(x + w - t, y, t, h, ink);
}

void Canvas::Pen(int x, int y, int t, Ink ink) const {
    const int offset = (t - 1) / 2;
    Rect(x - offset, y - offset, t, t, ink);
}

void Canvas::Line(double x0, double y0, double x1, double y1, int t, Ink ink) const {
    if (t <= 0) {
        return;
    }
    int x = Round(x0);
    int y = Round(y0);
    const int end_x = Round(x1);
    const int end_y = Round(y1);
    const int dx = std::abs(end_x - x);
    const int dy = -std::abs(end_y - y);
    const int sx = x < end_x ? 1 : -1;
    const int sy = y < end_y ? 1 : -1;
    int error = dx + dy;
    for (;;) {
        Pen(x, y, t, ink);
        if (x == end_x && y == end_y) {
            break;
        }
        const int doubled = 2 * error;
        if (doubled >= dy) {
            error += dy;
            x += sx;
        }
        if (doubled <= dx) {
            error += dx;
            y += sy;
        }
    }
}

void Canvas::Disc(int cx, int cy, int r, Ink ink) const {
    for (int dy = std::max(-r, -cy); dy <= std::min(r, height_ - 1 - cy); ++dy) {
        const int half_width = static_cast<int>(std::sqrt(double(r) * r - double(dy) * dy));
        Rect(cx - half_width, cy + dy, 2 * half_width + 1, 1, ink);
    }
}

void Canvas::Ring(int cx, int cy, int r, int t, Ink ink) const {
    if (t > 0) {
        Disc(cx, cy, r, ink);
        Disc(cx, cy, r - t, Invert(ink));
    }
}

void Canvas::Arc(int cx, int cy, int r, double start, double end, int t, Ink ink) const {
    if (r < 0 || t <= 0) {
        return;
    }
    const int steps = std::max(8, static_cast<int>(std::ceil(std::abs(end - start) * r * 2)));
    for (int i = 0; i <= steps; ++i) {
        const double angle = start + (end - start) * i / steps;
        Pen(Round(cx + std::cos(angle) * r), Round(cy + std::sin(angle) * r), t, ink);
    }
}

void Canvas::RoundedRect(int x, int y, int w, int h, int r, Ink ink) const {
    if (w <= 0 || h <= 0) {
        return;
    }
    r = std::clamp(r, 0, std::min(w, h) / 2);
    if (r == 0) {
        Rect(x, y, w, h, ink);
        return;
    }
    Rect(x + r, y, w - 2 * r, h, ink);
    Rect(x, y + r, w, h - 2 * r, ink);
    Disc(x + r, y + r, r, ink);
    Disc(x + w - 1 - r, y + r, r, ink);
    Disc(x + r, y + h - 1 - r, r, ink);
    Disc(x + w - 1 - r, y + h - 1 - r, r, ink);
}

void Canvas::RoundedFrame(int x, int y, int w, int h, int r, int t, Ink ink) const {
    if (t > 0) {
        RoundedRect(x, y, w, h, r, ink);
        RoundedRect(x + t, y + t, w - 2 * t, h - 2 * t, std::max(0, r - t), Invert(ink));
    }
}

void Canvas::Triangle(double x0, double y0, double x1, double y1, double x2, double y2,
                      Ink ink) const {
    const double xs[] = {x0, x1, x2};
    const double ys[] = {y0, y1, y2};
    const int top = static_cast<int>(std::max(0.0, std::floor(std::min({y0, y1, y2}))));
    const int bottom =
        static_cast<int>(std::min(double(height_ - 1), std::ceil(std::max({y0, y1, y2}))));
    for (int y = top; y <= bottom; ++y) {
        double left = std::numeric_limits<double>::infinity();
        double right = -left;
        for (int a = 0; a < 3; ++a) {
            const int b = (a + 1) % 3;
            if ((ys[a] <= y && ys[b] > y) || (ys[b] <= y && ys[a] > y)) {
                const double crossing = xs[a] + (y - ys[a]) / (ys[b] - ys[a]) * (xs[b] - xs[a]);
                left = std::min(left, crossing);
                right = std::max(right, crossing);
            }
        }
        if (left <= right) {
            const int start = Round(left);
            Rect(start, y, Round(right) - start + 1, 1, ink);
        }
    }
}

void Canvas::Dither(int x, int y, int w, int h, int level, Ink ink) const {
    constexpr int bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    const int right = ClipEnd(x, w, width_);
    const int bottom = ClipEnd(y, h, height_);
    for (int row = std::max(0, y); row < bottom; ++row) {
        for (int col = std::max(0, x); col < right; ++col) {
            if (bayer[row % 4][col % 4] < level) {
                Pixel(col, row, ink);
            }
        }
    }
}

int Canvas::Text(std::string_view text, dashboard_font::Size size, int x, int baseline,
                 int max_width, TextStyle style) const {
    if (style.align != Align::Left) {
        const int width = dashboard_font::Fit(text, size, max_width).width;
        x -= style.align == Align::Right ? width : width / 2;
    }
    struct Plot {
        const Canvas& canvas;
        TextStyle style;
    } plot{*this, style};
    return dashboard_font::Draw(
        text, size, x, baseline, max_width,
        [](void* context, int px, int py) {
            const auto& target = *static_cast<const Plot*>(context);
            if (!target.style.dim || ((px + py) & 1) == 0) {
                target.canvas.Pixel(px, py, target.style.ink);
            }
        },
        &plot);
}

}  // namespace dashboard_graphics
