#include "dashboard_thai_font.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <limits>

namespace dashboard_font {
namespace {

struct Glyph {
    uint16_t offset;
    int8_t left;
    int8_t top;
    uint8_t width;
    uint8_t height;
};

struct Strike {
    int size;
    const Glyph* glyphs;
    const uint8_t* pixels;
};

struct Placement {
    uint16_t glyph;
    int16_t x;
    int16_t y;
};

struct Layout {
    uint16_t first;
    uint16_t advance;
    uint8_t count;
};

struct Single {
    uint16_t code;
    uint16_t layout;
};

struct Cluster {
    uint32_t key;
    uint16_t layout;
};

#include "dashboard_thai_font_data.inc"

constexpr char32_t kReplacement = U'?';
constexpr char32_t kEllipsis = 0x2026;
constexpr char32_t kSaraAm = 0x0E33;
constexpr Layout kInvisible{};

// Consume one valid scalar or one invalid byte. A bad prefix never consumes
// the next valid scalar, which may be the base of a Thai cluster.
char32_t ReadScalar(std::string_view& text) {
    const auto first = static_cast<uint8_t>(text.front());
    text.remove_prefix(1);
    if (first < 0x80) {
        return first;
    }
    if (first < 0xC2 || first > 0xF4) {
        return kReplacement;
    }
    const size_t tail = first < 0xE0 ? 1 : first < 0xF0 ? 2 : 3;
    if (text.size() < tail) {
        return kReplacement;
    }
    char32_t value = first & (0x7F >> (tail + 1));
    for (size_t i = 0; i < tail; ++i) {
        const auto byte = static_cast<uint8_t>(text[i]);
        if ((byte & 0xC0) != 0x80) {
            return kReplacement;
        }
        value = (value << 6) | (byte & 0x3F);
    }
    constexpr char32_t minimum[] = {0, 0x80, 0x800, 0x10000};
    if (value < minimum[tail] || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) {
        return kReplacement;
    }
    text.remove_prefix(tail);
    return value;
}

const Layout& FindSingle(char32_t code) {
    if (code >= 0x200B && code <= 0x200D) {
        return kInvisible;
    }
    if (code == U'\n' || code == U'\r' || code == U'\t') {
        code = U' ';
    }
    auto find = [](char32_t value) {
        return std::lower_bound(std::begin(kSingles), std::end(kSingles), value,
                                [](const Single& entry, char32_t cp) { return entry.code < cp; });
    };
    const auto entry = find(code);
    if (entry != std::end(kSingles) && entry->code == code) {
        return kLayouts[entry->layout];
    }
    return kLayouts[find(kReplacement)->layout];
}

bool IsThaiBase(char32_t cp) { return cp >= 0x0E01 && cp <= 0x0E2E; }

bool IsThaiMark(char32_t cp) {
    return cp == 0x0E31 || cp == kSaraAm || (cp >= 0x0E34 && cp <= 0x0E3A) ||
           (cp >= 0x0E47 && cp <= 0x0E4E);
}

struct Unit {
    const Layout* prefix = nullptr;
    const Layout* core = nullptr;
    const Layout* suffix = nullptr;
};

Unit ReadUnit(std::string_view& rest) {
    Unit unit;
    auto base = ReadScalar(rest);
    if (base >= 0x0E40 && base <= 0x0E44 && !rest.empty()) {
        auto lookahead = rest;
        const auto next = ReadScalar(lookahead);
        if (IsThaiBase(next)) {
            unit.prefix = &FindSingle(base);
            base = next;
            rest = lookahead;
        }
    }
    unit.core = &FindSingle(base);
    if (!IsThaiBase(base)) {
        return unit;
    }

    uint32_t key = base - 0x0E00;
    unsigned count = 0;
    bool sara_am = false;
    while (!rest.empty()) {
        auto lookahead = rest;
        const auto next = ReadScalar(lookahead);
        if (!IsThaiMark(next)) {
            // Keep a spacing final vowel with its consonant when truncating.
            if (!sara_am && (next == 0x0E30 || next == 0x0E32 || next == 0x0E45)) {
                unit.suffix = &FindSingle(next);
                rest = lookahead;
            }
            break;
        }
        sara_am |= next == kSaraAm;
        ++count;
        if (count <= 3) {
            key |= (next - 0x0E00) << (7 * count);
        }
        rest = lookahead;
    }
    if (count != 0) {
        const auto entry =
            std::lower_bound(std::begin(kClusters), std::end(kClusters), key,
                             [](const Cluster& item, uint32_t value) { return item.key < value; });
        unit.core = count <= 3 && entry != std::end(kClusters) && entry->key == key
                        ? &kLayouts[entry->layout]
                        : &FindSingle(kReplacement);
    }
    return unit;
}

int Scale(int units, const Strike& strike) {
    return (units * strike.size + (units < 0 ? -kUnitsPerEm / 2 : kUnitsPerEm / 2)) / kUnitsPerEm;
}

struct Bounds {
    int left;
    int right;
    int Width() const { return right - left; }
};

Bounds MeasureLayout(const Layout& layout, const Strike& strike) {
    Bounds bounds{0, Scale(layout.advance, strike)};
    for (unsigned i = 0; i < layout.count; ++i) {
        const auto& position = kPlacements[layout.first + i];
        const auto& glyph = strike.glyphs[position.glyph];
        if (glyph.width != 0) {
            const int left = Scale(position.x, strike) + glyph.left;
            bounds.left = std::min(bounds.left, left);
            bounds.right = std::max(bounds.right, left + glyph.width);
        }
    }
    return bounds;
}

int MeasureUnit(const Unit& unit, const Strike& strike) {
    int width = 0;
    for (const auto* part : {unit.prefix, unit.core, unit.suffix}) {
        if (part != nullptr) {
            width += MeasureLayout(*part, strike).Width();
        }
    }
    return width;
}

int DrawLayout(const Layout& layout, const Strike& strike, int x, int baseline, PlotPixel plot,
               void* context) {
    const auto bounds = MeasureLayout(layout, strike);
    for (unsigned i = 0; i < layout.count; ++i) {
        const auto& position = kPlacements[layout.first + i];
        const auto& glyph = strike.glyphs[position.glyph];
        const int left = x - bounds.left + Scale(position.x, strike) + glyph.left;
        const int top = baseline - Scale(position.y, strike) + glyph.top;
        const int stride = (glyph.width + 7) / 8;
        for (int row = 0; row < glyph.height; ++row) {
            const uint8_t* bits = strike.pixels + glyph.offset + row * stride;
            for (int col = 0; col < glyph.width; ++col) {
                if ((bits[col / 8] & (0x80 >> (col % 8))) != 0) {
                    plot(context, left + col, top + row);
                }
            }
        }
    }
    return bounds.Width();
}

}  // namespace

void AdvanceCluster(std::string_view& text) {
    if (!text.empty()) {
        ReadUnit(text);
    }
}

int Measure(std::string_view text, Size size) {
    const auto& strike = kStrikes[static_cast<unsigned>(size)];
    int width = 0;
    while (!text.empty()) {
        const int next = MeasureUnit(ReadUnit(text), strike);
        if (next > std::numeric_limits<int>::max() - width) {
            return std::numeric_limits<int>::max();
        }
        width += next;
    }
    return width;
}

FittedLine Fit(std::string_view text, Size size, int max_width) {
    const auto& strike = kStrikes[static_cast<unsigned>(size)];
    const int ellipsis = MeasureLayout(FindSingle(kEllipsis), strike).Width();
    auto rest = text;
    int width = 0;
    FittedLine truncated{{}, ellipsis <= max_width, ellipsis <= max_width ? ellipsis : 0};
    while (!rest.empty()) {
        const int next = MeasureUnit(ReadUnit(rest), strike);
        if (max_width < 0 || next > max_width - width) {
            return truncated;
        }
        width += next;
        if (truncated.ellipsis && width <= max_width - ellipsis) {
            truncated.prefix = text.substr(0, text.size() - rest.size());
            truncated.width = width + ellipsis;
        }
    }
    return {text, false, width};
}

int Draw(std::string_view text, Size size, int x, int baseline, int max_width, PlotPixel plot,
         void* context) {
    const auto& strike = kStrikes[static_cast<unsigned>(size)];
    const auto line = Fit(text, size, max_width);
    auto rest = line.prefix;
    while (!rest.empty()) {
        const Unit unit = ReadUnit(rest);
        for (const auto* part : {unit.prefix, unit.core, unit.suffix}) {
            if (part != nullptr) {
                x += DrawLayout(*part, strike, x, baseline, plot, context);
            }
        }
    }
    if (line.ellipsis) {
        DrawLayout(FindSingle(kEllipsis), strike, x, baseline, plot, context);
    }
    return line.width;
}

}  // namespace dashboard_font
