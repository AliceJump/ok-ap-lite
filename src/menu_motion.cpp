#include "menu_motion.h"

#include <cmath>

namespace lite::menu {

void Motion::prepare(HWND hwnd, POINT offsetDip, bool highContrast) {
    cancel(hwnd);
    BOOL enabled = TRUE;
    if (highContrast || !SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) || !enabled ||
        !GetWindowRect(hwnd, &target_)) return;
    const auto dpi = GetDpiForWindow(hwnd);
    offset_ = {MulDiv(offsetDip.x, dpi, 96), MulDiv(offsetDip.y, dpi, 96)};
    running_ = true;
    progress_ = 0;
    present(hwnd);
}

void Motion::start(HWND hwnd) {
    if (!running_) return;
    started_ = GetTickCount64();
    if (!SetTimer(hwnd, kMotionTimer, 16, nullptr)) finish(hwnd);
}

void Motion::tick(HWND hwnd) {
    if (!running_) return;
    const double seconds = (GetTickCount64() - started_) / 1000.0;
    // Closed form of codex-muti's MorphSpring (omega = 17) at rest,
    // retargeted from zero to one. Use the reference's settling tolerances.
    const double omegaT = 17 * seconds;
    const double decay = std::exp(-omegaT);
    const double remaining = (1 + omegaT) * decay;
    if (remaining < 0.015 && 17 * omegaT * decay < 0.08) {
        finish(hwnd);
        return;
    }
    progress_ = static_cast<float>(1 - remaining);
    present(hwnd);
}

void Motion::present(HWND hwnd) {
    const double remaining = 1.0 - progress_;
    const int x = target_.left + static_cast<int>(std::lround(offset_.x * remaining));
    const int y = target_.top + static_cast<int>(std::lround(offset_.y * remaining));
    // Translate an already populated surface. Keeping its extent constant
    // avoids exposing fresh, unpainted strips to the desktop compositor.
    SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER);
    if (IsWindowVisible(hwnd))
        RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE | RDW_NOCHILDREN);
}

void Motion::finish(HWND hwnd) {
    if (!running_) return;
    cancel(hwnd);
    present(hwnd);
}

void Motion::cancel(HWND hwnd) {
    if (running_) KillTimer(hwnd, kMotionTimer);
    running_ = false;
    progress_ = 1;
}

RECT Motion::destination(HWND hwnd) const {
    if (running_) return target_;
    RECT r{};
    GetWindowRect(hwnd, &r);
    return r;
}

} // namespace lite::menu
