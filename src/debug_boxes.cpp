#include "debug_boxes.h"

namespace lite {
void DebugBoxes::clear() {
    if (window_) DestroyWindow(window_);
    window_ = nullptr;
    borders_.clear();
}

void DebugBoxes::show(HWND owner, const ScreenReader& screen, const std::vector<DebugBox>& boxes) {
    if (boxes.empty() || !screen.stillCurrent()) { clear(); return; }
    RECT bounds{};
    std::vector<Border> next;
    next.reserve(boxes.size());
    for (const auto& box : boxes) {
        RECT area = screen.screenRect(box.rect);
        if (IsRectEmpty(&area)) continue;
        InflateRect(&area, 1, 1);
        UnionRect(&bounds, &bounds, &area);
        next.push_back({area, box.color});
    }
    if (next.empty()) { clear(); return; }
    if (window_ && next.size() == borders_.size()) {
        bool same = true;
        for (std::size_t i = 0; i < next.size(); ++i)
            if (!EqualRect(&next[i].area, &borders_[i].area) || next[i].color != borders_[i].color) { same = false; break; }
        if (same) return;
    }
    if (!window_) {
        WNDCLASSW cls{};
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpfnWndProc = proc;
        cls.lpszClassName = L"OkApDetectionOutlines";
        if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
        window_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_LAYERED,
                                  cls.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, owner, nullptr, cls.hInstance, this);
        if (!window_) return;
        SetLayeredWindowAttributes(window_, RGB(0,0,0), 0, LWA_COLORKEY);
    }
    bounds_ = bounds;
    borders_.swap(next);
    SetWindowPos(window_, HWND_TOPMOST, bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
                 SWP_SHOWWINDOW | SWP_NOACTIVATE);
    InvalidateRect(window_, nullptr, FALSE);
}

LRESULT CALLBACK DebugBoxes::proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE)
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (message == WM_ERASEBKGND) return TRUE;
    if (message == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(window, &ps);
        FillRect(dc, &ps.rcPaint, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        const auto* self = reinterpret_cast<DebugBoxes*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (self) for (const auto& border : self->borders_) {
            RECT rect = border.area;
            OffsetRect(&rect, -self->bounds_.left, -self->bounds_.top);
            SetDCBrushColor(dc, border.color);
            FrameRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        }
        EndPaint(window, &ps);
        return 0;
    }
    return DefWindowProcW(window, message, w, l);
}
} // namespace lite
