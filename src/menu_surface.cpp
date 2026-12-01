#include "menu_surface.h"

#include <dwmapi.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace lite::menu {
namespace {

using Pixel = std::uint32_t; // Premultiplied BGRA in a top-down 32-bit DIB.

template<typename Proc> Proc entry(HMODULE lib, const char* name) {
    auto address = lib ? GetProcAddress(lib, name) : nullptr;
    Proc proc{};
    static_assert(sizeof(proc) == sizeof(address));
    std::memcpy(&proc, &address, sizeof(proc));
    return proc;
}

Pixel premultiply(COLORREF color, unsigned a) {
    auto channel = [a](unsigned v) { return (v * a + 127) / 255; };
    return (a << 24) | (channel(GetRValue(color)) << 16) |
           (channel(GetGValue(color)) << 8) | channel(GetBValue(color));
}

Pixel over(Pixel bottom, COLORREF ink, unsigned opacity) {
    if (!opacity) return bottom;
    const unsigned inv = 255 - opacity;
    auto blend = [inv](unsigned v) { return (v * inv + 127) / 255; };
    return premultiply(ink, opacity) +
        ((blend(bottom >> 24) << 24) | (blend((bottom >> 16) & 255) << 16) |
         (blend((bottom >> 8) & 255) << 8) | blend(bottom & 255));
}

class Dib {
public:
    Dib(HDC dst, int w, int h) : width(w), height(h) {
        if (w <= 0 || h <= 0) return;
        dc = CreateCompatibleDC(dst);
        if (!dc) return;
        BITMAPINFO format{};
        format.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        format.bmiHeader.biWidth = w;
        format.bmiHeader.biHeight = -h;
        format.bmiHeader.biPlanes = 1;
        format.bmiHeader.biBitCount = 32;
        format.bmiHeader.biCompression = BI_RGB;
        void* data = nullptr;
        bitmap = CreateDIBSection(dc, &format, DIB_RGB_COLORS, &data, nullptr, 0);
        if (bitmap) {
            old = SelectObject(dc, bitmap);
            if (old && old != HGDI_ERROR) pixels = static_cast<Pixel*>(data);
        }
    }
    ~Dib() {
        if (old && old != HGDI_ERROR) SelectObject(dc, old);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
    }
    Dib(const Dib&) = delete;
    Dib& operator=(const Dib&) = delete;

    void copyTo(HDC dst, int x, int y) const {
        BitBlt(dst, x, y, width, height, dc, 0, 0, SRCCOPY);
    }
    HDC dc{};
    Pixel* pixels{};
    const int width, height;
private:
    HBITMAP bitmap{};
    HGDIOBJ old{};
};

unsigned alpha(float coverage) {
    return static_cast<unsigned>(std::clamp(coverage, 0.0f, 1.0f) * 255.0f + 0.5f);
}

// Coverage at pixel centres for the reference menu's rounded hover surface.
unsigned roundedCoverage(float x, float y, float w, float h, float r) {
    const float dx = std::max({r - x, x - (w - r), 0.0f});
    const float dy = std::max({r - y, y - (h - r), 0.0f});
    if (dx == 0 && dy == 0) return 255;
    return alpha(r + 0.5f - std::sqrt(dx * dx + dy * dy));
}

void stroke(Dib& tile, float x1, float y1, float x2, float y2, float weight, COLORREF color) {
    const float radius = weight * 0.5f, dx = x2 - x1, dy = y2 - y1;
    const float length2 = dx * dx + dy * dy;
    if (length2 == 0) return;
    const int left = std::max(0, static_cast<int>(std::floor(std::min(x1,x2) - radius - 1)));
    const int top = std::max(0, static_cast<int>(std::floor(std::min(y1,y2) - radius - 1)));
    const int right = std::min(tile.width, static_cast<int>(std::ceil(std::max(x1,x2) + radius + 1)));
    const int bottom = std::min(tile.height, static_cast<int>(std::ceil(std::max(y1,y2) + radius + 1)));
    for (int y = top; y < bottom; ++y) {
        for (int x = left; x < right; ++x) {
            float vx = x + 0.5f - x1, vy = y + 0.5f - y1;
            const float t = std::clamp((vx * dx + vy * dy) / length2, 0.0f, 1.0f);
            vx -= t * dx;
            vy -= t * dy;
            auto& pixel = tile.pixels[y * tile.width + x];
            pixel = over(pixel, color, alpha(radius + 0.5f - std::sqrt(vx * vx + vy * vy)));
        }
    }
}

Pixel background(const Palette& p, bool glass) {
    return premultiply(p.surface, glass && !p.highContrast ? (p.light ? 190 : 185) : 255);
}

// Cross-fade foreground elements against the same tint on every frame.
// The system backdrop is a separate layer and does not follow our opacity.
Pixel fade(Pixel pixel, Pixel base, unsigned amount) {
    Pixel result = 0;
    for (int shift = 0; shift <= 24; shift += 8) {
        const auto a = (pixel >> shift) & 255;
        const auto b = (base >> shift) & 255;
        result |= ((amount * a + (255 - amount) * b + 127) / 255) << shift;
    }
    return result;
}

} // namespace

