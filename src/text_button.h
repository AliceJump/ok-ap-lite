#pragma once
#include "vision.h"

namespace lite {
struct HsvRange {
    int hLow, sLow, vLow, hHigh, sHigh, vHigh;
};
struct TextButtonStyle {
    HsvRange text{0, 0, 170, 180, 100, 255};
    HsvRange backdrop{0, 0, 30, 180, 80, 110};
    double left = .30, right = .70;
    double minBackdrop = .0;
    double minAspect = 1.2;
};
constexpr TextButtonStyle darkTextButton(double left, double right, double minBackdrop) {
    return {{0, 0, 170, 180, 100, 255}, {0, 0, 30, 180, 80, 110}, left, right, minBackdrop, 1.2};
}
constexpr TextButtonStyle goldTextButton(double left, double right, double minAspect = 1.2) {
    return {{8, 65, 35, 36, 255, 155}, {18, 60, 195, 35, 255, 255}, left, right, .80, minAspect};
}
// Locate the structured horizontal text band in a known button's bounding
// box. Every threshold is applied to 1920x1080 logical ROI pixels.
std::optional<Point> findTextButton(Reader& reader, Rect box, const TextButtonStyle& style);
} // namespace lite
