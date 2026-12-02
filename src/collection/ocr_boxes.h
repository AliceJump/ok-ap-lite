#pragma once

#include "../vision.h"
#include <array>
#include <vector>

namespace lite::collection {
struct OcrPoint {
    double x, y;
};
struct TextBox {
    std::array<OcrPoint, 4> corners; // clockwise, starting at top left
    Rect bounds;
};
std::vector<TextBox> textBoxes(const float* scores, int mapWidth, int mapHeight, int sourceWidth,
                               int sourceHeight);
} // namespace lite::collection