struct FrameBuffer::Storage : Dib { using Dib::Dib; };

FrameBuffer::FrameBuffer() = default;
FrameBuffer::~FrameBuffer() = default;
FrameBuffer::FrameBuffer(FrameBuffer&&) noexcept = default;
FrameBuffer& FrameBuffer::operator=(FrameBuffer&&) noexcept = default;

HDC FrameBuffer::begin(HDC target, int width, int height) {
    if (width <= 0 || height <= 0) return nullptr;
    if (!tile_ || tile_->width < width || tile_->height < height) {
        std::unique_ptr<Storage> next(new(std::nothrow) Storage(target, width, height));
        if (!next || !next->pixels) return nullptr;
        tile_ = std::move(next);
    }
    return tile_->dc;
}

void FrameBuffer::present(HDC target, int width, int height) const {
    if (tile_ && width > 0 && height > 0)
        BitBlt(target, 0, 0, std::min(width,tile_->width), std::min(height,tile_->height),
               tile_->dc, 0, 0, SRCCOPY);
}

void FrameBuffer::reset() { tile_.reset(); }

Palette palette() {
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof(hc);
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON)) {
        return {GetSysColor(COLOR_WINDOW), GetSysColor(COLOR_WINDOWTEXT), GetSysColor(COLOR_WINDOWTEXT),
                GetSysColor(COLOR_HIGHLIGHT), GetSysColor(COLOR_GRAYTEXT), true, false, false};
    }
    DWORD light{}, transparency = 1;
    HMODULE lib = LoadLibraryExW(L"advapi32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (auto read = entry<decltype(&RegGetValueW)>(lib, "RegGetValueW")) {
        constexpr auto key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
        DWORD value{}, size = sizeof(value);
        if (read(HKEY_CURRENT_USER,key,L"AppsUseLightTheme",RRF_RT_REG_DWORD,nullptr,&value,&size) == ERROR_SUCCESS) light = value;
        size = sizeof(value);
        if (read(HKEY_CURRENT_USER,key,L"EnableTransparency",RRF_RT_REG_DWORD,nullptr,&value,&size) == ERROR_SUCCESS) transparency = value;
    }
    if (lib) FreeLibrary(lib);
    if (light) return {RGB(245,248,253), RGB(26,38,53), RGB(209,217,228), RGB(220,228,240),
                       RGB(87,103,123), false, true, transparency != 0};
    return {RGB(24,30,39), RGB(237,242,249), RGB(64,73,86), RGB(45,56,71),
            RGB(163,177,198), false, false, transparency != 0};
}

bool applyMaterial(HWND window, const Palette& p) {
    HMODULE lib = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!lib) return false;
    auto attr = entry<decltype(&DwmSetWindowAttribute)>(lib, "DwmSetWindowAttribute");
    auto extend = entry<decltype(&DwmExtendFrameIntoClientArea)>(lib, "DwmExtendFrameIntoClientArea");
    auto composition = entry<decltype(&DwmIsCompositionEnabled)>(lib, "DwmIsCompositionEnabled");
    BOOL enabled = FALSE;
    bool glass = false;
    if (attr && extend && composition && SUCCEEDED(composition(&enabled)) && enabled) {
        constexpr DWORD immersiveDark = 20, corner = 33, border = 34, systemBackdrop = 38;
        const int dark = !p.light, roundCorner = 2, transient = 3, none = 1;
        attr(window, immersiveDark, &dark, sizeof(dark));
        attr(window, corner, &roundCorner, sizeof(roundCorner));
        attr(window, border, &p.edge, sizeof(p.edge));
        MARGINS margins{-1,-1,-1,-1};
        if (p.transparency && !p.highContrast && SUCCEEDED(attr(window,systemBackdrop,&transient,sizeof(transient))) &&
            SUCCEEDED(extend(window,&margins))) {
            glass = true;
        } else {
            margins = {};
            extend(window,&margins);
            attr(window,systemBackdrop,&none,sizeof(none));
        }
    }
    FreeLibrary(lib);
    return glass;
}

bool cloak(HWND window, bool hidden) {
    HMODULE lib = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!lib) return false;
    auto set = entry<decltype(&DwmSetWindowAttribute)>(lib, "DwmSetWindowAttribute");
    const BOOL value = hidden;
    constexpr DWORD cloakAttribute = 13; // DWMWA_CLOAK
    const bool applied = set && SUCCEEDED(set(window, cloakAttribute, &value, sizeof(value)));
    FreeLibrary(lib);
    return applied;
}

void flushComposition() {
    GdiFlush();
    HMODULE lib = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!lib) return;
    if (auto flush = entry<decltype(&DwmFlush)>(lib,"DwmFlush")) flush();
    FreeLibrary(lib);
}

