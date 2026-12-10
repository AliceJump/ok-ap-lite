#include "game_overlay.h"
#include "ambient_colors.h"
#include "i18n/text.h"
#include "components/features.h"
#include "option_editor.h"
#include "overlay_items.h"
#include "menu_tip.h"
#include "menu_surface.h"
#include "theme_config.h"
#include "ui_canvas.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <dwmapi.h>
#ifdef small
#undef small
#endif
#include <iterator>
#include <new>
#include <string>
#include <unordered_set>
#include <windowsx.h>

namespace lite {
namespace {
constexpr wchar_t editorClass[] = L"OkApGameEditor", hudClass[] = L"OkApGameHud";
constexpr int lockId = 401, pauseId = 402, closeId = 403, headerLockId = 405;
constexpr int topBarHeight = 30, rotaryBarTop = 0, rotaryBarBottom = 30, headHeight = 30;
constexpr int rowHeight = 26, footerHeight = 30;
constexpr int headerActionsWidth = 40;
constexpr int capsuleHeight = 24;
constexpr int taskCount = static_cast<int>(std::size(trayTasks));
constexpr UINT repaint = WM_APP + 1, reflow = WM_APP + 2;
constexpr UINT_PTR animTimerId = 7, idleTimerId = 8;
constexpr UINT_PTR helpTimerId = 9, expireHelpTimerId = 10, submenuTimerId = 11, leaveTimerId = 12;
constexpr UINT_PTR hudRotaryHoverTimer = 13, hudRotaryLeaveTimer = 14, hudRotaryDwellTimer = 15;
constexpr ULONGLONG expandMs = 180, collapseMs = 150, widthMs = 160, nameInMs = 400;
constexpr ULONGLONG pulseMs = 600, hoverMs = 80, idleDimMs = 600;
constexpr double twoPi = 6.283185307179586;

bool gameArea(HWND game, RECT& r) {
    POINT origin{};
    if (!game || !IsWindowVisible(game) || IsIconic(game) || !GetClientRect(game, &r) ||
        IsRectEmpty(&r) || !ClientToScreen(game, &origin)) return false;
    OffsetRect(&r, origin.x, origin.y);
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    RECT visible{};
    if (GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &monitor)) {
        if (!IntersectRect(&visible, &monitor.rcWork, &r)) return false;
        r = visible;
    }
    return true;
}

const TaskEntry* taskFor(int id) {
    for (const auto& t : trayTasks) if (t.id == id) return &t;
    return nullptr;
}

bool animationsAllowed(bool highContrast) {
    if (highContrast) return false;
    static thread_local ULONGLONG lastTick = 0;
    static thread_local bool valid = false;
    static thread_local bool cached = true;
    const ULONGLONG now = GetTickCount64();
    if (!valid || now < lastTick || now - lastTick >= 250) {
        BOOL enabled = TRUE;
        cached = SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) && enabled;
        lastTick = now;
        valid = true;
    }
    return cached;
}

float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }
float easeOutCubic(float t) { const float u = 1.0f - clamp01(t); return 1.0f - u * u * u; }
float easeOutBack(float t) {
    const float u = clamp01(t) - 1.0f;
    return 1.0f + 2.2f * u * u * u + 1.2f * u * u;
}

COLORREF lerpColor(COLORREF a, COLORREF b, float t) {
    const float k = clamp01(t);
    auto ch = [k](BYTE x, BYTE y) {
        return static_cast<BYTE>(std::lround(x + (y - x) * k));
    };
    return RGB(ch(GetRValue(a), GetRValue(b)), ch(GetGValue(a), GetGValue(b)), ch(GetBValue(a), GetBValue(b)));
}

const wchar_t* uiFontFace(int uiLanguage) {
    int lang = uiLanguage;
    if (lang == 1) {
        const LANGID sys = PRIMARYLANGID(GetUserDefaultUILanguage());
        if (sys == LANG_JAPANESE) lang = 4;
        else if (sys == LANG_KOREAN) lang = 5;
        else if (sys == LANG_ENGLISH || sys == LANG_SPANISH) lang = 3;
        else lang = 0;
    }
    switch (lang) {
        case 4: return L"Yu Gothic UI";
        case 5: return L"Malgun Gothic";
        case 3:
        case 6: return L"Segoe UI";
        default: return L"Microsoft YaHei UI";
    }
}

struct Colors {
    COLORREF capsuleBg, panelBg, edge, ink, muted, green, amber, error, accent, onAccent, highlight, hover, warnBtn, warnText;
    COLORREF capInk, capMuted, capEdge, capGreen, capAmber, capError, capAccent;
    unsigned capsuleAlpha, panelAlpha, edgeAlpha, hoverAlpha;
    bool highContrast, lightHud, lightCap;
};

template <typename Proc>
Proc loadProc(HMODULE lib, const char* name) {
    auto address = lib ? GetProcAddress(lib, name) : nullptr;
    Proc proc{};
    static_assert(sizeof(proc) == sizeof(address));
    std::memcpy(&proc, &address, sizeof(proc));
    return proc;
}

struct AccentPolicy {
    int accentState;
    int accentFlags;
    DWORD gradientColor;
    int animationId;
};
struct WindowCompAttrData {
    DWORD attrib;
    void* pvData;
    SIZE_T cbData;
};
using SetCompAttrFn = BOOL(WINAPI*)(HWND, WindowCompAttrData*);

struct DwmApi {
    decltype(&DwmIsCompositionEnabled) isCompositionEnabled{};
    decltype(&DwmExtendFrameIntoClientArea) extendFrame{};
    decltype(&DwmSetWindowAttribute) setAttr{};
    decltype(&DwmEnableBlurBehindWindow) enableBlurBehind{};
    SetCompAttrFn setCompAttr{};
};

const DwmApi& dwmApi() {
    static const DwmApi api = [] {
        DwmApi a{};
        if (HMODULE dwm = GetModuleHandleW(L"dwmapi.dll");
            dwm || (dwm = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))) {
            a.isCompositionEnabled = loadProc<decltype(&DwmIsCompositionEnabled)>(dwm, "DwmIsCompositionEnabled");
            a.extendFrame = loadProc<decltype(&DwmExtendFrameIntoClientArea)>(dwm, "DwmExtendFrameIntoClientArea");
            a.setAttr = loadProc<decltype(&DwmSetWindowAttribute)>(dwm, "DwmSetWindowAttribute");
            a.enableBlurBehind = loadProc<decltype(&DwmEnableBlurBehindWindow)>(dwm, "DwmEnableBlurBehindWindow");
        }
        if (HMODULE user = GetModuleHandleW(L"user32.dll");
            user || (user = LoadLibraryExW(L"user32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))) {
            a.setCompAttr = loadProc<SetCompAttrFn>(user, "SetWindowCompositionAttribute");
        }
        return a;
    }();
    return api;
}

bool isDefaultDesktop() {
    static thread_local HDESK cachedDesk = nullptr;
    static thread_local bool cachedResult = false;
    HDESK desk = GetThreadDesktop(GetCurrentThreadId());
    if (!desk) return false;
    if (desk == cachedDesk) return cachedResult;
    wchar_t name[64]{};
    DWORD needed{};
    cachedResult = GetUserObjectInformationW(desk, UOI_NAME, name, sizeof(name), &needed) &&
                   _wcsicmp(name, L"Default") == 0;
    cachedDesk = desk;
    return cachedResult;
}

struct DwmCompCache {
    ULONGLONG tick{};
    bool valid{};
    bool active{};
};
thread_local DwmCompCache tlDwmCache{};

void invalidateDwmCache() {
    tlDwmCache.valid = false;
}

bool dwmCompositionActive() {
    const ULONGLONG now = GetTickCount64();
    if (!tlDwmCache.valid || now < tlDwmCache.tick || now - tlDwmCache.tick >= 500) {
        BOOL enabled = FALSE;
        const auto& api = dwmApi();
        tlDwmCache.active = api.isCompositionEnabled && SUCCEEDED(api.isCompositionEnabled(&enabled)) && enabled;
        tlDwmCache.tick = now;
        tlDwmCache.valid = true;
    }
    return tlDwmCache.active;
}

bool setWindowBlurPolicy(HWND hwnd, int accentState) {
    const auto& api = dwmApi();
    AccentPolicy acc{accentState, 0, 0, 0};
    WindowCompAttrData data{19, &acc, sizeof(acc)};
    return api.setCompAttr && api.setCompAttr(hwnd, &data) != FALSE;
}

bool configureDwmBlur(HWND hwnd, bool enable, bool& outWin11Rounded) {
    outWin11Rounded = false;
    const auto& api = dwmApi();
    if (!api.extendFrame && !api.setAttr && !api.enableBlurBehind) return false;
    bool ok = false;
    if (enable) {
        MARGINS m{-1, -1, -1, -1};
        if (api.extendFrame && SUCCEEDED(api.extendFrame(hwnd, &m)) && setWindowBlurPolicy(hwnd, 3 /* ACCENT_ENABLE_BLURBEHIND */)) {
            if (api.setAttr) {
                const int round = 2; // DWMWCP_ROUND
                outWin11Rounded = SUCCEEDED(api.setAttr(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof(round)));
                if (outWin11Rounded) {
                    const DWORD noBorder = 0xFFFFFFFEu; // DWMWA_COLOR_NONE
                    api.setAttr(hwnd, 34 /* DWMWA_BORDER_COLOR */, &noBorder, sizeof(noBorder));
                }
            }
            ok = true;
        } else {
            m = {};
            if (api.extendFrame) api.extendFrame(hwnd, &m);
            setWindowBlurPolicy(hwnd, 0);
        }
    } else {
        setWindowBlurPolicy(hwnd, 0);
        MARGINS m{};
        if (api.extendFrame) api.extendFrame(hwnd, &m);
        if (api.enableBlurBehind) {
            DWM_BLURBEHIND bb{};
            bb.dwFlags = DWM_BB_ENABLE;
            bb.fEnable = FALSE;
            api.enableBlurBehind(hwnd, &bb);
        }
        if (api.setAttr) {
            const int defCorner = 0;
            api.setAttr(hwnd, 33, &defCorner, sizeof(defCorner));
        }
        SetWindowRgn(hwnd, nullptr, FALSE);
        ok = true;
    }
    return ok;
}

void resetLayeredMode(HWND hwnd) {
    const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (ex & WS_EX_LAYERED) {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~WS_EX_LAYERED);
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex);
    }
}

void applyWin10BlurRegion(HWND hwnd, int w, int h, float scale) {
    SetWindowRgn(hwnd, nullptr, FALSE);
    const auto& api = dwmApi();
    if (api.enableBlurBehind) {
        const int r2 = std::max(2, static_cast<int>(std::lround(16.0f * scale)));
        HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, r2, r2);
        DWM_BLURBEHIND bb{};
        bb.dwFlags = DWM_BB_ENABLE | DWM_BB_BLURREGION;
        bb.fEnable = TRUE;
        bb.hRgnBlur = rgn;
        api.enableBlurBehind(hwnd, &bb);
        if (rgn && !SetWindowRgn(hwnd, rgn, FALSE)) DeleteObject(rgn);
    }
}

Colors themeColors(const menu::Palette& sysPal, const theme::Config& cfg, bool blurActive = false) {
    if (sysPal.highContrast) {
        const COLORREF win = GetSysColor(COLOR_WINDOW);
        const COLORREF text = GetSysColor(COLOR_WINDOWTEXT);
        const COLORREF hl = GetSysColor(COLOR_HIGHLIGHT);
        const COLORREF hlText = GetSysColor(COLOR_HIGHLIGHTTEXT);
        const COLORREF gray = GetSysColor(COLOR_GRAYTEXT);
        return {win, win, text, text, gray, text, text, hl, hl, hlText, hlText, hl, hl, hlText,
                text, gray, text, text, text, hl, hl,
                255, 255, 255, 255, true, false, false};
    }

    const bool lightHud = cfg.hudTheme == theme::ModeOverride::light ||
                          (cfg.hudTheme == theme::ModeOverride::autoMode && sysPal.light);
    const bool lightCap = (cfg.capsuleTheme == theme::ModeOverride::light);

    auto pick = [](COLORREF ov, COLORREF fb) { return ov != CLR_INVALID ? ov : fb; };
    const auto& hudOv = lightHud ? cfg.light : cfg.dark;
    const auto& capOv = lightCap ? cfg.light : cfg.dark;

    Colors c{};
    c.highContrast = false;
    c.lightHud = lightHud;
    c.lightCap = lightCap;

    if (lightHud) {
        c.panelBg = pick(hudOv.surface, RGB(246, 249, 254));
        c.ink = pick(hudOv.ink, RGB(24, 36, 52));
        c.muted = pick(hudOv.muted, RGB(88, 104, 124));
        c.edge = pick(hudOv.edge, RGB(188, 202, 220));
        c.accent = pick(hudOv.accent, RGB(37, 139, 230));
        c.green = pick(hudOv.ok, RGB(30, 158, 99));
        c.amber = pick(hudOv.warn, RGB(194, 124, 18));
        c.error = pick(hudOv.error, RGB(220, 38, 38));
        c.hover = pick(hudOv.hover, c.accent);
        c.onAccent = RGB(255, 255, 255);
        c.highlight = c.accent;
        c.warnBtn = RGB(242, 180, 90);
        c.warnText = RGB(30, 20, 4);
        c.panelAlpha = 244;
        c.edgeAlpha = 225;
        c.hoverAlpha = hudOv.hover != CLR_INVALID ? 165u : 30u;
    } else {
        c.panelBg = pick(hudOv.surface, RGB(22, 26, 34));
        c.ink = pick(hudOv.ink, RGB(237, 242, 249));
        c.muted = pick(hudOv.muted, RGB(154, 169, 190));
        c.edge = pick(hudOv.edge, RGB(255, 255, 255));
        c.accent = pick(hudOv.accent, RGB(63, 169, 245));
        c.green = pick(hudOv.ok, RGB(91, 214, 154));
        c.amber = pick(hudOv.warn, RGB(242, 180, 90));
        c.error = pick(hudOv.error, RGB(248, 113, 113));
        c.hover = pick(hudOv.hover, RGB(255, 255, 255));
        c.onAccent = RGB(6, 19, 31);
        c.highlight = RGB(127, 208, 255);
        c.warnBtn = RGB(242, 180, 90);
        c.warnText = RGB(30, 20, 4);
        c.panelAlpha = 232;
        c.edgeAlpha = hudOv.edge != CLR_INVALID ? 220u : 24u;
        c.hoverAlpha = hudOv.hover != CLR_INVALID ? 165u : 22u;
    }

    if (lightCap) {
        c.capsuleBg = pick(capOv.surface, RGB(244, 248, 254));
        c.capsuleAlpha = cfg.capsuleTintAlpha >= 0
            ? static_cast<unsigned>(std::clamp(cfg.capsuleTintAlpha, 0, 255))
            : (blurActive ? 68u : 176u);
        c.capInk = pick(capOv.ink, RGB(24, 36, 52));
        c.capMuted = pick(capOv.muted, RGB(92, 108, 128));
        c.capEdge = pick(capOv.edge, RGB(176, 190, 208));
        c.capGreen = pick(capOv.ok, RGB(30, 158, 99));
        c.capAmber = pick(capOv.warn, RGB(194, 124, 18));
        c.capError = pick(capOv.error, RGB(220, 38, 38));
        c.capAccent = pick(capOv.accent, RGB(37, 139, 230));
    } else {
        c.capsuleBg = pick(capOv.surface, RGB(14, 18, 26));
        c.capsuleAlpha = cfg.capsuleTintAlpha >= 0
            ? static_cast<unsigned>(std::clamp(cfg.capsuleTintAlpha, 0, 255))
            : (blurActive ? 56u : 164u);
        c.capInk = pick(capOv.ink, RGB(244, 247, 252));
        c.capMuted = pick(capOv.muted, RGB(166, 180, 200));
        c.capEdge = pick(capOv.edge, RGB(148, 166, 190));
        c.capGreen = pick(capOv.ok, RGB(91, 214, 154));
        c.capAmber = pick(capOv.warn, RGB(242, 180, 90));
        c.capError = pick(capOv.error, RGB(248, 113, 113));
        c.capAccent = pick(capOv.accent, RGB(63, 169, 245));
    }
    return c;
}

menu::Palette toMenuPalette(const Colors& col, const menu::Palette& sysPal, const theme::Config& cfg) {
    if (col.highContrast) return sysPal;
    if (sysPal.light == col.lightHud) return sysPal;
    menu::Palette p = col.lightHud
        ? menu::Palette{RGB(245, 248, 253), RGB(26, 38, 53), RGB(205, 214, 228), RGB(220, 228, 240),
                        RGB(88, 104, 124), false, true, sysPal.transparency,
                        RGB(37, 139, 230), RGB(30, 158, 99), RGB(194, 124, 18), RGB(220, 38, 38), RGB(138, 152, 172)}
        : menu::Palette{RGB(24, 30, 39), RGB(237, 242, 249), RGB(59, 69, 84), RGB(42, 52, 67),
                        RGB(149, 164, 186), false, false, sysPal.transparency,
                        RGB(63, 169, 245), RGB(91, 214, 154), RGB(242, 180, 90), RGB(248, 113, 113), RGB(122, 137, 158)};
    const auto& ov = col.lightHud ? cfg.light : cfg.dark;
    if (ov.surface != CLR_INVALID) p.surface = ov.surface;
    if (ov.ink != CLR_INVALID) p.ink = ov.ink;
    if (ov.edge != CLR_INVALID) p.edge = ov.edge;
    if (ov.hover != CLR_INVALID) p.hover = ov.hover;
    if (ov.muted != CLR_INVALID) p.muted = ov.muted;
    if (ov.accent != CLR_INVALID) p.accent = ov.accent;
    if (ov.ok != CLR_INVALID) p.ok = ov.ok;
    if (ov.warn != CLR_INVALID) p.warn = ov.warn;
    if (ov.error != CLR_INVALID) p.error = ov.error;
    if (ov.idle != CLR_INVALID) p.idle = ov.idle;
    return p;
}

void drawPadlock(ui::Canvas& c, float cx, float cy, float scale, COLORREF color, unsigned alpha) {
    const float bw = 7.4f * scale, bh = 5.4f * scale;
    const RECT body{
        static_cast<LONG>(std::lround(cx - bw * 0.5f)),
        static_cast<LONG>(std::lround(cy - 0.5f * scale)),
        static_cast<LONG>(std::lround(cx + bw * 0.5f)),
        static_cast<LONG>(std::lround(cy - 0.5f * scale + bh))
    };
    c.strokeRound(body, 1.5f * scale, 1.2f * scale, color, alpha);
    const float sx = 2.2f * scale;
    const float syTop = cy - 4.2f * scale, syBot = cy - 0.5f * scale;
    c.line(cx - sx, syBot, cx - sx, syTop + 1.2f * scale, 1.2f * scale, color, alpha);
    c.line(cx + sx, syBot, cx + sx, syTop + 1.2f * scale, 1.2f * scale, color, alpha);
    c.line(cx - sx, syTop + 1.2f * scale, cx, syTop, 1.2f * scale, color, alpha);
    c.line(cx, syTop, cx + sx, syTop + 1.2f * scale, 1.2f * scale, color, alpha);
}

void drawPauseBars(ui::Canvas& c, float cx, float cy, float scale, COLORREF color, unsigned alpha) {
    const float barW = 1.8f * scale, barH = 6.5f * scale, gap = 2.0f * scale;
    const float top = cy - barH * 0.5f;
    c.line(cx - gap * 0.5f - barW * 0.5f, top, cx - gap * 0.5f - barW * 0.5f, top + barH, barW, color, alpha);
    c.line(cx + gap * 0.5f + barW * 0.5f, top, cx + gap * 0.5f + barW * 0.5f, top + barH, barW, color, alpha);
}

