#include "tray_guide.h"
#include "i18n/text.h"
#include "menu_surface.h"
#include "tray_panel.h"
#include "ui_canvas.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace lite {
namespace {

constexpr wchar_t kGuideClass[] = L"OkApTrayGuide";
constexpr UINT_PTR kFrameTimer = 1;
constexpr UINT kFrameIntervalMs = 16;
constexpr ULONGLONG kDwellMs = 150;
constexpr ULONGLONG kRippleMs = 640;
constexpr ULONGLONG kCalloutHoldMs = 2600;
constexpr ULONGLONG kCalloutFadeMs = 320;
constexpr int kMaxSparkles = 28;

struct PointF {
    float x{}, y{};
};

struct Sparkle {
    float x{}, y{}, vx{}, vy{}, radius{};
    ULONGLONG born{}, life{};
};

struct IconSprite {
    int width{}, height{};
    std::vector<ui::Pixel> pixels; // premultiplied BGRA
};

bool animationsAllowed(const menu::Palette& colors) {
    BOOL enabled = TRUE;
    return !colors.highContrast && SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) && enabled;
}

COLORREF accentColor(const menu::Palette& p) {
    if (p.highContrast) return GetSysColor(COLOR_HIGHLIGHT);
    return p.accent != CLR_INVALID ? p.accent : (p.light ? RGB(37, 139, 230) : RGB(63, 169, 245));
}

COLORREF surfaceColor(const menu::Palette& p) {
    if (p.highContrast) return GetSysColor(COLOR_INFOBK);
    return p.light ? RGB(255, 255, 255) : RGB(34, 42, 53);
}

COLORREF inkColor(const menu::Palette& p) {
    if (p.highContrast) return GetSysColor(COLOR_INFOTEXT);
    return p.light ? RGB(26, 38, 53) : RGB(237, 242, 249);
}

COLORREF mutedColor(const menu::Palette& p) {
    if (p.highContrast) return inkColor(p);
    return p.light ? RGB(93, 107, 124) : RGB(154, 168, 186);
}

float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }

float easeOutBack(float t) {
    const float u = clamp01(t) - 1.0f;
    return 1.0f + 2.3f * u * u * u + 1.3f * u * u;
}

float easeInOutCubic(float t) {
    t = clamp01(t);
    return t < 0.5f ? 4.0f * t * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 3.0f) * 0.5f;
}

PointF quadBezier(PointF p0, PointF p1, PointF p2, float t) {
    const float mt = 1.0f - t;
    return {
        mt * mt * p0.x + 2.0f * mt * t * p1.x + t * t * p2.x,
        mt * mt * p0.y + 2.0f * mt * t * p1.y + t * t * p2.y
    };
}

