#pragma once

namespace lite {

// Fractions of the available travel, in ten-thousandths. The default
// position is a small left margin and one fifth down the game client.
struct OverlayPosition {
    int x = -1, y = -1;
    bool placed() const { return x >= 0 && x <= 10000 && y >= 0 && y <= 10000; }
};

struct OverlayPreferences {
    bool enabled = true;
    OverlayPosition position{};
};
} // namespace lite