void drawPlayTri(ui::Canvas& c, float cx, float cy, float scale, COLORREF color, unsigned alpha) {
    const float lx = cx - 2.2f * scale, rx = cx + 2.8f * scale, h = 3.2f * scale;
    c.line(lx, cy - h, rx, cy, 1.3f * scale, color, alpha);
    c.line(rx, cy, lx, cy + h, 1.3f * scale, color, alpha);
    c.line(lx, cy + h, lx, cy - h, 1.3f * scale, color, alpha);
}

void drawCheckbox(ui::Canvas& c, float cx, float cy, float scale, bool on, const Colors& col, unsigned alpha,
                  float fillT = 1.0f) {
    const float half = 5.5f * scale;
    const RECT box{
        static_cast<LONG>(std::lround(cx - half)),
        static_cast<LONG>(std::lround(cy - half)),
        static_cast<LONG>(std::lround(cx + half)),
        static_cast<LONG>(std::lround(cy + half))
    };
    if (on) {
        const float ft = clamp01(fillT);
        c.fillRound(box, 3.0f * scale, col.accent, alpha);
        const float p1 = clamp01(ft / 0.45f);
        const float p2 = clamp01((ft - 0.38f) / 0.62f);
        const float ax = cx - 2.9f * scale, ay = cy + 0.1f * scale;
        const float mx = cx - 0.7f * scale, my = cy + 2.3f * scale;
        const float bx = cx + 3.1f * scale, by = cy - 2.2f * scale;
        if (p1 > 0.01f) {
            c.line(ax, ay, ax + (mx - ax) * p1, ay + (my - ay) * p1, 1.4f * scale, col.onAccent, alpha);
        }
        if (p2 > 0.01f) {
            c.line(mx, my, mx + (bx - mx) * p2, my + (by - my) * p2, 1.4f * scale, col.onAccent, alpha);
        }
    } else {
        c.strokeRound(box, 3.0f * scale, 1.2f * scale, col.muted, alpha);
    }
}

void pillPerimeterPoint(float left, float top, float right, float bottom, float r, float u, float& x, float& y) {
    constexpr float halfPi = 1.57079632679f;
    u = u - std::floor(u);
    const float w = std::max(1.0f, right - left);
    const float h = std::max(1.0f, bottom - top);
    const float rr = std::clamp(r, 0.5f, std::min(w, h) * 0.5f);
    const float topLen = std::max(0.0f, w - 2.0f * rr);
    const float sideLen = std::max(0.0f, h - 2.0f * rr);
    const float arcLen = halfPi * rr;
    const float perim = std::max(1.0f, 2.0f * topLen + 2.0f * sideLen + 4.0f * arcLen);
    float d = u * perim;

    if (d < topLen) { x = left + rr + d; y = top; return; }
    d -= topLen;
    if (d < arcLen) {
        const float a = -halfPi + (d / rr);
        x = right - rr + rr * std::cos(a);
        y = top + rr + rr * std::sin(a);
        return;
    }
    d -= arcLen;
    if (d < sideLen) { x = right; y = top + rr + d; return; }
    d -= sideLen;
    if (d < arcLen) {
        const float a = d / rr;
        x = right - rr + rr * std::cos(a);
        y = bottom - rr + rr * std::sin(a);
        return;
    }
    d -= arcLen;
    if (d < topLen) { x = right - rr - d; y = bottom; return; }
    d -= topLen;
    if (d < arcLen) {
        const float a = halfPi + (d / rr);
        x = left + rr + rr * std::cos(a);
        y = bottom - rr + rr * std::sin(a);
        return;
    }
    d -= arcLen;
    if (d < sideLen) { x = left; y = bottom - rr - d; return; }
    d -= sideLen;
    const float a = 2.0f * halfPi + (d / std::max(0.5f, rr));
    x = left + rr + rr * std::cos(a);
    y = top + rr + rr * std::sin(a);
}

void paintComet(ui::Canvas& c, float left, float top, float right, float bottom, float radius, float headU,
                float tailFraction, COLORREF headCol, COLORREF tailCol, float width, unsigned baseAlpha,
                unsigned darkRimAlpha = 0) {
    constexpr int segs = 22;
    for (int i = 0; i < segs; ++i) {
        const float t0 = static_cast<float>(i) / static_cast<float>(segs);
        const float t1 = static_cast<float>(i + 1) / static_cast<float>(segs);
        const float u0 = headU - t0 * tailFraction;
        const float u1 = headU - t1 * tailFraction;
        float x0{}, y0{}, x1{}, y1{};
        pillPerimeterPoint(left, top, right, bottom, radius, u0, x0, y0);
        pillPerimeterPoint(left, top, right, bottom, radius, u1, x1, y1);
        const float fade = (1.0f - t0);
        if (darkRimAlpha > 2) {
            const unsigned da = static_cast<unsigned>(std::lround(darkRimAlpha * fade * fade));
            if (da > 2) c.line(x0, y0, x1, y1, width * (0.45f + 0.55f * fade) + 1.6f, RGB(8, 13, 24), da);
        }
        const unsigned a = static_cast<unsigned>(std::lround(baseAlpha * fade * fade));
        if (a > 2) c.line(x0, y0, x1, y1, width * (0.45f + 0.55f * fade), lerpColor(headCol, tailCol, t0), a);
    }
}

float pillSignedDist(float x, float y, const RECT& r, float radius) {
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    const float hx = std::max(1.0f, (r.right - r.left) * 0.5f - radius);
    const float hy = std::max(1.0f, (r.bottom - r.top) * 0.5f - radius);
    const float qx = std::abs(x - cx) - hx;
    const float qy = std::abs(y - cy) - hy;
    return std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - radius;
}

} // namespace

struct GameOverlay::View {
    HWND owner{}, game{}, window{}, hot{};
    bool editing{}, paused{}, lockKey{}, pauseKey{}, dragging{}, dirty{};
    bool highContrast{}, keyboard{};
    TaskSwitches tasks{};
    TaskOptions options{};
    std::vector<overlay::Entry> entries;
    PanelPage page = PanelPage::triggers;
    PanelCommands commands{};
    std::wstring contextualHelp;
    menu::HoverTip help;
    mutable std::unordered_set<int> squeezedRows;
    menu::RotaryState hudRotary{};
    int hudClickZone{};
    bool hudPressedExpanded{};
    menu::SpringPill editorPill{};
    ULONGLONG hudPageSlideStart{};
    ULONGLONG hudCrownSparkStart{};
    int hudPageSlideDir{1};
    bool hudMouseActive{};
    ULONGLONG lastMoveRepaintTick{};
    bool hudHeaderDragArmed{};
    POINT hudHeaderDragStart{};
    mutable std::unique_ptr<ui::Dib> rotaryTile;
    std::wstring activeThemePack;
    theme::ModeOverride activeHudTheme{theme::ModeOverride::autoMode};
    static bool hasOptions(const overlay::Entry& e) {
        return e.group != TaskGroup::none || panel::compactManager(e.id);
    }
    int baseHeight() const {
        const int count = entries.empty()
            ? static_cast<int>(overlay::pageEntries(page).size())
            : static_cast<int>(entries.size());
        return headHeight + 3 + count * rowHeight + 3 + footerHeight;
    }
    const overlay::Entry* entryFor(int id, bool expander = false) const {
        for (const auto& e : entries)
            if (expander ? (hasOptions(e) && overlay::expanderId(e) == id) : e.id == id)
                return &e;
        return nullptr;
    }
    bool disabled(const overlay::Entry& entry) const {
        if (checked(entry.id))
            return false;
        return components::missingRow(entry.id, options, commands) ||
               (entry.kind == overlay::Kind::daily && commands.runningOneTime);
    }
    OverlayPosition* saved{};
    const bool* positionSaveFailed{};
    const bool* settingsSaveFailed{};
    const std::wstring* status{};
    HFONT normal{}, heading{}, smallFont{};
    WNDPROC standardButton{};
    menu::FrameBuffer frame;
    RECT work{};

    int dpi = 96, scroll{}, maxScroll{};
    mutable int cachedEditorWidth{};
    mutable unsigned widthGeneration{};
    unsigned shownGeneration{};

    // Morph and animation state
    bool morphActive{};
    RECT morphFrom{};
    RECT targetShape{};
    ULONGLONG morphStart{};

    int curCapW{}, fromCapW{}, toCapW{};
    ULONGLONG capWidthStart{};
    bool capWidthAnim{};

    bool prevTaskOn[taskCount]{};
    ULONGLONG nameAnimStart[taskCount]{};
    bool nameAnimActive[taskCount]{};

    struct Shockwave { ULONGLONG start{}; COLORREF tint{CLR_INVALID}; };
    std::array<Shockwave, 3> shockwaves{};
    ULONGLONG taskFlashStart[taskCount]{};
    ULONGLONG taskCheckAnimStart[taskCount]{};
    std::wstring badgeText;
    COLORREF badgeColor{CLR_INVALID};
    ULONGLONG badgeStart{};
    ULONGLONG badgeHoldMs{1800};
    bool badgeActive{};
    bool badgeIsMixedReason{};
    int badgeBaseW{};
    ULONGLONG* lastMixedReasonPopAt{};
    bool prevMixedOrState{};

    bool hasChameleon{};
    float chamR[2]{}, chamG[2]{}, chamB[2]{};

    ULONGLONG pulseStart{};
    int pulseCount{};
    ULONGLONG lastAnimTick{};
    double scenePhase{};
    double borderPhase{};

    ULONGLONG hotSince{};

    bool idleDimmed{}, idleFading{};
    ULONGLONG idleFadeStart{};
    BYTE idleAlpha{255};
    bool blurBehindActive{};
    bool win11RoundCorners{};
    BYTE appliedLayeredAlpha{255};
    SIZE lastBlurRegionSize{};
    UINT activeAnimInterval{};

    void syncBlurMode(const menu::Palette& sysPal, const theme::Config& cfg) {
        if (!window) return;
        const bool wantBlur = !editing && !highContrast && !sysPal.highContrast &&
                              cfg.capsuleBlur && sysPal.transparency &&
                              isDefaultDesktop() && dwmCompositionActive();
        if (wantBlur == blurBehindActive) return;
        if (wantBlur) {
            resetLayeredMode(window);
            appliedLayeredAlpha = 255;
            SetLayeredWindowAttributes(window, 0, 255, LWA_ALPHA);
            bool win11 = false;
            if (configureDwmBlur(window, true, win11)) {
                blurBehindActive = true;
                win11RoundCorners = win11;
                lastBlurRegionSize = {};
            } else {
                resetLayeredMode(window);
                blurBehindActive = false;
                win11RoundCorners = false;
            }
        } else {
            bool unused = false;
            configureDwmBlur(window, false, unused);
            resetLayeredMode(window);
            blurBehindActive = false;
            win11RoundCorners = false;
            appliedLayeredAlpha = 255;
            lastBlurRegionSize = {};
        }
    }

    void syncBlurMode() {
        syncBlurMode(menu::palette(), theme::current());
    }

    RECT capsuleBoundsNow(ULONGLONG now) const {
        if (morphActive) {
            const float t = clamp01(static_cast<float>(now - morphStart) / static_cast<float>(collapseMs));
            const float back = easeOutBack(t);
            const int fromW = morphFrom.right - morphFrom.left, fromH = morphFrom.bottom - morphFrom.top;
            const int toW = targetShape.right - targetShape.left, toH = targetShape.bottom - targetShape.top;
            const int sw = std::max(1, static_cast<int>(std::lround(fromW + (toW - fromW) * back)));
            const int sh = std::max(1, static_cast<int>(std::lround(fromH + (toH - fromH) * back)));
            return {targetShape.left, targetShape.top, targetShape.left + sw, targetShape.top + sh};
        }
        const int cw = curCapW > 0 ? curCapW : (targetShape.right - targetShape.left);
        const int w = std::clamp(cw, 1, std::max<int>(1, work.right - work.left));
        const int x = std::clamp<int>(targetShape.left, work.left, std::max<int>(work.left, work.right - w));
        return {x, targetShape.top, x + w, targetShape.bottom};
    }

    int px(int n) const { return MulDiv(n, dpi, 96); }
    RECT headerAction(int right, int top, int id) const {
        if (id == overlay::categoryId) {
            return {px(18), top + px(4), std::max(px(19), right - px(39)), top + px(28)};
        }
        const int slot = id == closeId ? 0 : 1;
        return {right - px(3 + 18 * slot + 17), top + px(5), right - px(3 + 18 * slot), top + px(25)};
    }
    float scale() const { return dpi / 96.0f; }

    int selected() const {
        int n = 0;
        for (const auto& t : trayTasks) n += tasks.*t.enabled;
        return n;
    }
    const wchar_t* runningName() const {
        const int n = commands.runningOneTime;
        return n > 0 && n <= static_cast<int>(std::size(panel::dailyItems)) ? panel::dailyItems[n - 1].name
                                                                            : nullptr;
    }

    bool checked(int id) const {
        if (const auto* t = taskFor(id)) return tasks.*t->enabled;
        if (id >= firstDailyId && id < firstDailyId + static_cast<int>(std::size(panel::dailyItems)))
            return commands.runningOneTime == id - firstDailyId + 1;
        return false;
    }

    bool pickupHasRuleError() const {
        return tasks.pickup && options.collection.filterNames &&
               (collectionRuleError(options.collection.miningBlacklist) ||
                collectionRuleError(options.collection.loggingBlacklist) ||
                collectionRuleError(options.collection.pickupBlacklist));
    }

    bool taskHasError(int id) const {
        if (id == kGeneralRow) return *settingsSaveFailed;
        if (const auto* t = taskFor(id)) {
            if (tasks.*t->enabled && components::missingRow(t->id, options, commands) != 0) return true;
            if (t->id == kPickupId && pickupHasRuleError()) return true;
            if (commands.non169Window && tasks.*t->enabled && taskRequires16By9(t->id, options)) return true;
            return false;
        }
        if (id >= firstDailyId && id < firstDailyId + static_cast<int>(std::size(panel::dailyItems))) {
            return commands.runningOneTime == id - firstDailyId + 1 &&
                   components::missingRow(id, options, commands) != 0;
        }
        return false;
    }

    void evaluateOrCounts(int& outRunnable, int& outBlocked) const {
        outRunnable = 0;
        outBlocked = 0;
        for (const auto& t : trayTasks) {
            if (!(tasks.*t.enabled)) continue;
            if (taskHasError(t.id)) ++outBlocked;
            else ++outRunnable;
        }
    }

    void computePageErrors(bool out[3]) const {
        out[0] = out[1] = out[2] = false;
        for (const auto& t : trayTasks) {
            if (taskHasError(t.id)) { out[0] = true; break; }
        }
        for (int i = 0; i < static_cast<int>(std::size(panel::dailyItems)); ++i) {
            if (taskHasError(panel::dailyItems[i].id)) { out[1] = true; break; }
        }
        out[2] = *settingsSaveFailed || !lockKey || !pauseKey;
    }

    bool anyEnabledTaskError() const {
        for (const auto& t : trayTasks) {
            if (tasks.*t.enabled && taskHasError(t.id)) return true;
        }
        if (const int j = commands.runningOneTime; j > 0 && j <= static_cast<int>(std::size(panel::dailyItems))) {
            if (taskHasError(panel::dailyItems[j - 1].id)) return true;
        }
        return false;
    }

    bool capsuleHasError() const {
        if (*settingsSaveFailed || *positionSaveFailed || !lockKey || !pauseKey ||
            (status && !status->empty()))
            return true;
        if (const int j = commands.runningOneTime; j > 0 && j <= static_cast<int>(std::size(panel::dailyItems))) {
            if (taskHasError(panel::dailyItems[j - 1].id)) return true;
        }
        int runnable = 0, blocked = 0;
        evaluateOrCounts(runnable, blocked);
        return blocked > 0 && runnable == 0;
    }

    menu::LampState editorLampState(const bool pageErrors[3]) const {
        if (*settingsSaveFailed || *positionSaveFailed || !lockKey || !pauseKey ||
            (status && !status->empty() && !paused) || pageErrors[1] || pageErrors[2])
            return menu::LampState::error;
        if (pageErrors[0]) {
            int runnable = 0, blocked = 0;
            evaluateOrCounts(runnable, blocked);
            if (blocked > 0 && runnable == 0) return menu::LampState::error;
        }
        if (paused) return menu::LampState::paused;
        if (runningName()) return menu::LampState::job;
        if (tasks.any()) return menu::LampState::active;
        return menu::LampState::idle;
    }

    std::wstring formatMixedReasonText(int focusTaskId) const {
        struct BlockedItem { int id; const wchar_t* shortName; const wchar_t* reason; };
        std::vector<BlockedItem> items;
        for (const auto& t : trayTasks) {
            if (!(tasks.*t.enabled)) continue;
            if (!taskHasError(t.id)) continue;
            const wchar_t* rsn = (t.id == kPickupId && pickupHasRuleError())
                ? i18n::tr(L"正则有误")
                : (components::missingRow(t.id, options, commands) != 0 ? i18n::tr(L"缺少组件") : i18n::tr(L"需 16:9"));
            items.push_back({t.id, i18n::tr(t.shortName), rsn});
        }
        if (items.empty()) return {};
        if (focusTaskId) {
            for (std::size_t i = 1; i < items.size(); ++i) {
                if (items[i].id == focusTaskId) {
                    const auto chosen = items[i];
                    items.erase(items.begin() + static_cast<std::ptrdiff_t>(i));
                    items.insert(items.begin(), chosen);
                    break;
                }
            }
        }
        const wchar_t* primaryReason = items[0].reason;
        std::vector<const wchar_t*> names;
        for (const auto& it : items) {
            if (std::wcscmp(it.reason, primaryReason) == 0) names.push_back(it.shortName);
        }
        if (names.size() == 1) {
            return i18n::format(L"{0}：{1}", {names[0], primaryReason});
        }
        if (names.size() == 2) {
            return i18n::format(L"{0}/{1}：{2}", {names[0], names[1], primaryReason});
        }
        return i18n::format(L"{0}等{1}项：{2}", {names[0], std::to_wstring(names.size()), primaryReason});
    }

    void triggerOrUpdateMixedReason(int focusTaskId, ULONGLONG now) {
        if (!window || editing) return;
        int runnable = 0, blocked = 0;
        evaluateOrCounts(runnable, blocked);
        const bool isMixedOr = !paused && !runningName() && !capsuleHasError() && runnable > 0 && blocked > 0;
        if (!isMixedOr) {
            if (badgeActive && badgeIsMixedReason) {
                badgeActive = false;
                badgeIsMixedReason = false;
                badgeText.clear();
                if (!IsRectEmpty(&work)) {
                    curCapW = toCapW = fromCapW = measureBaseCapsuleWidth();
                    position(work, true);
                }
                syncAnimTimer();
                invalidate();
            }
            return;
        }
        const std::wstring text = formatMixedReasonText(focusTaskId);
        if (text.empty()) return;
        const ULONGLONG lastPop = lastMixedReasonPopAt ? *lastMixedReasonPopAt : 0;
        const bool cooldownReady = !lastPop || now < lastPop || (now - lastPop) >= 2000u;
        const ULONGLONG openMs = animationsAllowed(highContrast) ? 200u : 0u;
        const bool openReason = badgeActive && badgeIsMixedReason && now >= badgeStart &&
                                (now - badgeStart) < (openMs + badgeHoldMs);
        if (cooldownReady) {
            if (lastMixedReasonPopAt) *lastMixedReasonPopAt = now;
            badgeBaseW = measureBaseCapsuleWidth();
            badgeText = text;
            badgeColor = RGB(248, 113, 113);
            badgeStart = now;
            badgeHoldMs = 1650u;
            badgeActive = true;
            badgeIsMixedReason = true;
            resetIdleTimer();
            if (!IsRectEmpty(&work)) {
                curCapW = toCapW = measureCapsuleWidth();
                position(work, true);
            }
            syncAnimTimer();
            invalidate();
        } else if (openReason && badgeText != text) {
            badgeBaseW = measureBaseCapsuleWidth();
            badgeText = text;
            if (!IsRectEmpty(&work)) {
                curCapW = toCapW = measureCapsuleWidth();
                position(work, true);
            }
            invalidate();
        }
    }