IconSprite extractIconSprite(HICON icon) {
    IconSprite out;
    if (!icon) return out;
    ICONINFO info{};
    if (!GetIconInfo(icon, &info)) return out;
    BITMAP bm{};
    HBITMAP colorBmp = info.hbmColor ? info.hbmColor : info.hbmMask;
    if (colorBmp && GetObjectW(colorBmp, sizeof(bm), &bm) == sizeof(bm) && bm.bmWidth > 0 && bm.bmHeight > 0) {
        const int w = bm.bmWidth;
        const int h = info.hbmColor ? bm.bmHeight : bm.bmHeight / 2;
        if (w > 0 && h > 0) {
            HDC screen = GetDC(nullptr);
            if (screen) {
                BITMAPINFO bi{};
                bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                bi.bmiHeader.biWidth = w;
                bi.bmiHeader.biHeight = -h;
                bi.bmiHeader.biPlanes = 1;
                bi.bmiHeader.biBitCount = 32;
                bi.bmiHeader.biCompression = BI_RGB;
                std::vector<std::uint32_t> color(static_cast<std::size_t>(w) * h);
                bool hasAlpha = false;
                if (info.hbmColor &&
                    GetDIBits(screen, info.hbmColor, 0, static_cast<UINT>(h), color.data(), &bi, DIB_RGB_COLORS)) {
                    for (std::uint32_t px : color) {
                        if ((px >> 24) != 0) { hasAlpha = true; break; }
                    }
                    if (!hasAlpha && info.hbmMask) {
                        std::vector<std::uint32_t> mask(static_cast<std::size_t>(w) * h);
                        if (GetDIBits(screen, info.hbmMask, 0, static_cast<UINT>(h), mask.data(), &bi, DIB_RGB_COLORS)) {
                            for (std::size_t i = 0; i < color.size(); ++i) {
                                const bool transparent = (mask[i] & 0x00FFFFFFu) != 0;
                                color[i] = (transparent ? 0u : 0xFF000000u) | (color[i] & 0x00FFFFFFu);
                            }
                            hasAlpha = true;
                        }
                    }
                    if (hasAlpha) {
                        out.width = w;
                        out.height = h;
                        out.pixels.resize(color.size());
                        for (std::size_t i = 0; i < color.size(); ++i) {
                            const std::uint32_t px = color[i];
                            const unsigned a = (px >> 24) & 0xFFu;
                            const unsigned r = ((px >> 16) & 0xFFu) * a / 255u;
                            const unsigned g = ((px >> 8) & 0xFFu) * a / 255u;
                            const unsigned b = (px & 0xFFu) * a / 255u;
                            out.pixels[i] = (a << 24) | (r << 16) | (g << 8) | b;
                        }
                    }
                }
                ReleaseDC(nullptr, screen);
            }
        }
    }
    if (info.hbmColor) DeleteObject(info.hbmColor);
    if (info.hbmMask) DeleteObject(info.hbmMask);
    return out;
}

void blendPixel(ui::Pixel& dst, ui::Pixel src, unsigned globalAlpha) {
    if (!globalAlpha || !src) return;
    const unsigned sa = (((src >> 24) & 0xFFu) * globalAlpha + 127) / 255;
    if (!sa) return;
    const unsigned sr = (((src >> 16) & 0xFFu) * globalAlpha + 127) / 255;
    const unsigned sg = (((src >> 8) & 0xFFu) * globalAlpha + 127) / 255;
    const unsigned sb = ((src & 0xFFu) * globalAlpha + 127) / 255;
    const unsigned inv = 255u - sa;
    const unsigned da = (dst >> 24) & 0xFFu;
    const unsigned dr = (dst >> 16) & 0xFFu;
    const unsigned dg = (dst >> 8) & 0xFFu;
    const unsigned db = dst & 0xFFu;
    dst = (std::min(255u, sa + (da * inv + 127) / 255) << 24) |
          (std::min(255u, sr + (dr * inv + 127) / 255) << 16) |
          (std::min(255u, sg + (dg * inv + 127) / 255) << 8) |
          std::min(255u, sb + (db * inv + 127) / 255);
}

void drawSpriteCircle(ui::Canvas& canvas, const IconSprite& sprite, float cx, float cy, float radius, unsigned alpha) {
    if (sprite.pixels.empty() || radius <= 1.0f || !alpha) return;
    const int x0 = std::max(0, static_cast<int>(std::floor(cx - radius)));
    const int y0 = std::max(0, static_cast<int>(std::floor(cy - radius)));
    const int x1 = std::min(canvas.width(), static_cast<int>(std::ceil(cx + radius)));
    const int y1 = std::min(canvas.height(), static_cast<int>(std::ceil(cy + radius)));
    const float invD = 1.0f / (2.0f * radius);
    ui::Pixel* pixels = canvas.pixels();
    const int stride = canvas.width();
    for (int y = y0; y < y1; ++y) {
        const float v = clamp01((y + 0.5f - (cy - radius)) * invD) * (sprite.height - 1);
        const int sy = std::clamp(static_cast<int>(std::lround(v)), 0, sprite.height - 1);
        for (int x = x0; x < x1; ++x) {
            const float dist = std::hypot(x + 0.5f - cx, y + 0.5f - cy);
            if (dist > radius + 0.5f) continue;
            const float u = clamp01((x + 0.5f - (cx - radius)) * invD) * (sprite.width - 1);
            const int sx = std::clamp(static_cast<int>(std::lround(u)), 0, sprite.width - 1);
            const unsigned cov = ui::alphaFromCoverage(radius + 0.5f - dist);
            const unsigned a = (cov * alpha + 127) / 255;
            blendPixel(pixels[y * stride + x], sprite.pixels[static_cast<std::size_t>(sy) * sprite.width + sx], a);
        }
    }
}

