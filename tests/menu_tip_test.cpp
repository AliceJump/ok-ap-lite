#include "menu_tip.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace tip_test {
RECT work{0, 0, 800, 600};
ULONGLONG now = 1000;
bool failTimer{}, failSubmit{}, failOpaque{};
std::vector<BYTE> alphas;

BOOL WINAPI monitorInfo(HMONITOR, LPMONITORINFO info) {
    info->rcWork = work;
    info->rcMonitor = work;
    return TRUE;
}
ULONGLONG WINAPI tick() { return now; }
BOOL WINAPI animation(UINT action, UINT, PVOID value, UINT) {
    if (action != SPI_GETCLIENTAREAANIMATION) return FALSE;
    *static_cast<BOOL*>(value) = TRUE;
    return TRUE;
}
UINT_PTR WINAPI timer(HWND, UINT_PTR id, UINT, TIMERPROC) { return failTimer ? 0 : id; }
BOOL WINAPI submit(HWND, HDC, const POINT*, const SIZE*, HDC, const POINT*, COLORREF,
                   const BLENDFUNCTION* blend, DWORD) {
    alphas.push_back(blend->SourceConstantAlpha);
    return !failSubmit && !(failOpaque && blend->SourceConstantAlpha == 255);
}
} // namespace tip_test

// Exercise the real layout, DIB rendering, and window lifecycle with
// deterministic monitor geometry and publication failures.
#define GetMonitorInfoW tip_test::monitorInfo
#define GetTickCount64 tip_test::tick
#define SystemParametersInfoW tip_test::animation
#define SetTimer tip_test::timer
#define UpdateLayeredWindow tip_test::submit
#include "../src/menu_tip.cpp"
#undef GetMonitorInfoW
#undef GetTickCount64
#undef SystemParametersInfoW
#undef SetTimer
#undef UpdateLayeredWindow

