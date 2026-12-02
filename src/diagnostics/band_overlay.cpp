#include "tools.h"
#include "capture.h"
#include "local_files.h"
#include <algorithm>
#include <limits>

namespace lite::diagnostics {
struct BandOverlay::State {
    HWND window{};
    RECT origin{};
    UINT dpi = 96;
    std::vector<ScreenshotBox> boxes;
    ~State() {
        if (window)
            DestroyWindow(window);
    }
    static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<State*>(GetWindowLongPtrW(w, GWLP_USERDATA));
        if (m == WM_NCCREATE) {
            self = static_cast<State*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            self->window = w;
            SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self)
            return DefWindowProcW(w, m, wp, lp);
        switch (m) {
        case WM_NCHITTEST:
            return HTTRANSPARENT;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_ERASEBKGND:
            return TRUE;
        case WM_TIMER:
            if (wp == 1) {
                ShowWindow(w, SW_HIDE);
                KillTimer(w, 1);
            }
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            auto dc = BeginPaint(w, &ps);
            self->paint(dc);
            EndPaint(w, &ps);
            return 0;
        }
        case WM_NCDESTROY:
            self->window = nullptr;
            SetWindowLongPtrW(w, GWLP_USERDATA, 0);
            break;
        }
        return DefWindowProcW(w, m, wp, lp);
    }
    bool create() {
        constexpr auto klass = L"OkApBandDebugOverlay";
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = klass;
        wc.lpfnWndProc = proc;
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return false;
        auto w = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOPMOST |
                                     WS_EX_TOOLWINDOW,
                                 klass, L"颜色带检测", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, wc.hInstance, this);
        return w && SetLayeredWindowAttributes(w, RGB(1, 1, 1), 255, LWA_COLORKEY);
    }
    RECT clientBox(const Rect& r) const {
        const int width = origin.right - origin.left, height = origin.bottom - origin.top;
        return {origin.left + MulDiv(r.x, width, 1920), origin.top + MulDiv(r.y, height, 1080),
                origin.left + MulDiv(r.x + r.w, width, 1920), origin.top + MulDiv(r.y + r.h, height, 1080)};
    }
    void paint(HDC dc) const {
        RECT area{};
        GetClientRect(window, &area);
        SetDCBrushColor(dc, RGB(1, 1, 1));
        FillRect(dc, &area, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        RECT pos{};
        GetWindowRect(window, &pos);
        const auto oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        SetBkMode(dc, TRANSPARENT);
        for (const auto& box : boxes) {
            auto b = clientBox(box.rect);
            OffsetRect(&b, -pos.left, -pos.top);
            const auto c = RGB(box.color[0], box.color[1], box.color[2]);
            HPEN pen = CreatePen(PS_SOLID, std::max(1, MulDiv(2, dpi, 96)), c);
            if (pen) {
                auto previous = SelectObject(dc, pen);
                Rectangle(dc, b.left, b.top, b.right, b.bottom);
                SelectObject(dc, previous);
                DeleteObject(pen);
            }
            if (box.feature != "treasure_roi") {
                SetTextColor(dc, c);
                const auto label = files::fromUtf8(box.feature);
                TextOutW(dc, b.right + 3, b.top, label.c_str(), static_cast<int>(label.size()));
            }
        }
        SelectObject(dc, oldBrush);
    }
    void update(HWND target, const std::vector<ScreenshotBox>& value) {
        if (!isGameWindow(target) || GetForegroundWindow() != target || value.empty()) {
            if (window)
                ShowWindow(window, SW_HIDE);
            return;
        }
        RECT bounds{};
        POINT pt{};
        if (!GetClientRect(target, &bounds) || !ClientToScreen(target, &pt)) {
            if (window)
                ShowWindow(window, SW_HIDE);
            return;
        }
        OffsetRect(&bounds, pt.x, pt.y);
        if (!window && !create())
            return;
        dpi = GetDpiForWindow(target);
        origin = bounds;
        boxes = value;
        RECT unionBox{LONG_MAX, LONG_MAX, LONG_MIN, LONG_MIN};
        for (const auto& b : boxes) {
            const auto p = clientBox(b.rect);
            unionBox.left = std::min(unionBox.left, p.left - 2);
            unionBox.top = std::min(unionBox.top, p.top - 2);
            unionBox.right = std::max(unionBox.right, p.right + MulDiv(108, dpi, 96));
            unionBox.bottom = std::max(unionBox.bottom, p.bottom + MulDiv(14, dpi, 96));
        }
        IntersectRect(&unionBox, &unionBox, &origin);
        if (IsRectEmpty(&unionBox)) {
            ShowWindow(window, SW_HIDE);
            return;
        }
        SetWindowPos(window, HWND_TOPMOST, unionBox.left, unionBox.top, unionBox.right - unionBox.left,
                     unionBox.bottom - unionBox.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(window, nullptr, FALSE);
        SetTimer(window, 1, 4000, nullptr);
    }
};
BandOverlay::BandOverlay() = default;
BandOverlay::~BandOverlay() = default;
void BandOverlay::update(HWND game, const std::vector<ScreenshotBox>& boxes) {
    if (!state_) {
        if (boxes.empty() || !isGameWindow(game) || GetForegroundWindow() != game)
            return;
        state_ = std::make_unique<State>();
    }
    state_->update(game, boxes);
}
void BandOverlay::hide() { state_.reset(); }
} // namespace lite::diagnostics