void paintSurface(HWND window, HDC dc, const Palette& p, bool material, bool printing, float) {
    RECT r{};
    GetClientRect(window,&r);
    Dib tile(dc,r.right,r.bottom);
    if (!tile.pixels) {
        SetDCBrushColor(dc,p.surface);
        FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        return;
    }
    const bool glass = material && !printing;
    const Pixel fill = background(p,glass);
    std::fill_n(tile.pixels, tile.width * tile.height, fill);
    // On the extended DWM frame SRCCOPY carries the premultiplied alpha
    // through to the compositor. Printing gets an opaque, readable snapshot.
    if (!glass && tile.width >= 2 && tile.height >= 2) {
        const Pixel rim = premultiply(p.edge,255);
        HDC t = tile.dc;
        HGDIOBJ brush = SelectObject(t,GetStockObject(NULL_BRUSH));
        HGDIOBJ pen = SelectObject(t,GetStockObject(DC_PEN));
        SetDCPenColor(t,p.edge);
        int radius = MulDiv(16,GetDpiForWindow(window),96);
        RoundRect(t,0,0,tile.width,tile.height,radius,radius);
        SelectObject(t,pen);
        SelectObject(t,brush);
        GdiFlush();
        for (int i = 0; i < tile.width * tile.height; ++i)
            if (!(tile.pixels[i] >> 24)) tile.pixels[i] = rim;
    }
    tile.copyTo(dc,0,0);
}

void paintRule(HDC dc, const RECT& bounds, const Palette& p, bool material, float opacity) {
    Dib tile(dc,bounds.right-bounds.left,bounds.bottom-bounds.top);
    if (!tile.pixels) return;
    const Pixel base = background(p,material);
    Pixel line = over(base,p.edge,material ? 190 : 255);
    if (opacity < 1) line = fade(line,base,alpha(opacity));
    std::fill_n(tile.pixels,tile.width*tile.height,line);
    tile.copyTo(dc,bounds.left,bounds.top);
}

void drawMenuRow(const DRAWITEMSTRUCT& d, const Palette& p, bool material, const wchar_t* label,
                 bool checked, bool hasChildren, bool selected, bool drawKeyboardFocus, HFONT font, float opacity) {
    const int w = d.rcItem.right-d.rcItem.left, h = d.rcItem.bottom-d.rcItem.top;
    const float scale = GetDpiForWindow(d.hwndItem) / 96.0f;
    Dib tile(d.hDC,w,h);
    if (!tile.pixels) return;
    std::fill_n(tile.pixels,w*h,0);
    // GDI text ordinarily writes zero alpha. Rasterize a white coverage mask
    // first, then composite the glyphs over the same tint used by the parent.
    HGDIOBJ old = SelectObject(tile.dc,font ? static_cast<HGDIOBJ>(font) : GetStockObject(DEFAULT_GUI_FONT));
    SetTextColor(tile.dc,RGB(255,255,255));
    SetBkMode(tile.dc,TRANSPARENT);
    RECT textBox{static_cast<LONG>(21*scale+0.5f),0,w-static_cast<LONG>(19*scale+0.5f),h};
    DrawTextW(tile.dc,label,-1,&textBox,DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX);
    SelectObject(tile.dc,old);
    GdiFlush();
    const Pixel surface = background(p,material);
    const bool highlighted = selected || (d.itemState & ODS_SELECTED);
    const COLORREF ink = d.itemState & ODS_DISABLED ? p.muted :
        highlighted && p.highContrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : p.ink;
    const float radius = std::min(h*0.5f,7.0f*scale);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            Pixel& pixel = tile.pixels[y*w+x];
            const unsigned glyph = (77*((pixel>>16)&255) + 150*((pixel>>8)&255) + 29*(pixel&255) + 128) >> 8;
            Pixel base = surface;
            if (highlighted || drawKeyboardFocus) {
                const unsigned cov = roundedCoverage(x+.5f,y+.5f,float(w),float(h),radius);
                if (highlighted) base = over(base,p.hover,(cov*(material && !p.highContrast ? 165u : 255u)+127)/255);
                if (drawKeyboardFocus && (x==0 || x==w-1 || y==0 || y==h-1))
                    base = over(base,p.muted,cov/2);
            }
            pixel = over(base,ink,glyph);
        }
    }
    const float cy = h*0.5f;
    if (checked) {
        stroke(tile,6*scale,cy,9.2f*scale,cy+3.1f*scale,1.6f*scale,ink);
        stroke(tile,9.2f*scale,cy+3.1f*scale,15.0f*scale,cy-3.6f*scale,1.6f*scale,ink);
    }
    if (hasChildren) {
        stroke(tile,w-13*scale,cy-3.4f*scale,w-9.5f*scale,cy,1.25f*scale,ink);
        stroke(tile,w-9.5f*scale,cy,w-13*scale,cy+3.4f*scale,1.25f*scale,ink);
    }
    if (opacity < 1) {
        const auto amount = alpha(opacity);
        for (int i = 0; i < w * h; ++i) tile.pixels[i] = fade(tile.pixels[i],surface,amount);
    }
    tile.copyTo(d.hDC,d.rcItem.left,d.rcItem.top);
}
} // namespace lite::menu