    ~View() {
        help.hide();
        closeHudOptions(window);
        if (window) {
            for (UINT_PTR t : {animTimerId, idleTimerId, helpTimerId, expireHelpTimerId, submenuTimerId,
                               leaveTimerId, hudRotaryHoverTimer, hudRotaryLeaveTimer, hudRotaryDwellTimer})
                KillTimer(window, t);
            activeAnimInterval = 0;
            DestroyWindow(window);
        }
        if (normal) DeleteObject(normal);
        if (heading) DeleteObject(heading);
        if (smallFont) DeleteObject(smallFont);
    }

    void invalidate() {
        if (window && !dirty) dirty = PostMessageW(window, repaint, 0, 0) != FALSE;
    }

    void setFonts(UINT value) {
        cachedEditorWidth = 0;
        dpi = value ? static_cast<int>(value) : 96;
        LOGFONTW lf{};
        lf.lfHeight = -px(12);
        lf.lfQuality = CLEARTYPE_QUALITY;
        lstrcpynW(lf.lfFaceName, uiFontFace(options.uiLanguage), LF_FACESIZE);
        HFONT body = CreateFontIndirectW(&lf);
        lf.lfWeight = FW_SEMIBOLD;
        HFONT bold = CreateFontIndirectW(&lf);
        lf.lfHeight = -px(11);
        lf.lfWeight = FW_NORMAL;
        HFONT sm = CreateFontIndirectW(&lf);
        for (HWND child = GetWindow(window, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(body), FALSE);
        if (normal) DeleteObject(normal);
        if (heading) DeleteObject(heading);
        if (smallFont) DeleteObject(smallFont);
        normal = body;
        heading = bold;
        smallFont = sm;
    }

    const wchar_t* statusText() const {
        if (*settingsSaveFailed) return L"设置未保存";
        return *positionSaveFailed ? L"位置未保存" : status->c_str();
    }

    void setNames() {
        cachedEditorWidth = 0;
        if (!window) return;
        if (editing) {
            SetDlgItemTextW(window, pauseId, i18n::tr(paused ? L"继续任务" : L"暂停任务"));
            const auto current = static_cast<int>(page);
            const std::wstring name = std::wstring(i18n::tr(overlay::categories[current])) + i18n::tr(L"，切换到") +
                                      i18n::tr(overlay::categories[(current + 1) % 3]);
            SetDlgItemTextW(window, overlay::categoryId, name.c_str());
            for (const auto& task : entries) {
                if (task.kind == overlay::Kind::daily) {
                    const auto label = std::wstring(i18n::tr(task.name)) + (checked(task.id) ? i18n::tr(L"，停止") : L"");
                    SetDlgItemTextW(window, task.id, label.c_str());
                } else SetDlgItemTextW(window, task.id, i18n::tr(task.name));
                if (!hasOptions(task))
                    continue;
                const auto label = std::wstring(i18n::tr(hudOptionsOpen(window, task.id) ? L"收起" : L"展开")) +
                                   i18n::tr(task.shortName) + i18n::tr(L"选项");
                SetDlgItemTextW(window, overlay::expanderId(task), label.c_str());
            }
        } else {
            std::wstring summary = L"ok-ap · ";
            if (paused) summary += i18n::tr(L"已暂停");
            else if (const auto* job = runningName())
                summary += i18n::tr(job);
            else if (!tasks.any()) summary += i18n::tr(L"待机");
            else {
                bool first = true;
                for (const auto& t : trayTasks) if (tasks.*t.enabled) {
                    if (!first) summary += L" · ";
                    summary += i18n::tr(t.shortName);
                    first = false;
                }
            }
            if (const auto* text = statusText(); *text) { summary += L" · "; summary += i18n::tr(text); }
            SetWindowTextW(window, summary.c_str());
        }
    }

    int measureBadgeExtraWidth() const {
        if (!badgeActive || badgeText.empty()) return 0;
        const int tw = ui::textWidth(normal, badgeText.c_str(), true);
        return std::min(px(180), px(22) + tw);
    }

    float badgeProgress(ULONGLONG now) const {
        if (!badgeActive || !badgeStart || now < badgeStart) return 0.0f;
        const ULONGLONG el = now - badgeStart;
        if (!animationsAllowed(highContrast)) {
            return el < badgeHoldMs ? 1.0f : 0.0f;
        }
        constexpr ULONGLONG openMs = 200, closeMs = 220;
        if (el < openMs) return easeOutBack(static_cast<float>(el) / static_cast<float>(openMs));
        if (el < openMs + badgeHoldMs) return 1.0f;
        if (el < openMs + badgeHoldMs + closeMs) {
            return 1.0f - easeOutCubic(static_cast<float>(el - openMs - badgeHoldMs) / static_cast<float>(closeMs));
        }
        return 0.0f;
    }

    int currentBadgeExtra(ULONGLONG now) const {
        const float p = badgeProgress(now);
        if (p <= 0.005f) return 0;
        return std::max(0, static_cast<int>(std::lround(measureBadgeExtraWidth() * p)));
    }

    int measureBaseCapsuleWidth() const {
        const int padX = px(12);
        int contentW = 0;
        const int n = selected();
        if (const auto* job = runningName())
            contentW = ui::textWidth(normal, job);
        else if (n > 0) {
            const int sepW = ui::textWidth(normal, L" · ");
            bool first = true;
            for (const auto& t : trayTasks) {
                if (!(tasks.*t.enabled)) continue;
                if (!first) contentW += sepW;
                contentW += ui::textWidth(normal, t.shortName);
                first = false;
            }
        } else {
            contentW = ui::textWidth(normal, L"ok-ap", true);
        }
        const wchar_t* errTxt = !paused ? statusText() : L"";
        if (errTxt && *errTxt) {
            contentW += ui::textWidth(normal, L" · ") + ui::textWidth(normal, errTxt);
        }
        const int maxCap = IsRectEmpty(&work) ? px(420) : std::min(std::max(px(64), static_cast<int>(work.right - work.left) - px(24)), px(420));
        return std::clamp(padX + contentW + padX + px(2), px(56), maxCap);
    }

    int measureCapsuleWidth() const {
        const int baseW = measureBaseCapsuleWidth();
        const int extra = badgeActive ? currentBadgeExtra(GetTickCount64()) : 0;
        const int maxCap = IsRectEmpty(&work) ? px(460) : std::min(std::max(px(64), static_cast<int>(work.right - work.left) - px(24)), px(460));
        return std::clamp(baseW + extra, px(56), maxCap);
    }

    void refreshStatus(bool warnAppearedOrChanged) {
        setNames();
        if (editing && !IsRectEmpty(&work)) position(work, true);
        resetIdleTimer();
        if (warnAppearedOrChanged) triggerPulse(2);
        if (!editing && !IsRectEmpty(&work)) {
            const int nextW = measureCapsuleWidth();
            if (animationsAllowed(highContrast)) {
                fromCapW = curCapW;
                toCapW = nextW;
                capWidthStart = GetTickCount64();
                capWidthAnim = true;
                if (nextW > curCapW) {
                    curCapW = nextW;
                    position(work, true);
                    curCapW = fromCapW;
                }
                syncAnimTimer();
            } else {
                curCapW = toCapW = fromCapW = nextW;
                position(work, true);
            }
        }
        invalidate();
    }

    int editorWidth() const {
        const auto& cfg = theme::current();
        const int minW = px(cfg.minMenuWidth);
        const int capW = i18n::lookup ? px(360) : std::max(minW, px(cfg.maxMenuWidth));
        if (!i18n::lookup && cachedEditorWidth) return std::clamp(cachedEditorWidth, minW, capW);
        if (i18n::lookup && cachedEditorWidth && widthGeneration == i18n::generation)
            return std::clamp(cachedEditorWidth, minW, capW);
        widthGeneration = i18n::generation;
        int w = minW;
        const auto fallbackEntries = entries.empty() ? overlay::pageEntries(page) : std::vector<overlay::Entry>{};
        const auto& refEntries = entries.empty() ? fallbackEntries : entries;
        for (const auto& entry : refEntries) {
            const int margin = 8 + (entry.kind == overlay::Kind::management ? 8 : 22) + (hasOptions(entry) ? 22 : 0);
            const int rightExtra = (entry.kind == overlay::Kind::daily && checked(entry.id)) ? 14 : 6;
            w = std::max(w, ui::textWidth(normal, entry.name) + px(margin + rightExtra));
        }
        const auto footer = std::max(ui::textWidth(normal, i18n::tr(paused ? L"继续" : L"暂停"), true),
                                     ui::textWidth(normal, i18n::tr(L"锁定"), true));
        w = std::max(w, 2 * (footer + px(28)));
        const int minHeaderW = px(148);
        w = std::max(w, minHeaderW);
        cachedEditorWidth = std::clamp(w, minW, capW);
        return cachedEditorWidth;
    }
    int desiredEditorHeight(int aw, int ah) const {
        (void)aw;
        return std::min(px(baseHeight()), std::max(1, ah));
    }

    int travelX() const { return std::max<int>(0, work.right - work.left - editorWidth()); }
    int travelY() const {
        return std::max<int>(0, work.bottom - work.top - desiredEditorHeight(work.right - work.left, work.bottom - work.top));
    }

    POINT anchorPos(const RECT& area) const {
        const int aw = area.right - area.left, ah = area.bottom - area.top;
        const int maxX = std::max<int>(0, aw - editorWidth());
        const int maxY = std::max<int>(0, ah - desiredEditorHeight(aw, ah));
        const int x = area.left + (saved->placed() ? MulDiv(maxX, saved->x, 10000) : std::min(maxX, px(14)));
        const int y = area.top + (saved->placed() ? MulDiv(maxY, saved->y, 10000) : maxY / 5);
        return {x, y};
    }

    RECT computeTargetRect(const RECT& area) const {
        const POINT pt = anchorPos(area);
        const int aw = area.right - area.left, ah = area.bottom - area.top;
        int w = 0, h = 0;
        if (editing) {
            w = std::min(editorWidth(), aw);
            h = desiredEditorHeight(aw, ah);
        } else {
            const int cw = curCapW > 0 ? curCapW : measureCapsuleWidth();
            w = std::clamp(cw, 1, aw);
            h = std::min(px(capsuleHeight), ah);
        }
        const int x = std::clamp<int>(pt.x, area.left, std::max<int>(area.left, area.right - w));
        const int y = std::clamp<int>(pt.y, area.top, std::max<int>(area.top, area.bottom - h));
        return {x, y, x + w, y + h};
    }

    bool rotaryAnimRunning(ULONGLONG now, const theme::Config& cfg) const {
        return cfg.headerMode == theme::HeaderMode::ring && hudRotary.expandAnimStart != 0 &&
               cfg.headerTransitionMs > 0 && now >= hudRotary.expandAnimStart &&
               (now - hudRotary.expandAnimStart) < static_cast<ULONGLONG>(cfg.headerTransitionMs);
    }

    bool capsuleIdleAnimating(const theme::Config& cfg) const {
        if (editing) return false;
        const bool err = capsuleHasError();
        if (err) return cfg.borderError == theme::BorderStyle::pulse;
        if (paused) return false;
        const bool job = runningName() != nullptr;
        const bool act = !job && tasks.any();
        const auto border = job ? cfg.borderJob : (act ? cfg.borderRun : theme::BorderStyle::solid);
        if (border == theme::BorderStyle::marquee || border == theme::BorderStyle::dualMarquee) return true;
        const auto scene = job ? cfg.jobScene : (act ? cfg.runScene : cfg.idleScene);
        return scene != theme::SceneKind::none;
    }

    bool shockwaveActive(ULONGLONG now) const {
        for (const auto& sw : shockwaves) {
            if (sw.start && now >= sw.start && now - sw.start < 380) return true;
        }
        for (int i = 0; i < taskCount; ++i) {
            if (taskFlashStart[i] && now >= taskFlashStart[i] && now - taskFlashStart[i] < 420) return true;
        }
        return false;
    }

    bool editorPillMoving() const {
        if (!editing) return false;
        const auto& p = editorPill;
        if (!p.initialized) return p.targetAlpha > 0.008f;
        return std::abs(p.x - p.tx) > 0.15f || std::abs(p.y - p.ty) > 0.15f ||
               std::abs(p.w - p.tw) > 0.15f || std::abs(p.h - p.th) > 0.15f ||
               std::abs(p.vx) > 0.6f || std::abs(p.vy) > 0.6f ||
               std::abs(p.alpha - p.targetAlpha) > 0.008f;
    }

    void syncEditorPillTarget() {
        if (!editing || !window) return;
        RECT wr{};
        if (!GetWindowRect(window, &wr)) return;
        const int w = morphActive ? (targetShape.right - targetShape.left) : (wr.right - wr.left);
        const int hWin = morphActive ? (targetShape.bottom - targetShape.top) : (wr.bottom - wr.top);
        const float s = scale();
        if (hot) {
            const int id = GetDlgCtrlID(hot);
            if (id == overlay::categoryId) {
                const RECT r{px(4), px(5), std::max(px(5), w - px(4)), px(headHeight - 1)};
                const float vpW = std::max(12.0f, static_cast<float>(r.right - r.left) - 8.0f * s);
                const float vcx = (r.left + r.right) * 0.5f;
                const float h = std::max(6.0f, static_cast<float>(r.bottom - r.top) - 2.0f * s);
                if (hudRotary.expanded && hudRotary.hotZone != 0) {
                    const float shift = std::clamp(vpW * 0.34f, 28.0f * s, 42.0f * s);
                    const float wcx = vcx + hudRotary.hotZone * shift;
                    const float ww = std::clamp(vpW * 0.30f, 34.0f * s, 56.0f * s);
                    editorPill.setTarget(wcx - ww * 0.5f, static_cast<float>(r.top) + 1.0f * s, ww, h - 1.0f * s, 5.0f * s, 1.0f);
                } else {
                    const float cw = std::clamp(vpW * 0.36f, 40.0f * s, 64.0f * s);
                    editorPill.setTarget(vcx - cw * 0.5f, static_cast<float>(r.top) + 0.5f * s, cw, h, 5.5f * s, 1.0f);
                }
                return;
            }
            if (id == headerLockId || id == closeId) {
                const RECT r = headerAction(w, 0, id);
                editorPill.setTarget(static_cast<float>(r.left), static_cast<float>(r.top),
                                     static_cast<float>(std::max<LONG>(1L, r.right - r.left)),
                                     static_cast<float>(std::max<LONG>(1L, r.bottom - r.top)), 4.5f * s, 0.9f);
                return;
            }
            if (id == pauseId || id == lockId) {
                const int footY = hWin - px(footerHeight) + px(3);
                const int mid = w / 2;
                const int fx0 = (id == pauseId) ? px(6) : (mid + px(2));
                const int fx1 = (id == pauseId) ? (mid - px(2)) : (w - px(6));
                editorPill.setTarget(static_cast<float>(fx0), static_cast<float>(footY),
                                     static_cast<float>(std::max(1, fx1 - fx0)),
                                     static_cast<float>(px(24)), 5.5f * s, 1.0f);
                return;
            }
            const int pad = px(4), row = px(rowHeight);
            int y = px(headHeight) + px(3) - scroll;
            for (const auto& e : entries) {
                const int rowRight = hasOptions(e) ? w - pad - px(22) : w - pad;
                if (id == e.id) {
                    editorPill.setTarget(static_cast<float>(pad), static_cast<float>(y),
                                         static_cast<float>(std::max(1, rowRight - pad)), static_cast<float>(row),
                                         5.0f * s, 1.0f);
                    return;
                }
                if (hasOptions(e) && id == overlay::expanderId(e)) {
                    editorPill.setTarget(static_cast<float>(rowRight), static_cast<float>(y),
                                         static_cast<float>(px(22)), static_cast<float>(row),
                                         5.0f * s, 1.0f);
                    return;
                }
                y += row;
            }
        }
        editorPill.setTarget(editorPill.tx, editorPill.ty, editorPill.tw, editorPill.th, editorPill.tr, 0.0f);
    }

    bool badgeTransitioning(ULONGLONG now) const {
        if (!badgeActive || !badgeStart || now < badgeStart) return false;
        const ULONGLONG el = now - badgeStart;
        constexpr ULONGLONG openMs = 200;
        return el < openMs + 32 || el + 32 >= openMs + badgeHoldMs;
    }

    bool fastAnimRunning(ULONGLONG now, const theme::Config& cfg) const {
        if (morphActive || capWidthAnim || idleFading || badgeTransitioning(now)) return true;
        if (animationsAllowed(highContrast)) {
            if (!editing && shockwaveActive(now)) return true;
            if (editing && (rotaryAnimRunning(now, cfg) || editorPillMoving())) return true;
            if (editing && hudPageSlideStart && now >= hudPageSlideStart && now - hudPageSlideStart < 230) return true;
            if (editing && hudCrownSparkStart && now >= hudCrownSparkStart && now - hudCrownSparkStart < 380) return true;
            if (editing) {
                for (int i = 0; i < taskCount; ++i)
                    if (taskCheckAnimStart[i] && now >= taskCheckAnimStart[i] && now - taskCheckAnimStart[i] < 160) return true;
            }
            if (hot && now - hotSince < hoverMs) return true;
            for (int i = 0; i < taskCount; ++i)
                if (nameAnimActive[i] && now - nameAnimStart[i] < nameInMs) return true;
            if (pulseCount > 0 && now - pulseStart < static_cast<ULONGLONG>(pulseCount) * pulseMs) return true;
        }
        return false;
    }

    bool editorCrownBreathing() const {
        if (!editing || !animationsAllowed(highContrast)) return false;
        bool pageErrors[3]{};
        computePageErrors(pageErrors);
        return editorLampState(pageErrors) != menu::LampState::idle;
    }

    void syncAnimTimer() {
        if (!window) return;
        if (!IsWindowVisible(window)) {
            if (activeAnimInterval) {
                KillTimer(window, animTimerId);
                activeAnimInterval = 0;
            }
            return;
        }
        const ULONGLONG now = GetTickCount64();
        const auto& cfg = theme::current();
        UINT wanted = 0;
        if (!animationsAllowed(highContrast)) {
            if (badgeActive) wanted = 50;
        } else if (fastAnimRunning(now, cfg)) {
            wanted = 16;
        } else if (badgeActive || capsuleIdleAnimating(cfg) || editorCrownBreathing()) {
            wanted = 33;
        }
        if (wanted == 0) {
            lastAnimTick = 0;
            if (activeAnimInterval) {
                KillTimer(window, animTimerId);
                activeAnimInterval = 0;
            }
        } else {
            lastAnimTick = lastAnimTick ? lastAnimTick : now;
            if (activeAnimInterval != wanted) {
                SetTimer(window, animTimerId, wanted, nullptr);
                activeAnimInterval = wanted;
            }
        }
    }

    void resetIdleTimer() {
        if (!window) return;
        const auto& cfg = theme::current();
        idleDimmed = false;
        idleFading = false;
        idleAlpha = 255;
        KillTimer(window, idleTimerId);
        if (!editing) SetTimer(window, idleTimerId, static_cast<UINT>(cfg.idleFadeMs), nullptr);
    }

    void triggerPulse(int count) {
        if (!animationsAllowed(highContrast) || count <= 0) return;
        pulseStart = GetTickCount64();
        pulseCount = count;
        syncAnimTimer();
    }

    bool add(int id, const wchar_t* name) {
        HWND row = CreateWindowExW(0, L"BUTTON", i18n::tr(name), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 1, 1,
            window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
        if (!row) return false;
        const auto previous = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(row, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(buttonProc)));
        if (!previous) { DestroyWindow(row); return false; }
        standardButton = previous;
        if (normal) SendMessageW(row, WM_SETFONT, reinterpret_cast<WPARAM>(normal), FALSE);
        return true;
    }

    bool create(const RECT& area, const RECT* morphSource) {
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = proc;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = editing ? editorClass : hudClass;
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        DWORD ex = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED;
        ex |= editing ? WS_EX_CONTROLPARENT : WS_EX_TRANSPARENT | WS_EX_NOACTIVATE;
        window = CreateWindowExW(ex, wc.lpszClassName, L"ok-ap", WS_POPUP, area.left, area.top, 1, 1,
                                 owner, nullptr, wc.hInstance, this);
        if (!window) return false;
        highContrast = menu::palette().highContrast;
        if (editing) {
            if (!add(headerLockId, L"锁定浮层") || !add(closeId, L"关闭浮层")) return false;
            if (!add(overlay::categoryId, L"切换分类") || !selectPage(page, false))
                return false;
            if (!add(pauseId, L"暂停任务") || !add(lockId, L"锁定浮层")) return false;
        } else if (morphSource)
            entries = overlay::pageEntries(page);
        setFonts(GetDpiForWindow(window));
        setNames();
        for (int i = 0; i < taskCount; ++i) prevTaskOn[i] = tasks.*trayTasks[i].enabled;
        toCapW = curCapW = fromCapW = measureCapsuleWidth();

        if (morphSource && !IsRectEmpty(morphSource) && animationsAllowed(highContrast)) {
            morphFrom = *morphSource;
            morphStart = GetTickCount64();
            morphActive = true;
        }
        syncBlurMode();
        position(area, true);
        const bool cloaked = blurBehindActive && menu::cloak(window, true);
        if (!paint()) {
            if (cloaked) menu::cloak(window, false);
            return false;
        }
        if (!SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE)) {
            if (cloaked) menu::cloak(window, false);
            return false;
        }
        if (blurBehindActive)
            RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
        if (cloaked) {
            menu::flushComposition();
            menu::cloak(window, false);
        }
        const HWND fg = GetForegroundWindow();
        if (editing && (fg == game || fg == window) && SetForegroundWindow(window))
            SetFocus(GetDlgItem(window, entries.empty() ? overlay::categoryId : entries.front().id));
        syncAnimTimer();
        resetIdleTimer();
        return true;
    }

