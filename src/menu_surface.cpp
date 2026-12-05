#include "menu_surface.h"
#include "theme_config.h"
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
    return ui::premultiply(p.surface, glass && !p.highContrast ? (p.light ? 196 : 192) : 255);
}

COLORREF accentOf(const Palette& p) {
    if (p.highContrast) return GetSysColor(COLOR_HIGHLIGHT);
    return p.accent != CLR_INVALID ? p.accent : (p.light ? RGB(37, 139, 230) : RGB(63, 169, 245));
}
COLORREF okOf(const Palette& p) {
    if (p.highContrast) return p.ink;
    return p.ok != CLR_INVALID ? p.ok : (p.light ? RGB(30, 158, 99) : RGB(91, 214, 154));
}
COLORREF warnOf(const Palette& p) {
    if (p.highContrast) return p.ink;
    return p.warn != CLR_INVALID ? p.warn : (p.light ? RGB(194, 124, 18) : RGB(242, 180, 90));
}
COLORREF errorOf(const Palette& p) {
    if (p.highContrast) return GetSysColor(COLOR_HIGHLIGHT);
    return p.error != CLR_INVALID ? p.error : (p.light ? RGB(220, 38, 38) : RGB(248, 113, 113));
}
COLORREF idleOf(const Palette& p) {
    if (p.highContrast) return p.muted;
    return p.idle != CLR_INVALID ? p.idle : (p.light ? RGB(138, 152, 172) : RGB(122, 137, 158));
}

COLORREF toneColor(const Palette& p, StatusTone tone) {
    if (p.highContrast) return p.ink;
    switch (tone) {
        case StatusTone::warn: return warnOf(p);
        case StatusTone::accent: return accentOf(p);
        case StatusTone::connected: return okOf(p);
        case StatusTone::muted: return p.muted;
    }
    return p.muted;
}

float dpiScale(HWND window) {
    const UINT dpi = window ? GetDpiForWindow(window) : 96;
    return (dpi ? dpi : 96u) / 96.0f;
}

float easeOutCubic(float t) {
    const float u = 1.0f - std::clamp(t, 0.0f, 1.0f);
    return 1.0f - u * u * u;
}

COLORREF lerpColor(COLORREF a, COLORREF b, float t) {
    const float k = std::clamp(t, 0.0f, 1.0f);
    auto ch = [k](BYTE x, BYTE y) { return static_cast<BYTE>(std::lround(x + (y - x) * k)); };
    return RGB(ch(GetRValue(a), GetRValue(b)), ch(GetGValue(a), GetGValue(b)), ch(GetBValue(a), GetBValue(b)));
}

void drawExclaimGlyph(ui::Canvas& canvas, float cx, float cy, float scale, COLORREF col, unsigned alpha) {
    const float w = std::max(1.1f, 1.25f * scale);
    canvas.line(cx, cy - 2.9f * scale, cx, cy + 0.5f * scale, w, col, alpha);
    canvas.fillCircle(cx, cy + 2.4f * scale, 0.78f * scale, col, alpha);
}

void drawAlarmIcon(ui::Canvas& canvas, float cx, float cy, float scale, COLORREF color, unsigned alpha) {
    const float r = 3.8f * scale;
    const RECT dial{
        static_cast<LONG>(std::lround(cx - r)), static_cast<LONG>(std::lround(cy - r + 0.4f * scale)),
        static_cast<LONG>(std::lround(cx + r)), static_cast<LONG>(std::lround(cy + r + 0.4f * scale))
    };
    canvas.strokeRound(dial, r, std::max(1.0f, 1.15f * scale), color, alpha);
    canvas.line(cx, cy - 2.0f * scale, cx, cy + 0.4f * scale, 1.1f * scale, color, alpha);
    canvas.line(cx, cy + 0.4f * scale, cx + 1.5f * scale, cy + 1.2f * scale, 1.1f * scale, color, alpha);
    canvas.line(cx - 3.6f * scale, cy - 3.4f * scale, cx - 2.1f * scale, cy - 4.7f * scale, 1.15f * scale, color, alpha);
    canvas.line(cx + 3.6f * scale, cy - 3.4f * scale, cx + 2.1f * scale, cy - 4.7f * scale, 1.15f * scale, color, alpha);
}

