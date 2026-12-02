#include "uid_patch.h"
#include "game_screenshot.h"
#include "vision_color.h"
#include <algorithm>
#include <cstring>

namespace lite::uid {
Rect contextRect(Rect uid, int width, int height, bool inpaint) {
    if (!inpaint)
        return uid;
    constexpr int pad = 10;
    const int x = std::max(0, uid.x - pad), y = std::max(0, uid.y - pad);
    return {x, y, std::min(width, uid.x + uid.w + pad) - x, std::min(height, uid.y + uid.h + pad) - y};
}
bool changed(const Patch& previous, const Patch& patch) {
    if (previous.size() != patch.size() || previous.empty())
        return true;
    std::uint64_t sum = 0, count = 0;
    for (size_t i = 0; i < patch.size(); ++i) {
        const auto a = previous[i], b = patch[i];
        const auto diff = std::abs(color::r(a) - color::r(b)) + std::abs(color::g(a) - color::g(b)) +
                          std::abs(color::b(a) - color::b(b));
        sum += diff;
        count += diff > 24;
    }
    return sum > 9 * patch.size() || count * 10 > patch.size();
}
bool Cache::configure(int w, int h) {
    if (width == w && height == h)
        return false;
    width = w;
    height = h;
    mask = screenshotUidMask(w, h);
    pixels.assign(size_t(std::max(0, mask.w)) * std::max(0, mask.h), 0xff000000u);
    sampled = false;
    return true;
}
bool Cache::publish(int w, int h, Patch patch) {
    if (w != width || h != height || patch.empty() || patch.size() != size_t(mask.w) * mask.h ||
        (sampled && !changed(pixels, patch)))
        return false;
    pixels = std::move(patch);
    sampled = true;
    return true;
}
namespace {
struct Dib {
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP surface{};
    HGDIOBJ old{};
    unsigned* pixels{};
    Dib(int w, int h) {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = w;
        info.bmiHeader.biHeight = -h;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* data = nullptr;
        surface = dc ? CreateDIBSection(dc, &info, DIB_RGB_COLORS, &data, nullptr, 0) : nullptr;
        if (surface) {
            old = SelectObject(dc, surface);
            pixels = static_cast<unsigned*>(data);
        }
    }
    ~Dib() {
        if (old)
            SelectObject(dc, old);
        if (surface)
            DeleteObject(surface);
        if (dc)
            DeleteDC(dc);
    }
};
constexpr wchar_t klass[] = L"OkApUidPrivacyPatch";
LRESULT CALLBACK layerProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_NCCREATE:
        SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
        break;
    case WM_NCDESTROY:
        if(auto* handle=reinterpret_cast<HWND*>(GetWindowLongPtrW(w,GWLP_USERDATA)); handle && *handle==w) *handle=nullptr;
        SetWindowLongPtrW(w,GWLP_USERDATA,0);
        break;
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return TRUE;
    }
    return DefWindowProcW(w, m, wp, lp);
}
} // namespace
bool readWindowPatch(HWND game, Rect area, Patch& out) {
    if (!IsWindow(game) || area.x < 0 || area.y < 0 || area.w < 1 || area.h < 1 || IsHungAppWindow(game))
        return false;
    RECT bounds{};
    if (!GetClientRect(game, &bounds) || area.w > bounds.right - area.x || area.h > bounds.bottom - area.y)
        return false;
    Dib dib(area.w, area.h);
    if (!dib.pixels)
        return false;
    const auto count = size_t(area.w) * area.h;
    static constexpr unsigned sentinel = 0x4c01fe02;
    std::fill_n(dib.pixels, count, sentinel);
    SetViewportOrgEx(dib.dc, -area.x, -area.y, nullptr);
    IntersectClipRect(dib.dc, area.x, area.y, area.x + area.w, area.y + area.h);
    DWORD_PTR ignored{};
    if (SendMessageTimeoutW(game, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dib.dc), PRF_CLIENT | PRF_ERASEBKGND,
                            SMTO_ABORTIFHUNG | SMTO_BLOCK, 250, &ignored) &&
        GdiFlush() && std::none_of(dib.pixels, dib.pixels + count, [](unsigned v) { return v == sentinel; })) {
        out.assign(dib.pixels, dib.pixels + count);
        return true;
    }
    // DWM's hardware redirection path can ignore viewport origins on a
    // clipped destination. Request this HWND alone at native size, crop and
    // release that transient surface. Never sample a composited desktop here.
    Dib client(bounds.right, bounds.bottom);
    if (!client.pixels || !PrintWindow(game, client.dc, PW_CLIENTONLY | 2) || !GdiFlush())
        return false;
    out.resize(count);
    for (int y = 0; y < area.h; ++y)
        std::copy_n(client.pixels + size_t(area.y + y) * bounds.right + area.x, area.w,
                    out.data() + size_t(y) * area.w);
    // Some GPU windows acknowledge PrintWindow but supply a wholly black
    // surface. Keep the previous protected patch instead of treating it as a new scene.
    if (std::none_of(out.begin(), out.end(), [](unsigned pixel) { return (pixel & 0xffffffu) != 0; }) &&
        std::none_of(client.pixels, client.pixels + size_t(bounds.right) * bounds.bottom,
                     [](unsigned pixel) { return (pixel & 0xffffffu) != 0; }))
        return false;
    return true;
}
Window::~Window() {
    if (hwnd_)
        DestroyWindow(hwnd_);
}
void Window::hide() {
    if (hwnd_)
        ShowWindow(hwnd_, SW_HIDE);
}
bool Window::present(POINT origin, Rect bounds, const Patch& patch, bool repaint) {
    if (bounds.w <= 0 || bounds.h <= 0 || patch.size() != size_t(bounds.w) * bounds.h) {
        hide();
        return false;
    }
    POINT pos{origin.x + bounds.x, origin.y + bounds.y};
    if (!hwnd_) {
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = layerProc;
        wc.lpszClassName = klass;
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return false;
        hwnd_ = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TOPMOST, klass,
            L"ok-ap", WS_POPUP, pos.x, pos.y, bounds.w, bounds.h, nullptr, nullptr, wc.hInstance, &hwnd_);
        if (!hwnd_)
            return false;
        repaint = true;
    }
    if (repaint) {
        Dib dib(bounds.w, bounds.h);
        if (!dib.pixels)
            return false;
        std::memcpy(dib.pixels, patch.data(), patch.size() * 4);
        SIZE size{bounds.w, bounds.h};
        POINT src{};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        if (!UpdateLayeredWindow(hwnd_, nullptr, &pos, &size, dib.dc, &src, 0, &blend, ULW_ALPHA))
            return false;
    }
    RECT current{};
    GetWindowRect(hwnd_, &current);
    if (!IsWindowVisible(hwnd_) || current.left != pos.x || current.top != pos.y ||
        current.right - current.left != bounds.w || current.bottom - current.top != bounds.h)
        return SetWindowPos(hwnd_, HWND_TOPMOST, pos.x, pos.y, bounds.w, bounds.h,
                            SWP_NOACTIVATE | SWP_SHOWWINDOW) != FALSE;
    return true;
}
// The four strips are disjoint from the privacy layer. Telea reads exclusively
// from these strips, even when the desktop capture API includes layered windows.
bool readSurroundings(POINT origin, Rect area, Rect mask, Patch& out) {
    if (area.w <= 0 || area.h <= 0)
        return false;
    Dib dib(area.w, area.h);
    if (!dib.pixels)
        return false;
    std::fill_n(dib.pixels, size_t(area.w) * area.h, 0);
    HDC display = GetDC(nullptr);
    if (!display)
        return false;
    auto blit = [&](int x, int y, int w, int h) {
        return w <= 0 || h <= 0 ||
               BitBlt(dib.dc, x - area.x, y - area.y, w, h, display, origin.x + x, origin.y + y, SRCCOPY) != FALSE;
    };
    const bool ok = blit(area.x, area.y, area.w, mask.y - area.y) &&
                    blit(area.x, mask.y, mask.x - area.x, mask.h) &&
                    blit(mask.x + mask.w, mask.y, area.x + area.w - mask.x - mask.w, mask.h) &&
                    blit(area.x, mask.y + mask.h, area.w, area.y + area.h - mask.y - mask.h) && GdiFlush();
    ReleaseDC(nullptr, display);
    if (!ok)
        return false;
    out.assign(dib.pixels, dib.pixels + size_t(area.w) * area.h);
    return true;
}
} // namespace lite::uid