    void position(const RECT& area, bool force = false) {
        if (dragging) { work = area; return; }
        if (!force && EqualRect(&work, &area)) return;
        work = area;
        targetShape = computeTargetRect(area);
        RECT bounds = targetShape;
        if (!editing && blurBehindActive) {
            bounds = capsuleBoundsNow(GetTickCount64());
        } else if (morphActive) {
            UnionRect(&bounds, &morphFrom, &targetShape);
            bounds.right = std::min<LONG>(area.right, bounds.right + px(12));
            bounds.bottom = std::min<LONG>(area.bottom, bounds.bottom + px(12));
            bounds.left = std::max<LONG>(area.left, bounds.left);
            bounds.top = std::max<LONG>(area.top, bounds.top);
        }
        if (editing) {
            const int fullContent = px(baseHeight());
            maxScroll = std::max<int>(0, fullContent - (targetShape.bottom - targetShape.top));
            scroll = std::clamp(scroll, 0, maxScroll);
        } else {
            maxScroll = 0;
            scroll = 0;
        }
        SetWindowPos(window, HWND_TOPMOST, bounds.left, bounds.top,
                     std::max<int>(1, bounds.right - bounds.left),
                     std::max<int>(1, bounds.bottom - bounds.top), SWP_NOACTIVATE);
        if (editing) {
            layout(bounds);
            placeHudOptions(window, work);
        }
        invalidate();
    }

