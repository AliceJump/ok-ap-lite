#include "backends.h"
#include "render_client.h"
#include "../realtime/wake.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <thread>

namespace lite::device {
bool renderClient(HWND target, HDC memory, std::uint32_t* pixels, std::size_t count, PrintPolicy& policy,
                  std::uint64_t now, WindowPrinter print) {
    if (!target || !memory || !pixels || !count) return false;
    auto black = [&] {
        if ((pixels[0] | pixels[count / 2] | pixels[count - 1]) & 0xffffffu) return false;
        return std::none_of(pixels, pixels + count, [](auto p) { return (p & 0xffffffu) != 0; });
    };
    auto capture = [&](bool client) {
        const bool rendered = print(target, memory, PW_CLIENTONLY | (client ? 0u : 2u)) != FALSE;
        return GdiFlush() && rendered;
    };
    const bool primary = capture(policy.clientFirst);
    if (primary && (now < policy.retryAfter || !black())) return true;
    const bool alternate = capture(!policy.clientFirst);
    if (alternate && !black()) {
        policy.clientFirst = !policy.clientFirst;
    } else if (primary && !alternate) {
        // A failed alternate may have partially painted over a valid black scene.
        std::fill_n(pixels, count, 0u);
    }
    // Both methods may legitimately show a black loading screen. Limit alternate
    // requests while still allowing a game to switch between GDI and DirectX.
    policy.retryAfter = now + 1000;
    return primary || alternate;
}
namespace {
struct Target {
    HWND hwnd{};
    DWORD pid{}, thread{};
    SIZE size{};
    POINT origin{};
    bool foregroundRequired{true};
};
bool sameTarget(const Target& a) {
    DWORD pid{};
    RECT r{};
    POINT p{};
    return a.hwnd && GetWindowThreadProcessId(a.hwnd, &pid) == a.thread && pid == a.pid && !IsIconic(a.hwnd) &&
           IsWindowVisible(a.hwnd) && (!a.foregroundRequired || GetForegroundWindow() == a.hwnd) &&
           GetClientRect(a.hwnd, &r) && ClientToScreen(a.hwnd, &p) && r.right == a.size.cx && r.bottom == a.size.cy &&
           p.x == a.origin.x && p.y == a.origin.y;
}
bool blit(HDC dst, Rect output, HDC source, Rect input) {
    if (input.w == output.w && input.h == output.h)
        return BitBlt(dst, 0, 0, output.w, output.h, source, input.x, input.y, SRCCOPY) != FALSE;
    SetStretchBltMode(dst, HALFTONE);
    SetBrushOrgEx(dst, 0, 0, nullptr);
    return StretchBlt(dst, 0, 0, output.w, output.h, source, input.x, input.y, input.w, input.h, SRCCOPY) != FALSE;
}
struct Handle {
    HANDLE h{};
    ~Handle() {
        if (h) CloseHandle(h);
    }
};
struct Printed {
    Target target;
    Handle stop{CreateEventW(nullptr, TRUE, FALSE, nullptr)}, request{CreateEventW(nullptr, FALSE, FALSE, nullptr)},
        completed{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    HDC memory{};
    HBITMAP bitmap{};
    HGDIOBJ old{};
    std::uint32_t* pixels{};
    PrintPolicy policy;
    std::atomic<bool> success{};
    explicit Printed(Target t) : target(t) {}
    ~Printed() {
        if (old) SelectObject(memory, old);
        if (bitmap) DeleteObject(bitmap);
        if (memory) DeleteDC(memory);
    }
    bool allocate() {
        memory = CreateCompatibleDC(nullptr);
        BITMAPINFO info{};
        auto& head = info.bmiHeader;
        head.biSize = sizeof(head);
        head.biWidth = target.size.cx;
        head.biHeight = -target.size.cy;
        head.biPlanes = 1;
        head.biBitCount = 32;
        head.biCompression = BI_RGB;
        bitmap = CreateDIBSection(memory, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&pixels), nullptr, 0);
        if (!memory || !bitmap || !pixels) return false;
        policy.clientFirst = (GetWindowLongPtrW(target.hwnd, GWL_STYLE) & WS_CHILD) != 0;
        old = SelectObject(memory, bitmap);
        return old && old != HGDI_ERROR;
    }
    void run() {
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const auto desktop = GetThreadDesktop(target.thread);
        if (!desktop || !SetThreadDesktop(desktop) || !allocate()) {
            SetEvent(completed.h);
            return;
        }
        HANDLE events[]{stop.h, request.h};
        while (WaitForMultipleObjects(2, events, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) {
            DWORD_PTR pong{};
            bool ok = sameTarget(target) &&
                      SendMessageTimeoutW(target.hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 250, &pong);
            if (ok) {
                ok = renderClient(target.hwnd, memory, pixels, static_cast<std::size_t>(target.size.cx) * target.size.cy,
                                  policy, realtime::nowMs()) && sameTarget(target);
            }
            success.store(ok);
            SetEvent(completed.h);
        }
    }
};
} // namespace

struct WindowBackends::Impl {
    CaptureMode preference{}, mode{};
    Target target;
    std::array<CaptureMode, 4> order{};
    std::size_t index{};
    WgcCapture wgc;
    std::shared_ptr<Printed> print;
    bool submitted{}, accepted{};
    std::uint64_t since{}, lastFresh{}, retryAt{};
    ~Impl() {
        if (print) SetEvent(print->stop.h);
    }
    void nextMode(std::uint64_t now) {
        wgc.reset();
        if (print) {
            SetEvent(print->stop.h);
            print.reset();
        }
        ++index;
        submitted = accepted = false;
        since = lastFresh = now;
        retryAt = 0;
        if (index < order.size()) mode = order[index];
    }
    void select(CaptureMode pref, Target t, std::uint64_t now) {
        target = t;
        preference = pref;
        constexpr std::array<CaptureMode, 4> defaults{CaptureMode::wgc, CaptureMode::foreground, CaptureMode::bitBlt,
                                                      CaptureMode::renderFull};
        order = defaults;
        if (pref != CaptureMode::automatic) {
            auto selected = std::find(order.begin(), order.end(), pref);
            if (selected != order.end()) std::rotate(order.begin(), selected, selected + 1);
        }
        mode = order[0];
        since = lastFresh = now;
    }
    FrameState prepareMode(std::uint64_t now) {
        // Background launch previews may only use a window-owned image.
        if (mode == CaptureMode::foreground && !target.foregroundRequired) return FrameState::failed;
        if (mode == CaptureMode::wgc) {
            if (now < retryAt) return FrameState::pending;
            if (!wgc.open(target.hwnd)) {
                // DWM may temporarily reject a new HWND before it has its
                // first redirected surface. The upstream probe budget is 1.5s.
                if (wgc.lastResult() == E_INVALIDARG && now - since < 1500) {
                    retryAt = now + 150;
                    return FrameState::pending;
                }
                return FrameState::failed;
            }
            const auto res = wgc.next();
            if (res == FrameState::fresh) {
                lastFresh = now;
                accepted = true;
            }
            if (res == FrameState::pending && now - lastFresh >= (accepted ? 10000u : 1500u))
                return FrameState::failed;
            return res;
        }
        if (mode != CaptureMode::renderFull) return FrameState::fresh;
        if (!print) {
            print = std::make_shared<Printed>(target);
            if (!print->stop.h || !print->request.h || !print->completed.h) return FrameState::failed;
            try {
                auto copy = print;
                std::thread([copy] { copy->run(); }).detach();
            } catch (...) {
                return FrameState::failed;
            }
        }
        if (!submitted) {
            since = now;
            submitted = true;
            SetEvent(print->request.h);
        }
        if (WaitForSingleObject(print->completed.h, 0) != WAIT_OBJECT_0)
            return now - since < 1500 ? FrameState::pending : FrameState::failed;
        submitted = false;
        return print->success.load() ? FrameState::fresh : FrameState::failed;
    }
};
WindowBackends::WindowBackends() = default;
WindowBackends::~WindowBackends() = default;
void WindowBackends::reset() { impl_.reset(); }
void WindowBackends::releasePixels() {
    if (impl_) impl_->wgc.releasePixels();
}
FrameState WindowBackends::prepare(CaptureMode mode, HWND hwnd, DWORD pid, DWORD thread, SIZE size, POINT origin,
                                   std::uint64_t now, bool foregroundRequired) {
    if (mode == CaptureMode::foreground) {
        reset();
        return foregroundRequired ? FrameState::fresh : FrameState::failed;
    }
    if (!impl_ || impl_->preference != mode || impl_->target.hwnd != hwnd || impl_->target.pid != pid ||
        impl_->target.thread != thread || impl_->target.size.cx != size.cx || impl_->target.size.cy != size.cy ||
        impl_->target.origin.x != origin.x || impl_->target.origin.y != origin.y ||
        impl_->target.foregroundRequired != foregroundRequired) {
        reset();
        impl_ = std::make_unique<Impl>();
        impl_->select(mode, {hwnd, pid, thread, size, origin, foregroundRequired}, now);
    }
    while (impl_->index < impl_->order.size()) {
        const auto current = impl_->prepareMode(now);
        if (current != FrameState::failed) return current;
        impl_->nextMode(now);
    }
    return FrameState::failed;
}
CaptureMode WindowBackends::active() const { return impl_ ? impl_->mode : CaptureMode::foreground; }
void WindowBackends::reject() {
    if (impl_ && impl_->index < impl_->order.size()) impl_->nextMode(realtime::nowMs());
}
std::optional<double> WindowBackends::timestampSeconds() const {
    return impl_ && impl_->mode == CaptureMode::wgc ? impl_->wgc.timestampSeconds() : std::nullopt;
}
bool WindowBackends::copy(Rect physical, HDC dest, std::uint32_t* pixels, int stride, Rect out) {
    if (!impl_ || !sameTarget(impl_->target)) return false;
    const auto& t = impl_->target;
    if (impl_->mode == CaptureMode::wgc)
        return impl_->wgc.copy(physical, t.size, t.origin, dest, pixels, stride, out);
    if (impl_->mode == CaptureMode::renderFull)
        return impl_->print && blit(dest, out, impl_->print->memory, physical);
    if (impl_->mode == CaptureMode::bitBlt) {
        RECT outer{};
        if (!GetWindowRect(t.hwnd, &outer)) return false;
        HDC window = GetWindowDC(t.hwnd);
        if (!window) return false;
        physical.x += t.origin.x - outer.left;
        physical.y += t.origin.y - outer.top;
        const bool ok = blit(dest, out, window, physical);
        ReleaseDC(t.hwnd, window);
        return ok;
    }
    return false;
}
} // namespace lite::device