void drawSoftGlow(ui::Canvas& canvas, float cx, float cy, float radius, COLORREF color, unsigned peakAlpha) {
    if (radius <= 1.0f || !peakAlpha) return;
    const int x0 = std::max(0, static_cast<int>(std::floor(cx - radius)));
    const int y0 = std::max(0, static_cast<int>(std::floor(cy - radius)));
    const int x1 = std::min(canvas.width(), static_cast<int>(std::ceil(cx + radius)));
    const int y1 = std::min(canvas.height(), static_cast<int>(std::ceil(cy + radius)));
    ui::Pixel* pixels = canvas.pixels();
    const int stride = canvas.width();
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const float d = std::hypot(x + 0.5f - cx, y + 0.5f - cy);
            if (d >= radius) continue;
            const float k = 1.0f - d / radius;
            const unsigned a = static_cast<unsigned>(peakAlpha * k * k + 0.5f);
            if (a) pixels[y * stride + x] = ui::over(pixels[y * stride + x], color, a);
        }
    }
}

void drawRing(ui::Canvas& canvas, float cx, float cy, float radius, float thickness, COLORREF color, unsigned alpha) {
    if (radius <= 0.5f || thickness <= 0.0f || !alpha) return;
    const float half = thickness * 0.5f;
    const int x0 = std::max(0, static_cast<int>(std::floor(cx - radius - half - 1.0f)));
    const int y0 = std::max(0, static_cast<int>(std::floor(cy - radius - half - 1.0f)));
    const int x1 = std::min(canvas.width(), static_cast<int>(std::ceil(cx + radius + half + 1.0f)));
    const int y1 = std::min(canvas.height(), static_cast<int>(std::ceil(cy + radius + half + 1.0f)));
    ui::Pixel* pixels = canvas.pixels();
    const int stride = canvas.width();
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const float d = std::hypot(x + 0.5f - cx, y + 0.5f - cy);
            const unsigned cov = ui::alphaFromCoverage(half + 0.5f - std::abs(d - radius));
            if (!cov) continue;
            const unsigned a = (cov * alpha + 127) / 255;
            if (a) pixels[y * stride + x] = ui::over(pixels[y * stride + x], color, a);
        }
    }
}

enum class Phase { idle, flying, arriving };

struct GuideState {
    HWND hwnd{};
    HWND owner{};
    Phase phase{Phase::idle};
    TrayGuideMode mode{TrayGuideMode::coldLaunch};
    menu::Palette palette{};
    IconSprite sprite;
    UINT dpi{96};
    float scale{1.0f};
    PointF start{};
    PointF ctrl{};
    PointF end{};
    float flightDist{};
    ULONGLONG flyMs{420};
    RECT anchor{};
    RECT workArea{};
    bool inOverflow{};
    bool showCallout{};
    bool calloutDismissed{};
    bool arrivedNotified{};
    TrayGuideArrived onArrived{};
    void* onArrivedCtx{};
    std::uint32_t rng{0x9E3779B9u};
    std::vector<Sparkle> sparkles;
    HFONT titleFont{}, subFont{};
    std::unique_ptr<ui::Dib> dib;

    void resetResources() {
        if (titleFont) { DeleteObject(titleFont); titleFont = nullptr; }
        if (subFont) { DeleteObject(subFont); subFont = nullptr; }
        dib.reset();
        sparkles.clear();
    }

