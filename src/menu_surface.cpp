#include "menu_surface.h"
#include "theme_config.h"
#include "ui_canvas.h"

#include <dwmapi.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>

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

void SpringPill::setTarget(float nx, float ny, float nw, float nh, float nr, float na) {
    tx = nx;
    ty = ny;
    tw = std::max(1.0f, nw);
    th = std::max(1.0f, nh);
    tr = std::max(1.0f, nr);
    targetAlpha = std::clamp(na, 0.0f, 1.0f);
    if (!initialized && targetAlpha > 0.01f) {
        x = tx;
        y = ty;
        w = tw;
        h = th;
        r = tr;
        vx = vy = vw = vh = vr = 0.0f;
        initialized = true;
    }
}

bool SpringPill::step(float dtSeconds) {
    const float dt = std::clamp(dtSeconds, 0.001f, 0.033f);
    if (!initialized) {
        if (targetAlpha <= 0.001f) {
            alpha = 0.0f;
            return false;
        }
        x = tx; y = ty; w = tw; h = th; r = tr;
        vx = vy = vw = vh = vr = 0.0f;
        initialized = true;
    }
    constexpr float k = 540.0f;
    constexpr float d = 35.0f;
    vx += (-k * (x - tx) - d * vx) * dt;
    vy += (-k * (y - ty) - d * vy) * dt;
    vw += (-k * (w - tw) - d * vw) * dt;
    vh += (-k * (h - th) - d * vh) * dt;
    vr += (-k * (r - tr) - d * vr) * dt;
    x += vx * dt;
    y += vy * dt;
    w = std::max(1.0f, w + vw * dt);
    h = std::max(1.0f, h + vh * dt);
    r = std::max(1.0f, r + vr * dt);
    alpha += (targetAlpha - alpha) * std::min(1.0f, dt * 18.0f);
    if (alpha < 0.008f && targetAlpha <= 0.001f) {
        alpha = 0.0f;
        initialized = false;
        return false;
    }
    const bool moving = std::abs(x - tx) > 0.15f || std::abs(y - ty) > 0.15f ||
                        std::abs(w - tw) > 0.15f || std::abs(h - th) > 0.15f ||
                        std::abs(vx) > 0.6f || std::abs(vy) > 0.6f ||
                        std::abs(vw) > 0.6f || std::abs(vh) > 0.6f ||
                        std::abs(alpha - targetAlpha) > 0.008f;
    if (!moving) {
        x = tx; y = ty; w = tw; h = th; r = tr;
        vx = vy = vw = vh = vr = 0.0f;
        alpha = targetAlpha;
    }
    return moving;
}

