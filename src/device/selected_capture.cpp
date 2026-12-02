#include "selected_capture.h"
#include "../capture.h"
#include "../realtime/wake.h"

namespace lite::device {
namespace {
bool sameWindow(GameWindow target) {
    DWORD pid{};
    return target && GetWindowThreadProcessId(target.hwnd, &pid) == target.thread && pid == target.pid;
}
} // namespace
bool stillForeground(const SelectedCapture& request) {
    return sameWindow(request.target) && GetForegroundWindow() == request.target.hwnd &&
           !IsIconic(request.target.hwnd);
}
SelectedCapture selectCapture(HWND preferred, const std::wstring& path, CaptureMode mode) {
    SelectedCapture request{findGameWindow(preferred, path), mode, false};
    if (!request) return {};
    if (!stillForeground(request)) requestGameForeground(request.target);
    request.initiallyForeground = stillForeground(request);
    return request;
}
FreshResult captureFresh(const SelectedCapture& request, const std::atomic<bool>& stop,
                         const Reader::Snapshot& onFrame) {
    if (stop.load()) return FreshResult::cancelled;
    if (!request || !sameWindow(request.target)) return FreshResult::missingTarget;
    if (!onFrame) return FreshResult::rejected;
    const auto desktop = GetThreadDesktop(request.target.thread);
    if (!desktop || !SetThreadDesktop(desktop)) return FreshResult::noFrame;
    struct Dpi {
        DPI_AWARENESS_CONTEXT previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        ~Dpi() {
            if (previous) SetThreadDpiAwarenessContext(previous);
        }
    } dpi;
    bool acquired = request.initiallyForeground, restoredFocusAttempt = false;
    ScreenReader screen;
    screen.setCaptureMode(request.mode);
    const auto begin = realtime::nowMs();
    while (!stop.load()) {
        if (!sameWindow(request.target)) return FreshResult::missingTarget;
        const auto now = realtime::nowMs();
        if (!stillForeground(request)) {
            if (acquired || now - begin >= 500) return FreshResult::focusLost;
            if (!restoredFocusAttempt && !IsIconic(request.target.hwnd)) {
                requestGameForeground(request.target);
                restoredFocusAttempt = true;
            }
            Sleep(15);
            continue;
        }
        acquired = true;
        const auto binding = screen.bindForScreenshot(request.target.hwnd);
        if (binding == BindResult::capturePending && now - begin < 5000) {
            Sleep(12);
            continue;
        }
        if (binding != BindResult::ready) return FreshResult::noFrame;
        bool invoked = false;
        const bool accepted = screen.snapshotPhysical([&](const Image& image) {
            if (stop.load() || !stillForeground(request)) return false;
            invoked = true;
            return onFrame(image);
        });
        if (stop.load()) return FreshResult::cancelled;
        if (accepted) return FreshResult::complete;
        if (!stillForeground(request)) return FreshResult::focusLost;
        return invoked ? FreshResult::rejected : FreshResult::noFrame;
    }
    return FreshResult::cancelled;
}
} // namespace lite::device