    float nextRand() {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<float>((rng >> 8) & 0xFFFFu) / 65535.0f;
    }

    void closeWindow() {
        if (hwnd) {
            KillTimer(hwnd, kFrameTimer);
            HWND w = hwnd;
            hwnd = nullptr;
            DestroyWindow(w);
        }
        phase = Phase::idle;
        resetResources();
    }

    bool ensureFonts() {
        if (titleFont && subFont) return true;
        LOGFONTW lf = trayMenuFont(static_cast<int>(dpi));
        lf.lfHeight = -MulDiv(10, static_cast<int>(dpi), 96);
        lf.lfWeight = FW_SEMIBOLD;
        titleFont = CreateFontIndirectW(&lf);
        lf.lfHeight = -MulDiv(9, static_cast<int>(dpi), 96);
        lf.lfWeight = FW_NORMAL;
        subFont = CreateFontIndirectW(&lf);
        return titleFont && subFont;
    }

    bool ensureDib(HDC refDc, int w, int h) {
        if (dib && dib->width == w && dib->height == h && dib->pixels) return true;
        dib = std::make_unique<ui::Dib>(refDc, w, h);
        return dib && dib->dc && dib->pixels;
    }

    void spawnSparkle(PointF pt, ULONGLONG now) {
        if (sparkles.size() >= kMaxSparkles) sparkles.erase(sparkles.begin());
        const float vx = (nextRand() - 0.5f) * 1.1f * scale;
        const float vy = ((nextRand() - 0.5f) * 1.1f - 0.25f) * scale;
        sparkles.push_back({pt.x, pt.y, vx, vy, (1.5f + nextRand() * 1.8f) * scale, now,
                            240ull + static_cast<ULONGLONG>(nextRand() * 160.0f)});
    }

    void fireArrivedCallback() {
        if (arrivedNotified) return;
        arrivedNotified = true;
        if (onArrived) {
            auto cb = onArrived;
            auto ctx = onArrivedCtx;
            onArrived = nullptr;
            onArrivedCtx = nullptr;
            cb(ctx);
        }
    }

    void presentSurface(int x, int y, int w, int h) {
        POINT dst{x, y};
        SIZE size{w, h};
        POINT src{0, 0};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        if (!UpdateLayeredWindow(hwnd, nullptr, &dst, &size, dib->dc, &src, 0, &blend, ULW_ALPHA)) {
            closeWindow();
        }
    }

