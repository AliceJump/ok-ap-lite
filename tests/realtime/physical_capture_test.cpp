#include "capture.h"

#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <vector>

namespace fixture {
const HWND game = reinterpret_cast<HWND>(std::uintptr_t{0x101});
const HWND other = reinterpret_cast<HWND>(std::uintptr_t{0x202});
HWND foreground = game;
RECT client{0, 0, 2560, 1080};
POINT origin{27, 19};
DWORD pid = 101, thread = 102;
HDC desktop{};
bool visible = true, minimized = false;
enum class DuringCopy { none, blur, resize, move, reuse } change{};

HWND WINAPI getForeground() { return foreground; }
BOOL WINAPI isVisible(HWND h) { return h == game && visible; }
BOOL WINAPI isIconic(HWND h) { return h == game && minimized; }
BOOL WINAPI getBounds(HWND h, RECT* r) {
    if (h != game) return FALSE;
    *r = client;
    return TRUE;
}
BOOL WINAPI toScreen(HWND h, POINT* p) {
    if (h != game) return FALSE;
    p->x += origin.x;
    p->y += origin.y;
    return TRUE;
}
DWORD WINAPI identity(HWND h, DWORD* id) {
    if (h != game) return 0;
    *id = pid;
    return thread;
}
HMONITOR WINAPI monitor(POINT, DWORD) { return reinterpret_cast<HMONITOR>(std::uintptr_t{1}); }
HDC WINAPI getDC(HWND) { return desktop; }
int WINAPI releaseDC(HWND, HDC) { return 1; }
void changed() {
    switch (change) {
    case DuringCopy::blur:
        foreground = other;
        break;
    case DuringCopy::resize:
        ++client.right;
        break;
    case DuringCopy::move:
        ++origin.x;
        break;
    case DuringCopy::reuse:
        ++pid;
        break;
    case DuringCopy::none:
        break;
    }
    change = DuringCopy::none;
}
BOOL WINAPI copy(HDC destination, int x, int y, int w, int h, HDC source, int sx, int sy, DWORD rop) {
    auto ok = ::BitBlt(destination, x, y, w, h, source, sx, sy, rop);
    changed();
    return ok;
}
BOOL WINAPI stretch(HDC destination, int x, int y, int w, int h, HDC source, int sx, int sy, int sw, int sh,
                    DWORD rop) {
    auto ok = ::StretchBlt(destination, x, y, w, h, source, sx, sy, sw, sh, rop);
    changed();
    return ok;
}
void require(bool ok, const char* why) {
    if (!ok) throw std::runtime_error(why);
}
} // namespace fixture

// Exercise production ScreenReader with a private synthetic GDI memory DC.
// A focus/geometry/identity change can be inserted between BitBlt and its
// post-capture validation, without reading or focusing a user's desktop.
#define GetForegroundWindow fixture::getForeground
#define IsWindowVisible fixture::isVisible
#define IsIconic fixture::isIconic
#define GetClientRect fixture::getBounds
#define ClientToScreen fixture::toScreen
#define GetWindowThreadProcessId fixture::identity
#define MonitorFromPoint fixture::monitor
#define GetDC fixture::getDC
#define ReleaseDC fixture::releaseDC
#define BitBlt fixture::copy
#define StretchBlt fixture::stretch
#include "../../src/capture.cpp"
#undef StretchBlt
#undef BitBlt
#undef ReleaseDC
#undef GetDC
#undef MonitorFromPoint
#undef GetWindowThreadProcessId
#undef ClientToScreen
#undef GetClientRect
#undef IsIconic
#undef IsWindowVisible
#undef GetForegroundWindow

namespace {
using namespace lite;
using namespace fixture;
void verify() {
    constexpr int width = 2600, height = 1220;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    desktop = CreateCompatibleDC(nullptr);
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(desktop, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    require(desktop && bmp && bits, "synthetic GDI fixture");
    HGDIOBJ saved = SelectObject(desktop, bmp);
    auto expected = [](int x, int y) { return std::uint32_t((x & 255) << 16 | (y & 255) << 8 | 42); };
    auto* pixels = static_cast<std::uint32_t*>(bits);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            pixels[y * width + x] = expected(x, y);
    {
        ScreenReader reader;
        PhysicalReader raw(reader);
        require(reader.bind(game) == BindResult::wrongAspectRatio && !reader.stillCurrent(),
                "16:9 task accepted ultrawide");
        require(reader.bind(game, true) == BindResult::rhythmOnly && reader.clientWidth() == 2560,
                "wide rhythm cannot bind");
        auto view = raw.read({2200, 340, 13, 12});
        require(view && view.rect.x == 2200 && view.at(2202, 345) == expected(2202 + origin.x, 345 + origin.y),
                "rhythm reader stretched or clipped physical coordinates");
        require(!reader.read({100, 340, 10, 10}) && reader.press({5, 5}) == ClickResult::skipped &&
                    !reader.scroll({5, 5}, 1),
                "other tasks leaked normalized actions to a non-16:9 client");
        require(!raw.read({2559, 1079, 2, 1}) && !raw.read({2147483647, 0, 32, 4}), "out-of-bounds raw read");
        for (auto cause : {DuringCopy::blur, DuringCopy::resize, DuringCopy::move, DuringCopy::reuse}) {
            change = cause;
            require(!raw.read({10, 10, 9, 9}), "raw capture returned pixels after focus/geometry/identity changed");
            require(!reader.stillCurrent(), "captured target still marked current after identity change");
            foreground = game;
            client.right = 2560;
            origin = {27, 19};
            pid = 101;
            require(reader.bind(game, true) == BindResult::rhythmOnly, "raw capture rebind");
        }
        for (auto dimensions :
             {SIZE{800, 600}, SIZE{1920, 1002}, SIZE{1920, 1200}, SIZE{3440, 1440}, SIZE{5120, 1440}}) {
            client.right = dimensions.cx;
            client.bottom = dimensions.cy;
            require(reader.bind(game, true) == BindResult::rhythmOnly, "official tall/wide rhythm geometry");
        }
        client.right = 1280;
        client.bottom = 720;
        require(reader.bind(game, true) == BindResult::ready, "16:9 normal task refused");
        const auto existing = reader.read({1200,400,90,30});
        require(bool(existing), "normalized ROI on 16:9 failed");
        const auto prior=existing.at(1205,405);
        require(reader.snapshotPhysical([&](const Image& frame){
            return frame.rect.w==1280 && frame.rect.h==720 &&
                   frame.at(100,100)==expected(100+origin.x,100+origin.y);
        }),"physical exception/diagnostic screenshot was resized");
        require(existing.at(1205,405)==prior,"screenshot invalidated or overwrote the pending task's ROI");
        bool saved=false;
        change=DuringCopy::blur;
        require(!reader.snapshotPhysical([&](const Image&){saved=true;return true;}) && !saved,
                "capture-time focus loss reached the PNG writer");
        foreground=game;
        change = DuringCopy::blur;
        require(!reader.read({0, 0, 1920, 1080}), "full screenshot leaked after focus changed");
        require(!reader.read({1200, 400, 90, 30}), "stale foreground accepted");
        foreground = game;
        minimized = true;
        require(reader.bind(game, true) == BindResult::unavailable, "minimized game accepted");
    }
    SelectObject(desktop, saved);
    DeleteObject(bmp);
    DeleteDC(desktop);
}
} // namespace

int main() {
    try {
        verify();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Physical capture regression: %s\n", e.what());
        return 1;
    }
    std::puts("Physical ultrawide rhythm and foreground-safe full/partial captures passed.");
    return 0;
}
