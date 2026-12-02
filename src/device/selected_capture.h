#pragma once
#include "capture_mode.h"
#include "launcher.h"
#include "../vision.h"
#include <atomic>

namespace lite::device {
enum class FreshResult { complete, cancelled, missingTarget, focusLost, noFrame, rejected };
struct SelectedCapture {
    GameWindow target;
    CaptureMode mode{CaptureMode::foreground};
    bool initiallyForeground{};
    explicit operator bool() const { return static_cast<bool>(target); }
};

// selectCapture is a user-initiated foreground request. captureFresh runs on
// the caller's worker; Image storage belongs to it until onFrame returns.
SelectedCapture selectCapture(HWND preferred, const std::wstring& path, CaptureMode mode);
FreshResult captureFresh(const SelectedCapture& request, const std::atomic<bool>& stop,
                         const Reader::Snapshot& onFrame);
bool stillForeground(const SelectedCapture& request);

} // namespace lite::device
