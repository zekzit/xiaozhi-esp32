#pragma once

#include "dashboard_thai_font.h"

namespace dashboard_graphics {

enum class Ink { White, Black };
enum class Align { Left, Center, Right };

struct TextStyle {
    Ink ink = Ink::Black;
    Align align = Align::Left;
    bool dim = false;
};

// Write-only drawing view over a 1-bpp surface; it does not allocate a buffer.
class Canvas {
public:
    using PaintRect = void (*)(void* context, int x, int y, int w, int h, Ink ink);

    Canvas(int width, int height, PaintRect paint, void* context)
        : width_(width), height_(height), paint_(paint), context_(context) {}

    int Width() const { return width_; }
    void Clear(Ink ink = Ink::White) const;
    void Pixel(int x, int y, Ink ink = Ink::Black) const;
    void Rect(int x, int y, int w, int h, Ink ink = Ink::Black) const;
    void Frame(int x, int y, int w, int h, int t = 1, Ink ink = Ink::Black) const;
    void Line(double x0, double y0, double x1, double y1, int t = 1, Ink ink = Ink::Black) const;
    void Disc(int cx, int cy, int r, Ink ink = Ink::Black) const;
    void Ring(int cx, int cy, int r, int t = 1, Ink ink = Ink::Black) const;
    void Arc(int cx, int cy, int r, double start, double end, int t = 1,
             Ink ink = Ink::Black) const;
    void RoundedRect(int x, int y, int w, int h, int r, Ink ink = Ink::Black) const;
    void RoundedFrame(int x, int y, int w, int h, int r, int t = 1, Ink ink = Ink::Black) const;
    void Triangle(double x0, double y0, double x1, double y1, double x2, double y2,
                  Ink ink = Ink::Black) const;
    void Dither(int x, int y, int w, int h, int level, Ink ink = Ink::Black) const;
    int Text(std::string_view text, dashboard_font::Size size, int x, int baseline, int max_width,
             TextStyle style = {}) const;

private:
    void Pen(int x, int y, int t, Ink ink) const;

    int width_;
    int height_;
    PaintRect paint_;
    void* context_;
};

}  // namespace dashboard_graphics
