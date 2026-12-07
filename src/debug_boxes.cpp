#include "debug_boxes.h"
#include "ui_canvas.h"

#include <algorithm>
#include <cmath>

namespace lite {
namespace {

constexpr UINT_PTR kArTimer = 1;
constexpr ULONGLONG kReticleMs = 340;
constexpr ULONGLONG kSkipMs = 540;
constexpr float kTwoPi = 6.283185307f;
constexpr float kHalfPi = 1.570796327f;

float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }
float easeOutCubic(float t) { const float u = 1.0f - clamp01(t); return 1.0f - u * u * u; }

COLORREF blendWhite(COLORREF c, float t) {
    const float k = clamp01(t);
    auto ch = [k](BYTE a) -> BYTE { return static_cast<BYTE>(std::lround(a + (255.0f - a) * k)); };
    return RGB(ch(GetRValue(c)), ch(GetGValue(c)), ch(GetBValue(c)));
}

void drawCornerBrackets(ui::Canvas& c, float left, float top, float right, float bottom,
                        float leg, float weight, COLORREF color, unsigned alpha) {
    const float lx = std::min(leg, (right - left) * 0.4f);
    const float ly = std::min(leg, (bottom - top) * 0.4f);
    // Top-left ⌜
    c.line(left, top + ly, left, top, weight, color, alpha);
    c.line(left, top, left + lx, top, weight, color, alpha);
    // Top-right ⌝
    c.line(right - lx, top, right, top, weight, color, alpha);
    c.line(right, top, right, top + ly, weight, color, alpha);
    // Bottom-right ⌟
    c.line(right, bottom - ly, right, bottom, weight, color, alpha);
    c.line(right, bottom, right - lx, bottom, weight, color, alpha);
    // Bottom-left ⌞
    c.line(left + lx, bottom, left, bottom, weight, color, alpha);
    c.line(left, bottom, left, bottom - ly, weight, color, alpha);
}

void drawRotatedBrackets(ui::Canvas& c, float cx, float cy, float radius, float angleRad,
                         float leg, float weight, COLORREF color, unsigned alpha) {
    for (int corner = 0; corner < 4; ++corner) {
        const float a = angleRad + corner * kHalfPi;
        const float cs = std::cos(a), sn = std::sin(a);
        auto rot = [&](float px, float py, float& ox, float& oy) {
            ox = cx + px * cs - py * sn;
            oy = cy + px * sn + py * cs;
        };
        float x0{}, y0{}, x1{}, y1{}, x2{}, y2{};
        rot(radius - leg, -radius, x0, y0);
        rot(radius, -radius, x1, y1);
        rot(radius, -radius + leg, x2, y2);
        c.line(x0, y0, x1, y1, weight, color, alpha);
        c.line(x1, y1, x2, y2, weight, color, alpha);
    }
}

} // namespace

void DebugBoxes::clear() {
    if (window_) {
        KillTimer(window_, kArTimer);
        DestroyWindow(window_);
    }
    window_ = nullptr;
    borders_.clear();
    reticles_.clear();
    skips_.clear();
    bounds_ = {};
}

bool DebugBoxes::ensureWindow(HWND owner) {
    if (window_) return true;
    WNDCLASSW cls{};
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpfnWndProc = proc;
    cls.lpszClassName = L"OkApDetectionOutlines";
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    window_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_LAYERED,
                              cls.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, owner, nullptr, cls.hInstance, this);
    return window_ != nullptr;
}

void DebugBoxes::syncTimer() {
    if (!window_) return;
    if (!reticles_.empty() || !skips_.empty()) {
        SetTimer(window_, kArTimer, 16, nullptr);
    } else {
        KillTimer(window_, kArTimer);
    }
}

void DebugBoxes::show(HWND owner, const ScreenReader& screen, const std::vector<DebugBox>& boxes) {
    if (boxes.empty() || !screen.stillCurrent()) {
        if (borders_.empty()) return;
        borders_.clear();
        if (reticles_.empty() && skips_.empty()) clear();
        else updateWindowAndPaint();
        return;
    }
    std::vector<Border> next;
    next.reserve(boxes.size());
    for (const auto& box : boxes) {
        RECT area = screen.screenRect(box.rect);
        if (IsRectEmpty(&area)) continue;
        InflateRect(&area, 2, 2);
        next.push_back({area, box.color});
    }
    if (next.empty()) {
        borders_.clear();
        if (reticles_.empty() && skips_.empty()) clear();
        else updateWindowAndPaint();
        return;
    }
    if (window_ && next.size() == borders_.size() && reticles_.empty() && skips_.empty()) {
        bool same = true;
        for (std::size_t i = 0; i < next.size(); ++i)
            if (!EqualRect(&next[i].area, &borders_[i].area) || next[i].color != borders_[i].color) { same = false; break; }
        if (same) return;
    }
    if (!ensureWindow(owner)) return;
    borders_.swap(next);
    updateWindowAndPaint();
}