    void stepFlying(ULONGLONG now) {
        const ULONGLONG elapsed = now - phaseStart_;
        const ULONGLONG totalFly = kDwellMs + flyMs;
        PointF pos = start;
        float orbScale = 1.0f;
        std::array<PointF, 21> tailPts{};
        int tailCount = 0;

        if (elapsed < kDwellMs) {
            orbScale = easeOutBack(static_cast<float>(elapsed) / static_cast<float>(kDwellMs));
        } else {
            const float t = clamp01(static_cast<float>(elapsed - kDwellMs) / static_cast<float>(flyMs));
            const float eased = easeInOutCubic(t);
            pos = quadBezier(start, ctrl, end, eased);
            orbScale = 1.0f - 0.35f * eased;

            const float maxTailParam = std::min(0.20f, (280.0f * scale) / std::max(1.0f, flightDist));
            const float tailSpan = maxTailParam * (1.0f - eased * 0.35f);
            const float s0 = std::max(0.0f, eased - tailSpan);
            constexpr int kSegments = 20;
            for (int i = 0; i <= kSegments; ++i) {
                const float s = s0 + (eased - s0) * (static_cast<float>(i) / static_cast<float>(kSegments));
                tailPts[tailCount++] = quadBezier(start, ctrl, end, s);
            }
            if (nextRand() < 0.7f) spawnSparkle(pos, now);
        }

        const bool drawOriginRipple = elapsed < 420 && std::hypot(pos.x - start.x, pos.y - start.y) < 180.0f * scale;

        // Prune expired or distant sparkles so the per-frame DIB stays compact
        for (std::size_t i = sparkles.size(); i-- > 0;) {
            auto& sp = sparkles[i];
            if (now - sp.born >= sp.life || std::hypot(sp.x - pos.x, sp.y - pos.y) > 300.0f * scale) {
                sparkles.erase(sparkles.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            sp.x += sp.vx;
            sp.y += sp.vy;
        }

        // Compute tight bounding box covering orb, bounded tail, and active sparkles
        const int pad = static_cast<int>(std::ceil(36.0f * scale));
        float minX = pos.x, maxX = pos.x, minY = pos.y, maxY = pos.y;
        for (int i = 0; i < tailCount; ++i) {
            minX = std::min(minX, tailPts[i].x);
            maxX = std::max(maxX, tailPts[i].x);
            minY = std::min(minY, tailPts[i].y);
            maxY = std::max(maxY, tailPts[i].y);
        }
        if (drawOriginRipple) {
            minX = std::min(minX, start.x);
            maxX = std::max(maxX, start.x);
            minY = std::min(minY, start.y);
            maxY = std::max(maxY, start.y);
        }
        for (const auto& sp : sparkles) {
            minX = std::min(minX, sp.x);
            maxX = std::max(maxX, sp.x);
            minY = std::min(minY, sp.y);
            maxY = std::max(maxY, sp.y);
        }
        const int maxSpan = static_cast<int>(std::ceil(680.0f * scale));
        int bx = static_cast<int>(std::floor(minX)) - pad;
        int by = static_cast<int>(std::floor(minY)) - pad;
        int bw = std::clamp(static_cast<int>(std::ceil(maxX - minX)) + pad * 2, 64, maxSpan);
        int bh = std::clamp(static_cast<int>(std::ceil(maxY - minY)) + pad * 2, 64, maxSpan);

        HDC screen = GetDC(nullptr);
        if (!screen || !ensureDib(screen, bw, bh)) {
            if (screen) ReleaseDC(nullptr, screen);
            closeWindow();
            return;
        }
        ReleaseDC(nullptr, screen);

        ui::Canvas canvas(dib->dc, dib->pixels, bw, bh);
        canvas.clear(0);
        const COLORREF accent = accentColor(palette);
        const COLORREF bg = surfaceColor(palette);

        // Origin click ripple
        if (drawOriginRipple) {
            const float rt = static_cast<float>(elapsed) / 420.0f;
            const float rk = 1.0f - std::pow(1.0f - rt, 3.0f);
            drawRing(canvas, start.x - bx, start.y - by, (6.0f + 22.0f * rk) * scale,
                     2.0f * scale * (1.0f - rt * 0.5f), accent, static_cast<unsigned>((1.0f - rt) * 165.0f));
        }

        // Analytical bounded comet tail
        if (tailCount > 1) {
            for (int i = 1; i < tailCount; ++i) {
                const float frac = static_cast<float>(i) / static_cast<float>(tailCount - 1);
                const unsigned a = static_cast<unsigned>(frac * 175.0f);
                const float w = (1.5f + frac * 6.0f) * scale;
                canvas.line(tailPts[i - 1].x - bx, tailPts[i - 1].y - by, tailPts[i].x - bx, tailPts[i].y - by, w, accent, a);
            }
        }

        // Sparkles
        for (const auto& sp : sparkles) {
            const float left = 1.0f - static_cast<float>(now - sp.born) / static_cast<float>(sp.life);
            canvas.fillCircle(sp.x - bx, sp.y - by, sp.radius * left, accent, static_cast<unsigned>(left * 210.0f));
        }

        // Glowing orb + real tray icon
        const float ox = pos.x - bx;
        const float oy = pos.y - by;
        const float orbR = 14.5f * scale * orbScale;
        drawSoftGlow(canvas, ox, oy, orbR * 2.0f, accent, 125);
        canvas.fillCircle(ox, oy, orbR, bg, 245);
        drawRing(canvas, ox, oy, orbR, 1.5f * scale, accent, 235);
        drawSpriteCircle(canvas, sprite, ox, oy, orbR * 0.72f, 255);

        presentSurface(bx, by, bw, bh);

        if (elapsed >= totalFly) {
            phase = Phase::arriving;
            phaseStart_ = now;
            sparkles.clear();
            fireArrivedCallback();
        }
    }

    void stepArriving(ULONGLONG now) {
        const ULONGLONG elapsed = now - phaseStart_;
        const bool drawCard = showCallout && inOverflow && !calloutDismissed && !trayPanelVisible() &&
                              !FindWindowW(L"NotifyIconOverflowWindow", nullptr);
        const ULONGLONG totalMs = drawCard ? (kCalloutHoldMs + kCalloutFadeMs) : kRippleMs;
        if (elapsed >= totalMs) {
            closeWindow();
            return;
        }

        const int bw = static_cast<int>(std::ceil(300.0f * scale));
        const int bh = static_cast<int>(std::ceil(156.0f * scale));
        const int ripplePad = static_cast<int>(std::ceil(44.0f * scale));
        int bx = static_cast<int>(std::lround(end.x)) - bw / 2;
        int by = static_cast<int>(std::lround(end.y)) - (bh - ripplePad);

        // Clamp horizontally inside monitor work area (or virtual screen)
        const int minLeft = workArea.right > workArea.left ? workArea.left + static_cast<int>(6 * scale) : 0;
        const int maxRight = workArea.right > workArea.left ? workArea.right - static_cast<int>(6 * scale) : GetSystemMetrics(SM_CXSCREEN);
        bx = std::clamp(bx, minLeft, std::max(minLeft, maxRight - bw));

        HDC screen = GetDC(nullptr);
        if (!screen || !ensureDib(screen, bw, bh)) {
            if (screen) ReleaseDC(nullptr, screen);
            closeWindow();
            return;
        }
        ReleaseDC(nullptr, screen);

        ui::Canvas canvas(dib->dc, dib->pixels, bw, bh);
        canvas.clear(0);
        const COLORREF accent = accentColor(palette);
        const float rcx = end.x - bx;
        const float rcy = end.y - by;

        // Concentric arrival halo ripples
        const int ringCount = (mode == TrayGuideMode::repeatWake) ? 3 : 2;
        for (int i = 0; i < ringCount; ++i) {
            const ULONGLONG delay = static_cast<ULONGLONG>(i) * 130ull;
            if (elapsed < delay) continue;
            const ULONGLONG age = elapsed - delay;
            if (age >= kRippleMs) continue;
            const float t = static_cast<float>(age) / static_cast<float>(kRippleMs);
            const float k = 1.0f - std::pow(1.0f - t, 3.0f);
            const float maxR = ((mode == TrayGuideMode::repeatWake ? 34.0f : 28.0f) + i * 9.0f) * scale;
            const float rad = 5.0f * scale + maxR * k;
            const unsigned alpha = static_cast<unsigned>((1.0f - t) * 185.0f);
            drawSoftGlow(canvas, rcx, rcy, rad * 0.85f, accent, alpha / 3);
            drawRing(canvas, rcx, rcy, rad, 2.0f * scale * (1.0f - t * 0.45f), accent, alpha);
        }

        // Frosted callout above ^ chevron when hidden in overflow
        if (drawCard && ensureFonts()) {
            float fade = 1.0f;
            if (elapsed < 180) fade = clamp01(static_cast<float>(elapsed) / 180.0f);
            else if (elapsed > kCalloutHoldMs) fade = 1.0f - clamp01(static_cast<float>(elapsed - kCalloutHoldMs) / static_cast<float>(kCalloutFadeMs));
            const unsigned cardAlpha = static_cast<unsigned>(fade * 242.0f);
            const unsigned textAlpha = static_cast<unsigned>(fade * 255.0f);

            const wchar_t* title = i18n::tr(L"ok-ap 已在托盘就绪");
            const wchar_t* sub = i18n::tr(L"点击 ^ 展开，可拖到任务栏固定");
            const int titleW = ui::textWidth(titleFont, title);
            const int subW = ui::textWidth(subFont, sub);
            const int iconBox = static_cast<int>(std::lround(26.0f * scale));
            const int padX = static_cast<int>(std::lround(12.0f * scale));
            const int padY = static_cast<int>(std::lround(9.0f * scale));
            const int cardW = std::min(bw - 12, padX * 2 + iconBox + std::max(titleW, subW) + static_cast<int>(8 * scale));
            const int cardH = static_cast<int>(std::lround(46.0f * scale));

            const float bob = std::sin(static_cast<float>(elapsed) * 0.005f) * 2.5f * scale;
            const int cardLeft = std::clamp(static_cast<int>(std::lround(rcx)) - cardW / 2, 4, bw - cardW - 4);
            const int anchorTopLocal = (anchor.bottom > anchor.top)
                ? static_cast<int>(anchor.top - by)
                : static_cast<int>(std::lround(rcy - 16.0f * scale));
            const int cardTop = std::max(4, anchorTopLocal - cardH - static_cast<int>(std::lround(12.0f * scale + bob)));
            const RECT cardRect{cardLeft, cardTop, cardLeft + cardW, cardTop + cardH};

            const COLORREF cardBg = surfaceColor(palette);
            const COLORREF border = palette.highContrast ? inkColor(palette) : palette.edge;
            canvas.fillRound(cardRect, 9.0f * scale, cardBg, cardAlpha);
            canvas.strokeRound(cardRect, 9.0f * scale, 1.0f * scale, border, cardAlpha);

            // Pointer notch toward ^
            const float px = std::clamp(rcx, static_cast<float>(cardLeft + 14.0f * scale), static_cast<float>(cardRect.right - 14.0f * scale));
            const float py = static_cast<float>(cardRect.bottom);
            canvas.line(px - 5.0f * scale, py, px, py + 5.0f * scale, 1.4f * scale, border, cardAlpha);
            canvas.line(px + 5.0f * scale, py, px, py + 5.0f * scale, 1.4f * scale, border, cardAlpha);

            // Icon badge on left
            const float icx = cardLeft + padX + 9.0f * scale;
            const float icy = (cardRect.top + cardRect.bottom) * 0.5f;
            drawSoftGlow(canvas, icx, icy, 13.0f * scale, accent, static_cast<unsigned>(fade * 80.0f));
            drawSpriteCircle(canvas, sprite, icx, icy, 9.0f * scale, textAlpha);

            // Texts
            const int tx = cardLeft + padX + iconBox;
            const RECT rTitle{tx, cardTop + padY - static_cast<int>(2 * scale), cardRect.right - padX, cardTop + cardH / 2 + static_cast<int>(1 * scale)};
            const RECT rSub{tx, cardTop + cardH / 2 - static_cast<int>(1 * scale), cardRect.right - padX, cardRect.bottom - padY + static_cast<int>(2 * scale)};
            canvas.text(rTitle, title, titleFont, inkColor(palette), DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX, textAlpha);
            canvas.text(rSub, sub, subFont, mutedColor(palette), DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX, textAlpha);
        }

        presentSurface(bx, by, bw, bh);
    }

    // Stored in ULONGLONG member because stepFlying/stepArriving use phaseStart_
    ULONGLONG phaseStart_{};
};

GuideState g_guide;

LRESULT CALLBACK guideProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_TIMER && w == kFrameTimer) {
        const ULONGLONG now = GetTickCount64();
        if (g_guide.phase == Phase::flying) g_guide.stepFlying(now);
        else if (g_guide.phase == Phase::arriving) g_guide.stepArriving(now);
        else g_guide.closeWindow();
        return 0;
    }
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_DESTROY) {
        KillTimer(hwnd, kFrameTimer);
        if (g_guide.hwnd == hwnd) g_guide.hwnd = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

} // namespace

