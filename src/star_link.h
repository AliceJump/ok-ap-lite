#pragma once

#include "vision.h"
#include "task_options.h"
#include <cstdint>
#include <optional>
#include <vector>

namespace lite {

inline constexpr Rect kStarRoi{907, 478, 123, 128};

struct StarLinkState {
    bool inScene = false;
    int streak = 0;
    int detectedColor = 0; // red = 1, yellow = 2, green = 4
    bool detectedArc = false;
    double radius{}, residual{};
    std::optional<Rect> targetBox;
    std::optional<std::uint64_t> lastClick;
    // Storage is allocated only after the scene icon appears, then reused between frames.
    std::vector<std::uint8_t> mask, dilated;
    std::vector<std::uint16_t> component;
};

std::optional<Point> starLinkStep(Reader& reader, StarLinkState& state, std::uint64_t now,
                                  const StarOptions& options = {});

} // namespace lite
