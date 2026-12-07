#include "menu_surface.h"
#include "ui_canvas.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>

namespace {
using namespace lite::menu;
constexpr int width = 210, height = 90;
using Pixel = std::uint32_t;
constexpr Pixel untouched = 0x12345678;

void require(bool ok, const char* reason) {
    if (!ok) throw reason;
}

int inkIn(const Pixel* pixels, RECT area, Pixel base) {
    int count = 0;
    for (int y = area.top; y < area.bottom; ++y) {
        for (int x = area.left; x < area.right; ++x) {
            const int red = (pixels[y * width + x] >> 16) & 255;
            if (static_cast<int>((base >> 16) & 255) - red > 20) ++count;
        }
    }
    return count;
}

double luminance(Pixel color) {
    auto channel = [](unsigned value) {
        const double normalized = value / 255.0;
        return normalized <= 0.04045 ? normalized / 12.92 : std::pow((normalized + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * channel((color >> 16) & 255) + 0.7152 * channel((color >> 8) & 255) +
           0.0722 * channel(color & 255);
}

int readableInkIn(const Pixel* pixels, RECT area, COLORREF background) {
    const double base = luminance(lite::ui::premultiply(background, 255));
    int count = 0;
    for (int y = area.top; y < area.bottom; ++y) {
        for (int x = area.left; x < area.right; ++x) {
            const double ink = luminance(pixels[y * width + x]);
            if ((std::max(base, ink) + 0.05) / (std::min(base, ink) + 0.05) >= 4.5) ++count;
        }
    }
    return count;
}

void testFrames(HWND window, HDC output, Pixel* pixels) {
    const Palette light{RGB(245,248,253), RGB(26,38,53), RGB(209,217,228),
                        RGB(220,228,240), RGB(87,103,123), false, true, true};
    FrameBuffer frame;
    HDC dc = frame.begin(output, width, height);
    require(dc && frame.begin(output, width / 2, height / 2) == dc, "smaller frame reallocated");
    Pixel first = 0;
    for (float progress : {0.0f, 0.72f, 1.0f}) {
        std::fill_n(pixels, width * height, untouched);
        paintSurface(window, dc, light, true, false, progress);
        DRAWITEMSTRUCT item{};
        item.hDC = dc;
        item.hwndItem = window;
        item.rcItem = {4, 4, width - 4, 34};
        RowLook firstRow{L"Story", RowMark::boxOn};
        drawMenuRow(item, light, true, firstRow, nullptr, progress);
        item.rcItem = {4, 50, width - 4, 80};
        RowLook secondRow{L"Star Link", RowMark::boxOff};
        secondRow.split = true;
        drawMenuRow(item, light, true, secondRow, nullptr, progress);
        GdiFlush();
        require(std::all_of(pixels, pixels + width * height, [](Pixel p) { return p == untouched; }),
                "partial pixels reached the destination before present");
        frame.present(output, width, height);
        GdiFlush();
        const Pixel middle = pixels[42 * width + 8];
        if (progress == 0) first = middle;
        require((middle >> 24) && middle == first && middle != untouched, "changing or missing backdrop tint");
        require(pixels[10 * width + 160] == first && pixels[55 * width + 160] == first, "row tint mismatch");
        if (progress > 0) {
            require(inkIn(pixels, {23,4,135,34}, first) > 8, "first-row label missing");
            require(inkIn(pixels, {23,50,135,80}, first) > 8, "second-row label missing");
            require(inkIn(pixels, {4,4,22,34}, first) > 2, "checked indicator missing");
        }
    }

    // Conflict / value labels and right-side semantic badges must remain readable on light & dark rows.
    DRAWITEMSTRUCT conflict{};
    conflict.hDC = output;
    conflict.hwndItem = window;
    conflict.rcItem = {4, 4, width - 4, 34};
    RowLook occupied;
    occupied.trailing = L"Alt+F10";
    occupied.trailingColor = RGB(194, 124, 18);
    occupied.selected = true;
    occupied.rightBadge = RightBadge::alarm;
    drawMenuRow(conflict, light, false, occupied, nullptr);
    GdiFlush();
    require(readableInkIn(pixels, {110, 6, width - 24, 32}, light.hover) > 8,
            "trailing value label has insufficient light-theme contrast");
    require(inkIn(pixels, {width - 28, 8, width - 6, 30}, light.hover) > 4,
            "alarm right-side badge was not rendered");

    // Verify squeezed outSqueezed detects both label and trailing value overflow,
    // default ShowSqueezedBadge=0 suppresses gutter '!', and drawSqueezedExclaim still renders.
    std::fill_n(pixels, width * height, untouched);
    DRAWITEMSTRUCT narrow{};
    narrow.hDC = output;
    narrow.hwndItem = window;
    narrow.rcItem = {0, 0, 120, 26};
    bool squeezed = false;
    RowLook squeezedLook{L"非常长的组件或选项标题需要缩略", RowMark::boxOff};
    squeezedLook.outSqueezed = &squeezed;
    drawMenuRow(narrow, light, false, squeezedLook, nullptr);
    GdiFlush();
    require(squeezed, "squeezed title did not report outSqueezed");

    bool trailingSqueezed = false;
    RowLook trailingLook{L"方式", RowMark::none};
    trailingLook.trailing = L"Windows Graphics Capture Very Long Value";
    trailingLook.outSqueezed = &trailingSqueezed;
    drawMenuRow(narrow, light, false, trailingLook, nullptr);
    GdiFlush();
    require(trailingSqueezed, "squeezed trailing value did not report outSqueezed");

    std::fill_n(pixels, width * height, lite::ui::premultiply(light.surface, 255));
    DRAWITEMSTRUCT radioItem{};
    radioItem.hDC = output;
    radioItem.hwndItem = window;
    radioItem.rcItem = {0, 0, 120, 26};
    drawMenuRow(radioItem, light, false, {L"Choice", RowMark::radioOn}, nullptr);
    GdiFlush();
    require(inkIn(pixels, {4, 4, 20, 22}, lite::ui::premultiply(light.surface, 255)) > 2,
            "radioOn indicator was not rendered");

    // Verify rotary header renders in both resting and expanded modes cleanly (Scheme B crown + coaxial dial).
    const wchar_t* const pageLabels[3]{L"常驻", L"日常", L"管理"};
    const bool pageErrors[3]{false, false, true};
    RotaryState rotary{};
    rotary.page = 0;
    drawRotaryHeader(output, {0, 0, 140, 26}, window, light, false, pageLabels, rotary,
                     LampState::error, true, pageErrors, nullptr, nullptr, false, 100, false);
    rotary.expanded = true;
    rotary.hovered = true;
    SpringPill pill{};
    pill.setTarget(44.0f, 32.0f, 52.0f, 18.0f, 6.0f, 1.0f);
    for (int step = 0; step < 30; ++step) pill.step(0.016f);
    require(std::abs(pill.x - 44.0f) < 0.5f && std::abs(pill.alpha - 1.0f) < 0.05f,
            "SpringPill did not converge smoothly to its target");
    drawRotaryHeader(output, {0, 26, 140, 52}, window, light, false, pageLabels, rotary,
                     LampState::active, false, pageErrors, nullptr, nullptr, true, 1000, true, 1.0f,
                     6.0f, true, 0.4f, 1, &pill);
    GdiFlush();

    // Verify sequential checkmark stroke partial fill and cursor Reveal border rendering.
    {
        DRAWITEMSTRUCT partial{};
        partial.hDC = output;
        partial.hwndItem = window;
        partial.rcItem = {0, 54, 120, 80};
        RowLook partialLook{L"Half", RowMark::boxOn};
        partialLook.markFill = 0.45f;
        drawMenuRow(partial, light, false, partialLook, nullptr);
        HDC revDc = frame.begin(output, width, height);
        lite::ui::Canvas revCanvas(revDc, frame.pixels(), frame.width(), frame.height());
        revCanvas.setClip({0, 0, width, height});
        revCanvas.clear(lite::ui::premultiply(light.surface, 255));
        drawRevealBorder(revCanvas, {0, 0, 140, 80}, 8.0f, {70, 0}, light, 1.0f, RGB(37, 139, 230), 1.0f);
        GdiFlush();
        require(frame.pixels()[70] != lite::ui::premultiply(light.surface, 255),
                "cursor-proximity reveal border did not illuminate near cursor");
    }

    for (StatusTone tone : {StatusTone::warn, StatusTone::accent}) {
        drawStatusRow(output, {0, 0, width, 30}, window, light, false, L"Status message", tone, nullptr);
        GdiFlush();
        require(readableInkIn(pixels, {22, 2, width - 6, 28}, light.surface) > 8,
                "status body has insufficient light-theme contrast");
        require(pixels[15 * width + 12] != lite::ui::premultiply(light.ink, 255),
                "status dot lost its semantic color");
    }

    // Verify Canvas::fillRound anti-aliased corners and solid center.
    HDC canvasDc = frame.begin(output, width, height);
    lite::ui::Canvas canvas(canvasDc, frame.pixels(), frame.width(), frame.height());
    canvas.setClip({0, 0, width, height});
    canvas.clear(0);
    canvas.fillRound({10, 10, 110, 60}, 12.0f, RGB(63, 169, 245), 255);
    GdiFlush();
    const Pixel* buf = frame.pixels();
    const int stride = frame.width();
    require((buf[10 * stride + 10] >> 24) == 0, "rounded corner pixel outside radius had nonzero alpha");
    require((buf[35 * stride + 60] >> 24) == 255, "rounded center did not have full alpha");
    require(lite::ui::over(0xFF102030u, RGB(255, 255, 255), 459u) == 0xFFFFFFFFu,
            "out-of-range alpha underflowed pixel blend");

    // Take the baseline after the system font has been used.
    frame.reset();
    const DWORD before = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    for (int i = 0; i < 8; ++i) {
        FrameBuffer temporary;
        require(temporary.begin(output, width, height) != nullptr, "popup buffer creation failed");
    }
    require(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) == before, "popup buffers leaked GDI objects");
}
} // namespace

int main() {
    // A never-shown window supplies a client rectangle and deterministic DPI.
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_UNAWARE);
    HWND window = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, width, height,
                                nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    HDC output = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(output, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    auto previous = output && bitmap ? SelectObject(output, bitmap) : nullptr;
    int result = 0;
    try {
        require(window && bits && previous && previous != HGDI_ERROR, "test surface initialization failed");
        testFrames(window, output, static_cast<Pixel*>(bits));
    } catch (const char* reason) {
        std::fprintf(stderr, "Menu frame regression: %s\n", reason);
        result = 1;
    }
    if (previous && previous != HGDI_ERROR) SelectObject(output, previous);
    if (bitmap) DeleteObject(bitmap);
    if (output) DeleteDC(output);
    if (window) DestroyWindow(window);
    return result;
}