namespace {
using namespace lite::menu;
const Palette colors{RGB(245,248,253), RGB(26,38,53), RGB(209,217,228),
                     RGB(220,228,240), RGB(87,103,123), false, true, true};

void require(bool ok, const char* why) { if (!ok) throw why; }

struct PrivateDesktop {
    HDESK original = GetThreadDesktop(GetCurrentThreadId());
    HDESK desktop{};
    PrivateDesktop() {
        const auto name = L"OkApTipTest-" + std::to_wstring(GetCurrentProcessId());
        desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
        if (!desktop || !SetThreadDesktop(desktop)) {
            if (desktop) CloseDesktop(desktop);
            throw "private desktop unavailable";
        }
    }
    ~PrivateDesktop() {
        SetThreadDesktop(original);
        CloseDesktop(desktop);
    }
};

void reset() {
    tip_test::work = {0, 0, 800, 600};
    tip_test::now = 1000;
    tip_test::failTimer = tip_test::failSubmit = tip_test::failOpaque = false;
    tip_test::alphas.clear();
}

void requireInside(HWND window, const char* why) {
    RECT bounds{};
    const auto& work = tip_test::work;
    require(window && IsWindowVisible(window) && GetWindowRect(window, &bounds) &&
            bounds.left >= work.left && bounds.top >= work.top &&
            bounds.right <= work.right && bounds.bottom <= work.bottom, why);
}

void testConstrainedText(HWND row) {
    reset();
    HDC source = GetDC(row);
    require(source != nullptr, "row DC unavailable");
    const auto previous = SelectObject(source, GetStockObject(DEFAULT_GUI_FONT));
    tip_test::work = {0, 0, 160, 100};
    const LONG maxText = 160 - 24, maxHeight = 100 - 18;
    auto measure = [&](const wchar_t* label) {
        RECT text{0, 0, maxText, 0};
        require(DrawTextW(source, label, -1, &text, textFlags | DT_CALCRECT) > 0 && text.bottom > 0,
                "could not measure overflow fixture");
        return text;
    };
    const std::wstring word(1000, L'W');
    // Stock-font metrics vary between desktop Windows and CI Windows Server.
    // Build enough measured lines to overflow instead of assuming six do.
    const auto line = measure(L"Line");
    std::wstring tall = L"Line";
    for (LONG i = 0; i <= maxHeight / line.bottom; ++i) tall += L"\nLine";
    require(measure(word.c_str()).right > maxText, "wide fixture does not exceed the available text width");
    require(measure(tall.c_str()).bottom > maxHeight, "tall fixture does not exceed the available text height");
    for (const auto* label : {word.c_str(), tall.c_str()}) {
        Layout layout{};
        require(place(layout, source, label, {145, 90}, 96), "oversized text has no fallback");
        require(layout.size.cx <= 160, "fallback width still exceeds the work area");
        require(layout.size.cy <= 100, "fallback height still exceeds the work area");
        require(layout.flags & DT_END_ELLIPSIS, "measured overflow did not select the ellipsis fallback");
        FrameBuffer frame;
        HDC dc = frame.begin(source, layout.size.cx, layout.size.cy);
        require(dc != nullptr, "private DIB unavailable");
        const auto oldFont = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
        require(render(dc, layout, 96, colors, label), "fallback could not render");
        SelectObject(dc, oldFont);
        unsigned ink = 0;
        for (LONG y = layout.text.top; y < layout.text.bottom; ++y)
            for (LONG x = layout.text.left; x < layout.text.right; ++x)
                if (((frame.pixels()[y * frame.width() + x] >> 16) & 255) < 128) ++ink;
        require(ink > 0, "fallback has no visible text");
    }
    TEXTMETRICW metrics{};
    SIZE ellipsis{};
    require(GetTextMetricsW(source, &metrics) && GetTextExtentPoint32W(source, L"...", 3, &ellipsis),
            "font metrics unavailable");
    tip_test::work = {0, 0, 160, metrics.tmHeight + 18};
    Layout tiny{};
    require(place(tiny, source, tall.c_str(), {100, 10}, 96) && tiny.size.cy <= tip_test::work.bottom,
            "one-line work area lost its visible fallback");
    --tip_test::work.bottom;
    require(!place(tiny, source, tall.c_str(), {100, 10}, 96), "sub-line work area produced an unreadable popup");
    tip_test::work = {0, 0, ellipsis.cx + 24, 100};
    require(place(tiny, source, word.c_str(), {0, 0}, 96) && tiny.size.cx <= tip_test::work.right,
            "ellipsis-sized work area lost its fallback");
    --tip_test::work.right;
    require(!place(tiny, source, word.c_str(), {0, 0}, 96), "sub-ellipsis work area produced a blank popup");
    SelectObject(source, previous);
    ReleaseDC(row, source);
}

void testMoveToSmallerWorkArea(HWND row) {
    reset();
    HoverTip tip;
    const auto label = std::wstring(L"A long description that needs several lines. ") +
                       L"The tooltip must reflow when it enters a smaller work area.";
    require(tip.show(row, {200, 200}, label.c_str(), colors, false), "initial tooltip failed");
    requireInside(tip.window(), "initial tooltip outside monitor");
    tip_test::work = {500, 0, 640, 80};
    tip.moveTo({630, 70});
    requireInside(tip.window(), "moving tooltip did not fit the smaller monitor");
    require(tip_test::alphas.back() == 255, "reflow restarted an invisible fade");
    tip_test::work = {500, 0, 640, 19};
    tip.moveTo({630, 10});
    require(!tip.window(), "unusable work area retained an oversized tooltip");
}

void testFailedFinalFrame(HWND row) {
    reset();
    HoverTip tip;
    require(tip.show(row, {100, 100}, L"A tooltip", colors), "animated tooltip failed");
    require(tip_test::alphas.back() == 0, "fade did not start transparent");
    tip_test::now = 1060;
    SendMessageW(tip.window(), WM_TIMER, 1, 0);
    require(tip_test::alphas.back() > 0 && tip_test::alphas.back() < 255, "middle fade frame missing");
    tip_test::now = 1120;
    tip_test::failSubmit = true;
    const auto old = tip.window();
    SendMessageW(old, WM_TIMER, 1, 0);
    require(!tip.window() && !IsWindow(old), "failed final frame left a partial tooltip alive");
}

void testFailedTimerFallback(HWND row) {
    reset();
    tip_test::failTimer = true;
    tip_test::failOpaque = true;
    HoverTip tip;
    require(!tip.show(row, {100, 100}, L"A tooltip", colors) && !tip.window(),
            "failed opaque fallback left a transparent tooltip alive");
    require(tip_test::alphas.size() == 2 && tip_test::alphas[0] == 0 && tip_test::alphas[1] == 255,
            "timer failure did not attempt exactly one opaque fallback");
    tip_test::failOpaque = false;
    require(tip.show(row, {100, 100}, L"A tooltip", colors) && tip.window(),
            "successful opaque fallback did not show a tooltip");
    require(tip_test::alphas.back() == 255, "successful fallback is not opaque");
}
} // namespace

int main() {
    try {
        PrivateDesktop desktop;
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_UNAWARE);
        HWND row = CreateWindowW(L"STATIC", L"Tip host", WS_POPUP | WS_VISIBLE,
                                  0, 0, 300, 100, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        require(row != nullptr, "private tooltip host unavailable");
        try {
            testConstrainedText(row);
            testMoveToSmallerWorkArea(row);
            testFailedFinalFrame(row);
            testFailedTimerFallback(row);
        } catch (...) {
            DestroyWindow(row);
            throw;
        }
        DestroyWindow(row);
        return 0;
    } catch (const char* why) {
        std::fprintf(stderr, "Menu tooltip regression: %s\n", why);
        return 1;
    }
}