void drawAvatar(Pixel* dst, int dstW, int dstH, const RECT& area, float radius,
                const std::uint32_t* src, int srcW, int srcH) {
    if (!dst || !src || srcW <= 0 || srcH <= 0) return;
    const int x0 = std::max<int>(0, area.left), y0 = std::max<int>(0, area.top);
    const int x1 = std::min<int>(dstW, area.right), y1 = std::min<int>(dstH, area.bottom);
    const int boxW = area.right - area.left, boxH = area.bottom - area.top;
    if (x0 >= x1 || y0 >= y1 || boxW <= 0 || boxH <= 0) return;

    for (int y = y0; y < y1; ++y) {
        const float dy = std::min(y - area.top + 0.5f, area.bottom - y - 0.5f);
        const int sy = std::clamp<int>((y - area.top) * srcH / boxH, 0, srcH - 1);
        for (int x = x0; x < x1; ++x) {
            const float dx = std::min(x - area.left + 0.5f, area.right - x - 0.5f);
            const float dist = (dx < radius && dy < radius)
                ? (radius - std::hypot(radius - dx, radius - dy))
                : std::min(dx, dy);
            const float cov = std::clamp(dist + 0.5f, 0.0f, 1.0f);
            if (cov <= 0.0f) continue;

            const int sx = std::clamp<int>((x - area.left) * srcW / boxW, 0, srcW - 1);
            const std::uint32_t sp = src[static_cast<std::size_t>(sy) * srcW + sx];
            const unsigned sa = ((sp >> 24) & 0xFFu);
            const unsigned a = static_cast<unsigned>((sa ? sa : 255u) * cov + 0.5f);
            if (!a) continue;
            // Source portraits may be straight RGB with alpha=0xFF or 0x00; keep destination opaque over bottom pixel.
            const COLORREF c = RGB((sp >> 16) & 0xFFu, (sp >> 8) & 0xFFu, sp & 0xFFu);
            dst[static_cast<std::size_t>(y) * dstW + x] = ui::over(dst[static_cast<std::size_t>(y) * dstW + x], c, a);
        }
    }
}

} // namespace

float RotaryState::currentExpand(ULONGLONG now, int transitionMs, bool animationsOk) const {
    const auto& cfg = theme::current();
    if (cfg.headerMode == theme::HeaderMode::step) return 0.0f;
    const float target = expanded ? 1.0f : 0.0f;
    if (!animationsOk || transitionMs <= 0 || !expandAnimStart || now <= expandAnimStart) return target;
    const ULONGLONG elapsed = now - expandAnimStart;
    if (elapsed >= static_cast<ULONGLONG>(transitionMs)) return target;
    const float t = easeOutCubic(static_cast<float>(elapsed) / static_cast<float>(transitionMs));
    return std::clamp(expandStartVal + (target - expandStartVal) * t, 0.0f, 1.0f);
}

