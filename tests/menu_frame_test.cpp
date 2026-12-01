#include "menu_surface.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>

namespace {
using namespace lite::menu;
constexpr int width = 210, height = 90;
using Pixel = std::uint32_t;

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

void testFrames(HWND window, HDC output, Pixel* pixels) {
    const Palette light{RGB(245,248,253), RGB(26,38,53), RGB(209,217,228),
                        RGB(220,228,240), RGB(87,103,123), false, true, true};
    FrameBuffer frame;
    HDC dc = frame.begin(output, width, height);
    require(dc && frame.begin(output, width / 2, height / 2) == dc, "smaller frame reallocated");
    Pixel first = 0;
    for (float progress : {0.0f, 0.72f, 1.0f}) {
        constexpr Pixel untouched = 0x12345678;
        std::fill_n(pixels, width * height, untouched);
        paintSurface(window, dc, light, true, false, progress);
        DRAWITEMSTRUCT item{};
        item.hDC = dc;
        item.hwndItem = window;
        item.rcItem = {4, 4, width - 4, 34};
        drawMenuRow(item, light, true, L"Story", true, false, false, false, nullptr, progress);
        item.rcItem = {4, 50, width - 4, 80};
        drawMenuRow(item, light, true, L"Star Link", false, true, false, false, nullptr, progress);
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
