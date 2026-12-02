#include "menu_surface.h"
#include "ui_canvas.h"

#include <dwmapi.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace lite::menu {
namespace {

using Pixel = ui::Pixel;

template<typename Proc> Proc entry(HMODULE lib, const char* name) {
    auto address = lib ? GetProcAddress(lib, name) : nullptr;
    Proc proc{};
    static_assert(sizeof(proc) == sizeof(address));
    std::memcpy(&proc, &address, sizeof(proc));
    return proc;
}

Pixel background(const Palette& p, bool glass) {
    return ui::premultiply(p.surface, glass && !p.highContrast ? (p.light ? 190 : 185) : 255);
}

COLORREF toneColor(const Palette& p, StatusTone tone) {
    if (p.highContrast) return p.ink;
    switch (tone) {
        case StatusTone::warn: return p.light ? RGB(194, 124, 18) : RGB(242, 180, 90);
        case StatusTone::accent: return RGB(63, 169, 245);
        case StatusTone::connected: return p.light ? RGB(48,145,94) : RGB(98,198,139);
        case StatusTone::muted: return p.muted;
    }
    return p.muted;
}

float dpiScale(HWND window) {
    const UINT dpi = window ? GetDpiForWindow(window) : 96;
    return (dpi ? dpi : 96u) / 96.0f;
}

} // namespace

FrameBuffer::FrameBuffer() = default;
FrameBuffer::~FrameBuffer() = default;
FrameBuffer::FrameBuffer(FrameBuffer&&) noexcept = default;
FrameBuffer& FrameBuffer::operator=(FrameBuffer&&) noexcept = default;

HDC FrameBuffer::begin(HDC target, int width, int height) {
    if (width <= 0 || height <= 0) return nullptr;
    if (!tile_ || tile_->width < width || tile_->height < height) {
        std::unique_ptr<ui::Dib> next(new(std::nothrow) ui::Dib(target, width, height));
        if (!next || !next->pixels) return nullptr;
        tile_ = std::move(next);
    }
    return tile_->dc;
}

HDC FrameBuffer::dc() const { return tile_ ? tile_->dc : nullptr; }
std::uint32_t* FrameBuffer::pixels() const { return tile_ ? tile_->pixels : nullptr; }
int FrameBuffer::width() const { return tile_ ? tile_->width : 0; }
int FrameBuffer::height() const { return tile_ ? tile_->height : 0; }

