#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace lite::menu {
inline constexpr UINT_PTR kMotionTimer = 0x4150;

// One short-lived entrance per visible popup. Geometry is sampled against
// elapsed time, so delayed WM_TIMER deliveries never stretch the transition.
class Motion {
public:
    void prepare(HWND hwnd, POINT offsetDip, bool highContrast);
    void start(HWND hwnd);
    void tick(HWND hwnd);
    void finish(HWND hwnd);
    void cancel(HWND hwnd);
    // The first published frame already has readable labels.
    float opacity() const { return 0.72f + 0.28f * progress_; }
    bool active() const { return running_; }
    RECT destination(HWND hwnd) const;
private:
    void present(HWND hwnd);
    RECT target_{};
    POINT offset_{};
    ULONGLONG started_{};
    bool running_{};
    float progress_ = 1.0f;
};
} // namespace lite::menu