    void layout(const RECT& windowBounds) {
        const int ox = morphActive ? (targetShape.left - windowBounds.left) : 0;
        const int oy = morphActive ? (targetShape.top - windowBounds.top) : 0;
        const int w = morphActive ? (targetShape.right - targetShape.left) : (windowBounds.right - windowBounds.left);
        auto set = [&](int id, int left, int y, int right, int h, bool visible) {
            HWND c = GetDlgItem(window, id);
            if (!c) return;
            if (!visible) { ShowWindow(c, SW_HIDE); return; }
            SetWindowPos(c, nullptr, ox + left, oy + y, std::max(1, right - left), std::max(1, h),
                         SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
        };
        for (int id : {overlay::categoryId, headerLockId, closeId}) {
            const auto r = headerAction(w, 0, id);
            set(id, r.left, r.top, r.right, r.bottom - r.top, true);
        }
        const int pad = px(4), bodyStart = px(headHeight);
        const int panelHeight =
            morphActive ? targetShape.bottom - targetShape.top : windowBounds.bottom - windowBounds.top;
        const int bodyBottom = std::max(bodyStart, panelHeight - px(footerHeight));
        auto body = [&](int id, int x, int y, int right, int bottom, bool visible = true) {
            const int top = std::max(y, bodyStart), last = std::min(bottom, bodyBottom);
            set(id, x, top, right, last - top, visible && last > top);
        };
        const int row = px(rowHeight);
        int y = bodyStart + px(3) - scroll;
        for (const auto& e : entries) {
            const int right = hasOptions(e) ? w - pad - px(22) : w - pad;
            body(e.id, pad, y, right, y + row);
            if (hasOptions(e))
                body(overlay::expanderId(e), right, y, w - pad, y + row);
            y += row;
        }
        const int footY = panelHeight - px(footerHeight) + px(3), mid = w / 2;
        set(pauseId, px(6), footY, mid - px(2), px(24), true);
        set(lockId, mid + px(2), footY, w - px(6), px(24), true);
    }

    void setScroll(int value) {
        const int next = std::clamp(value, 0, maxScroll);
        if (next != scroll) {
            scroll = next;
            RECT wr{};
            GetWindowRect(window, &wr);
            layout(wr);
            placeHudOptions(window, work);
            invalidate();
        }
    }

    void reveal(HWND child) {
        if (!child || !maxScroll)
            return;
        const int id = GetDlgCtrlID(child), start = px(headHeight), row = px(rowHeight);
        const int bottom = targetShape.bottom - targetShape.top - px(footerHeight);
        int y = start + px(3), h = row;
        bool found = false;
        for (const auto& e : entries) {
            if (id == e.id || (hasOptions(e) && id == overlay::expanderId(e))) {
                found = true;
                break;
            }
            y += row;
        }
        if (!found)
            return;
        if (y - scroll < start)
            setScroll(y - start);
        else if (y + h - scroll > bottom)
            setScroll(y + h - bottom);
    }

    void cancelHelp() {
        if (window) {
            KillTimer(window, helpTimerId);
            KillTimer(window, expireHelpTimerId);
        }
        help.hide();
    }
    const wchar_t* helpFor(int id) {
        const auto* entry = entryFor(id);
        if (!entry) entry = entryFor(id, true);
        if (entry) {
            auto required = checked(entry->id) ? 0 : components::missingRow(entry->id, options, commands);
            const bool squeezed = squeezedRows.count(entry->id) != 0;
            if (required) {
                if (!squeezed) {
                    contextualHelp = components::missingReason(required);
                    return contextualHelp.c_str();
                }
                contextualHelp.clear();
                if (entry->name && *entry->name) {
                    contextualHelp += i18n::tr(entry->name);
                    contextualHelp += L"\n";
                }
                contextualHelp += components::missingReason(required);
                return contextualHelp.c_str();
            }
            bool ruleErr = false;
            if (entry->id == kPickupId && tasks.pickup && options.collection.filterNames) {
                ruleErr = collectionRuleError(options.collection.miningBlacklist) ||
                          collectionRuleError(options.collection.loggingBlacklist) ||
                          collectionRuleError(options.collection.pickupBlacklist);
            }
            const bool ratioErr = commands.non169Window && checked(entry->id) && taskRequires16By9(entry->id, options);
            if (!squeezed && !ruleErr && !ratioErr) return entry->help;
            contextualHelp.clear();
            if (entry->name && *entry->name) {
                contextualHelp += i18n::tr(entry->name);
                contextualHelp += L"\n";
            }
            if (ruleErr) {
                contextualHelp += i18n::tr(L"正则规则语法有误，请在黑名单中修正。");
                if (ratioErr || (entry->help && *entry->help)) contextualHelp += L"\n";
            }
            if (ratioErr) {
                contextualHelp += i18n::tr(L"当前游戏窗口非 16:9，此任务暂不生效。");
                if (entry->help && *entry->help) contextualHelp += L"\n";
            }
            if (entry->help && *entry->help) contextualHelp += i18n::tr(entry->help);
            return contextualHelp.c_str();
        }
        if (id == overlay::categoryId) {
            constexpr const wchar_t* names[]{L"当前为常驻任务，点击切换到日常。",
                                             L"当前为日常任务，点击切换到管理。",
                                             L"当前为管理，点击切换到常驻任务。"};
            const wchar_t* st = statusText();
            const wchar_t* stateStr = (st && *st) ? st
                : (paused ? L"已暂停" : (runningName() ? runningName() : (tasks.any() ? L"已连接" : L"待机")));
            contextualHelp = i18n::format(L"{0}：{1}", {i18n::tr(L"状态"), i18n::tr(stateStr)});
            if (!lockKey || !pauseKey) {
                contextualHelp += L" · ";
                contextualHelp += i18n::tr(L"快捷键被占用");
            }
            contextualHelp += L"\n";
            contextualHelp += i18n::tr(names[static_cast<int>(page)]);
            return contextualHelp.c_str();
        }
        if (id == pauseId) return L"暂停或继续全部任务。Ctrl+Alt+F11";
        if (id == lockId || id == headerLockId) return L"锁定面板并恢复操作游戏。Ctrl+Alt+F9";
        if (id == closeId) return L"关闭游戏内浮层。";
        return nullptr;
    }
    void removeRow(int id) {
        if (auto w = GetDlgItem(window, id)) {
            if (w == hot) {
                cancelHelp();
                hot = nullptr;
            }
            if (GetFocus() == w)
                SetFocus(GetDlgItem(window, overlay::categoryId));
            DestroyWindow(w);
        }
    }
    bool selectPage(PanelPage next, bool focus) {
        if (static_cast<unsigned>(next) > 2)
            return false;
        auto replacement = overlay::pageEntries(next);
        std::vector<int> added;
        auto ensure = [&](int id, const wchar_t* name) {
            if (GetDlgItem(window, id))
                return true;
            if (!add(id, name))
                return false;
            added.push_back(id);
            return true;
        };
        for (const auto& e : replacement) {
            if (!ensure(e.id, e.name) || (hasOptions(e) && !ensure(overlay::expanderId(e), e.name))) {
                for (auto id : added)
                    removeRow(id);
                return false;
            }
        }
        cancelHelp();
        closeHudOptions(window);
        if (focus)
            SetFocus(GetDlgItem(window, overlay::categoryId));
        for (const auto& e : entries)
            if (std::none_of(replacement.begin(), replacement.end(),
                             [&](const auto& x) { return x.id == e.id; })) {
                removeRow(e.id);
                if (hasOptions(e))
                    removeRow(overlay::expanderId(e));
            }
        entries = std::move(replacement);
        page = next;
        hudRotary.page = static_cast<int>(page);
        scroll = 0;
        setNames();
        if (!IsRectEmpty(&work))
            position(work, true);
        if (focus && hot == GetDlgItem(window, overlay::categoryId))
            SetTimer(window, helpTimerId, 500, nullptr);
        return true;
    }
    void rotateHeader(int dir, bool fromMouse) {
        const ULONGLONG now = GetTickCount64();
        if (fromMouse) {
            hudRotary.lockedZone = dir;
            hudRotary.cooldownUntil = now + 440;
            hudRotary.pendingZone = 0;
            hudRotary.dwellStart = 0;
            if (window) KillTimer(window, hudRotaryDwellTimer);
        }
        const int delta = dir < 0 ? -1 : 1;
        hudPageSlideStart = now;
        hudCrownSparkStart = now;
        hudPageSlideDir = delta;
        const auto next = static_cast<PanelPage>((static_cast<int>(page) + delta + 3) % 3);
        if (selectPage(next, true)) {
            syncAnimTimer();
            SendMessageW(owner, kPanelPageChanged, static_cast<WPARAM>(next), 0);
        }
    }
    bool showOptions(const overlay::Entry& e, bool focus) {
        if (!hasOptions(e))
            return false;
        HWND rowWin = GetDlgItem(window, e.id);
        HWND expWin = GetDlgItem(window, overlay::expanderId(e));
        if (focus || (hot != rowWin && hot != expWin))
            cancelHelp();
        const auto sysPal = menu::palette();
        const auto& cfg = theme::current();
        const Colors col = themeColors(sysPal, cfg);
        const menu::Palette colors = toMenuPalette(col, sysPal, cfg);
        const bool opened = openHudOptions(owner, window, rowWin, e.id, work, tasks, options,
                                           commands, colors, focus);
        if (opened) {
            if (help.window()) {
                POINT cursor{};
                if (GetCursorPos(&cursor)) {
                    RECT ex{};
                    const RECT* avoid = nullptr;
                    for (HWND p = FindWindowExW(nullptr, nullptr, L"OkApTaskOptions", nullptr); p;
                         p = FindWindowExW(nullptr, p, L"OkApTaskOptions", nullptr)) {
                        if (IsWindowVisible(p) && hudOptionsOwns(window, p)) {
                            GetWindowRect(p, &ex);
                            avoid = &ex;
                            break;
                        }
                    }
                    help.moveTo(cursor, avoid);
                }
            }
            invalidate();
        }
        return opened;
    }
    void activate(int id) {
        cancelHelp();
        if (id == overlay::categoryId) {
            if (hudPressedExpanded) {
                if (hudClickZone != 0) rotateHeader(hudClickZone, true);
                else {
                    const ULONGLONG now = GetTickCount64();
                    hudRotary.expandStartVal = hudRotary.currentExpand(
                        now, theme::current().headerTransitionMs, animationsAllowed(highContrast));
                    hudRotary.expanded = false;
                    hudRotary.lockedZone = 0;
                    hudRotary.expandAnimStart = now;
                    invalidate();
                    syncAnimTimer();
                }
            } else {
                rotateHeader(1, false);
            }
            return;
        }
        if (const auto* task = entryFor(id, true)) {
            if (hudOptionsOpen(window, task->id))
                closeHudOptions(window, keyboard);
            else
                showOptions(*task, keyboard);
            invalidate();
            return;
        }
        if (id == lockId || id == headerLockId || id == closeId) {
            PostMessageW(owner, id == closeId ? kOverlayClose : kOverlayLock, 0, 0);
            return;
        }
        if (id == pauseId) {
            SendMessageW(owner, kOverlayPause, 0, 0);
            return;
        }
        if (const auto* e = entryFor(id)) {
            if (e->kind == overlay::Kind::management && hasOptions(*e)) {
                showOptions(*e, keyboard);
                return;
            }
            if (disabled(*e))
                return;
            if (e->kind == overlay::Kind::trigger)
                SendMessageW(owner, kPanelToggle, id, 0);
            else if (e->kind == overlay::Kind::daily) {
                const int job = id - firstDailyId + 1;
                if (!commands.runningOneTime || commands.runningOneTime == job)
                    PostMessageW(owner, kRunOneTime, job, 0);
            } else
                PostMessageW(owner, id == kCharactersRow ? kOpenCharacters : kManageSettings, id, 0);
            return;
        }
    }
    void moveFocus(int id, WPARAM key) {
        std::vector<int> sequence{overlay::categoryId};
        for (const auto& e : entries) {
            sequence.push_back(e.id);
        }
        sequence.push_back(pauseId);
        sequence.push_back(lockId);
        auto it = std::find(sequence.begin(), sequence.end(), id);
        int i = it == sequence.end() ? 0 : static_cast<int>(it - sequence.begin());
        const int n = static_cast<int>(sequence.size());
        if (key == VK_HOME)
            i = 0;
        else if (key == VK_END)
            i = n - 1;
        else
            i = (i + (key == VK_UP ? n - 1 : 1)) % n;
        auto next = GetDlgItem(window, sequence[i]);
        reveal(next);
        if (next)
            SetFocus(next);
    }

    void moved() {
        RECT windowRect{}, area{};
        if (!GetWindowRect(window, &windowRect) || !gameArea(game, area)) return;
        work = area;
        const int aw = area.right - area.left, ah = area.bottom - area.top;
        const int maxX = std::max<int>(0, aw - editorWidth());
        const int maxY = std::max<int>(0, ah - desiredEditorHeight(aw, ah));
        const int x = std::clamp<int>(windowRect.left - area.left, 0, maxX);
        const int y = std::clamp<int>(windowRect.top - area.top, 0, maxY);
        if (maxX) saved->x = MulDiv(x, 10000, maxX);
        else if (!saved->placed()) saved->x = 0;
        if (maxY) saved->y = MulDiv(y, 10000, maxY);
        else if (!saved->placed()) saved->y = 0;
        position(area, true);
        SendMessageW(owner, kOverlayMoved, static_cast<WPARAM>(saved->x), static_cast<LPARAM>(saved->y));
    }

    void paintBackdropImage(ui::Canvas& c, const RECT& shape, float radius, const theme::Config& cfg,
                            unsigned alphaScale) const {
        if (cfg.backdropPixels.empty() || cfg.backdropW <= 0 || cfg.backdropH <= 0 || !c.pixels()) return;
        const int x0 = std::max<int>(0, shape.left);
        const int y0 = std::max<int>(0, shape.top);
        const int x1 = std::min<int>(c.width(), shape.right);
        const int y1 = std::min<int>(c.height(), shape.bottom);
        if (x0 >= x1 || y0 >= y1) return;
        const int sw = cfg.backdropW, sh = cfg.backdropH;
        const int bh = std::max(1, static_cast<int>(shape.bottom - shape.top));
        const int scrollX = static_cast<int>(std::fmod(scenePhase * 12.0 * scale(), static_cast<double>(sw)));
        ui::Pixel* dst = c.pixels();
        const int dstW = c.width();

        for (int y = y0; y < y1; ++y) {
            const int sy = std::clamp<int>((y - shape.top) * sh / bh, 0, sh - 1);
            for (int x = x0; x < x1; ++x) {
                const float sd = pillSignedDist(x + 0.5f, y + 0.5f, shape, radius);
                const float cov = std::clamp(0.5f - sd, 0.0f, 1.0f);
                if (cov <= 0.01f) continue;
                const int sx = (x - shape.left + scrollX) % sw;
                const std::uint32_t sp = cfg.backdropPixels[static_cast<std::size_t>(sy) * sw + sx];
                const unsigned sa = (sp >> 24) & 0xFFu;
                const unsigned a = static_cast<unsigned>((sa ? sa : 255u) * cov * alphaScale / 255.0f + 0.5f);
                if (!a) continue;
                const COLORREF col = RGB((sp >> 16) & 0xFFu, (sp >> 8) & 0xFFu, sp & 0xFFu);
                dst[static_cast<std::size_t>(y) * dstW + x] = ui::over(dst[static_cast<std::size_t>(y) * dstW + x], col, a);
            }
        }
    }

    COLORREF activeChameleonColor(int idx, COLORREF fallback, const theme::Config& cfg) const {
        if (!cfg.adaptiveTint || !hasChameleon) return fallback;
        return RGB(
            static_cast<BYTE>(std::clamp(static_cast<int>(std::lround(chamR[idx])), 0, 255)),
            static_cast<BYTE>(std::clamp(static_cast<int>(std::lround(chamG[idx])), 0, 255)),
            static_cast<BYTE>(std::clamp(static_cast<int>(std::lround(chamB[idx])), 0, 255)));
    }

    void paintCapsuleScene(ui::Canvas& c, RECT shape, float radius, const Colors& col, const theme::Config& cfg,
                           unsigned capAlpha) const {
        if (!capAlpha || col.highContrast) return;
        const float s = scale();
        const float bw = static_cast<float>(shape.right - shape.left);
        const float bh = static_cast<float>(shape.bottom - shape.top);
        const bool err = capsuleHasError();
        const bool job = runningName() != nullptr;
        const bool act = !job && tasks.any();
        const theme::SceneKind scene = err ? theme::SceneKind::none : (job ? cfg.jobScene : (act ? cfg.runScene : cfg.idleScene));
        const auto scA = [capAlpha](unsigned v) { return (v * capAlpha + 127u) / 255u; };

        if (!cfg.backdropPixels.empty() && !err && (scene == theme::SceneKind::custom || !cfg.backdropImage.empty())) {
            paintBackdropImage(c, shape, radius, cfg, scA(165));
        }

        if (err) {
            const float pulse = animationsAllowed(highContrast)
                ? (0.45f + 0.55f * static_cast<float>(0.5 + 0.5 * std::sin(borderPhase * twoPi * 2.2)))
                : 0.75f;
            const RECT inner{shape.left + px(2), shape.top + px(2), shape.right - px(2), shape.bottom - px(2)};
            if (inner.right > inner.left && inner.bottom > inner.top)
                c.fillRound(inner, std::max(1.0f, radius - 2.0f * s), col.capError, scA(static_cast<unsigned>(24.0f * pulse)));
            return;
        }

        if (paused) {
            const RECT inner{shape.left + px(2), shape.top + px(2), shape.right - px(2), shape.bottom - px(2)};
            if (inner.right > inner.left && inner.bottom > inner.top)
                c.fillRound(inner, std::max(1.0f, radius - 2.0f * s), col.capAmber, scA(18));
        }

        if (scene == theme::SceneKind::clouds) {
            const COLORREF starAccent = activeChameleonColor(0, col.capAccent, cfg);
            const COLORREF cloudBase = paused ? col.capAmber
                : (cfg.particleColor != CLR_INVALID ? cfg.particleColor
                   : (col.lightCap ? RGB(255, 255, 255) : lerpColor(RGB(232, 244, 255), starAccent, 0.20f)));
            const COLORREF cloudCore = paused ? col.capAmber : RGB(246, 251, 255);
            const float cy = shape.top + bh * 0.56f;
            for (int k = 0; k < 3; ++k) {
                const float span = bw + 52.0f * s;
                const float drift = static_cast<float>(std::fmod(scenePhase * (11.0 + k * 4.8) + k * 54.0, static_cast<double>(span)));
                const float cx = shape.left - 24.0f * s + drift;
                const float y = cy + (k - 1) * 2.8f * s;
                // 29% boosted base opacity (~74/255) with layered soft cloud body + bright puff core
                const unsigned outerA = scA(col.lightCap ? (78u - k * 11u) : (74u - k * 11u));
                const unsigned coreA = scA(col.lightCap ? (48u - k * 7u) : (44u - k * 7u));
                const float rMain = (7.4f - k * 0.8f) * s;
                c.fillCircle(cx, y, rMain, cloudBase, outerA);
                c.fillCircle(cx - 6.2f * s, y + 1.3f * s, rMain * 0.74f, cloudBase, outerA);
                c.fillCircle(cx + 6.4f * s, y + 1.5f * s, rMain * 0.70f, cloudBase, outerA);
                c.fillCircle(cx, y - 0.6f * s, rMain * 0.56f, cloudCore, coreA);
            }
            const int stars = std::min(4, cfg.particleCount);
            for (int i = 0; i < stars; ++i) {
                const float sx = shape.left + (0.17f + i * 0.22f) * bw;
                const float sy = shape.top + (0.26f + (i % 2) * 0.42f) * bh;
                const float tw = 0.42f + 0.58f * static_cast<float>(0.5 + 0.5 * std::sin(scenePhase * 2.5 + i * 1.9));
                c.fillCircle(sx, sy, 3.4f * s, starAccent, scA(static_cast<unsigned>(48.0f * tw)));
                c.fillCircle(sx, sy, 1.35f * s, lerpColor(starAccent, RGB(255, 255, 255), 0.55f),
                             scA(static_cast<unsigned>(170.0f * tw)));
            }
        } else if (scene == theme::SceneKind::fireflies) {
            const COLORREF moteCol = cfg.particleColor != CLR_INVALID ? cfg.particleColor
                : activeChameleonColor(0, col.capAccent, cfg);
            const int count = std::max(1, std::min(8, cfg.particleCount));
            const float midY = shape.top + bh * 0.5f;
            for (int i = 0; i < count; ++i) {
                const float frac = static_cast<float>(std::fmod(scenePhase * 0.16 * (1.0 + i * 0.25) + i * 0.23, 1.0));
                const float mx = shape.left + px(8) + frac * std::max(4.0f, bw - px(16));
                const float my = midY + std::sin(static_cast<float>(scenePhase * 2.0 + i * 1.7)) * 4.5f * s;
                const float glow = 0.4f + 0.6f * static_cast<float>(0.5 + 0.5 * std::sin(scenePhase * 3.1 + i * 2.1));
                c.fillCircle(mx, my, 4.2f * s, moteCol, scA(static_cast<unsigned>(66.0f * glow)));
                c.fillCircle(mx, my, 1.6f * s, moteCol, scA(static_cast<unsigned>(210.0f * glow)));
            }
        } else if (scene == theme::SceneKind::silk) {
            const float span = bw + 40.0f * s;
            const float sx = shape.left - 20.0f * s + static_cast<float>(std::fmod(scenePhase * 16.0, static_cast<double>(span)));
            const COLORREF sheen = col.lightCap ? RGB(255, 255, 255)
                : lerpColor(RGB(220, 236, 255), activeChameleonColor(0, col.capAccent, cfg), 0.25f);
            c.line(sx - 6.0f * s, static_cast<float>(shape.bottom - px(3)),
                   sx + 8.0f * s, static_cast<float>(shape.top + px(3)),
                   8.0f * s, sheen, scA(col.lightCap ? 64u : 48u));
        }
    }

    void paintCapsuleBorder(ui::Canvas& c, RECT shape, float radius, const Colors& col, const theme::Config& cfg,
                            unsigned capAlpha, ULONGLONG now) const {
        const float s = scale();
        if (col.highContrast) {
            c.strokeRound(shape, radius, 1.2f * s, col.edge, capAlpha);
            return;
        }
        auto scA = [capAlpha](unsigned v) { return (v * capAlpha + 127u) / 255u; };
        if (capsuleHasError()) {
            const float pulse = (cfg.borderError == theme::BorderStyle::pulse && animationsAllowed(highContrast))
                ? (0.42f + 0.58f * static_cast<float>(0.5 + 0.5 * std::sin(borderPhase * twoPi * 2.2)))
                : 1.0f;
            c.strokeRound(shape, radius, 1.6f * s, col.capError, scA(static_cast<unsigned>(240.0f * pulse)));
            return;
        }
        if (paused) {
            c.strokeRound(shape, radius, 1.3f * s, col.capAmber, scA(215));
            return;
        }
        const bool job = runningName() != nullptr;
        const bool act = !job && tasks.any();
        if (!job && !act) {
            c.strokeRound(shape, radius, 1.1f * s, col.capEdge, scA(155));
            return;
        }
        const auto style = job ? cfg.borderJob : cfg.borderRun;
        c.strokeRound(shape, radius, 1.0f * s, col.capEdge,
                      scA(blurBehindActive ? 72u : (col.lightCap ? 140u : 52u)));
        if (!animationsAllowed(highContrast) || style == theme::BorderStyle::solid) {
            c.strokeRound(shape, radius, 1.3f * s, job ? col.capAccent : col.capGreen, scA(210));
            return;
        }
        const float u = static_cast<float>(borderPhase - std::floor(borderPhase));
        const unsigned darkRim = col.lightCap ? 0u : scA(130u);
        if (style == theme::BorderStyle::dualMarquee) {
            const COLORREF defaultViolet = col.lightCap ? RGB(124, 58, 237) : RGB(167, 139, 250);
            const COLORREF head = cfg.jobHead != CLR_INVALID ? cfg.jobHead : activeChameleonColor(0, col.capAccent, cfg);
            const COLORREF tail = cfg.jobTail != CLR_INVALID ? cfg.jobTail : activeChameleonColor(1, defaultViolet, cfg);
            paintComet(c, static_cast<float>(shape.left), static_cast<float>(shape.top),
                       static_cast<float>(shape.right), static_cast<float>(shape.bottom),
                       radius, u, 0.24f, head, tail, 1.8f * s, scA(245), darkRim);
            paintComet(c, static_cast<float>(shape.left), static_cast<float>(shape.top),
                       static_cast<float>(shape.right), static_cast<float>(shape.bottom),
                       radius, u + 0.5f, 0.22f, tail, head, 1.65f * s, scA(225), (darkRim * 2u) / 3u);
        } else {
            const COLORREF head = cfg.marqueeHead != CLR_INVALID ? cfg.marqueeHead : activeChameleonColor(0, col.capGreen, cfg);
            const COLORREF tail = cfg.marqueeTail != CLR_INVALID ? cfg.marqueeTail : activeChameleonColor(1, col.capAccent, cfg);
            paintComet(c, static_cast<float>(shape.left), static_cast<float>(shape.top),
                       static_cast<float>(shape.right), static_cast<float>(shape.bottom),
                       radius, u, 0.28f, head, tail, 1.85f * s, scA(248), darkRim);
        }

        // Dynamic-Island Action Heartbeat Shockwaves (dual-symmetric comets racing along perimeter)
        for (const auto& sw : shockwaves) {
            if (!sw.start || now < sw.start) continue;
            const ULONGLONG el = now - sw.start;
            if (el >= 360) continue;
            const float p = static_cast<float>(el) / 360.0f;
            const float ep = easeOutCubic(p);
            const unsigned a = scA(static_cast<unsigned>(std::lround(245.0f * (1.0f - p))));
            const COLORREF swCol = sw.tint != CLR_INVALID ? sw.tint : activeChameleonColor(0, col.capGreen, cfg);
            paintComet(c, static_cast<float>(shape.left), static_cast<float>(shape.top),
                       static_cast<float>(shape.right), static_cast<float>(shape.bottom),
                       radius, 0.78f + ep * 0.52f, 0.22f * (1.0f - p * 0.4f), RGB(255, 255, 255), swCol, 2.3f * s, a);
            paintComet(c, static_cast<float>(shape.left), static_cast<float>(shape.top),
                       static_cast<float>(shape.right), static_cast<float>(shape.bottom),
                       radius, 0.78f - ep * 0.52f, -0.22f * (1.0f - p * 0.4f), RGB(255, 255, 255), swCol, 2.3f * s, a);
        }
    }

    void paintCapsuleContent(ui::Canvas& c, RECT box, const Colors& col, unsigned contentAlpha, ULONGLONG now) const {
        if (!contentAlpha) return;
        const int padX = px(12);
        const int xStart = box.left + padX;
        const int badgeExtra = badgeActive ? currentBadgeExtra(now) : 0;
        const int xLimit = std::max<int>(xStart, box.right - padX - badgeExtra);
        const int y0 = box.top, y1 = box.bottom;
        const int n = selected();

        auto drawTransientBadge = [&]() {
            if (!badgeActive || badgeExtra <= px(10) || badgeText.empty()) return;
            const float p = clamp01(badgeProgress(now));
            const unsigned ba = static_cast<unsigned>(std::lround(contentAlpha * p));
            if (ba <= 2) return;
            const int divX = std::min<int>(box.right - px(10), box.left + (badgeBaseW > 0 ? badgeBaseW : measureBaseCapsuleWidth()) - px(4));
            const float s = scale();
            const float cy = (y0 + y1) * 0.5f;
            c.line(static_cast<float>(divX), y0 + 5.0f * s, static_cast<float>(divX), y1 - 5.0f * s,
                   1.0f * s, col.capMuted, (ba * 115u + 127u) / 255u);
            const COLORREF dotCol = badgeColor != CLR_INVALID ? badgeColor : col.capGreen;
            c.fillCircle(static_cast<float>(divX) + 8.5f * s, cy, 2.7f * s, dotCol, ba);
            const int tx = divX + px(15);
            const int tr = std::max<int>(tx, box.right - px(8));
            c.text({tx, y0, tr, y1}, badgeText.c_str(), normal, col.capInk,
                   DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX, ba, true);
        };

        // Locked Capsule contains ZERO status circles/dots (not even on error).
        const wchar_t* errTxt = !paused ? statusText() : L"";
        const bool hasErrText = errTxt && *errTxt;
        const int sepW = ui::textWidth(normal, L" · ");
        const int errW = hasErrText ? ui::textWidth(normal, errTxt) : 0;
        const int errReserve = hasErrText ? (sepW + errW) : 0;

        if (const auto* job = runningName()) {
            const COLORREF colTxt = anyEnabledTaskError() ? col.capError : col.capInk;
            const int mainLim = std::max(xStart, xLimit - errReserve);
            c.text({xStart, y0, mainLim, y1}, job, normal, colTxt,
                   DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX, contentAlpha);
            if (hasErrText && mainLim + sepW < xLimit) {
                const int jw = std::min(ui::textWidth(normal, job), std::max(0, mainLim - xStart));
                int ex = xStart + jw;
                c.text({ex, y0, std::min(ex + sepW + 2, xLimit), y1}, L" · ", normal, col.capMuted,
                       DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, contentAlpha);
                ex += sepW;
                c.text({ex, y0, xLimit, y1}, errTxt, normal, col.capError,
                       DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX, contentAlpha);
            }
            drawTransientBadge();
            return;
        }
        if (n <= 0) {
            if (!hasErrText) {
                c.text({xStart, y0, xLimit, y1}, L"ok-ap", normal, col.capMuted,
                       DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX, contentAlpha, true);
            } else {
                const int okW = ui::textWidth(normal, L"ok-ap", true);
                int ex = xStart;
                c.text({ex, y0, std::min(ex + okW + 2, xLimit), y1}, L"ok-ap", normal, col.capMuted,
                       DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, contentAlpha, true);
                ex += okW;
                if (ex + sepW < xLimit) {
                    c.text({ex, y0, std::min(ex + sepW + 2, xLimit), y1}, L" · ", normal, col.capMuted,
                           DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, contentAlpha);
                    ex += sepW;
                    c.text({ex, y0, xLimit, y1}, errTxt, normal, col.capError,
                           DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX, contentAlpha);
                }
            }
            drawTransientBadge();
            return;
        }

        int totalW = 0;
        bool firstMeasure = true;
        for (int i = 0; i < taskCount; ++i) {
            if (!(tasks.*trayTasks[i].enabled)) continue;
            if (!firstMeasure) totalW += sepW;
            totalW += ui::textWidth(normal, trayTasks[i].shortName);
            firstMeasure = false;
        }

        const unsigned baseNameAlpha = paused ? (contentAlpha * 165u + 127u) / 255u : contentAlpha;
        const int mainLim = (totalW + errReserve > xLimit - xStart)
            ? std::max(xStart, xLimit - (hasErrText ? std::min(errReserve, (xLimit - xStart) / 2) : 0))
            : xLimit;

        int x = xStart;
        bool first = true;
        for (int i = 0; i < taskCount; ++i) {
            if (!(tasks.*trayTasks[i].enabled)) continue;
            if (x >= mainLim) break;
            if (!first) {
                const unsigned sepAlpha = (baseNameAlpha * 155u + 127u) / 255u;
                c.text({x, y0, std::min(x + sepW + 2, mainLim), y1}, L" · ", normal, col.capMuted,
                       DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, sepAlpha);
                x += sepW;
                if (x >= mainLim) break;
            }
            const wchar_t* label = trayTasks[i].shortName;
            const int w = ui::textWidth(normal, label);
            const bool errTask = taskHasError(trayTasks[i].id);
            COLORREF nameCol = errTask ? col.capError : col.capInk;
            unsigned nameAlpha = errTask ? std::min<unsigned>(255u, baseNameAlpha + 32u) : baseNameAlpha;
            int yLift = 0;
            if (!errTask && nameAnimActive[i] && animationsAllowed(highContrast)) {
                const ULONGLONG el = now - nameAnimStart[i];
                if (el < nameInMs) {
                    const float t = static_cast<float>(el) / static_cast<float>(nameInMs);
                    nameAlpha = static_cast<unsigned>(baseNameAlpha * t + 0.5f);
                    nameCol = lerpColor(col.highlight, col.capInk, t);
                }
            }
            if (!errTask && taskFlashStart[i] && now >= taskFlashStart[i] && animationsAllowed(highContrast)) {
                const ULONGLONG el = now - taskFlashStart[i];
                if (el < 400) {
                    const float f = 1.0f - static_cast<float>(el) / 400.0f;
                    nameCol = lerpColor(nameCol, col.lightCap ? col.capAccent : RGB(255, 255, 255), f);
                    nameAlpha = std::max(nameAlpha, contentAlpha);
                    yLift = -static_cast<int>(std::lround(1.5f * scale() * std::sin(f * 3.14159265f)));
                }
            }
            const bool clipped = (x + w > mainLim);
            c.text({x, y0 + yLift, std::min(x + w + 2, mainLim), y1 + yLift}, label, normal, nameCol,
                   DT_SINGLELINE | DT_VCENTER | (clipped ? DT_END_ELLIPSIS : 0u) | DT_NOPREFIX, nameAlpha);
            x += w;
            first = false;
        }
        if (hasErrText) {
            int ex = std::min(x, mainLim);
            if (ex + sepW < xLimit) {
                c.text({ex, y0, std::min(ex + sepW + 2, xLimit), y1}, L" · ", normal, col.capMuted,
                       DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, contentAlpha);
                ex += sepW;
                c.text({ex, y0, xLimit, y1}, errTxt, normal, col.capError,
                       DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX, contentAlpha);
            }
        }
        drawTransientBadge();
    }

    void compositeRotaryBar(ui::Canvas& c, const RECT& rotaryRc, const menu::Palette& hudPal, COLORREF panelBg,
                            const bool pageErrors[3], menu::LampState lamp, ULONGLONG now,
                            unsigned panAlpha, bool liveFx) const {
        const int rw = rotaryRc.right - rotaryRc.left;
        const int rh = rotaryRc.bottom - rotaryRc.top;
        if (rw <= 0 || rh <= 0 || !c.pixels()) return;

        if (!rotaryTile || rotaryTile->width != rw || rotaryTile->height != rh) {
            rotaryTile.reset(new(std::nothrow) ui::Dib(c.dc(), rw, rh));
        }
        if (!rotaryTile || !rotaryTile->pixels) return;
        menu::Palette rp = hudPal;
        rp.surface = panelBg;

        const wchar_t* labels[3]{i18n::tr(overlay::categories[0]),
                                 i18n::tr(overlay::categories[1]),
                                 i18n::tr(overlay::categories[2])};
        menu::RotaryState rot = hudRotary;
        rot.page = static_cast<int>(page);
        HWND catBtn = GetDlgItem(window, overlay::categoryId);
        const bool catFocused = keyboard && catBtn && GetFocus() == catBtn;
        float pageSlidePx = 0.0f;
        if (liveFx && hudPageSlideStart && now >= hudPageSlideStart && now - hudPageSlideStart < 210) {
            const float u = 1.0f - static_cast<float>(now - hudPageSlideStart) / 210.0f;
            pageSlidePx = static_cast<float>(hudPageSlideDir) * (u * u * u) * 20.0f * scale();
        }
        float crownSpark = 1.0f;
        if (liveFx && hudCrownSparkStart && now >= hudCrownSparkStart && now - hudCrownSparkStart < 360) {
            crownSpark = static_cast<float>(now - hudCrownSparkStart) / 360.0f;
        }
        const bool usePill = liveFx && !highContrast && editorPill.alpha > 0.01f;
        menu::SpringPill localPill = editorPill;
        localPill.x -= static_cast<float>(rotaryRc.left);
        localPill.y -= static_cast<float>(rotaryRc.top);
        menu::drawRotaryHeader(rotaryTile->dc, {0, 0, rw, rh}, window, rp, false, labels, rot, lamp,
                               true, pageErrors, normal, smallFont ? smallFont : normal, catFocused, now,
                               liveFx, 1.0f, pageSlidePx, usePill, crownSpark, hudPageSlideDir,
                               usePill ? &localPill : nullptr);
        GdiFlush();

        const ui::Pixel bgSolid = ui::premultiply(panelBg, 255);
        ui::Pixel* dst = c.pixels();
        const int dstW = c.width(), dstH = c.height();
        for (int sy = 0; sy < rh; ++sy) {
            const int dy = rotaryRc.top + sy;
            if (dy < 0 || dy >= dstH) continue;
            for (int sx = 0; sx < rw; ++sx) {
                const int dx = rotaryRc.left + sx;
                if (dx < 0 || dx >= dstW) continue;
                const ui::Pixel pxSrc = rotaryTile->pixels[static_cast<std::size_t>(sy) * rw + sx];
                if (pxSrc == bgSolid) continue;
                if (panAlpha == 255) {
                    dst[static_cast<std::size_t>(dy) * dstW + dx] = pxSrc;
                } else {
                    const ui::Pixel base = dst[static_cast<std::size_t>(dy) * dstW + dx];
                    dst[static_cast<std::size_t>(dy) * dstW + dx] = ui::fade(pxSrc, base, panAlpha);
                }
            }
        }
    }

    void paintEditorContent(ui::Canvas& c, RECT box, const Colors& col, const menu::Palette& hudPal,
                            unsigned contentAlpha, ULONGLONG now, bool liveFx) const {
        if (!contentAlpha) return;
        squeezedRows.clear();
        const float s = scale();
        const int w = box.right - box.left;
        const int head = px(headHeight);
        const int hy0 = box.top;
        const int hy1 = hy0 + head;

        bool pageErrors[3]{};
        computePageErrors(pageErrors);
        const menu::LampState lamp = editorLampState(pageErrors);

        // Unified Scheme B Single-Tier Header: Zenith Breathing Crown + Coaxial 3-Category Dial
        // (Zero duplicate round lamp, zero "ok-ap" title stack, zero horizontal gray divider!)
        {
            const RECT rotaryAbs{box.left, hy0, box.right, hy1};
            compositeRotaryBar(c, rotaryAbs, hudPal, col.panelBg, pageErrors, lamp, now, contentAlpha, liveFx);

            const float rotExp = hudRotary.currentExpand(now, theme::current().headerTransitionMs, liveFx);
            const float cornerFade = clamp01(1.0f - rotExp * 0.80f);
            const unsigned cornerA = static_cast<unsigned>(std::lround(contentAlpha * cornerFade));

            // Subtle 2x3 drag grip on far left
            if (cornerA > 4) {
                const float gripX = box.left + 8.5f * s;
                const float dialCy = hy0 + 17.0f * s;
                const unsigned gripA = (cornerA * 145u + 127u) / 255u;
                for (int r = -1; r <= 1; ++r) {
                    for (int colIdx = 0; colIdx <= 1; ++colIdx) {
                        c.fillCircle(gripX + colIdx * 3.0f * s, dialCy + r * 3.0f * s, 0.85f * s, col.muted, gripA);
                    }
                }
            }

            // Right micro Lock & Close icons (fading cleanly out of the way when rotary wings unfold)
            if (cornerA > 4 || col.highContrast) {
                for (int id : {headerLockId, closeId}) {
                    const RECT rect = headerAction(box.right, hy0, id);
                    const auto button = GetDlgItem(window, id);
                    const bool highlighted = button && (hot == button || (keyboard && GetFocus() == button));
                    const unsigned iconA = (highlighted || col.highContrast) ? contentAlpha : (cornerA * 185u + 127u) / 255u;
                    if (highlighted && (col.highContrast || !liveFx))
                        c.fillRound(rect, 4.f * s, col.hover, (col.hoverAlpha * contentAlpha + 127u) / 255u);
                    const auto ink = col.highContrast && highlighted ? col.onAccent : (highlighted ? col.ink : col.muted);
                    const float cx = (rect.left + rect.right) * .5f, cy = (rect.top + rect.bottom) * .5f;
                    if (id == closeId) {
                        c.line(cx - 3.0f * s, cy - 3.0f * s, cx + 3.0f * s, cy + 3.0f * s, 1.25f * s, ink, iconA);
                        c.line(cx + 3.0f * s, cy - 3.0f * s, cx - 3.0f * s, cy + 3.0f * s, 1.25f * s, ink, iconA);
                    } else {
                        drawPadlock(c, cx, cy, s * 0.88f, ink, iconA);
                    }
                }
            }
        }

        const int bodyStart = hy1;
        RECT bodyClip{box.left, std::max<LONG>(box.top, bodyStart), box.right, box.bottom - px(footerHeight)};
        c.setClip(bodyClip);

        const int pad = px(4), row = px(rowHeight);
        int y = bodyStart + px(3) - scroll;
        HWND focused = GetFocus();

        // Single unbroken Magnetic Liquid Hover Pill spanning Header -> Rows -> Bottom Actions
        const bool useEditorPill = liveFx && !col.highContrast && editorPill.alpha > 0.01f;
        if (useEditorPill) {
            c.setClip(box);
            menu::SpringPill shifted = editorPill;
            shifted.x += static_cast<float>(box.left);
            shifted.y += static_cast<float>(box.top);
            // Draw pill behind body rows & footer (header draws its own clipped slice inside compositeRotaryBar)
            if (shifted.y + shifted.h > static_cast<float>(hy1)) {
                menu::paintSpringPill(c, shifted, hudPal, false, s, static_cast<float>(contentAlpha) / 255.0f);
            }
            c.setClip(bodyClip);
        }

        int entryIdx = 0;
        for (const auto& t : entries) {
            HWND rowWin = GetDlgItem(window, t.id);
            const int rowRight = hasOptions(t) ? box.right - pad - px(22) : box.right - pad;
            const RECT r{box.left + pad, y, rowRight, y + row};
            const bool hov = rowWin && (hot == rowWin || hudOptionsOpen(window, t.id));
            const bool foc = keyboard && rowWin && focused == rowWin;
            if ((hov || foc) && (!useEditorPill || foc || hudOptionsOpen(window, t.id))) {
                const float hAlpha = hov && liveFx
                    ? clamp01(static_cast<float>(now - hotSince) / static_cast<float>(hoverMs)) : 1.0f;
                c.fillRound(r, 5.0f * s, col.hover,
                            static_cast<unsigned>((col.hoverAlpha * contentAlpha * hAlpha) / 255.0f + 0.5f));
            }
            int slideX = 0;
            if (liveFx && hudPageSlideStart && now >= hudPageSlideStart) {
                const ULONGLONG delay = static_cast<ULONGLONG>(std::min(entryIdx, 6)) * 14u;
                const ULONGLONG el = now - hudPageSlideStart;
                if (el < delay + 175u) {
                    const float localT = el <= delay ? 0.0f : clamp01(static_cast<float>(el - delay) / 175.0f);
                    const float u = 1.0f - localT;
                    slideX = static_cast<int>(std::lround(hudPageSlideDir * (u * u * u) * 18.0f * s));
                }
            }
            ++entryIdx;
            const float cy = (r.top + r.bottom) * 0.5f;
            const float cx = r.left + 11.5f * s + static_cast<float>(slideX);
            int labelOffset = 22, trail = px(6);
            const bool unavailable = disabled(t);
            COLORREF textCol = (col.highContrast && (hov || foc)) ? col.onAccent
                                                                  : (unavailable ? col.muted : col.ink);

            menu::RightBadge badge = menu::RightBadge::none;
            if (t.kind == overlay::Kind::trigger) {
                float fillT = 1.0f;
                if (liveFx && checked(t.id)) {
                    for (int ti = 0; ti < taskCount; ++ti) {
                        if (trayTasks[ti].id == t.id && taskCheckAnimStart[ti] && now >= taskCheckAnimStart[ti]) {
                            const ULONGLONG el = now - taskCheckAnimStart[ti];
                            if (el < 140u) fillT = static_cast<float>(el) / 140.0f;
                            break;
                        }
                    }
                }
                drawCheckbox(c, cx, cy, s, checked(t.id), col, unavailable ? contentAlpha / 2 : contentAlpha, fillT);
            } else if (t.kind == overlay::Kind::daily) {
                if (checked(t.id)) {
                    drawPauseBars(c, cx, cy, s, col.amber, contentAlpha);
                    badge = menu::RightBadge::runningDot;
                } else {
                    if (commands.runningOneTime) textCol = col.muted;
                    drawPlayTri(c, cx, cy, s, unavailable ? col.muted : col.accent, contentAlpha);
                }
            } else {
                labelOffset = 21;
                if (t.id == kScheduleRow && commands.scheduleActive) badge = menu::RightBadge::alarm;
            }
            if (taskHasError(t.id)) badge = menu::RightBadge::errorDot;

            int badgeConsumed = 0;
            if (badge != menu::RightBadge::none) {
                badgeConsumed = menu::drawRightBadge(c, r.right - px(6) + slideX, cy, s, hudPal, badge, contentAlpha);
            }
            const int textL = r.left + px(labelOffset) + slideX;
            const int textR = std::max<int>(textL, r.right - trail - badgeConsumed + slideX);
            const int natW = ui::textWidth(normal, t.name);
            const bool squeezed = natW > std::max(0, textR - textL);
            if (squeezed) {
                squeezedRows.insert(t.id);
                if (!col.highContrast && theme::current().showSqueezedBadge) {
                    menu::drawSqueezedExclaim(c, cx, cy, s, hudPal, t.kind != overlay::Kind::management, contentAlpha);
                }
            }
            c.text({textL, r.top, textR, r.bottom}, t.name, normal, textCol,
                   DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX, contentAlpha);

            if (hasOptions(t)) {
                HWND optBtn = GetDlgItem(window, overlay::expanderId(t));
                const RECT cr{box.right - pad - px(22), y, box.right - pad, y + row};
                const bool chov = optBtn && hot == optBtn;
                const bool cfoc = keyboard && optBtn && focused == optBtn;
                if ((chov || cfoc) && (!useEditorPill || cfoc)) {
                    c.fillRound(cr, 5.0f * s, col.hover, (col.hoverAlpha * contentAlpha + 127u) / 255u);
                }
                const float divAlpha = col.edgeAlpha * contentAlpha / 255.0f;
                if (divAlpha > 0.5f) {
                    c.line(static_cast<float>(cr.left) + 0.5f, cr.top + 4.0f * s,
                           static_cast<float>(cr.left) + 0.5f, cr.bottom - 4.0f * s, 1.0f * s,
                           col.edge, static_cast<unsigned>(divAlpha));
                }
                const float ccx = (cr.left + cr.right) * 0.5f;
                const float x1 = ccx - 1.6f * s, x2 = ccx + 1.8f * s, x3 = x1;
                const float y1 = cy - 3.2f * s, y2 = cy, y3 = cy + 3.2f * s;
                const COLORREF cc = (col.highContrast && (chov || cfoc)) ? col.onAccent : col.ink;
                c.line(x1, y1, x2, y2, 1.25f * s, cc, contentAlpha);
                c.line(x2, y2, x3, y3, 1.25f * s, cc, contentAlpha);
            }
            y += row;
        }

        // Unified Slim Inline Bottom Action Row (Pause | Lock) sharing the exact same SpringPill!
        c.setClip(box);
        const int footY = box.bottom - px(footerHeight) + px(3);
        const int mid = box.left + w / 2;
        const RECT pRect{box.left + px(6), footY, mid - px(2), footY + px(24)};
        const RECT lRect{mid + px(2), footY, box.right - px(6), footY + px(24)};

        HWND pBtn = GetDlgItem(window, pauseId);
        HWND lBtn = GetDlgItem(window, lockId);
        const bool phov = pBtn && (hot == pBtn || (keyboard && focused == pBtn));
        const bool lhov = lBtn && (hot == lBtn || (keyboard && focused == lBtn));

        // Center subtle vertical divider between Pause and Lock
        if (!col.highContrast) {
            const float divAlpha = col.edgeAlpha * contentAlpha / 255.0f;
            if (divAlpha > 0.5f) {
                c.line(static_cast<float>(mid) + 0.5f, footY + 6.0f * s,
                       static_cast<float>(mid) + 0.5f, footY + 18.0f * s, 1.0f * s,
                       col.edge, static_cast<unsigned>(divAlpha));
            }
        }

        auto paintFooterFallbackBg = [&](const RECT& rect, bool hov) {
            if (col.highContrast) {
                if (hov) c.fillRound(rect, 5.0f * s, col.hover, contentAlpha);
                else c.strokeRound(rect, 5.0f * s, 1.0f * s, col.edge, contentAlpha);
                return;
            }
            if (hov && (!useEditorPill || (keyboard && (focused == pBtn || focused == lBtn)))) {
                c.fillRound(rect, 5.5f * s, col.hover, (col.hoverAlpha * contentAlpha + 127u) / 255u);
            }
        };

        if (paused) {
            const wchar_t* resumeLbl = i18n::tr(L"继续");
            c.fillRound(pRect, 5.5f * s, col.warnBtn, contentAlpha);
            const int tw = ui::textWidth(normal, resumeLbl, true);
            const int totalW = px(12) + tw;
            const int startX = (pRect.left + pRect.right - totalW) / 2;
            drawPlayTri(c, startX + 4.0f * s, (pRect.top + pRect.bottom) * 0.5f, s, col.warnText, contentAlpha);
            c.text({startX + px(11), pRect.top, pRect.right, pRect.bottom}, resumeLbl, normal, col.warnText,
                   DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, contentAlpha, true);
        } else {
            const wchar_t* pauseLbl = i18n::tr(L"暂停");
            paintFooterFallbackBg(pRect, phov);
            const COLORREF pc = (col.highContrast && phov) ? col.onAccent : col.ink;
            const int tw = ui::textWidth(normal, pauseLbl, true);
            const int totalW = px(12) + tw;
            const int startX = (pRect.left + pRect.right - totalW) / 2;
            drawPauseBars(c, startX + 4.0f * s, (pRect.top + pRect.bottom) * 0.5f, s, pc, contentAlpha);
            c.text({startX + px(11), pRect.top, pRect.right, pRect.bottom}, pauseLbl, normal, pc,
                   DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, contentAlpha, true);
        }

        paintFooterFallbackBg(lRect, lhov);
        const COLORREF lc = (col.highContrast && lhov) ? col.onAccent : col.ink;
        const wchar_t* lockLbl = i18n::tr(L"锁定");
        const int lw = ui::textWidth(normal, lockLbl, true);
        const int lTotalW = px(13) + lw;
        const int lStartX = (lRect.left + lRect.right - lTotalW) / 2;
        drawPadlock(c, lStartX + 4.5f * s, (lRect.top + lRect.bottom) * 0.5f, s * 0.92f, lc, contentAlpha);
        c.text({lStartX + px(12), lRect.top, lRect.right, lRect.bottom}, lockLbl, normal, lc,
               DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, contentAlpha, true);

        if (maxScroll > 0) {
            const int areaH = std::max<int>(1, bodyClip.bottom - bodyStart);
            const int contentH = areaH + maxScroll;
            const int thumb = std::max(px(10), areaH * areaH / std::max(1, contentH));
            const int sy = bodyStart + scroll * (areaH - thumb) / maxScroll;
            const int tw = std::max(2, px(3));
            c.fillRound({box.right - tw - 1, sy, box.right - 1, sy + thumb}, tw * 0.5f, col.muted,
                        (160u * contentAlpha + 127u) / 255u);
        }
        c.clearClip();
    }

    void stepAnimations(ULONGLONG now) {
        const auto& cfg = theme::current();
        const double dt = lastAnimTick && now > lastAnimTick
            ? std::min(0.1, static_cast<double>(now - lastAnimTick) / 1000.0)
            : 0.0;
        lastAnimTick = now;
        if (!editing && animationsAllowed(highContrast)) {
            if (!paused) {
                scenePhase += dt * cfg.particleSpeed;
                borderPhase += dt * cfg.marqueeSpeed;
            } else if (capsuleHasError() && cfg.borderError == theme::BorderStyle::pulse) {
                borderPhase += dt * cfg.marqueeSpeed;
            }
            // Smooth exponential Chameleon ambient color interpolation
            COLORREF rawHead{}, rawTail{};
            if (cfg.adaptiveTint && ambient::read(rawHead, rawTail)) {
                const float k = hasChameleon ? (1.0f - std::exp(static_cast<float>(-dt) * 4.5f)) : 1.0f;
                const COLORREF raw[2]{rawHead, rawTail};
                for (int i = 0; i < 2; ++i) {
                    chamR[i] += (static_cast<float>(GetRValue(raw[i])) - chamR[i]) * k;
                    chamG[i] += (static_cast<float>(GetGValue(raw[i])) - chamG[i]) * k;
                    chamB[i] += (static_cast<float>(GetBValue(raw[i])) - chamB[i]) * k;
                }
                hasChameleon = true;
            } else if (!cfg.adaptiveTint) {
                hasChameleon = false;
            }
        }
        if (editing && animationsAllowed(highContrast)) {
            editorPill.step(dt > 0.0 ? static_cast<float>(dt) : 0.016f);
        }
        if (badgeActive) {
            const ULONGLONG totalMs = animationsAllowed(highContrast) ? (200u + badgeHoldMs + 220u) : badgeHoldMs;
            if (now >= badgeStart + totalMs) {
                badgeActive = false;
                badgeIsMixedReason = false;
                badgeText.clear();
                curCapW = toCapW = fromCapW = measureBaseCapsuleWidth();
                if (!editing && !morphActive && !dragging) position(work, true);
            } else {
                const int wanted = measureCapsuleWidth();
                if (wanted != curCapW) {
                    curCapW = toCapW = wanted;
                    if (!editing && !morphActive && !dragging) position(work, true);
                }
            }
        }
        if (morphActive) {
            const ULONGLONG dur = editing ? expandMs : collapseMs;
            if (now - morphStart >= dur) {
                morphActive = false;
                if (!editing)
                    std::vector<overlay::Entry>().swap(entries);
                if (!dragging) position(work, true);
            }
        }
        if (capWidthAnim) {
            const ULONGLONG el = now - capWidthStart;
            if (el >= widthMs) {
                capWidthAnim = false;
                curCapW = toCapW;
                if (!editing && !morphActive && !dragging) position(work, true);
            } else {
                const float e = easeOutCubic(static_cast<float>(el) / static_cast<float>(widthMs));
                curCapW = fromCapW + static_cast<int>(std::lround((toCapW - fromCapW) * e));
            }
        }
        for (int i = 0; i < taskCount; ++i) {
            if (nameAnimActive[i] && now - nameAnimStart[i] >= nameInMs) nameAnimActive[i] = false;
        }
        if (pulseCount > 0 && now - pulseStart >= static_cast<ULONGLONG>(pulseCount) * pulseMs) {
            pulseCount = 0;
        }
        if (idleFading) {
            const int targetA = std::clamp(cfg.idleAlpha, 40, 255);
            const ULONGLONG el = now - idleFadeStart;
            if (el >= idleDimMs) {
                idleFading = false;
                idleAlpha = static_cast<BYTE>(targetA);
            } else {
                const float t = static_cast<float>(el) / static_cast<float>(idleDimMs);
                idleAlpha = static_cast<BYTE>(std::lround(255.0f - (255 - targetA) * t));
            }
        }
        syncAnimTimer();
    }

    bool paint(bool printing = false) {
        const auto sysPal = menu::palette();
        const auto& cfg = theme::current();
        syncBlurMode(sysPal, cfg);
        const ULONGLONG now = GetTickCount64();
        RECT wr{};
        if (!GetWindowRect(window, &wr) || IsRectEmpty(&wr)) return false;
        if (!editing && blurBehindActive) {
            const RECT capRect = capsuleBoundsNow(now);
            if (!EqualRect(&wr, &capRect)) {
                SetWindowPos(window, HWND_TOPMOST, capRect.left, capRect.top,
                             std::max<int>(1, capRect.right - capRect.left),
                             std::max<int>(1, capRect.bottom - capRect.top), SWP_NOACTIVATE | SWP_NOREDRAW);
                wr = capRect;
            }
            const int cw = std::max<int>(1, wr.right - wr.left), ch = std::max<int>(1, wr.bottom - wr.top);
            if (!win11RoundCorners && (lastBlurRegionSize.cx != cw || lastBlurRegionSize.cy != ch)) {
                applyWin10BlurRegion(window, cw, ch, scale());
                lastBlurRegionSize = {cw, ch};
            }
        }
        const int winW = std::max<int>(1, wr.right - wr.left), winH = std::max<int>(1, wr.bottom - wr.top);
        HDC ref = GetDC(window);
        HDC dc = ref ? frame.begin(ref, winW, winH) : nullptr;
        if (ref) ReleaseDC(window, ref);
        if (!dc || !frame.pixels()) return false;

        const Colors col = themeColors(sysPal, cfg, blurBehindActive);
        const menu::Palette hudPal = toMenuPalette(col, sysPal, cfg);
        const float s = scale();
        const float capRadius = 8.0f * s;
        const bool liveFx = !printing && animationsAllowed(highContrast);
        ui::Canvas c(dc, frame.pixels(), frame.width(), frame.height());
        c.setClip({0, 0, winW, winH});
        c.clear(0);

        // Decoupled per-layer idle attenuation:
        // Backing & center text follow the exact original idleAlpha fade (~55%),
        // inner clouds/particles retain gentle visibility (~82%), and outer Chameleon
        // marquee border ALWAYS remains 100% vivid!
        BYTE effectiveIdle = editing ? 255 : idleAlpha;
        if (!editing && idleDimmed && shockwaveActive(now)) {
            float maxBoost = 0.0f;
            for (const auto& sw : shockwaves) {
                if (sw.start && now >= sw.start && now - sw.start < 380) {
                    maxBoost = std::max(maxBoost, 1.0f - static_cast<float>(now - sw.start) / 380.0f);
                }
            }
            const int lifted = static_cast<int>(idleAlpha) + static_cast<int>(std::lround((215 - static_cast<int>(idleAlpha)) * maxBoost));
            effectiveIdle = static_cast<BYTE>(std::clamp(lifted, static_cast<int>(idleAlpha), 255));
        }
        const float idleFactor = editing ? 1.0f : (static_cast<float>(effectiveIdle) / 255.0f);

        RECT shape{};
        float radius = 0;
        unsigned bgAlpha = 0;
        unsigned capAlpha = 0;
        unsigned panAlpha = 0;

        if (morphActive) {
            const ULONGLONG dur = editing ? expandMs : collapseMs;
            const float t = clamp01(static_cast<float>(now - morphStart) / static_cast<float>(dur));
            if (!editing && blurBehindActive) {
                shape = {0, 0, winW, winH};
            } else {
                const float back = easeOutBack(t);
                const int fromW = morphFrom.right - morphFrom.left, fromH = morphFrom.bottom - morphFrom.top;
                const int toW = targetShape.right - targetShape.left, toH = targetShape.bottom - targetShape.top;
                const int sx = targetShape.left - wr.left;
                const int sy = targetShape.top - wr.top;
                const int sw = std::clamp<int>(static_cast<int>(std::lround(fromW + (toW - fromW) * back)), 1, std::max(1, winW - sx));
                const int sh = std::clamp<int>(static_cast<int>(std::lround(fromH + (toH - fromH) * back)), 1, std::max(1, winH - sy));
                shape = {sx, sy, sx + sw, sy + sh};
            }
            const float fromR = editing ? capRadius : 8.0f * s;
            const float toR = editing ? 8.0f * s : capRadius;
            radius = fromR + (toR - fromR) * t;
            const unsigned fromBg = editing ? col.capsuleAlpha : col.panelAlpha;
            const unsigned toBg = editing ? col.panelAlpha : col.capsuleAlpha;
            bgAlpha = static_cast<unsigned>(std::lround(fromBg + (static_cast<int>(toBg) - static_cast<int>(fromBg)) * t));
            if (editing) {
                capAlpha = static_cast<unsigned>(std::lround(255.0f * clamp01(1.0f - (t * expandMs) / 120.0f)));
                panAlpha = static_cast<unsigned>(std::lround(255.0f * clamp01((t * expandMs - 60.0f) / 120.0f)));
            } else {
                panAlpha = static_cast<unsigned>(std::lround(255.0f * clamp01(1.0f - (t * collapseMs) / 90.0f)));
                capAlpha = static_cast<unsigned>(std::lround(255.0f * clamp01((t * collapseMs - 60.0f) / 90.0f)));
            }
        } else {
            shape = {0, 0, winW, winH};
            if (!editing && capWidthAnim && !blurBehindActive) {
                const int cw = std::clamp<int>(curCapW, 1, std::max<int>(1, winW));
                shape.right = cw;
            }
            radius = editing ? 8.0f * s : capRadius;
            bgAlpha = editing ? col.panelAlpha : static_cast<unsigned>(std::lround(col.capsuleAlpha * idleFactor));
            capAlpha = editing ? 0 : 255;
            panAlpha = editing ? 255 : 0;
        }

        const COLORREF bgCol = editing ? (morphActive ? lerpColor(col.capsuleBg, col.panelBg, clamp01(static_cast<float>(now - morphStart) / expandMs)) : col.panelBg)
                                       : (morphActive ? lerpColor(col.panelBg, col.capsuleBg, clamp01(static_cast<float>(now - morphStart) / collapseMs)) : col.capsuleBg);
        c.fillRound(shape, radius, bgCol, bgAlpha);

        c.setClip(shape);
        if (capAlpha) {
            const unsigned sceneAlpha = static_cast<unsigned>(std::lround(capAlpha * (0.18f + 0.82f * idleFactor)));
            const unsigned textAlpha = static_cast<unsigned>(std::lround(capAlpha * idleFactor));
            paintCapsuleScene(c, shape, radius, col, cfg, sceneAlpha);
            paintCapsuleContent(c, shape, col, textAlpha, now);
        }
        if (panAlpha) {
            paintEditorContent(c, shape, col, hudPal, panAlpha, now, liveFx);
        }
        c.clearClip();

        if (!editing && !morphActive) {
            // Outer border / Chameleon marquee stays 100% vivid (capAlpha == 255) even when idle-dimmed!
            paintCapsuleBorder(c, shape, radius, col, cfg, capAlpha, now);
        } else {
            c.strokeRound(shape, radius, 1.0f * s, (editing && dragging && !col.highContrast) ? col.accent : col.edge,
                          (editing && dragging && !col.highContrast) ? 160u : col.edgeAlpha);
            if (editing && !morphActive && hudMouseActive && liveFx && !col.highContrast) {
                POINT cur{};
                if (GetCursorPos(&cur)) {
                    ScreenToClient(window, &cur);
                    menu::drawRevealBorder(c, shape, radius, cur, hudPal, s, col.accent, 1.0f);
                }
            }
        }

        GdiFlush();
        if (printing) return true;
        if (blurBehindActive) {
            if (appliedLayeredAlpha != 255) {
                SetLayeredWindowAttributes(window, 0, 255, LWA_ALPHA);
                appliedLayeredAlpha = 255;
            }
            if (IsWindowVisible(window)) {
                RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
            }
            return true;
        }
        POINT dst{wr.left, wr.top}, src{};
        SIZE size{winW, winH};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        return UpdateLayeredWindow(window, nullptr, &dst, &size, dc, &src, 0, &blend, ULW_ALPHA) != FALSE;
    }

    static LRESULT CALLBACK buttonProc(HWND row, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<View*>(GetWindowLongPtrW(GetParent(row), GWLP_USERDATA));
        if (!self) return DefWindowProcW(row, msg, wp, lp);
        const int id = GetDlgCtrlID(row);
        if (msg == WM_ERASEBKGND) return TRUE;
        if (msg == WM_PAINT) { PAINTSTRUCT ps{}; BeginPaint(row, &ps); EndPaint(row, &ps); return 0; }
        if (msg == WM_PRINT || msg == WM_PRINTCLIENT) return 0;
        if (msg == BM_GETCHECK) return self->checked(id) ? BST_CHECKED : BST_UNCHECKED;
        if (msg == BM_CLICK) { self->activate(id); return 0; }
        if (msg == WM_MOUSEWHEEL && id == overlay::categoryId) {
            const int delta = GET_WHEEL_DELTA_WPARAM(wp);
            if (delta) self->rotateHeader(delta < 0 ? 1 : -1, false);
            return 0;
        }
        if (msg == WM_LBUTTONDOWN) {
            self->keyboard = false;
            self->hudClickZone = 0;
            self->hudPressedExpanded = false;
            self->hudHeaderDragArmed = (id == overlay::categoryId);
            if (self->hudHeaderDragArmed) GetCursorPos(&self->hudHeaderDragStart);
            if (id == overlay::categoryId && self->hudRotary.expanded) {
                self->hudPressedExpanded = true;
                RECT rc{};
                GetClientRect(row, &rc);
                self->hudClickZone = self->hudRotary.zoneAt(GET_X_LPARAM(lp), self->px(4),
                                                             std::max(self->px(5), static_cast<int>(rc.right) - self->px(4)),
                                                             self->scale());
            }
        }
        if (msg == WM_LBUTTONUP) {
            self->hudHeaderDragArmed = false;
            const auto res = CallWindowProcW(self->standardButton, row, msg, wp, lp);
            self->hudClickZone = 0;
            self->hudPressedExpanded = false;
            return res;
        }
        if (msg == WM_MOUSEMOVE) {
            if (self->hudHeaderDragArmed && (wp & MK_LBUTTON)) {
                POINT cur{};
                if (GetCursorPos(&cur) &&
                    (std::abs(cur.x - self->hudHeaderDragStart.x) >= GetSystemMetrics(SM_CXDRAG) ||
                     std::abs(cur.y - self->hudHeaderDragStart.y) >= GetSystemMetrics(SM_CYDRAG))) {
                    self->hudHeaderDragArmed = false;
                    ReleaseCapture();
                    SendMessageW(self->window, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(cur.x, cur.y));
                    return 0;
                }
            } else {
                self->hudHeaderDragArmed = false;
            }
            self->hudMouseActive = true;
            const bool entered = self->keyboard || self->hot != row;
            self->keyboard = false;
            const ULONGLONG nowMove = GetTickCount64();
            if (entered) {
                self->cancelHelp();
                self->hot = row;
                self->hotSince = nowMove;
                self->lastMoveRepaintTick = nowMove;
                self->syncEditorPillTarget();
                KillTimer(self->window, leaveTimerId);
                if (!hudOptionsEditing(self->window))
                    SetTimer(self->window, submenuTimerId, 105, nullptr);
                TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, row, 0};
                TrackMouseEvent(&t);
                self->syncAnimTimer();
                self->invalidate();
                if (self->helpFor(id))
                    SetTimer(self->window, helpTimerId, 500, nullptr);
            } else if (!self->lastMoveRepaintTick || nowMove - self->lastMoveRepaintTick >= 15) {
                self->lastMoveRepaintTick = nowMove;
                self->invalidate();
            }
            if (id == overlay::categoryId) {
                const auto& cfg = theme::current();
                const ULONGLONG now = GetTickCount64();
                self->hudRotary.hovered = true;
                KillTimer(self->window, hudRotaryLeaveTimer);
                if (!self->hudRotary.expanded && cfg.headerMode == theme::HeaderMode::ring) {
                    if (cfg.ringHoverDelayMs <= 0) {
                        self->hudRotary.expandStartVal = self->hudRotary.currentExpand(
                            now, cfg.headerTransitionMs, animationsAllowed(self->highContrast));
                        self->hudRotary.expanded = true;
                        self->hudRotary.expandAnimStart = now;
                        self->syncEditorPillTarget();
                        self->invalidate();
                        self->syncAnimTimer();
                    } else {
                        SetTimer(self->window, hudRotaryHoverTimer, static_cast<UINT>(cfg.ringHoverDelayMs), nullptr);
                    }
                } else if (self->hudRotary.expanded) {
                    RECT rc{};
                    GetClientRect(row, &rc);
                    const int zone = self->hudRotary.zoneAt(GET_X_LPARAM(lp), self->px(4),
                                                            std::max(self->px(5), static_cast<int>(rc.right) - self->px(4)),
                                                            self->scale());
                    if (self->hudRotary.hotZone != zone) {
                        self->hudRotary.hotZone = zone;
                        self->syncEditorPillTarget();
                        self->invalidate();
                        self->syncAnimTimer();
                    }
                    if (zone == 0) {
                        self->hudRotary.lockedZone = 0;
                        self->hudRotary.pendingZone = 0;
                        self->hudRotary.dwellStart = 0;
                        KillTimer(self->window, hudRotaryDwellTimer);
                    } else if (cfg.ringAutoCenterMs > 0 && zone != self->hudRotary.lockedZone &&
                               now >= self->hudRotary.cooldownUntil &&
                               (zone != self->hudRotary.pendingZone || !self->hudRotary.dwellStart)) {
                        self->hudRotary.pendingZone = zone;
                        self->hudRotary.dwellStart = now;
                        SetTimer(self->window, hudRotaryDwellTimer, static_cast<UINT>(cfg.ringAutoCenterMs), nullptr);
                    }
                }
            }
            if (self->help.window()) {
                POINT cursor{};
                if (GetCursorPos(&cursor)) {
                    RECT ex{};
                    const RECT* avoid = nullptr;
                    if (hudOptionsOpen(self->window)) {
                        for (const auto* cls : {L"OkApTaskOptions", L"OkApTaskChoices", L"OkApTaskChoiceGroup"}) {
                            for (HWND p = FindWindowExW(nullptr, nullptr, cls, nullptr); p;
                                 p = FindWindowExW(nullptr, p, cls, nullptr)) {
                                if (IsWindowVisible(p) && hudOptionsOwns(self->window, p)) {
                                    GetWindowRect(p, &ex);
                                    avoid = &ex;
                                    break;
                                }
                            }
                            if (avoid) break;
                        }
                    }
                    self->help.moveTo(cursor, avoid);
                }
            }
        }
        if (msg == WM_MOUSELEAVE || msg == WM_NCDESTROY) {
            if (id == overlay::categoryId) {
                self->hudRotary.hovered = false;
                self->hudRotary.hotZone = 0;
                self->hudRotary.pendingZone = 0;
                self->hudRotary.dwellStart = 0;
                KillTimer(self->window, hudRotaryHoverTimer);
                KillTimer(self->window, hudRotaryDwellTimer);
                if (msg == WM_MOUSELEAVE && self->hudRotary.expanded) {
                    SetTimer(self->window, hudRotaryLeaveTimer, 180, nullptr);
                } else {
                    self->hudRotary.expanded = false;
                    self->hudRotary.lockedZone = 0;
                }
            }
            if (self->hot == row) {
                self->cancelHelp();
                self->hot = nullptr;
                self->syncEditorPillTarget();
                KillTimer(self->window, submenuTimerId);
                if (msg == WM_MOUSELEAVE && hudOptionsOpen(self->window))
                    SetTimer(self->window, leaveTimerId, 340, nullptr);
                self->syncAnimTimer();
                self->invalidate();
            }
        }
        if (msg == WM_SETFOCUS) { self->reveal(row); self->invalidate(); }
        if (msg == WM_KILLFOCUS) self->invalidate();
        if (msg == WM_GETDLGCODE) {
            auto* key = reinterpret_cast<const MSG*>(lp);
            if (key && (key->wParam == VK_ESCAPE || key->wParam == VK_RETURN || key->wParam == VK_LEFT ||
                        key->wParam == VK_RIGHT || key->wParam == VK_UP || key->wParam == VK_DOWN ||
                        key->wParam == VK_HOME || key->wParam == VK_END))
                return DLGC_WANTMESSAGE;
        }
        if (msg == WM_KEYDOWN) {
            self->keyboard = true;
            self->cancelHelp();
            if (wp == VK_ESCAPE) { PostMessageW(self->owner, kOverlayLock, 0, 0); return 0; }
            if (wp == VK_RETURN) { if (!(lp & (1L << 30))) self->activate(id); return 0; }
            if (id == overlay::categoryId && (wp == VK_LEFT || wp == VK_RIGHT)) {
                if (!(lp & (1L << 30))) self->rotateHeader(wp == VK_LEFT ? -1 : 1, false);
                return 0;
            }
            if (wp == VK_RIGHT) {
                auto* task = self->entryFor(id);
                if (!task)
                    task = self->entryFor(id, true);
                if (task && self->showOptions(*task, true))
                    return 0;
            }
            if (wp == VK_LEFT && hudOptionsOpen(self->window)) {
                closeHudOptions(self->window, true);
                self->invalidate();
                return 0;
            }
            if (wp == VK_UP || wp == VK_DOWN || wp == VK_HOME || wp == VK_END) {
                self->moveFocus(id, wp);
                return 0;
            }
        }
        return CallWindowProcW(self->standardButton, row, msg, wp, lp);
    }

