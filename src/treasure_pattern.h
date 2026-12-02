#pragma once

#include "vision.h"
#include <cstddef>

namespace lite::treasure_patterns {

struct Tile { std::uint8_t x, y, w, h; };
struct ColorPattern {
    Rect box;
    double means[3], energy;
    const unsigned char* rgb;
    const Tile* tiles;
    std::size_t tileCount;
};

#define LITE_TREASURE_PATTERNS
#include "templates.inc"
#undef LITE_TREASURE_PATTERNS

} // namespace lite::treasure_patterns
