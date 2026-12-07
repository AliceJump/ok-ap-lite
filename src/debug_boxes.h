#pragma once

#include "capture.h"
#include <array>
#include <vector>

namespace lite {
struct DebugBox { Rect rect; COLORREF color; };

class DebugBoxes {
public:
    ~DebugBoxes() { clear(); }
    void show(HWND owner, const ScreenReader& screen, const std::vector<DebugBox>& boxes);
    void pulseLockOn(HWND owner, POINT screenPt, COLORREF color);
    void pulseFiltered(HWND owner, POINT screenPt);
    void clear();
private:
    struct Border { RECT area; COLORREF color; };
    struct ReticleBurst {
        POINT pt{};
        COLORREF color{};
        ULONGLONG start{};
        std::array<float, 6> vx{}, vy{};
    };
    struct SkipMark {
        POINT pt{};
        ULONGLONG start{};
    };
    bool ensureWindow(HWND owner);
    void updateWindowAndPaint();
    void syncTimer();
    HWND window_{};
    std::vector<Border> borders_;
    std::vector<ReticleBurst> reticles_;
    std::vector<SkipMark> skips_;
    RECT bounds_{};
    static LRESULT CALLBACK proc(HWND window, UINT message, WPARAM w, LPARAM l);
};
} // namespace lite
