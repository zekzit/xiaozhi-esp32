#pragma once

#include <string_view>

namespace dashboard_font {

enum class Size { Px16, Px18, Px20, Px22 };

struct FittedLine {
    std::string_view prefix;  // Refers to the caller's UTF-8 string.
    bool ellipsis;
    int width;
};

using PlotPixel = void (*)(void* context, int x, int y);

// Single-line layout in pixels. Fit never splits a supported Thai cluster.
int Measure(std::string_view text, Size size);
FittedLine Fit(std::string_view text, Size size, int max_width);
// Advance by one whole rendered cluster, including any Thai combining marks.
void AdvanceCluster(std::string_view& text);

// Draw at the left edge and the alphabetic baseline. The caller owns clipping
// against its surface. Return the exact width used, including any ellipsis.
int Draw(std::string_view text, Size size, int x, int baseline, int max_width, PlotPixel plot,
         void* context);

}  // namespace dashboard_font