void SpringPill::reset() {
    *this = {};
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
    struct SysThemeCache {
        ULONGLONG tick{};
        bool valid{};
        bool highContrast{};
        DWORD light{};
        DWORD transparency{1};
        COLORREF hcWin{}, hcText{}, hcHighlight{}, hcGray{};
    };
    static thread_local SysThemeCache sysCache{};
    const ULONGLONG now = GetTickCount64();
    if (!sysCache.valid || now < sysCache.tick || now - sysCache.tick >= 250) {
        sysCache.tick = now;
        sysCache.valid = true;
        HIGHCONTRASTW hc{};
        hc.cbSize = sizeof(hc);
        sysCache.highContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) &&
                                (hc.dwFlags & HCF_HIGHCONTRASTON);
        if (sysCache.highContrast) {
            sysCache.hcWin = GetSysColor(COLOR_WINDOW);
            sysCache.hcText = GetSysColor(COLOR_WINDOWTEXT);
            sysCache.hcHighlight = GetSysColor(COLOR_HIGHLIGHT);
            sysCache.hcGray = GetSysColor(COLOR_GRAYTEXT);
        } else {
            static const auto readReg = []() -> decltype(&RegGetValueW) {
                HMODULE lib = GetModuleHandleW(L"advapi32.dll");
                if (!lib) lib = LoadLibraryExW(L"advapi32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
                return entry<decltype(&RegGetValueW)>(lib, "RegGetValueW");
            }();
            DWORD light = 0, transparency = 1;
            if (readReg) {
                constexpr auto key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
                DWORD value{}, size = sizeof(value);
                if (readReg(HKEY_CURRENT_USER, key, L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS)
                    light = value;
                size = sizeof(value);
                if (readReg(HKEY_CURRENT_USER, key, L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS)
                    transparency = value;
            }
            sysCache.light = light;
            sysCache.transparency = transparency;
        }
    }
    if (sysCache.highContrast) {
        return {sysCache.hcWin, sysCache.hcText, sysCache.hcText, sysCache.hcHighlight, sysCache.hcGray, true, false, false};
    }
    const DWORD light = sysCache.light, transparency = sysCache.transparency;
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

struct CachedTile {
    std::unique_ptr<ui::Dib> dib;
    bool inUse{};
    ULONGLONG lastUsed{};
};

struct TileLease {
    CachedTile* slot{};
    std::unique_ptr<ui::Dib> owned;
    ui::Dib* dib{};

    TileLease(HDC ref, int w, int h) {
        if (w <= 0 || h <= 0) return;
        static thread_local std::array<CachedTile, 8> pool{};
        static thread_local ULONGLONG clock = 0;
        const ULONGLONG stamp = ++clock;
        if (w <= 1024 && h <= 1024) {
            CachedTile* victim = nullptr;
            for (auto& c : pool) {
                if (!c.inUse && c.dib && c.dib->width == w && c.dib->height == h) {
                    c.inUse = true;
                    c.lastUsed = stamp;
                    slot = &c;
                    dib = c.dib.get();
                    return;
                }
                if (!c.inUse && (!victim || !c.dib || (victim->dib && c.lastUsed < victim->lastUsed))) {
                    victim = &c;
                }
            }
            if (victim) {
                victim->dib.reset(new(std::nothrow) ui::Dib(ref, w, h));
                if (victim->dib && victim->dib->pixels) {
                    victim->inUse = true;
                    victim->lastUsed = stamp;
                    slot = victim;
                    dib = victim->dib.get();
                    return;
                }
                victim->dib.reset();
            }
        }
        owned.reset(new(std::nothrow) ui::Dib(ref, w, h));
        if (owned && owned->pixels) dib = owned.get();
    }
    ~TileLease() {
        if (slot) slot->inUse = false;
    }
    TileLease(const TileLease&) = delete;
    TileLease& operator=(const TileLease&) = delete;
};

void paintSurface(HWND window, HDC dc, const Palette& p, bool material, bool printing, float) {
    RECT r{};
    GetClientRect(window, &r);
    TileLease lease(dc, r.right, r.bottom);
    if (!lease.dib || !lease.dib->pixels) {
        SetDCBrushColor(dc, p.surface);
        FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        return;
    }
    auto& tile = *lease.dib;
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
    TileLease lease(d.hDC, w, h);
    if (!lease.dib || !lease.dib->pixels) return;
    auto& tile = *lease.dib;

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

    if (look.sharedPill && look.sharedPill->alpha > 0.01f && !p.highContrast) {
        if (look.split && look.splitHot) {
            canvas.fillRound({0, 0, w, h}, radius, p.hover, material ? 42u : 64u);
        }
        SpringPill local = *look.sharedPill;
        local.x -= static_cast<float>(d.rcItem.left);
        local.y -= static_cast<float>(d.rcItem.top);
        paintSpringPill(canvas, local, p, material, scale, 1.0f);
    }

    if (highlighted && hoverAlpha && (!look.suppressHoverFill || p.highContrast)) {
        canvas.fillRound({0, 0, w, h}, radius, p.hover, hoverAlpha);
    }

    const int splitW = look.split ? static_cast<int>(std::lround(22.0f * scale)) : 0;
    const int splitX = w - splitW;
    if (look.split && look.splitHot && (!look.suppressHoverFill || p.highContrast)) {
        canvas.setClip({splitX, 0, w, h});
        canvas.fillRound({0, 0, w, h}, radius, p.hover, highlighted ? hoverAlpha : maxHoverAlpha);
        canvas.clearClip();
    }

    if (look.keyboardFocus) {
        canvas.strokeRound({0, 0, w, h}, radius, std::max(1.0f, 1.0f * scale), p.muted, 128);
    }

    const int offX = look.contentOffsetX;
    if (offX != 0) {
        canvas.setClip({0, 0, look.split ? splitX : w, h});
    }

    const float cy = h * 0.5f;
    const float cx = 10.5f * scale + static_cast<float>(offX);
    const bool hasAvatar = look.avatarPixels && look.avatarW > 0 && look.avatarH > 0;

    if (hasAvatar) {
        const int av = std::max(12, static_cast<int>(std::lround(16.0f * scale)));
        const int avLeft = static_cast<int>(std::lround(4.0f * scale)) + offX;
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
                canvas.line(6.0f * scale + offX, cy, 9.2f * scale + offX, cy + 3.1f * scale, 1.6f * scale, markInk);
                canvas.line(9.2f * scale + offX, cy + 3.1f * scale, 15.0f * scale + offX, cy - 3.6f * scale, 1.6f * scale, markInk);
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
                    const float fillT = std::clamp(look.markFill, 0.0f, 1.0f);
                    const unsigned fillAlpha = ui::alphaFromCoverage(fillT);
                    if (fillAlpha) {
                        canvas.fillRound(box, boxR, fill, fillAlpha);
                        const float s = look.markScale;
                        const float x0 = cx - 3.2f * scale * s, y0 = cy + 0.1f * scale * s;
                        const float x1 = cx - 0.8f * scale * s, y1 = cy + 2.5f * scale * s;
                        const float x2 = cx + 3.4f * scale * s, y2 = cy - 2.4f * scale * s;
                        const float p1 = std::clamp(fillT / 0.45f, 0.0f, 1.0f);
                        const float p2 = std::clamp((fillT - 0.38f) / 0.62f, 0.0f, 1.0f);
                        if (p1 > 0.01f) {
                            canvas.line(x0, y0, x0 + (x1 - x0) * p1, y0 + (y1 - y0) * p1, 1.5f * scale, chk, fillAlpha);
                        }
                        if (p2 > 0.01f) {
                            canvas.line(x1, y1, x1 + (x2 - x1) * p2, y1 + (y2 - y1) * p2, 1.5f * scale, chk, fillAlpha);
                        }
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
    int cursorRight = w - splitW - rightPad + offX;

    // Right-side semantic badge (always right-aligned cleanly before split divider)
    cursorRight -= drawRightBadge(canvas, cursorRight, cy, scale, p, look.rightBadge, 255);

    const int textLeft = (look.fullLeft
        ? static_cast<int>(std::lround(8.0f * scale))
        : static_cast<int>(std::lround((hasAvatar ? 24.0f : 21.0f) * scale))) + offX;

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

    const int textRight = std::max(textLeft, std::min(cursorRight, w - splitW - rightPad - look.editInset + offX));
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

    if (offX != 0) canvas.clearClip();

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
                      bool focused, ULONGLONG now, bool animationsOk, float opacity,
                      float pageSlidePx, bool suppressSlotHover, float crownSpark, int crownDir,
                      const SpringPill* sharedPill) {
    const int w = bounds.right - bounds.left, h = bounds.bottom - bounds.top;
    if (w <= 0 || h <= 0) return;
    const float s = dpiScale(window);
    TileLease lease(dc, w, h);
    if (!lease.dib || !lease.dib->pixels) return;
    auto& tile = *lease.dib;
    const Pixel surface = background(p, material);
    ui::Canvas c(tile.dc, tile.pixels, w, h);
    c.clear(surface);

    const auto& cfg = theme::current();
    const float exp = rotary.currentExpand(now, cfg.headerTransitionMs, animationsOk);
    const COLORREF acc = accentOf(p);
    const COLORREF errCol = errorOf(p);
    const int curPage = ((rotary.page % 3) + 3) % 3;

    // Scheme B: Top Breathing Status Crown centered symmetrically across [0.18*w, 0.82*w].
    if (drawLamp) {
        COLORREF lampCol = idleOf(p);
        switch (lamp) {
            case LampState::error: lampCol = errCol; break;
            case LampState::paused: lampCol = warnOf(p); break;
            case LampState::job: lampCol = acc; break;
            case LampState::active: lampCol = okOf(p); break;
            case LampState::idle: lampCol = idleOf(p); break;
        }
        const float pulse = !animationsOk
            ? 1.0f
            : (lamp == LampState::error
                   ? (0.50f + 0.50f * static_cast<float>(0.5 + 0.5 * std::sin(static_cast<double>(now) * 0.01)))
                   : (lamp == LampState::idle
                          ? 0.72f
                          : (0.74f + 0.26f * static_cast<float>(0.5 + 0.5 * std::sin(static_cast<double>(now) * 0.0036)))));

        const float cx0 = static_cast<float>(w) * 0.18f;
        const float cx1 = static_cast<float>(w) * 0.82f;
        const float cy0 = 0.8f * s;
        const float cy1 = std::max(cy0 + 2.6f * s, 3.8f * s);

        // Soft downward atmospheric crown wash (live animation only, deterministic on WM_PRINTCLIENT)
        if (animationsOk && !p.highContrast && tile.pixels) {
            const float washCx = w * 0.5f;
            const float washRx = std::max(24.0f * s, (cx1 - cx0) * 0.72f);
            const float washRy = std::min(static_cast<float>(h), 18.0f * s);
            const int maxY = std::min(h, static_cast<int>(std::ceil(washRy)));
            for (int y = 0; y < maxY; ++y) {
                const float ny = (y + 0.5f) / washRy;
                const float fy = (1.0f - ny) * (1.0f - ny);
                for (int x = 0; x < w; ++x) {
                    const float nx = (x + 0.5f - washCx) / washRx;
                    const float d2 = nx * nx + ny * ny * 0.65f;
                    if (d2 >= 1.0f) continue;
                    const float falloff = (1.0f - d2) * fy;
                    const unsigned wa = static_cast<unsigned>(std::lround((p.light ? 22.0f : 28.0f) * pulse * falloff));
                    if (wa > 1) {
                        const auto idx = static_cast<std::size_t>(y) * w + x;
                        tile.pixels[idx] = ui::over(tile.pixels[idx], lampCol, wa);
                    }
                }
            }
        }

        const RECT crownRc{
            static_cast<LONG>(std::lround(cx0)),
            static_cast<LONG>(std::lround(cy0)),
            static_cast<LONG>(std::lround(cx1)),
            static_cast<LONG>(std::lround(cy1))
        };
        const unsigned crownAlpha = p.highContrast ? 255u : static_cast<unsigned>(std::lround(255.0f * pulse));
        c.fillRound(crownRc, 1.6f * s, lampCol, crownAlpha);

        if (animationsOk && crownSpark < 0.99f && !p.highContrast) {
            const float sp = easeOutCubic(crownSpark);
            const float sx = crownDir >= 0 ? (cx0 + (cx1 - cx0) * sp) : (cx1 - (cx1 - cx0) * sp);
            const float sy = (cy0 + cy1) * 0.5f;
            const float fade = 1.0f - std::clamp(crownSpark, 0.0f, 1.0f);
            c.fillCircle(sx, sy, 5.2f * s, lampCol, static_cast<unsigned>(std::lround(145.0f * fade)));
            c.fillCircle(sx, sy, 2.4f * s, RGB(255, 255, 255), static_cast<unsigned>(std::lround(220.0f * fade)));
        }
    }

    const int vpLeft = static_cast<int>(std::lround(4.0f * s));
    const int vpRight = std::max(vpLeft + 1, w - vpLeft);
    const int vpW = std::max(1, vpRight - vpLeft);
    const int dialTop = drawLamp ? static_cast<int>(std::lround(5.0f * s)) : static_cast<int>(std::lround(1.0f * s));
    const int dialBot = std::max(dialTop + 1, h - static_cast<int>(std::lround(1.0f * s)));
    const float dialCy = (dialTop + dialBot) * 0.5f;

    // Subtle recessed coaxial dial track
    if (!p.highContrast) {
        const float trackMix = 0.30f + 0.70f * exp;
        const unsigned trackA = static_cast<unsigned>(std::lround((p.light ? 22.0f : 28.0f) * trackMix));
        c.fillRound({vpLeft, dialTop, vpRight, dialBot}, 6.0f * s, p.hover, trackA);
    } else if (rotary.hovered) {
        c.fillRound({vpLeft, dialTop, vpRight, dialBot}, 6.0f * s, p.hover, 255);
    }
    if (focused) c.strokeRound({vpLeft, dialTop, vpRight, dialBot}, 6.0f * s, std::max(1.0f, s), p.muted, 150);

    c.setClip({vpLeft, dialTop, vpRight, dialBot});

    if (sharedPill && sharedPill->alpha > 0.01f && !p.highContrast) {
        SpringPill local = *sharedPill;
        local.x -= static_cast<float>(bounds.left);
        local.y -= static_cast<float>(bounds.top);
        paintSpringPill(c, local, p, material, s, 1.0f);
    }

    // 100% centered coaxial dial: active category stays centered at all exp values (zero threshold jump).
    const float vcx = vpLeft + vpW * 0.5f;
    const float curCx = vcx + pageSlidePx;
    const int centerW = std::max(ui::textWidth(normalFont, labels[curPage]) + static_cast<int>(std::lround(14.0f * s)),
                                 static_cast<int>(std::lround(38.0f * s)));
    const int pillL = static_cast<int>(std::lround(curCx - centerW * 0.5f));
    const int pillR = static_cast<int>(std::lround(curCx + centerW * 0.5f));

    if (!suppressSlotHover && (rotary.hovered || exp > 0.02f)) {
        const float slotStrength = std::max(rotary.hovered ? 0.45f : 0.0f, exp);
        c.fillRound({pillL, dialTop + static_cast<LONG>(std::lround(1.0f * s)),
                     pillR, dialBot - static_cast<LONG>(std::lround(1.0f * s))},
                    5.5f * s, acc, static_cast<unsigned>(std::lround((p.light ? 34.0f : 44.0f) * slotStrength)));
    }

    const COLORREF curCol = (p.highContrast && rotary.hovered)
        ? GetSysColor(COLOR_HIGHLIGHTTEXT)
        : (exp > 0.05f ? lerpColor(p.ink, acc, exp * 0.80f) : p.ink);
    c.text({pillL, dialTop, pillR, dialBot}, labels[curPage], normalFont, curCol,
           DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX, 255);
    if (pageErrors[curPage]) {
        c.fillCircle(static_cast<float>(pillR) - 3.5f * s, dialTop + 4.0f * s, 1.9f * s, errCol, 255);
    }

    // Symmetrical resting micro-ticks (· 常驻 ·) that cross-fade smoothly into cylindrical wings
    const float tickFade = std::clamp(1.0f - exp * 1.7f, 0.0f, 1.0f);
    if (tickFade > 0.01f) {
        const float tickOff = std::min(std::max(centerW * 0.5f + 7.5f * s, 26.0f * s), vpW * 0.38f);
        const int prevIdx = (curPage + 2) % 3;
        const int nextIdx = (curPage + 1) % 3;
        const COLORREF lCol = pageErrors[prevIdx] ? errCol : p.muted;
        const COLORREF rCol = pageErrors[nextIdx] ? errCol : p.muted;
        const unsigned lA = static_cast<unsigned>(std::lround((pageErrors[prevIdx] ? 255.0f : 120.0f) * tickFade));
        const unsigned rA = static_cast<unsigned>(std::lround((pageErrors[nextIdx] ? 255.0f : 120.0f) * tickFade));
        c.fillCircle(vcx - tickOff, dialCy, 1.7f * s, lCol, lA);
        c.fillCircle(vcx + tickOff, dialCy, 1.7f * s, rCol, rA);
    }

    // Continuous cylindrical wing unfolding
    const float wingFade = std::clamp((exp - 0.06f) / 0.94f, 0.0f, 1.0f);
    if (wingFade > 0.01f) {
        const float targetShift = std::clamp(vpW * 0.34f, 28.0f * s, 42.0f * s);
        const float wingShift = 22.0f * s + (targetShift - 22.0f * s) * exp;
        for (int idx = 0; idx < 3; ++idx) {
            int rel = (idx - curPage + 3) % 3;
            if (rel == 0) continue;
            if (rel == 2) rel = -1;
            const wchar_t* lbl = labels[idx];
            const float wcx = vcx + rel * wingShift + pageSlidePx * 0.7f;
            const int ww = ui::textWidth(smallFont, lbl) + static_cast<int>(std::lround(8.0f * s));
            const int wl = static_cast<int>(std::lround(wcx - ww * 0.5f));
            const int wr = static_cast<int>(std::lround(wcx + ww * 0.5f));
            const bool wingHot = rotary.hovered && rotary.hotZone == rel;
            if (!suppressSlotHover && wingHot) {
                c.fillRound({wl, dialTop + static_cast<LONG>(std::lround(1.5f * s)),
                             wr, dialBot - static_cast<LONG>(std::lround(1.5f * s))},
                            4.5f * s, p.hover,
                            p.highContrast ? 200u : static_cast<unsigned>(std::lround(130.0f * wingFade)));
            }
            const COLORREF wingCol = wingHot ? (p.highContrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : p.ink) : p.muted;
            const unsigned wingA = static_cast<unsigned>(std::lround((wingHot ? 240.0f : 175.0f) * wingFade));
            c.text({wl, dialTop, wr, dialBot}, lbl, smallFont, wingCol,
                   DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX, wingA);
            if (pageErrors[idx]) {
                const float pipX = std::clamp(static_cast<float>(wr) - 2.0f * s,
                                              static_cast<float>(vpLeft) + 2.0f * s,
                                              static_cast<float>(vpRight) - 2.0f * s);
                c.fillCircle(pipX, dialTop + 4.0f * s, 1.8f * s, errCol, static_cast<unsigned>(std::lround(235.0f * wingFade)));
            }
        }

        // Soft horizontal edge fade inside the coaxial dial viewport
        if (!p.highContrast) {
            const float fadeW = std::max(8.0f * s, vpW * 0.13f);
            for (int y = dialTop; y < dialBot; ++y) {
                for (int x = vpLeft; x < vpRight; ++x) {
                    const float dEdge = std::min(static_cast<float>(x - vpLeft), static_cast<float>(vpRight - 1 - x));
                    if (dEdge >= fadeW) continue;
                    const float keep = 0.25f + 0.75f * (dEdge / fadeW);
                    const auto idxPx = static_cast<std::size_t>(y) * w + x;
                    tile.pixels[idxPx] = ui::fade(tile.pixels[idxPx], surface,
                                                  ui::alphaFromCoverage(1.0f - (1.0f - keep) * wingFade));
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

void paintSpringPill(ui::Canvas& canvas, const SpringPill& pill, const Palette& p, bool material,
                     float scale, float opacity) {
    if (p.highContrast || pill.alpha <= 0.01f || opacity <= 0.01f) return;
    const float stretch = std::clamp(std::abs(pill.vy) * 0.0055f, 0.0f, 4.5f * scale);
    const RECT rc{
        static_cast<LONG>(std::lround(pill.x)),
        static_cast<LONG>(std::lround(pill.y - stretch * 0.5f)),
        static_cast<LONG>(std::lround(pill.x + pill.w)),
        static_cast<LONG>(std::lround(pill.y + pill.h + stretch * 0.5f))
    };
    if (rc.right <= rc.left || rc.bottom <= rc.top) return;
    const float vis = std::clamp(pill.alpha * opacity, 0.0f, 1.0f);
    const COLORREF acc = accentOf(p);
    const unsigned fillA = static_cast<unsigned>(std::lround((material ? (p.light ? 52.0f : 56.0f) : (p.light ? 44.0f : 52.0f)) * vis));
    const unsigned baseHoverA = static_cast<unsigned>(std::lround((material ? 130.0f : 185.0f) * vis));
    canvas.fillRound(rc, pill.r, p.hover, baseHoverA);
    canvas.fillRound(rc, pill.r, acc, fillA);
    canvas.strokeRound(rc, pill.r, std::max(1.0f, 1.0f * scale), acc,
                       static_cast<unsigned>(std::lround((p.light ? 88.0f : 102.0f) * vis)));
}

void drawRevealBorder(ui::Canvas& canvas, RECT bounds, float radius, POINT clientCursor, const Palette& p,
                      float scale, COLORREF glowColor, float opacity) {
    if (p.highContrast || !canvas.pixels() || opacity <= 0.01f) return;
    const int cw = canvas.width(), ch = canvas.height();
    const int x0 = std::max<int>(0, bounds.left), y0 = std::max<int>(0, bounds.top);
    const int x1 = std::min<int>(cw, bounds.right), y1 = std::min<int>(ch, bounds.bottom);
    if (x0 >= x1 || y0 >= y1) return;

    const float maxR = 124.0f * std::max(0.75f, scale);
    const float dxBox = clientCursor.x < bounds.left ? static_cast<float>(bounds.left - clientCursor.x)
        : (clientCursor.x > bounds.right ? static_cast<float>(clientCursor.x - bounds.right) : 0.0f);
    const float dyBox = clientCursor.y < bounds.top ? static_cast<float>(bounds.top - clientCursor.y)
        : (clientCursor.y > bounds.bottom ? static_cast<float>(clientCursor.y - bounds.bottom) : 0.0f);
    if (dxBox * dxBox + dyBox * dyBox > maxR * maxR) return;

    const float cx = (bounds.left + bounds.right) * 0.5f;
    const float cy = (bounds.top + bounds.bottom) * 0.5f;
    const float rr = std::clamp(radius, 1.0f, std::min(bounds.right - bounds.left, bounds.bottom - bounds.top) * 0.5f);
    const float hx = std::max(1.0f, (bounds.right - bounds.left) * 0.5f - rr);
    const float hy = std::max(1.0f, (bounds.bottom - bounds.top) * 0.5f - rr);
    const int skipL = static_cast<int>(std::ceil(bounds.left + rr + 2.0f));
    const int skipR = static_cast<int>(std::floor(bounds.right - rr - 2.0f));
    const int skipT = static_cast<int>(std::ceil(bounds.top + 3.0f * scale));
    const int skipB = static_cast<int>(std::floor(bounds.bottom - 3.0f * scale));

    const COLORREF col = glowColor != CLR_INVALID ? glowColor : accentOf(p);
    const float peakA = (p.light ? 195.0f : 225.0f) * std::clamp(opacity, 0.0f, 1.0f);
    ui::Pixel* dst = canvas.pixels();
    const float maxR2 = maxR * maxR;
    const float invR2 = 1.0f / maxR2;

    for (int y = y0; y < y1; ++y) {
        const bool midY = (y > skipT && y < skipB);
        const float py = y + 0.5f;
        const float qy = std::abs(py - cy) - hy;
        const float dyc = py - static_cast<float>(clientCursor.y);
        const float dyc2 = dyc * dyc;
        if (dyc2 >= maxR2) continue;
        for (int x = x0; x < x1; ++x) {
            if (midY && x > skipL && x < skipR) {
                x = skipR - 1;
                continue;
            }
            const float px = x + 0.5f;
            const float dxc = px - static_cast<float>(clientCursor.x);
            const float d2 = dxc * dxc + dyc2;
            if (d2 >= maxR2) continue;
            const float qx = std::abs(px - cx) - hx;
            const float sd = (qx <= 0.0f || qy <= 0.0f)
                ? (std::max(qx, qy) - rr)
                : (std::hypot(qx, qy) - rr);
            const float edgeCov = std::clamp(1.25f - std::abs(sd + 0.65f), 0.0f, 1.0f);
            if (edgeCov <= 0.01f) continue;
            const float fall = 1.0f - d2 * invR2;
            const unsigned a = static_cast<unsigned>(std::lround(peakA * fall * fall * edgeCov));
            if (a > 1) {
                const auto idx = static_cast<std::size_t>(y) * cw + x;
                dst[idx] = ui::over(dst[idx], col, a);
            }
        }
    }
}

void drawStatusRow(HDC dc, const RECT& bounds, HWND window, const Palette& p, bool material,
                   const wchar_t* text, StatusTone tone, HFONT font, float opacity) {
    const int w = bounds.right - bounds.left;
    const int h = bounds.bottom - bounds.top;
    if (w <= 0 || h <= 0) return;
    const float scale = dpiScale(window);
    TileLease lease(dc, w, h);
    if (!lease.dib || !lease.dib->pixels) return;
    auto& tile = *lease.dib;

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
