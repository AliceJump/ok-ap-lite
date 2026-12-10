#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <array>
#include <vector>

namespace lite {

// Renders transient diegetic feedback overlays (Star-Link lock reticle & Auto-Gather filter mark).
class DebugBoxes {
public:
    ~DebugBoxes() { clear(); }
    void pulseLockOn(HWND owner, POINT screenPt, COLORREF color);
    void pulseFiltered(HWND owner, POINT screenPt);
    void clear();
private:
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
    std::vector<ReticleBurst> reticles_;
    std::vector<SkipMark> skips_;
    RECT bounds_{};
    static LRESULT CALLBACK proc(HWND window, UINT message, WPARAM w, LPARAM l);
};

} // namespace lite
