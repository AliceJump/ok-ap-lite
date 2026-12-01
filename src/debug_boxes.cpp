#include "debug_boxes.h"

namespace lite {
namespace {
constexpr wchar_t kBoxClass[] = L"OkApStarDebugBorder";

LRESULT CALLBACK borderProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(l);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    } else if (msg == WM_NCHITTEST) {
        return HTTRANSPARENT;
    } else if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        SetDCBrushColor(dc, static_cast<COLORREF>(GetWindowLongPtrW(hwnd, GWLP_USERDATA)));
        FillRect(dc, &ps.rcPaint, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

void closeBox(HWND& hwnd) {
    if (hwnd) DestroyWindow(hwnd);
    hwnd = nullptr;
}

void showBorder(HWND& hwnd, RECT r, COLORREF color, int stroke) {
    // Place the stroke just outside the detector bounds. Only the narrow
    // outline owns pixels and hit testing passes through to the game.
    InflateRect(&r, stroke, stroke);
    RECT current{};
    if (hwnd && GetWindowRect(hwnd, &current) && EqualRect(&r, &current)) return;
    const int width = r.right - r.left, height = r.bottom - r.top;
    if (width <= 2 * stroke || height <= 2 * stroke) { closeBox(hwnd); return; }
    if (!hwnd) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = borderProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kBoxClass;
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
        hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
            kBoxClass, L"", WS_POPUP, r.left, r.top, width, height, nullptr, nullptr, wc.hInstance,
            reinterpret_cast<void*>(static_cast<UINT_PTR>(color)));
        if (!hwnd) return;
        SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
        SetWindowDisplayAffinity(hwnd, 0x00000011); // WDA_EXCLUDEFROMCAPTURE on Windows 10 2004+
    }
    HRGN outline = CreateRectRgn(0, 0, width, height);
    HRGN inside = CreateRectRgn(stroke, stroke, width - stroke, height - stroke);
    const bool shaped = outline && inside && CombineRgn(outline, outline, inside, RGN_DIFF) != ERROR &&
                        SetWindowRgn(hwnd, outline, FALSE);
    if (inside) DeleteObject(inside);
    if (!shaped) {
        if (outline) DeleteObject(outline);
        closeBox(hwnd);
        return;
    }
    SetWindowPos(hwnd, HWND_TOPMOST, r.left, r.top, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(hwnd, nullptr, FALSE);
}
} // namespace

void DebugBoxes::update(const ScreenReader& screen, Rect region, std::optional<Rect> target) {
    showBorder(region_, screen.screenRect(region), RGB(60, 125, 255), 1);
    if (target) showBorder(target_, screen.screenRect(*target), RGB(80, 240, 125), 1);
    else closeBox(target_);
}

void DebugBoxes::clear() {
    closeBox(target_);
    closeBox(region_);
}
} // namespace lite
