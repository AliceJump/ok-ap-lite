#pragma once

#include "capture.h"

namespace lite {

class DebugBoxes {
public:
    void update(const ScreenReader& screen, Rect region, std::optional<Rect> target);
    void clear();
private:
    HWND region_{}, target_{};
};

} // namespace lite
