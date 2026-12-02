#pragma once
#include "capture_mode.h"
#include "wgc.h"

namespace lite::device {
class WindowBackends {
  public:
    WindowBackends();
    ~WindowBackends();
    WindowBackends(const WindowBackends&) = delete;
    WindowBackends& operator=(const WindowBackends&) = delete;
    void reset();
    void releasePixels();
    FrameState prepare(CaptureMode preference, HWND target, DWORD pid, DWORD thread, SIZE client, POINT origin,
                       std::uint64_t now, bool foregroundRequired = true);
    CaptureMode active() const;
    // Desktop BitBlt is handled by ScreenReader's existing, cheaper ROI path.
    bool copy(Rect physical, HDC destination, std::uint32_t* pixels, int stride, Rect output);
    void reject();
    std::optional<double> timestampSeconds() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace lite::device