void showTrayGuide(HWND owner, HICON icon, POINT startCursor, const TrayGuideTarget& target,
                   TrayGuideMode mode, bool showCallout, TrayGuideArrived onArrived, void* context) {
    hideTrayGuide();

    const auto colors = menu::palette();
    if (!animationsAllowed(colors)) {
        if (onArrived) onArrived(context);
        return;
    }

    WNDCLASSW wc{};
    wc.lpfnWndProc = guideProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kGuideClass;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        if (onArrived) onArrived(context);
        return;
    }

    g_guide.owner = owner;
    g_guide.mode = mode;
    g_guide.palette = colors;
    g_guide.sprite = extractIconSprite(icon);
    g_guide.anchor = target.anchor;
    g_guide.inOverflow = target.inOverflow;
    g_guide.showCallout = showCallout;
    g_guide.calloutDismissed = false;
    g_guide.arrivedNotified = false;
    g_guide.onArrived = onArrived;
    g_guide.onArrivedCtx = context;

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    HMONITOR mon = MonitorFromPoint(target.center, MONITOR_DEFAULTTONEAREST);
    if (GetMonitorInfoW(mon, &mi)) g_guide.workArea = mi.rcWork;
    else g_guide.workArea = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};

    const UINT dpi = owner ? GetDpiForWindow(owner) : GetDpiForSystem();
    g_guide.dpi = dpi ? dpi : 96u;
    g_guide.scale = static_cast<float>(g_guide.dpi) / 96.0f;

    PointF endPt{static_cast<float>(target.center.x), static_cast<float>(target.center.y)};
    PointF startPt{static_cast<float>(startCursor.x), static_cast<float>(startCursor.y)};
    const float dx = endPt.x - startPt.x;
    const float dy = endPt.y - startPt.y;
    float dist = std::hypot(dx, dy);
    if (dist < 16.0f * g_guide.scale) {
        startPt.x = endPt.x - 36.0f * g_guide.scale;
        startPt.y = endPt.y - 44.0f * g_guide.scale;
        dist = std::hypot(endPt.x - startPt.x, endPt.y - startPt.y);
    }

    g_guide.start = startPt;
    g_guide.end = endPt;
    g_guide.flightDist = dist;
    g_guide.flyMs = static_cast<ULONGLONG>(std::clamp(340.0f + (dist / g_guide.scale) * 0.14f, 360.0f, 620.0f));
    const float arcLift = std::clamp(dist * 0.18f, 32.0f * g_guide.scale, 150.0f * g_guide.scale);
    g_guide.ctrl = {
        (startPt.x + endPt.x) * 0.5f + (startPt.x < endPt.x ? 28.0f : -28.0f) * g_guide.scale,
        std::min(startPt.y, endPt.y) - arcLift
    };

    const DWORD exStyle = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT;
    g_guide.hwnd = CreateWindowExW(exStyle, kGuideClass, L"", WS_POPUP, 0, 0, 1, 1,
                                   nullptr, nullptr, wc.hInstance, nullptr);
    if (!g_guide.hwnd) {
        g_guide.resetResources();
        if (onArrived) onArrived(context);
        return;
    }

    g_guide.phase = Phase::flying;
    g_guide.phaseStart_ = GetTickCount64();
    ShowWindow(g_guide.hwnd, SW_SHOWNOACTIVATE);
    g_guide.stepFlying(g_guide.phaseStart_);
    if (g_guide.hwnd && !SetTimer(g_guide.hwnd, kFrameTimer, kFrameIntervalMs, nullptr)) {
        g_guide.fireArrivedCallback();
        g_guide.closeWindow();
    }
}

void dismissTrayGuideCallout() {
    if (g_guide.phase == Phase::arriving && g_guide.showCallout && !g_guide.calloutDismissed) {
        g_guide.calloutDismissed = true;
    }
}

void hideTrayGuide() {
    g_guide.closeWindow();
}

bool trayGuideActive() {
    return g_guide.hwnd != nullptr && g_guide.phase != Phase::idle;
}

} // namespace lite