int RotaryState::zoneAt(int clientX, int left, int right, float scale) const {
    const float center = (left + right) * 0.5f;
    const float deadHalf = std::min(20.0f * scale, std::max(12.0f * scale, (right - left) * 0.18f));
    const float dx = static_cast<float>(clientX) - center;
    if (dx < -deadHalf) return -1;
    if (dx > deadHalf) return 1;
    return 0;
}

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
    const auto& cfg = theme::current();
    const bool isLight = cfg.hudTheme == theme::ModeOverride::light ||
                         (cfg.hudTheme == theme::ModeOverride::autoMode && light != 0);
    Palette out = isLight
        ? Palette{RGB(245, 248, 253), RGB(26, 38, 53), RGB(205, 214, 228), RGB(220, 228, 240),
                  RGB(88, 104, 124), false, true, transparency != 0,
                  RGB(37, 139, 230), RGB(30, 158, 99), RGB(194, 124, 18), RGB(220, 38, 38), RGB(138, 152, 172)}
        : Palette{RGB(24, 30, 39), RGB(237, 242, 249), RGB(59, 69, 84), RGB(42, 52, 67),
                  RGB(149, 164, 186), false, false, transparency != 0,
                  RGB(63, 169, 245), RGB(91, 214, 154), RGB(242, 180, 90), RGB(248, 113, 113), RGB(122, 137, 158)};

    const auto& ov = isLight ? cfg.light : cfg.dark;
    if (ov.surface != CLR_INVALID) out.surface = ov.surface;
    if (ov.ink != CLR_INVALID) out.ink = ov.ink;
    if (ov.edge != CLR_INVALID) out.edge = ov.edge;
    if (ov.hover != CLR_INVALID) out.hover = ov.hover;
    if (ov.muted != CLR_INVALID) out.muted = ov.muted;
    if (ov.accent != CLR_INVALID) out.accent = ov.accent;
    if (ov.ok != CLR_INVALID) out.ok = ov.ok;
    if (ov.warn != CLR_INVALID) out.warn = ov.warn;
    if (ov.error != CLR_INVALID) out.error = ov.error;
    if (ov.idle != CLR_INVALID) out.idle = ov.idle;
    return out;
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
    const COLORREF ink = highlighted && p.highContrast ? GetSysColor(COLOR_HIGHLIGHTTEXT)
        : (disabled ? p.muted : p.ink);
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
    const bool hasAvatar = look.avatarPixels && look.avatarW > 0 && look.avatarH > 0;

    if (hasAvatar) {
        const int av = std::max(12, static_cast<int>(std::lround(16.0f * scale)));
        const int avLeft = static_cast<int>(std::lround(4.0f * scale));
        const int avTop = (h - av) / 2;
        drawAvatar(tile.pixels, w, h, {avLeft, avTop, avLeft + av, avTop + av}, 3.5f * scale,
                   look.avatarPixels, look.avatarW, look.avatarH);
    } else {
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
                    const COLORREF fill = p.highContrast ? GetSysColor(COLOR_HIGHLIGHT) : accentOf(p);
                    const COLORREF chk = p.highContrast ? GetSysColor(COLOR_HIGHLIGHTTEXT)
                        : (p.light ? RGB(255, 255, 255) : RGB(6, 19, 31));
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
            case RowMark::radioOff: {
                const float r = 5.0f * scale;
                const RECT ring{
                    static_cast<LONG>(std::lround(cx - r)),
                    static_cast<LONG>(std::lround(cy - r)),
                    static_cast<LONG>(std::lround(cx + r)),
                    static_cast<LONG>(std::lround(cy + r))
                };
                canvas.strokeRound(ring, r, 1.25f * scale, p.muted, 210);
                break;
            }
            case RowMark::radioOn: {
                const float r = 5.0f * scale;
                const RECT ring{
                    static_cast<LONG>(std::lround(cx - r)),
                    static_cast<LONG>(std::lround(cy - r)),
                    static_cast<LONG>(std::lround(cx + r)),
                    static_cast<LONG>(std::lround(cy + r))
                };
                const COLORREF fill = p.highContrast ? GetSysColor(COLOR_HIGHLIGHT) : accentOf(p);
                canvas.strokeRound(ring, r, 1.35f * scale, fill, 255);
                canvas.fillCircle(cx, cy, 2.6f * scale, fill, 255);
                break;
            }
            case RowMark::pause: {
                const float barW = 2.0f * scale, barH = 7.0f * scale, gap = 2.0f * scale;
                const float top = cy - barH * 0.5f;
                canvas.line(cx - gap * 0.5f - barW * 0.5f, top, cx - gap * 0.5f - barW * 0.5f, top + barH, barW, markInk);
                canvas.line(cx + gap * 0.5f + barW * 0.5f, top, cx + gap * 0.5f + barW * 0.5f, top + barH, barW, markInk);
                break;
            }
            case RowMark::play: {
                const float wTri = 5.5f * scale, hTri = 3.5f * scale;
                const float lx = cx - wTri * 0.45f, rx = cx + wTri * 0.55f;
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
    }

    const int rightPad = static_cast<int>(std::lround((look.split ? 6.0f : 8.0f) * scale));
    int cursorRight = w - splitW - rightPad;

    // Right-side semantic badge (always right-aligned cleanly before split divider)
    cursorRight -= drawRightBadge(canvas, cursorRight, cy, scale, p, look.rightBadge, 255);

    const int textLeft = look.fullLeft
        ? static_cast<int>(std::lround(8.0f * scale))
        : static_cast<int>(std::lround((hasAvatar ? 24.0f : 21.0f) * scale));

    int trailingReserved = 0;
    bool trailingSqueezed = false;
    if (look.trailing && *look.trailing) {
        HFONT trFont = look.trailingFont ? look.trailingFont : font;
        const int naturalTw = ui::textWidth(trFont, look.trailing, look.literal);
        const int availRow = std::max(0, cursorRight - textLeft);
        // Priority to value display ("吞左标题"), while capping extreme path strings if a title exists.
        const int maxTrW = (look.label && *look.label) ? std::max(static_cast<int>(std::lround(36.0f * scale)), availRow * 70 / 100) : availRow;
        const int tw = std::min(naturalTw + 4, std::min(availRow, maxTrW));
        const int trLeft = std::max(textLeft, cursorRight - tw);
        const int drawnTrW = cursorRight - trLeft;
        trailingSqueezed = (naturalTw + 2 > drawnTrW);
        const COLORREF trInk = highlighted && p.highContrast
            ? GetSysColor(COLOR_HIGHLIGHTTEXT)
            : (p.light && !p.highContrast && !material ? p.ink
               : (look.trailingColor != CLR_INVALID ? look.trailingColor : p.muted));
        canvas.text({trLeft, 0, cursorRight, h}, look.trailing, trFont, trInk,
                    DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_END_ELLIPSIS | DT_NOPREFIX, 255, look.literal);
        trailingReserved = drawnTrW + static_cast<int>(std::lround(6.0f * scale));
        cursorRight -= trailingReserved;
    }

    const int textRight = std::max(textLeft, std::min(cursorRight, w - splitW - rightPad - look.editInset));
    const int availLabelW = std::max(0, textRight - textLeft);
    const int natLabelW = (look.label && *look.label) ? ui::textWidth(font, look.label, look.literal) : 0;
    const bool labelSqueezed = (look.label && *look.label && natLabelW + 2 > availLabelW);
    const bool squeezed = labelSqueezed || trailingSqueezed;
    if (look.outSqueezed) *look.outSqueezed = squeezed;

    if (look.label && *look.label && availLabelW > 0) {
        canvas.text({textLeft, 0, textRight, h}, look.label, font, ink,
                    DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX, 255, look.literal);
    }

    // Zero-offset tiny '!' indicator inside the fixed left gutter when a title is squeezed.
    if (labelSqueezed && look.showSqueezedExclaim && theme::current().showSqueezedBadge && !p.highContrast && !hasAvatar) {
        drawSqueezedExclaim(canvas, cx, cy, scale, p, look.mark != RowMark::none, 255);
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

void drawRotaryHeader(HDC dc, const RECT& bounds, HWND window, const Palette& p, bool material,
                      const wchar_t* const labels[3], const RotaryState& rotary, LampState lamp,
                      bool drawLamp, const bool pageErrors[3], HFONT normalFont, HFONT smallFont,
                      bool focused, ULONGLONG now, bool animationsOk, float opacity) {
    const int w = bounds.right - bounds.left, h = bounds.bottom - bounds.top;
    if (w <= 0 || h <= 0) return;
    const float s = dpiScale(window);
    ui::Dib tile(dc, w, h);
    if (!tile.pixels) return;
    const Pixel surface = background(p, material);
    ui::Canvas c(tile.dc, tile.pixels, w, h);
    c.clear(surface);

    const auto& cfg = theme::current();
    const float cy = h * 0.5f;
    const float exp = rotary.currentExpand(now, cfg.headerTransitionMs, animationsOk);
    if (rotary.hovered || exp > 0.01f) {
        const unsigned bgA = static_cast<unsigned>(std::lround((rotary.hovered ? 26.0f : 18.0f * exp)));
        c.fillRound({0, 0, w, h}, 6.0f * s, p.hover, p.highContrast ? 255 : bgA);
    }
    if (focused) c.strokeRound({0, 0, w, h}, 6.0f * s, std::max(1.0f, s), p.muted, 150);

    int vpLeft = static_cast<int>(std::lround(4.0f * s));
    if (drawLamp) {
        COLORREF lampCol = idleOf(p);
        switch (lamp) {
            case LampState::error: lampCol = errorOf(p); break;
            case LampState::paused: lampCol = warnOf(p); break;
            case LampState::job: lampCol = accentOf(p); break;
            case LampState::active: lampCol = okOf(p); break;
            case LampState::idle: lampCol = idleOf(p); break;
        }
        c.fillCircle(10.5f * s, cy, 3.5f * s, lampCol, 255);
        vpLeft = static_cast<int>(std::lround(20.0f * s));
    }

    const int vpRight = w - static_cast<int>(std::lround(3.0f * s));
    const int vpW = std::max(1, vpRight - vpLeft);
    c.setClip({vpLeft, 0, vpRight, h});

    const int curPage = ((rotary.page % 3) + 3) % 3;
    const COLORREF acc = accentOf(p);
    const COLORREF errCol = errorOf(p);

    if (exp < 0.04f) {
        // Resting minimal header: active category label + 3 tiny micro-dots (•••) on the right
        const wchar_t* cur = labels[curPage];
        const int textW = ui::textWidth(normalFont, cur);
        const int tx = drawLamp ? vpLeft : std::max(vpLeft, (vpLeft + vpRight - textW) / 2);
        c.text({tx, 0, std::max(tx, vpRight - static_cast<int>(std::lround(20.0f * s))), h}, cur, normalFont,
               (p.highContrast && rotary.hovered) ? GetSysColor(COLOR_HIGHLIGHTTEXT) : p.ink,
               DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX, 255);
        for (int i = 0; i < 3; ++i) {
            const float dx = vpRight - static_cast<float>(3 - i) * 5.6f * s + 1.5f * s;
            const COLORREF dcCol = pageErrors[i] ? errCol : (i == curPage ? acc : p.muted);
            const unsigned da = (pageErrors[i] || i == curPage) ? 255u : 115u;
            c.fillCircle(dx, cy, 1.7f * s, dcCol, da);
        }
    } else {
        // Expanded 3-slot cyclic rotary ring ("中间大两边小")
        const float vcx = vpLeft + vpW * 0.5f;
        const int centerW = std::max(ui::textWidth(normalFont, labels[curPage]) + static_cast<int>(std::lround(12.0f * s)),
                                     static_cast<int>(std::lround(36.0f * s)));
        const int pillL = static_cast<int>(std::lround(vcx - centerW * 0.5f));
        const int pillR = static_cast<int>(std::lround(vcx + centerW * 0.5f));
        c.fillRound({pillL, static_cast<LONG>(std::lround(1.5f * s)), pillR, h - static_cast<LONG>(std::lround(1.5f * s))},
                    5.0f * s, acc, static_cast<unsigned>(std::lround((p.light ? 38.0f : 48.0f) * exp)));

        const float wingShift = std::clamp(vpW * 0.34f, 28.0f * s, 38.0f * s) * exp;
        for (int idx = 0; idx < 3; ++idx) {
            int rel = (idx - curPage + 3) % 3;
            if (rel == 2) rel = -1;
            const wchar_t* lbl = labels[idx];
            if (rel == 0) {
                const COLORREF curCol = p.highContrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : lerpColor(p.ink, acc, exp * 0.85f);
                c.text({pillL, 0, pillR, h}, lbl, normalFont, curCol,
                       DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX, 255);
                if (pageErrors[idx]) {
                    c.fillCircle(pillR - 3.5f * s, 4.5f * s, 2.0f * s, errCol, 255);
                }
            } else {
                const float wcx = vcx + rel * wingShift;
                const int ww = ui::textWidth(smallFont, lbl) + static_cast<int>(std::lround(8.0f * s));
                const int wl = static_cast<int>(std::lround(wcx - ww * 0.5f));
                const int wr = static_cast<int>(std::lround(wcx + ww * 0.5f));
                const bool wingHot = rotary.hovered && rotary.hotZone == rel;
                if (wingHot) {
                    c.fillRound({wl, static_cast<LONG>(std::lround(2.5f * s)), wr, h - static_cast<LONG>(std::lround(2.5f * s))},
                                4.5f * s, p.hover,
                                p.highContrast ? 200u : static_cast<unsigned>(std::lround(130.0f * exp)));
                }
                const COLORREF wingCol = wingHot ? (p.highContrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : p.ink) : p.muted;
                const unsigned wingA = static_cast<unsigned>(std::lround((wingHot ? 235.0f : 170.0f) * exp));
                c.text({wl, 0, wr, h}, lbl, smallFont, wingCol,
                       DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX, wingA);
                if (pageErrors[idx]) {
                    const float pipX = std::clamp(static_cast<float>(wr) - 2.0f * s, static_cast<float>(vpLeft) + 2.0f * s, static_cast<float>(vpRight) - 2.0f * s);
                    c.fillCircle(pipX, 4.5f * s, 1.9f * s, errCol, static_cast<unsigned>(std::lround(235.0f * exp)));
                }
            }
        }

        // Soft horizontal edge fade inside the expanded rotary viewport
        if (!p.highContrast) {
            const float fadeW = std::max(8.0f * s, vpW * 0.14f);
            for (int y = 0; y < h; ++y) {
                for (int x = vpLeft; x < vpRight; ++x) {
                    const float dEdge = std::min(static_cast<float>(x - vpLeft), static_cast<float>(vpRight - 1 - x));
                    if (dEdge >= fadeW) continue;
                    const float keep = 0.25f + 0.75f * (dEdge / fadeW);
                    const float fAmt = 1.0f - keep * exp;
                    if (fAmt < 0.999f) {
                        const auto idxPx = static_cast<std::size_t>(y) * w + x;
                        tile.pixels[idxPx] = ui::fade(tile.pixels[idxPx], surface, ui::alphaFromCoverage(1.0f - (1.0f - keep) * exp));
                    }
                }
            }
        }
    }

    c.clearClip();
    if (opacity < 1.0f) {
        const auto amount = ui::alphaFromCoverage(opacity);
        for (int i = 0; i < w * h; ++i) tile.pixels[i] = ui::fade(tile.pixels[i], surface, amount);
    }
    tile.copyTo(dc, bounds.left, bounds.top);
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

int drawRightBadge(ui::Canvas& canvas, int cursorRight, float cy, float scale, const Palette& p,
                   RightBadge badge, unsigned alpha) {
    if (badge == RightBadge::none || !alpha) return 0;
    if (badge == RightBadge::alarm) {
        const float bx = cursorRight - 5.5f * scale;
        drawAlarmIcon(canvas, bx, cy, scale, accentOf(p), alpha);
        return static_cast<int>(std::lround(15.0f * scale));
    }
    const float br = 2.75f * scale;
    const float bx = cursorRight - br;
    COLORREF bc = accentOf(p);
    if (badge == RightBadge::errorDot) bc = errorOf(p);
    else if (badge == RightBadge::runningDot || badge == RightBadge::okDot) bc = okOf(p);
    canvas.fillCircle(bx, cy, br, bc, alpha);
    return static_cast<int>(std::lround(10.0f * scale));
}

void drawSqueezedExclaim(ui::Canvas& canvas, float cx, float cy, float scale, const Palette& p,
                         bool onMark, unsigned alpha) {
    if (!alpha) return;
    const COLORREF warn = warnOf(p);
    auto scaledA = [alpha](unsigned base) -> unsigned { return (base * alpha + 127u) / 255u; };
    if (!onMark) {
        const float r = 5.5f * scale;
        const RECT pill{
            static_cast<LONG>(std::lround(cx - r)), static_cast<LONG>(std::lround(cy - r)),
            static_cast<LONG>(std::lround(cx + r)), static_cast<LONG>(std::lround(cy + r))
        };
        canvas.fillRound(pill, r, warn, scaledA(45));
        canvas.strokeRound(pill, r, std::max(1.0f, 1.0f * scale), warn, scaledA(235));
        drawExclaimGlyph(canvas, cx, cy, scale, warn, alpha);
    } else {
        const float px = cx + 4.3f * scale, py = cy + 4.3f * scale;
        canvas.fillCircle(px, py, 5.2f * scale, p.surface, scaledA(240));
        canvas.fillCircle(px, py, 4.1f * scale, warn, alpha);
        const COLORREF glyphCol = p.light ? RGB(255, 255, 255) : RGB(24, 16, 4);
        drawExclaimGlyph(canvas, px, py, scale * 0.72f, glyphCol, alpha);
    }
}

} // namespace lite::menu