void FrameBuffer::present(HDC target, int width, int height) const {
    if (tile_ && width > 0 && height > 0)
        BitBlt(target, 0, 0, std::min(width, tile_->width), std::min(height, tile_->height),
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
        if (read(HKEY_CURRENT_USER, key, L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS) light = value;
        size = sizeof(value);
        if (read(HKEY_CURRENT_USER, key, L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS) transparency = value;
    }
    if (lib) FreeLibrary(lib);
    if (light) return {RGB(245, 248, 253), RGB(26, 38, 53), RGB(209, 217, 228), RGB(220, 228, 240),
                       RGB(87, 103, 123), false, true, transparency != 0};
    return {RGB(24, 30, 39), RGB(237, 242, 249), RGB(64, 73, 86), RGB(45, 56, 71),
            RGB(163, 177, 198), false, false, transparency != 0};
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
        MARGINS margins{-1, -1, -1, -1};
        if (p.transparency && !p.highContrast && SUCCEEDED(attr(window, systemBackdrop, &transient, sizeof(transient))) &&
            SUCCEEDED(extend(window, &margins))) {
            glass = true;
        } else {
            margins = {};
            extend(window, &margins);
            attr(window, systemBackdrop, &none, sizeof(none));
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
    if (auto flush = entry<decltype(&DwmFlush)>(lib, "DwmFlush")) flush();
    FreeLibrary(lib);
}

void paintSurface(HWND window, HDC dc, const Palette& p, bool material, bool printing, float) {
    RECT r{};
    GetClientRect(window, &r);
    ui::Dib tile(dc, r.right, r.bottom);
    if (!tile.pixels) {
        SetDCBrushColor(dc, p.surface);
        FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        return;
    }
    const bool glass = material && !printing;
    const Pixel fill = background(p, glass);
    std::fill_n(tile.pixels, tile.width * tile.height, fill);
    if (!glass && tile.width >= 2 && tile.height >= 2) {
        const Pixel rim = ui::premultiply(p.edge, 255);
        HDC t = tile.dc;
        HGDIOBJ brush = SelectObject(t, GetStockObject(NULL_BRUSH));
        HGDIOBJ pen = SelectObject(t, GetStockObject(DC_PEN));
        SetDCPenColor(t, p.edge);
        int radius = MulDiv(16, GetDpiForWindow(window), 96);
        RoundRect(t, 0, 0, tile.width, tile.height, radius, radius);
        SelectObject(t, pen);
        SelectObject(t, brush);
        GdiFlush();
        for (int i = 0; i < tile.width * tile.height; ++i)
            if (!(tile.pixels[i] >> 24)) tile.pixels[i] = rim;
    }
    tile.copyTo(dc, 0, 0);
}

void paintRule(HDC dc, const RECT& bounds, const Palette& p, bool material, float opacity) {
    ui::Dib tile(dc, bounds.right - bounds.left, bounds.bottom - bounds.top);
    if (!tile.pixels) return;
    const Pixel base = background(p, material);
    Pixel line = ui::over(base, p.edge, material ? 190 : 255);
    if (opacity < 1) line = ui::fade(line, base, ui::alphaFromCoverage(opacity));
    std::fill_n(tile.pixels, tile.width * tile.height, line);
    tile.copyTo(dc, bounds.left, bounds.top);
}

void drawMenuRow(const DRAWITEMSTRUCT& d, const Palette& p, bool material,
                 const RowLook& look, HFONT font, float opacity) {
    const int w = d.rcItem.right - d.rcItem.left;
    const int h = d.rcItem.bottom - d.rcItem.top;
    if (w <= 0 || h <= 0) return;
    const float scale = dpiScale(d.hwndItem);
    ui::Dib tile(d.hDC, w, h);
    if (!tile.pixels) return;

    const Pixel surface = background(p, material);
    ui::Canvas canvas(tile.dc, tile.pixels, w, h);
    canvas.clear(surface);

    const bool highlighted = look.selected || (d.itemState & ODS_SELECTED);
    const bool disabled = look.disabled || (d.itemState & ODS_DISABLED);
    const COLORREF ink = disabled ? p.muted :
        highlighted && p.highContrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : p.ink;
    const COLORREF markInk = look.markColor != CLR_INVALID ? look.markColor : ink;
    const float radius = std::min(h * 0.5f, 7.0f * scale);
    const unsigned maxHoverAlpha = (material && !p.highContrast) ? 165u : 255u;
    const unsigned hoverAlpha = static_cast<unsigned>(maxHoverAlpha * std::clamp(look.selectedAlpha, 0.0f, 1.0f) + 0.5f);

    if (highlighted && hoverAlpha) {
        canvas.fillRound({0, 0, w, h}, radius, p.hover, hoverAlpha);
    }

    const int splitW = look.split ? static_cast<int>(std::lround(22.0f * scale)) : 0;
    const int splitX = w - splitW;
    if (look.split && look.splitHot) {
        canvas.setClip({splitX, 0, w, h});
        canvas.fillRound({0, 0, w, h}, radius, p.hover, highlighted ? hoverAlpha : maxHoverAlpha);
        canvas.clearClip();
    }

    if (look.keyboardFocus) {
        canvas.strokeRound({0, 0, w, h}, radius, std::max(1.0f, 1.0f * scale), p.muted, 128);
    }

    const float cy = h * 0.5f;
    const float cx = 10.5f * scale;
    switch (look.mark) {
        case RowMark::none:
            break;
        case RowMark::back:
            canvas.line(cx + 1.8f*scale, cy - 3.5f*scale, cx - 1.6f*scale, cy, 1.4f*scale, markInk);
            canvas.line(cx - 1.6f*scale, cy, cx + 1.8f*scale, cy + 3.5f*scale, 1.4f*scale, markInk);
            break;
        case RowMark::check:
            canvas.line(6.0f * scale, cy, 9.2f * scale, cy + 3.1f * scale, 1.6f * scale, markInk);
            canvas.line(9.2f * scale, cy + 3.1f * scale, 15.0f * scale, cy - 3.6f * scale, 1.6f * scale, markInk);
            break;
        case RowMark::boxOff:
        case RowMark::boxOn: {
            const float half = 6.0f * scale * (look.mark == RowMark::boxOn ? look.markScale : 1.0f);
            const RECT box{
                static_cast<LONG>(std::lround(cx - half)),
                static_cast<LONG>(std::lround(cy - half)),
                static_cast<LONG>(std::lround(cx + half)),
                static_cast<LONG>(std::lround(cy + half))
            };
            const float boxR = 3.0f * scale * (look.mark == RowMark::boxOn ? look.markScale : 1.0f);
            if (look.mark == RowMark::boxOff || look.markFill < 1.0f) {
                canvas.strokeRound(box, boxR, 1.3f * scale, p.muted, 255);
            }
            if (look.mark == RowMark::boxOn) {
                const COLORREF fill = p.highContrast ? GetSysColor(COLOR_HIGHLIGHT) : RGB(63, 169, 245);
                const COLORREF chk = p.highContrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : RGB(6, 19, 31);
                const unsigned fillAlpha = ui::alphaFromCoverage(look.markFill);
                if (fillAlpha) {
                    canvas.fillRound(box, boxR, fill, fillAlpha);
                    const float s = look.markScale;
                    canvas.line(cx - 3.2f * scale * s, cy + 0.1f * scale * s,
                                cx - 0.8f * scale * s, cy + 2.5f * scale * s, 1.5f * scale, chk, fillAlpha);
                    canvas.line(cx - 0.8f * scale * s, cy + 2.5f * scale * s,
                                cx + 3.4f * scale * s, cy - 2.4f * scale * s, 1.5f * scale, chk, fillAlpha);
                }
            }
            break;
        }
        case RowMark::pause: {
            const float barW = 2.0f * scale;
            const float barH = 7.0f * scale;
            const float gap = 2.0f * scale;
            const float top = cy - barH * 0.5f;
            canvas.line(cx - gap * 0.5f - barW * 0.5f, top, cx - gap * 0.5f - barW * 0.5f, top + barH, barW, markInk);
            canvas.line(cx + gap * 0.5f + barW * 0.5f, top, cx + gap * 0.5f + barW * 0.5f, top + barH, barW, markInk);
            break;
        }
        case RowMark::play: {
            const float wTri = 5.5f * scale;
            const float hTri = 3.5f * scale;
            const float lx = cx - wTri * 0.45f;
            const float rx = cx + wTri * 0.55f;
            canvas.line(lx, cy - hTri, rx, cy, 1.4f * scale, markInk);
            canvas.line(rx, cy, lx, cy + hTri, 1.4f * scale, markInk);
            canvas.line(lx, cy + hTri, lx, cy - hTri, 1.4f * scale, markInk);
            break;
        }
        case RowMark::overlay: {
            const RECT outer{
                static_cast<LONG>(std::lround(cx - 5.0f * scale)),
                static_cast<LONG>(std::lround(cy - 5.0f * scale)),
                static_cast<LONG>(std::lround(cx + 5.0f * scale)),
                static_cast<LONG>(std::lround(cy + 5.0f * scale))
            };
            canvas.strokeRound(outer, 2.0f * scale, 1.3f * scale, markInk, 255);
            const RECT inner{
                static_cast<LONG>(std::lround(cx - 2.0f * scale)),
                static_cast<LONG>(std::lround(cy - 2.0f * scale)),
                static_cast<LONG>(std::lround(cx + 2.0f * scale)),
                static_cast<LONG>(std::lround(cy + 2.0f * scale))
            };
            canvas.fillRect(inner, markInk, 255);
            break;
        }
    }

    int trailingW = 0;
    if (look.trailing && *look.trailing) {
        HFONT trFont = look.trailingFont ? look.trailingFont : font;
        const int tw = ui::textWidth(trFont, look.trailing);
        const int rightPad = static_cast<int>(std::lround(8.0f * scale));
        const int trRight = w - splitW - rightPad;
        const int trLeft = std::max(static_cast<int>(std::lround(21.0f * scale)), trRight - tw - 2);
        const COLORREF trInk = highlighted && p.highContrast
            ? GetSysColor(COLOR_HIGHLIGHTTEXT)
            : (p.light && !p.highContrast && !material ? p.ink
               : (look.trailingColor != CLR_INVALID ? look.trailingColor : p.muted));
        canvas.text({trLeft, 0, trRight, h}, look.trailing, trFont, trInk,
                    DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
        trailingW = (w - splitW - trLeft) + static_cast<int>(std::lround(4.0f * scale));
    }

    const int textLeft = look.flushLabel || (disabled && look.mark == RowMark::none)
        ? static_cast<int>(std::lround(8.0f * scale))
        : static_cast<int>(std::lround(21.0f * scale));
    const int textRight = std::max(textLeft, w - (look.split || trailingW ? 0 : static_cast<int>(std::lround(8.0f * scale))) - trailingW - splitW);
    if (look.label && *look.label) {
        if (look.centerLabel) canvas.text({0, 0, w, h}, look.label, font, ink,
            DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        else if (look.detail || look.labelLines > 1) {
            const int detailH = look.detail ? static_cast<int>(std::lround(14*scale)) : 0;
            const int labelH = static_cast<int>(std::lround(16*scale*look.labelLines));
            const int top = std::max(0, (h - labelH - detailH) / 2);
            canvas.text({textLeft,top,textRight,top + labelH},look.label,font,ink,
                        DT_WORDBREAK | DT_NOPREFIX);
            if (look.detail) canvas.text({textLeft,top + labelH,textRight,top + labelH + detailH},
                look.detail,look.trailingFont ? look.trailingFont : font,
                highlighted && p.highContrast ? ink : p.muted,DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        } else canvas.text({textLeft, 0, textRight, h}, look.label, font, ink,
            DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    }

    if (look.split) {
        const float divX = static_cast<float>(splitX) + 0.5f;
        canvas.line(divX, 5.0f * scale, divX, h - 5.0f * scale, std::max(1.0f, 1.0f * scale), p.edge,
                    material && !p.highContrast ? 190 : 255);
        const float chevCx = splitX + splitW * 0.5f;
        const COLORREF chevInk = look.splitHot && p.highContrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : ink;
        canvas.line(chevCx - 1.8f * scale, cy - 3.4f * scale, chevCx + 1.7f * scale, cy, 1.25f * scale, chevInk);
        canvas.line(chevCx + 1.7f * scale, cy, chevCx - 1.8f * scale, cy + 3.4f * scale, 1.25f * scale, chevInk);
    }

    if (opacity < 1.0f) {
        const auto amount = ui::alphaFromCoverage(opacity);
        for (int i = 0; i < w * h; ++i) tile.pixels[i] = ui::fade(tile.pixels[i], surface, amount);
    }
    tile.copyTo(d.hDC, d.rcItem.left, d.rcItem.top);
}

void drawCategoryIcon(HDC dc,const RECT& bounds,HWND window,const Palette& p,bool material,
                      int page,bool hot,bool focused,float opacity) {
    const int w=bounds.right-bounds.left, h=bounds.bottom-bounds.top;
    if(w<=0 || h<=0) return;
    ui::Dib tile(dc,w,h);
    if(!tile.pixels) return;
    const Pixel surface=background(p,material);
    ui::Canvas c(tile.dc,tile.pixels,w,h);
    c.clear(surface);
    const float s=dpiScale(window), cx=w*.5f, cy=h*.5f;
    const COLORREF ink=hot && p.highContrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : (hot ? p.ink : p.muted);
    if(hot) c.fillRound({0,0,w,h},4*s,p.hover);
    if(focused) c.strokeRound({0,0,w,h},4*s,s,p.muted,150);
    auto line=[&](float x,float y,float xx,float yy) { c.line(cx+x*s,cy+y*s,cx+xx*s,cy+yy*s,1.15f*s,ink); };
    if(page==0) {
        for(float y : {-3.5f,0.f,3.5f}) { c.fillCircle(cx-4.3f*s,cy+y*s,.85f*s,ink); line(-1.6f,y,4.8f,y); }
    } else if(page==1) {
        RECT box{static_cast<LONG>(std::lround(cx-5*s)),static_cast<LONG>(std::lround(cy-4*s)),
                 static_cast<LONG>(std::lround(cx+5*s)),static_cast<LONG>(std::lround(cy+5*s))};
        c.strokeRound(box,1.5f*s,s,ink); line(-4,-1.3f,4,-1.3f);
        line(-2.5f,-5,-2.5f,-3); line(2.5f,-5,2.5f,-3); c.fillCircle(cx,cy+2*s,.85f*s,ink);
    } else {
        line(-5,-3,5,-3); line(-5,3,5,3);
        c.fillCircle(cx-1.7f*s,cy-3*s,1.7f*s,ink); c.fillCircle(cx+2*s,cy+3*s,1.7f*s,ink);
    }
    if(opacity<1.f) {
        const auto amount=ui::alphaFromCoverage(opacity);
        for(int i=0;i<w*h;++i) tile.pixels[i]=ui::fade(tile.pixels[i],surface,amount);
    }
    tile.copyTo(dc,bounds.left,bounds.top);
}

void drawStatusRow(HDC dc, const RECT& bounds, HWND window, const Palette& p, bool material,
                   const wchar_t* text, StatusTone tone, HFONT font, float opacity) {
    const int w = bounds.right - bounds.left;
    const int h = bounds.bottom - bounds.top;
    if (w <= 0 || h <= 0) return;
    const float scale = dpiScale(window);
    ui::Dib tile(dc, w, h);
    if (!tile.pixels) return;

    const Pixel surface = background(p, material);
    ui::Canvas canvas(tile.dc, tile.pixels, w, h);
    canvas.clear(surface);

    const COLORREF color = toneColor(p, tone);
    canvas.fillCircle(12.0f * scale, h * 0.5f, 3.5f * scale, color, 255);
    if (text && *text) {
        canvas.text({static_cast<LONG>(std::lround(22.0f * scale)), 0,
                     std::max<LONG>(static_cast<LONG>(std::lround(22.0f * scale)), w - static_cast<LONG>(std::lround(6.0f * scale))), h},
                    text, font, p.ink, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    if (opacity < 1.0f) {
        const auto amount = ui::alphaFromCoverage(opacity);
        for (int i = 0; i < w * h; ++i) tile.pixels[i] = ui::fade(tile.pixels[i], surface, amount);
    }
    tile.copyTo(dc, bounds.left, bounds.top);
}

} // namespace lite::menu