    static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            auto* create = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto* self = reinterpret_cast<View*>(GetWindowLongPtrW(w, GWLP_USERDATA));
        if (!self) return DefWindowProcW(w, msg, wp, lp);
        switch (msg) {
        case kHudOptionsChanged:
            self->setNames();
            self->invalidate();
            return 0;
        case kHudManageRow:
            if (static_cast<int>(wp) == kRoutesRow || static_cast<int>(wp) == kKeyMappingRow ||
                static_cast<int>(wp) == kPatrolRow || static_cast<int>(wp) == kWorkshopRow) {
                PostMessageW(self->owner, kManageSettings, wp, 0);
                return 0;
            }
            if (self->editing && self->selectPage(PanelPage::manage, false)) {
                SendMessageW(self->owner, kPanelPageChanged, static_cast<WPARAM>(PanelPage::manage), 0);
                if (auto* entry = self->entryFor(static_cast<int>(wp)))
                    self->showOptions(*entry, true);
            }
            return 0;
        case repaint:
            if (!self->dirty) return 0;
            self->dirty = false;
            self->paint();
            return 0;
        case WM_TIMER:
            if (wp == submenuTimerId) {
                KillTimer(w, submenuTimerId);
                if (!self->hot || self->dragging || hudOptionsEditing(w))
                    return 0;
                auto id = GetDlgCtrlID(self->hot);
                auto* e = self->entryFor(id);
                if (!e)
                    e = self->entryFor(id, true);
                if (e && self->hasOptions(*e)) {
                    if (!hudOptionsOpen(w, e->id))
                        self->showOptions(*e, false);
                } else {
                    closeHudOptions(w);
                }
                return 0;
            }
            if (wp == leaveTimerId) {
                KillTimer(w, leaveTimerId);
                POINT point{};
                if (!hudOptionsOpen(w) || hudOptionsEditing(w) || !GetCursorPos(&point))
                    return 0;
                HWND hit = WindowFromPoint(point);
                HWND top = hit ? GetAncestor(hit, GA_ROOT) : nullptr;
                for (; top; top = GetWindow(top, GW_OWNER))
                    if (top == w)
                        return 0;
                closeHudOptions(w);
                self->invalidate();
                return 0;
            }
            if (wp == helpTimerId) {
                KillTimer(w, helpTimerId);
                POINT pt{};
                if (self->hot && GetCursorPos(&pt) && WindowFromPoint(pt) == self->hot) {
                    const auto sysPal = menu::palette();
                    const auto& cfg = theme::current();
                    const Colors col = themeColors(sysPal, cfg);
                    const menu::Palette colors = toMenuPalette(col, sysPal, cfg);
                    RECT ex{};
                    const RECT* avoid = nullptr;
                    if (hudOptionsOpen(w)) {
                        for (const auto* cls : {L"OkApTaskOptions", L"OkApTaskChoices", L"OkApTaskChoiceGroup"}) {
                            for (HWND p = FindWindowExW(nullptr, nullptr, cls, nullptr); p;
                                 p = FindWindowExW(nullptr, p, cls, nullptr)) {
                                if (IsWindowVisible(p) && hudOptionsOwns(w, p)) {
                                    GetWindowRect(p, &ex);
                                    avoid = &ex;
                                    break;
                                }
                            }
                            if (avoid) break;
                        }
                    }
                    if (auto* desc = self->helpFor(GetDlgCtrlID(self->hot));
                        desc && self->help.show(self->hot, pt, desc, colors, true, avoid))
                        SetTimer(w, expireHelpTimerId, 7000, nullptr);
                }
                return 0;
            }
            if (wp == expireHelpTimerId) {
                self->cancelHelp();
                return 0;
            }
            if (wp == hudRotaryHoverTimer) {
                KillTimer(w, hudRotaryHoverTimer);
                const auto& cfg = theme::current();
                const ULONGLONG now = GetTickCount64();
                if (self->hudRotary.hovered && !self->hudRotary.expanded && cfg.headerMode == theme::HeaderMode::ring) {
                    self->hudRotary.expandStartVal = self->hudRotary.currentExpand(
                        now, cfg.headerTransitionMs, animationsAllowed(self->highContrast));
                    self->hudRotary.expanded = true;
                    self->hudRotary.expandAnimStart = now;
                    self->syncEditorPillTarget();
                    self->invalidate();
                    self->syncAnimTimer();
                }
                return 0;
            }
            if (wp == hudRotaryLeaveTimer) {
                KillTimer(w, hudRotaryLeaveTimer);
                const auto& cfg = theme::current();
                const ULONGLONG now = GetTickCount64();
                if (!self->hudRotary.hovered && self->hudRotary.expanded) {
                    self->hudRotary.expandStartVal = self->hudRotary.currentExpand(
                        now, cfg.headerTransitionMs, animationsAllowed(self->highContrast));
                    self->hudRotary.expanded = false;
                    self->hudRotary.lockedZone = 0;
                    self->hudRotary.expandAnimStart = now;
                    self->syncEditorPillTarget();
                    self->invalidate();
                    self->syncAnimTimer();
                }
                return 0;
            }
            if (wp == hudRotaryDwellTimer) {
                KillTimer(w, hudRotaryDwellTimer);
                const ULONGLONG now = GetTickCount64();
                if (self->hudRotary.hovered && self->hudRotary.expanded && self->hudRotary.pendingZone != 0 &&
                    self->hudRotary.pendingZone != self->hudRotary.lockedZone && now >= self->hudRotary.cooldownUntil) {
                    self->rotateHeader(self->hudRotary.pendingZone, true);
                }
                return 0;
            }
            if (wp == animTimerId) {
                self->stepAnimations(GetTickCount64());
                self->dirty = false;
                self->paint();
                return 0;
            }
            if (wp == idleTimerId) {
                KillTimer(w, idleTimerId);
                const auto& cfg = theme::current();
                if (!self->editing) {
                    self->idleDimmed = true;
                    if (animationsAllowed(self->highContrast)) {
                        self->idleFading = true;
                        self->idleFadeStart = GetTickCount64();
                        self->syncAnimTimer();
                    } else {
                        self->idleAlpha = static_cast<BYTE>(std::clamp(cfg.idleAlpha, 40, 255));
                        self->paint();
                    }
                }
                return 0;
            }
            break;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(w, &ps);
            if (self->blurBehindActive && hdc) {
                RECT r{};
                GetClientRect(w, &r);
                self->frame.present(hdc, r.right, r.bottom);
            }
            EndPaint(w, &ps);
            return 0;
        }
        case WM_PRINT:
        case WM_PRINTCLIENT: {
            RECT r{};
            GetClientRect(w, &r);
            self->paint(true);
            self->frame.present(reinterpret_cast<HDC>(wp), r.right, r.bottom);
            if (self->editing) self->dirty = true;
            return 0;
        }
        case WM_ERASEBKGND: return TRUE;
        case WM_MOUSEACTIVATE: if (!self->editing) return MA_NOACTIVATE; break;
        case WM_NCHITTEST: {
            if (!self->editing) return HTTRANSPARENT;
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(w, &p);
            RECT wr{};
            GetWindowRect(w, &wr);
            RECT localShape = self->morphActive
                ? RECT{self->targetShape.left - wr.left, self->targetShape.top - wr.top,
                       self->targetShape.right - wr.left, self->targetShape.bottom - wr.top}
                : RECT{0, 0, wr.right - wr.left, wr.bottom - wr.top};
            if (!PtInRect(&localShape, p)) return HTTRANSPARENT;
            if ((p.y >= localShape.top && p.y < localShape.top + self->px(5) &&
                 p.x < localShape.right - self->px(headerActionsWidth)) ||
                (p.y >= localShape.top && p.y < localShape.top + self->px(headHeight) &&
                 p.x < localShape.left + self->px(18)))
                return HTCAPTION;
            break;
        }
        case WM_COMMAND:
            if (LOWORD(wp) == IDCANCEL) { PostMessageW(self->owner, kOverlayLock, 0, 0); return 0; }
            if (lp && reinterpret_cast<HWND>(lp) == GetDlgItem(w, LOWORD(wp)) && HIWORD(wp) == BN_CLICKED)
                self->activate(LOWORD(wp));
            return 0;
        case WM_CLOSE: PostMessageW(self->owner, kOverlayClose, 0, 0); return 0;
        case WM_MOUSEWHEEL:
            self->setScroll(self->scroll - MulDiv(GET_WHEEL_DELTA_WPARAM(wp), self->px(rowHeight * 2), WHEEL_DELTA));
            return 0;
        case WM_VSCROLL:
            if (LOWORD(wp) == SB_BOTTOM) self->setScroll(self->maxScroll);
            if (LOWORD(wp) == SB_TOP) self->setScroll(0);
            return 0;
        case WM_ENTERSIZEMOVE: {
            self->cancelHelp();
            closeHudOptions(w);
            bool snap = false;
            if (self->morphActive) {
                self->morphActive = false;
                snap = true;
            }
            if (snap) {
                self->position(self->work, true);
                self->syncAnimTimer();
            }
            self->dragging = true;
            self->paint();
            return 0;
        }
        case WM_MOVE:
            if (self->dragging && !self->morphActive) GetWindowRect(w, &self->targetShape);
            return 0;
        case WM_MOVING: {
            auto& moved = *reinterpret_cast<RECT*>(lp);
            const RECT& area = self->work;
            const LONG x = std::clamp<LONG>(moved.left, area.left, std::max(area.left, area.right - (moved.right - moved.left)));
            const LONG y = std::clamp<LONG>(moved.top, area.top, std::max(area.top, area.bottom - (moved.bottom - moved.top)));
            OffsetRect(&moved, x - moved.left, y - moved.top);
            return TRUE;
        }
        case WM_EXITSIZEMOVE:
            if (self->dragging) {
                self->dragging = false;
                self->moved();
            }
            return 0;
        case WM_DPICHANGED: PostMessageW(w, reflow, HIWORD(wp), 0); return 0;
        case reflow: {
            self->setFonts(static_cast<UINT>(wp));
            self->toCapW = self->curCapW = self->fromCapW = self->measureCapsuleWidth();
            RECT r{};
            if (gameArea(self->game, r)) self->position(r, true);
            return 0;
        }
        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED:
        case WM_DWMCOMPOSITIONCHANGED:
            invalidateDwmCache();
            self->highContrast = menu::palette().highContrast;
            self->syncBlurMode();
            self->invalidate();
            return 0;
        case WM_NCDESTROY:
            self->window = nullptr;
            SetWindowLongPtrW(w, GWLP_USERDATA, 0);
            break;
        }
        return DefWindowProcW(w, msg, wp, lp);
    }
};