void DebugBoxes::pulseLockOn(HWND owner, POINT screenPt, COLORREF color) {
    if (!ensureWindow(owner)) return;
    ReticleBurst burst{};
    burst.pt = screenPt;
    burst.color = color;
    burst.start = GetTickCount64();
    for (int i = 0; i < 6; ++i) {
        const float a = (static_cast<float>(i) / 6.0f) * kTwoPi + 0.35f;
        const float sp = 24.0f + (i % 3) * 8.0f;
        burst.vx[static_cast<std::size_t>(i)] = std::cos(a) * sp;
        burst.vy[static_cast<std::size_t>(i)] = std::sin(a) * sp;
    }
    if (reticles_.size() >= 4) reticles_.erase(reticles_.begin());
    reticles_.push_back(burst);
    syncTimer();
    updateWindowAndPaint();
}

void DebugBoxes::pulseFiltered(HWND owner, POINT screenPt) {
    if (!ensureWindow(owner)) return;
    if (skips_.size() >= 4) skips_.erase(skips_.begin());
    skips_.push_back({screenPt, GetTickCount64()});
    syncTimer();
    updateWindowAndPaint();
}

void DebugBoxes::updateWindowAndPaint() {
    if (!window_) return;
    const ULONGLONG now = GetTickCount64();
    reticles_.erase(std::remove_if(reticles_.begin(), reticles_.end(), [&](const ReticleBurst& b) {
        return now < b.start || (now - b.start) >= kReticleMs;
    }), reticles_.end());
    skips_.erase(std::remove_if(skips_.begin(), skips_.end(), [&](const SkipMark& s) {
        return now < s.start || (now - s.start) >= kSkipMs;
    }), skips_.end());

    if (borders_.empty() && reticles_.empty() && skips_.empty()) {
        clear();
        return;
    }

    const UINT dpi = GetDpiForWindow(window_) ? GetDpiForWindow(window_) : 96u;
    const float sc = static_cast<float>(dpi) / 96.0f;
    const int padRet = static_cast<int>(std::ceil(44.0f * sc));
    const int padSkip = static_cast<int>(std::ceil(24.0f * sc));

    RECT nextBounds{};
    bool hasBounds = false;
    auto merge = [&](RECT r) {
        if (!hasBounds) { nextBounds = r; hasBounds = true; }
        else UnionRect(&nextBounds, &nextBounds, &r);
    };
    for (const auto& b : borders_) {
        RECT r = b.area;
        InflateRect(&r, static_cast<int>(std::ceil(4.0f * sc)), static_cast<int>(std::ceil(4.0f * sc)));
        merge(r);
    }
    for (const auto& rt : reticles_) {
        merge({rt.pt.x - padRet, rt.pt.y - padRet, rt.pt.x + padRet, rt.pt.y + padRet});
    }
    for (const auto& sk : skips_) {
        merge({sk.pt.x - padSkip, sk.pt.y - padSkip, sk.pt.x + padSkip, sk.pt.y + padSkip});
    }
    if (!hasBounds || IsRectEmpty(&nextBounds)) {
        clear();
        return;
    }

    const int w = std::clamp<int>(nextBounds.right - nextBounds.left, 1, 2048);
    const int h = std::clamp<int>(nextBounds.bottom - nextBounds.top, 1, 2048);
    bounds_ = {nextBounds.left, nextBounds.top, nextBounds.left + w, nextBounds.top + h};

    HDC screenDc = GetDC(nullptr);
    if (!screenDc) return;
    ui::Dib dib(screenDc, w, h);
    ReleaseDC(nullptr, screenDc);
    if (!dib.pixels) return;

    ui::Canvas c(dib.dc, dib.pixels, w, h);
    c.setClip({0, 0, w, h});
    c.clear(0);

    // 1. Live detection anchors: subtle corner ticks for large ROI, glowing astral brackets for targets
    for (const auto& b : borders_) {
        const float l = static_cast<float>(b.area.left - bounds_.left);
        const float t = static_cast<float>(b.area.top - bounds_.top);
        const float r = static_cast<float>(b.area.right - bounds_.left);
        const float bt = static_cast<float>(b.area.bottom - bounds_.top);
        const bool isLargeRoi = (r - l) > 140.0f * sc && (bt - t) > 140.0f * sc;
        if (isLargeRoi) {
            drawCornerBrackets(c, l, t, r, bt, 10.0f * sc, 1.3f * sc, b.color, 95);
        } else {
            drawCornerBrackets(c, l, t, r, bt, 7.5f * sc, 2.8f * sc, b.color, 55);
            drawCornerBrackets(c, l, t, r, bt, 7.5f * sc, 1.5f * sc, blendWhite(b.color, 0.35f), 235);
        }
    }

    // 2. Transient Diegetic Star-Link AR Reticle Bursts (45° -> 0° converging brackets + stardust)
    for (const auto& rt : reticles_) {
        const float e = static_cast<float>(now - rt.start);
        const float lockT = easeOutCubic(clamp01(e / 120.0f));
        const float fadeT = e < 140.0f ? 1.0f : (1.0f - clamp01((e - 140.0f) / 200.0f));
        const float cx = static_cast<float>(rt.pt.x - bounds_.left);
        const float cy = static_cast<float>(rt.pt.y - bounds_.top);
        const float radius = (26.0f - 14.0f * lockT) * sc;
        const float angle = (0.78539816f) * (1.0f - lockT);

        if (e >= 95.0f && e < 300.0f) {
            const float ep = (e - 95.0f) / 205.0f;
            const float ringR = (11.0f + easeOutCubic(ep) * 18.0f) * sc;
            const RECT ringRc{
                static_cast<LONG>(std::lround(cx - ringR)), static_cast<LONG>(std::lround(cy - ringR)),
                static_cast<LONG>(std::lround(cx + ringR)), static_cast<LONG>(std::lround(cy + ringR))
            };
            c.strokeRound(ringRc, ringR, 1.1f * sc, rt.color, static_cast<unsigned>(std::lround((1.0f - ep) * 160.0f)));
        }
        if (fadeT > 0.02f) {
            const unsigned ba = static_cast<unsigned>(std::lround(240.0f * fadeT));
            drawRotatedBrackets(c, cx, cy, radius, angle, 6.2f * sc, 1.6f * sc, blendWhite(rt.color, 0.45f), ba);
            if (e >= 90.0f && e <= 185.0f) {
                const float sp = 1.0f - std::abs(e - 135.0f) / 50.0f;
                const unsigned sa = static_cast<unsigned>(std::lround(clamp01(sp) * 235.0f));
                c.line(cx - 5.5f * sc, cy, cx + 5.5f * sc, cy, 1.2f * sc, RGB(255, 255, 255), sa);
                c.line(cx, cy - 5.5f * sc, cx, cy + 5.5f * sc, 1.2f * sc, RGB(255, 255, 255), sa);
            }
        }
        if (e >= 95.0f) {
            const float pt = clamp01((e - 95.0f) / 245.0f);
            const float ep = easeOutCubic(pt);
            const float pa = 1.0f - pt;
            const unsigned ma = static_cast<unsigned>(std::lround(220.0f * pa));
            for (std::size_t i = 0; i < 6; ++i) {
                const float mx = cx + rt.vx[i] * ep * sc * 0.72f;
                const float my = cy + rt.vy[i] * ep * sc * 0.72f;
                c.fillCircle(mx, my, std::max(0.8f, 1.9f * pa * sc), blendWhite(rt.color, 0.3f), ma);
            }
        }
    }

    // 3. Transient Restrained Amber Skip Micro-Marks (×)
    for (const auto& sk : skips_) {
        const float p = clamp01(static_cast<float>(now - sk.start) / static_cast<float>(kSkipMs));
        const float a = p < 0.18f ? (p / 0.18f) : (1.0f - (p - 0.18f) / 0.82f);
        const unsigned sa = static_cast<unsigned>(std::lround(clamp01(a) * 225.0f));
        const float cx = static_cast<float>(sk.pt.x - bounds_.left);
        const float cy = static_cast<float>(sk.pt.y - bounds_.top) - easeOutCubic(p) * 10.0f * sc;
        const float r = 4.6f * sc;
        const COLORREF amber = RGB(242, 180, 90);
        c.line(cx - r, cy - r, cx + r, cy + r, 1.6f * sc, amber, sa);
        c.line(cx + r, cy - r, cx - r, cy + r, 1.6f * sc, amber, sa);
    }

    c.clearClip();
    GdiFlush();

    POINT dst{bounds_.left, bounds_.top}, src{0, 0};
    SIZE size{w, h};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(window_, nullptr, &dst, &size, dib.dc, &src, 0, &blend, ULW_ALPHA);
    SetWindowPos(window_, HWND_TOPMOST, bounds_.left, bounds_.top, w, h, SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOREDRAW);
    syncTimer();
}

LRESULT CALLBACK DebugBoxes::proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE)
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (message == WM_ERASEBKGND) return TRUE;
    if (message == WM_TIMER && w == kArTimer) {
        if (auto* self = reinterpret_cast<DebugBoxes*>(GetWindowLongPtrW(window, GWLP_USERDATA))) {
            self->updateWindowAndPaint();
        }
        return 0;
    }
    return DefWindowProcW(window, message, w, l);
}

} // namespace lite
