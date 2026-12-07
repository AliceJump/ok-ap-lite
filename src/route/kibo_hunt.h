#pragma once
#include "../vision.h"
#include <array>
#include <cstdint>
#include <vector>

namespace lite::route {

struct HuntView {
    static constexpr int kWidth = 960;
    static constexpr int kHeight = 540;
    int width = kWidth;
    int height = kHeight;
    std::vector<std::uint32_t> bgra;

    explicit operator bool() const { return width == kWidth && height == kHeight && bgra.size() == kWidth * kHeight; }
    std::uint32_t at(int x, int y) const { return bgra[static_cast<std::size_t>(y) * width + x]; }
};

struct MarkerPoint {
    int x{};
    int y{};
    bool operator==(const MarkerPoint& o) const { return x == o.x && y == o.y; }
};

HuntView makeHuntView(const Image& frame);
HuntView makeHuntView(Reader& reader);

bool hasKiboTargetLock(const HuntView& view);
bool hasKiboTargetLock(const Image& frame);
bool hasKiboTargetLock(Reader& reader);

std::vector<MarkerPoint> specialKiboMarkers(const HuntView& view);
bool shinyBadgeRim(const HuntView& view, int x, int y);
bool isPartySlotFalsePositive(int x, int y, const std::array<double, 3>& contrasts);
Rect markerDistanceBox(int x, int y);

} // namespace lite::route