GameOverlay::GameOverlay() = default;
GameOverlay::~GameOverlay() = default;
void GameOverlay::hide() {
    if (view_)
        closeHudOptions(view_->window);
    view_.reset();
}
bool GameOverlay::owns(HWND w) const {
    if (!w || !view_) return false;
    if (hudOptionsOwns(view_->window, w))
        return true;
    for (HWND top = GetAncestor(w, GA_ROOT); top; top = GetWindow(top, GW_OWNER))
        if (top == view_->window) return true;
    return false;
}
HWND GameOverlay::editorWindow() const { return view_ && view_->editing ? view_->window : nullptr; }
bool GameOverlay::resumeTextEdit(OptionId id) {
    if (!editorWindow())
        return false;
    if (resumeHudTextEdit(view_->window, id))
        return true;
    const auto group = optionGroup(id);
    if (view_->page != PanelPage::triggers) {
        if (!view_->selectPage(PanelPage::triggers, false))
            return false;
        SendMessageW(view_->owner, kPanelPageChanged, static_cast<WPARAM>(PanelPage::triggers), 0);
    }
    for (const auto& e : view_->entries)
        if (e.group == group && view_->showOptions(e, false))
            return resumeHudTextEdit(view_->window, id);
    return false;
}

void GameOverlay::setStatus(const wchar_t* title) {
    const wchar_t* value = title ? std::wcsstr(title, L" · ") : nullptr;
    value = value ? value + 3 : L"";
    if (!std::wcscmp(value, L"已连接") || !std::wcscmp(value, L"等待游戏") || !std::wcscmp(value, L"等待画面") ||
        std::wcsstr(value, L"编辑") || std::wcsstr(value, L"已暂停")) {
        value = L"";
    } else if (std::wcsstr(value, L"16:9")) {
        value = L"需 16:9";
    } else if (std::wcsstr(value, L"管理员")) {
        value = L"需管理员权限";
    } else if (!menu::isErrorStatusText(value)) {
        value = L"";
    }
    if (status_ == value) return;
    status_ = value;
    if (view_ && view_->window) view_->refreshStatus(*value != 0);
}

