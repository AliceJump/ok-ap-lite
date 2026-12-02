#include "uid_patch.h"
#include "game_screenshot.h"
#include "native_png.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace {
using namespace lite;
namespace fs = std::filesystem;
void require(bool v, const char* s) {
    if (!v)
        throw std::runtime_error(s);
}
void cache() {
    uid::Cache c;
    require(c.configure(1920, 1080) && c.mask.x == 163 && c.mask.y + c.mask.h == 1080, "bottom anchored 1080p");
    require(c.mask.w == 135 && c.mask.h == 23, "upstream rounded privacy size");
    require(c.publish(1920, 1080, uid::Patch(c.pixels.size(), 0xff010101u)),
            "even a dark first sample replaces provisional black");
    uid::Patch data(c.pixels.size(), 0xff7a5a37u);
    require(c.publish(1920, 1080, data), "initial patch");
    require(!c.configure(1920, 1080) && c.pixels == data, "retain same-size cache");
    require(c.configure(2560, 1440) &&
                std::all_of(c.pixels.begin(), c.pixels.end(), [](unsigned p) { return p == 0xff000000u; }),
            "resize covers with black");
    require(!c.publish(1920, 1080, data), "stale patch rejected");
    const auto context = uid::contextRect(c.mask, 2560, 1440, true);
    require(context.x == c.mask.x - 10 && context.y == c.mask.y - 10 && context.h == c.mask.h + 10,
            "Telea clipped context");
    uid::Patch previous(100, 0xff000000u), next(100, 0xff030303u);
    require(!uid::changed(previous, next), "mean at threshold");
    next.assign(100, 0xff040404u);
    require(uid::changed(previous, next), "mean above threshold");
    next = previous;
    std::fill_n(next.begin(), 10, 0xff0a0a0au);
    require(!uid::changed(previous, next), "ten percent edge threshold");
    next[10] = 0xff0a0a0au;
    require(uid::changed(previous, next), "above ten percent");
}
LRESULT CALLBACK canvas(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    auto paint = [](HDC dc) {
        const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
        RECT full{0, 0, 270, 140};
        SetDCBrushColor(dc, RGB(9, 33, 7));
        FillRect(dc, &full, brush);
        RECT patch{95, 64, 131, 81};
        SetDCBrushColor(dc, RGB(42, 96, 214));
        FillRect(dc, &patch, brush);
    };
    if (m == WM_PRINT || m == WM_PRINTCLIENT) {
        paint(reinterpret_cast<HDC>(wp));
        return 0;
    }
    if (m == WM_PAINT) {
        PAINTSTRUCT ps{};
        auto dc = BeginPaint(w, &ps);
        paint(dc);
        EndPaint(w, &ps);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}
DWORD WINAPI testWindow(void* param) {
    if (!SetThreadDesktop(static_cast<HDESK>(param)))
        return 1;
    try {
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"OkApUidFixture";
        wc.lpfnWndProc = canvas;
        require(RegisterClassW(&wc) != 0, "register private synthetic window");
        HWND game = CreateWindowW(wc.lpszClassName, L"", WS_POPUP, 20, 25, 270, 140, nullptr, nullptr,
                                  wc.hInstance, nullptr);
        require(game, "create private synthetic window");
        ShowWindow(game, SW_SHOWNOACTIVATE);
        UpdateWindow(game);
        POINT origin{};
        ClientToScreen(game, &origin);
        Rect area{95, 64, 36, 17};
        uid::Patch underlying;
        require(uid::readWindowPatch(game, area, underlying), "target-specific color capture");
        require(std::all_of(underlying.begin(), underlying.end(),
                            [](unsigned p) { return (p & 0xffffff) == 0x2a60d6u; }),
                "PrintWindow reads exact requested tile");
        uid::Window overlay;
        uid::Patch cover(36 * 17, 0xffc21b7fu);
        require(overlay.present(origin, area, cover, true) && IsWindowVisible(overlay.handle()),
                "opaque privacy layer");
        DWORD affinity = 99;
        require(GetWindowDisplayAffinity(overlay.handle(), &affinity) && affinity == WDA_NONE,
                "remote privacy layer must be visible");
        auto style = GetWindowLongPtrW(overlay.handle(), GWL_EXSTYLE);
        require((style & (WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED)) ==
                        (WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED) &&
                    SendMessageW(overlay.handle(), WM_NCHITTEST, 0, 0) == HTTRANSPARENT,
                "opaque patch remains click-through");
        uid::Patch sampled;
        require(uid::readWindowPatch(game, area, sampled) && sampled == underlying,
                "never recapture composited cover");
        overlay.hide();
        require(!IsWindowVisible(overlay.handle()), "hide on loss");
        require(overlay.present(origin, area, cover, false), "re-show cached");
        uid::Window compositorTarget;
        uid::Patch rendered(270 * 140, 0xff092107u);
        for (int y = area.y; y < area.y + area.h; ++y)
            std::fill_n(rendered.begin() + 270 * y + area.x, area.w, 0xff2a60d6u);
        require(compositorTarget.present(origin, {0, 0, 270, 140}, rendered, true),
                "standalone compositor surface");
        overlay.hide();
        require(overlay.present(origin, area, cover, false), "overlap compositor target");
        uid::Patch compositorRead;
        require(uid::readWindowPatch(compositorTarget.handle(), area, compositorRead) &&
                    std::all_of(compositorRead.begin(), compositorRead.end(),
                                [](unsigned p) { return (p & 0xffffffu) == 0x2a60d6u; }),
                "full native PrintWindow crop of redirected layer");
        DestroyWindow(overlay.handle());
        require(!overlay.handle() && overlay.present(origin,area,cover,true),"recreate an externally closed patch window");
        DestroyWindow(game);
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "private uid test: %s\n", ex.what());
        return 1;
    }
    return 0;
}
void privateDesktop() {
    auto name = L"OkApUidTest" + std::to_wstring(GetCurrentProcessId());
    HDESK desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    require(desktop, "create passive test desktop");
    HANDLE t = CreateThread(nullptr, 0, testWindow, desktop, 0, nullptr);
    DWORD rc = 1;
    if (t) {
        WaitForSingleObject(t, INFINITE);
        GetExitCodeThread(t, &rc);
        CloseHandle(t);
    }
    CloseDesktop(desktop);
    require(rc == 0, "private desktop UID test");
}
void algorithms(uid::Processor fn, const fs::path& dir) {
    constexpr int w = 42, h = 21;
    Rect area{90, 20, w, h}, mask{100, 30, 22, 11};
    std::vector<unsigned> src(w * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            src[y * w + x] = 0xff000000u | (((13 * x + 9 * y + 63) % 256) << 16) |
                             (((7 * x + 31 * y + 11) % 256) << 8) | ((23 * x + 5 * y + 19) % 256);
    Image img{src.data(), w, area};
    std::vector<unsigned> ref(22 * 22);
    NativePng p;
    require(p.read(dir / "opencv-patches.png", ref.data(), 22, 22), "OpenCV reference image");
    for (int method : {0, 1}) {
        std::vector<unsigned> result(22 * 11), repeat(result.size());
        require(fn(&img, &mask, method, result.data(), 22) != 0, "native vision export");
        int maxDelta = 0;
        for (size_t i = 0; i < result.size(); ++i)
            for (int sh : {0, 8, 16})
                maxDelta = std::max(maxDelta, std::abs(int((result[i] >> sh) & 255) -
                                                       int((ref[i + method * result.size()] >> sh) & 255)));
        require(maxDelta <= 2, "pinned algorithm pixels agree with upstream OpenCV");
        if (method) {
            for (int y = 10; y < 21; ++y)
                for (int x = 10; x < 32; ++x)
                    src[y * w + x] = 0xffaa22ccu;
            require(fn(&img, &mask, 1, repeat.data(), 22) && repeat == result,
                    "Telea insensitive to previously painted patch");
        }
    }
}
} // namespace
int main(int argc, char** argv) {
    try {
        cache();
        privateDesktop();
        if (argc > 1) {
            auto dll = fs::absolute(fs::path(argv[1]));
            auto m = LoadLibraryExW(dll.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            require(m, "load Windows vision DLL");
            auto raw = GetProcAddress(m, "okap_uid_patch");
            uid::Processor fn{};
            static_assert(sizeof(fn) == sizeof(raw));
            std::memcpy(&fn, &raw, sizeof(fn));
            require(fn, "missing UID export");
            algorithms(fn, argc > 2 ? argv[2] : "tests/uid/fixtures");
            FreeLibrary(m);
        }
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "UID regression: %s\n", ex.what());
        return 1;
    }
    return 0;
}