void GameOverlay::setPositionSaveFailed(bool failed) {
    if (positionSaveFailed_ == failed) return;
    positionSaveFailed_ = failed;
    if (view_ && view_->window) view_->refreshStatus(false);
}

void GameOverlay::setSettingsSaveFailed(bool failed) {
    if (settingsSaveFailed_ == failed) return;
    settingsSaveFailed_ = failed;
    if (view_ && view_->window) view_->refreshStatus(false);
}

void GameOverlay::setPosition(OverlayPosition position) {
    if (position_.x == position.x && position_.y == position.y) return;
    position_ = position;
    if (view_ && view_->window && !view_->dragging) {
        RECT r{};
        if (gameArea(view_->game, r)) view_->position(r, true);
    }
}

bool GameOverlay::show(HWND owner, HWND game, bool editing, const TaskSwitches& tasks,
                       const TaskOptions& options, bool paused, bool lockKeyAvailable, bool pauseKeyAvailable,
                       PanelCommands commands) {
    RECT area{};
    if (!owner || !gameArea(game, area)) { hide(); return false; }
    bool fresh = !view_ || !view_->window || view_->owner != owner || view_->game != game || view_->editing != editing;
    RECT morphRect{};
    bool hasMorph = false;
    if (fresh) {
        if (view_ && view_->window && view_->game == game && view_->editing != editing) {
            morphRect = view_->targetShape;
            if (!view_->editing && view_->curCapW > 0) {
                morphRect.right = morphRect.left + std::min<LONG>(view_->curCapW, view_->work.right - view_->work.left);
            }
            hasMorph = !IsRectEmpty(&morphRect);
        }
        hide();
        view_.reset(new(std::nothrow) View{});
        if (!view_) return false;
        view_->owner = owner;
        view_->game = game;
        view_->editing = editing;
        view_->saved = &position_;
        view_->positionSaveFailed = &positionSaveFailed_;
        view_->settingsSaveFailed = &settingsSaveFailed_;
        view_->status = &status_;
        view_->lastMixedReasonPopAt = &lastMixedReasonPopAt_;
    }
    update(tasks, options, paused, lockKeyAvailable, pauseKeyAvailable, commands);
    if (fresh && !view_->create(area, hasMorph ? &morphRect : nullptr)) { hide(); return false; }
    if (fresh && !editing && view_->prevMixedOrState) {
        view_->triggerOrUpdateMixedReason(0, GetTickCount64());
    }
    if (!fresh) {
        view_->position(area);
        if (!editing && !view_->dragging && view_->window)
            SetWindowPos(view_->window, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOREDRAW);
    }
    return true;
}

void GameOverlay::update(const TaskSwitches& tasks, const TaskOptions& options, bool paused,
                         bool lockKeyAvailable, bool pauseKeyAvailable, PanelCommands commands) {
    if (!view_) return;
    auto& v = *view_;
    bool changed = v.paused != paused || v.lockKey != lockKeyAvailable || v.pauseKey != pauseKeyAvailable;
    commands.paused = paused;
    changed |= v.commands.installedComponents != commands.installedComponents ||
               v.commands.busyComponent != commands.busyComponent ||
               v.commands.runningGroups != commands.runningGroups ||
               v.commands.overlayEditing != commands.overlayEditing ||
               v.commands.scheduleActive != commands.scheduleActive ||
               v.shownGeneration != i18n::generation;
    v.shownGeneration = i18n::generation;
    const bool uiLangChanged = v.options.uiLanguage != options.uiLanguage;
    changed |= uiLangChanged;
    v.options.uiLanguage = options.uiLanguage;
    const auto& curTheme = theme::current();
    const bool themeChanged = v.activeThemePack != curTheme.themePack || v.activeHudTheme != curTheme.hudTheme;
    if (themeChanged) {
        v.activeThemePack = curTheme.themePack;
        v.activeHudTheme = curTheme.hudTheme;
        v.cachedEditorWidth = 0;
        changed = true;
    }
    v.options.themePack = theme::activePackIndex();
    changed |= v.commands.runningOneTime != commands.runningOneTime ||
               v.commands.launchingGame != commands.launchingGame ||
               v.commands.non169Window != commands.non169Window;
    const bool hostPageChanged = commands.page != v.commands.page;
    v.commands = commands;
    if (!v.window && static_cast<unsigned>(commands.page) < 3) {
        v.page = commands.page;
        v.hudRotary.page = static_cast<int>(v.page);
    }
    bool tasksChanged = false;
    int firstNewlyEnabledId = 0;
    const auto now = GetTickCount64();
    for (int i = 0; i < taskCount; ++i) {
        const bool nowOn = tasks.*trayTasks[i].enabled;
        const bool wasOn = v.tasks.*trayTasks[i].enabled;
        if (nowOn != wasOn) {
            changed = true;
            tasksChanged = true;
            if (!wasOn && nowOn && !firstNewlyEnabledId) firstNewlyEnabledId = trayTasks[i].id;
            if (v.window && !wasOn && nowOn && animationsAllowed(v.highContrast)) {
                v.nameAnimStart[i] = now;
                v.nameAnimActive[i] = true;
                v.taskCheckAnimStart[i] = now;
            }
        }
    }
    if (v.editing) {
        updateHudOptions(v.window, tasks, options, commands);
        if (v.options.collection.miningBlacklist != options.collection.miningBlacklist ||
            v.options.collection.loggingBlacklist != options.collection.loggingBlacklist ||
            v.options.collection.pickupBlacklist != options.collection.pickupBlacklist ||
            v.options.collection.filterNames != options.collection.filterNames ||
            v.options.minigames.rhythm != options.minigames.rhythm)
            changed = true;
        v.options = options;
        if (v.window && hostPageChanged && v.page != commands.page) {
            v.selectPage(commands.page, false);
            changed = true;
        }
    } else {
        if (v.options.collection.miningBlacklist != options.collection.miningBlacklist ||
            v.options.collection.loggingBlacklist != options.collection.loggingBlacklist ||
            v.options.collection.pickupBlacklist != options.collection.pickupBlacklist ||
            v.options.collection.filterNames != options.collection.filterNames ||
            v.options.collection.mining != options.collection.mining ||
            v.options.collection.logging != options.collection.logging ||
            v.options.collection.pickup != options.collection.pickup ||
            v.options.minigames.rhythm != options.minigames.rhythm ||
            v.options.language != options.language) {
            v.options = options;
            changed = true;
        }
    }
    const bool becamePaused = !v.paused && paused;
    v.tasks = tasks;
    v.paused = paused;
    v.lockKey = lockKeyAvailable;
    v.pauseKey = pauseKeyAvailable;
    if (v.window && uiLangChanged) v.setFonts(v.dpi);
    int orRun = 0, orBlk = 0;
    v.evaluateOrCounts(orRun, orBlk);
    const bool nowMixedOr = !v.paused && !v.runningName() && !v.capsuleHasError() && orRun > 0 && orBlk > 0;
    const bool enteredMixedOr = !v.prevMixedOrState && nowMixedOr;
    v.prevMixedOrState = nowMixedOr;
    if (!changed || !v.window) {
        if (v.window && !v.editing && enteredMixedOr) v.triggerOrUpdateMixedReason(firstNewlyEnabledId, now);
        return;
    }

    v.setNames();
    if (v.editing && !IsRectEmpty(&v.work)) v.position(v.work, true);
    v.resetIdleTimer();
    if (becamePaused) v.triggerPulse(1);

    if (!v.editing && !IsRectEmpty(&v.work)) {
        if (enteredMixedOr || (!nowMixedOr && v.badgeActive && v.badgeIsMixedReason)) {
            v.triggerOrUpdateMixedReason(firstNewlyEnabledId, now);
        }
        const int nextW = v.measureCapsuleWidth();
        if (animationsAllowed(v.highContrast) && (tasksChanged || nextW != v.toCapW)) {
            v.fromCapW = v.curCapW;
            v.toCapW = nextW;
            v.capWidthStart = now;
            v.capWidthAnim = true;
            if (nextW > v.curCapW) {
                v.curCapW = nextW;
                v.position(v.work, true);
                v.curCapW = v.fromCapW;
            }
            v.syncAnimTimer();
        } else {
            v.curCapW = v.toCapW = v.fromCapW = nextW;
            v.position(v.work, true);
        }
    }
    v.syncAnimTimer();
    v.invalidate();
}

void GameOverlay::pulseTask(int taskId, COLORREF tint) {
    if (!view_ || !view_->window || view_->editing) return;
    auto& v = *view_;
    if (!animationsAllowed(v.highContrast)) return;
    const ULONGLONG now = GetTickCount64();
    std::size_t slot = 0;
    ULONGLONG oldest = v.shockwaves[0].start;
    for (std::size_t i = 0; i < v.shockwaves.size(); ++i) {
        if (!v.shockwaves[i].start || now - v.shockwaves[i].start >= 380) { slot = i; break; }
        if (v.shockwaves[i].start < oldest) { oldest = v.shockwaves[i].start; slot = i; }
    }
    v.shockwaves[slot] = {now, tint};
    for (int i = 0; i < taskCount; ++i) {
        if (trayTasks[i].id == taskId) {
            v.taskFlashStart[i] = now;
            break;
        }
    }
    v.syncAnimTimer();
    v.invalidate();
}

void GameOverlay::showTransientBadge(const wchar_t* text, COLORREF dotColor, ULONGLONG holdMs) {
    if (!view_ || !view_->window || view_->editing || !text || !*text) return;
    auto& v = *view_;
    const ULONGLONG now = GetTickCount64();
    v.badgeBaseW = v.measureBaseCapsuleWidth();
    v.badgeText = text;
    v.badgeColor = dotColor;
    v.badgeStart = now;
    v.badgeHoldMs = std::clamp<ULONGLONG>(holdMs, 400, 5000);
    v.badgeActive = true;
    v.badgeIsMixedReason = false;
    v.resetIdleTimer();
    if (!IsRectEmpty(&v.work)) {
        v.curCapW = v.toCapW = v.measureCapsuleWidth();
        v.position(v.work, true);
    }
    v.syncAnimTimer();
    v.invalidate();
}

void GameOverlay::onUserTaskInteraction(int focusedTaskId) {
    if (!view_ || !view_->window || view_->editing) return;
    view_->triggerOrUpdateMixedReason(focusedTaskId, GetTickCount64());
}

} // namespace lite
