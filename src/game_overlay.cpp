#include "game_overlay.h"
#include "i18n/text.h"
#include "components/features.h"
#include "option_editor.h"
#include "overlay_items.h"
#include "menu_tip.h"
#include "menu_surface.h"
#include "theme_config.h"
#include "ui_canvas.h"

#include <algorithm>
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
constexpr int topBarHeight = 24, rotaryBarTop = 24, rotaryBarBottom = 46, headHeight = 48;
constexpr int rowHeight = 26, footerHeight = 36;
constexpr int headerActionsWidth = 48;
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
    BOOL enabled = TRUE;
    return !highContrast && SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) && enabled;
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

bool isDefaultDesktop() {
    wchar_t name[64]{};
    DWORD needed{};
    HDESK desk = GetThreadDesktop(GetCurrentThreadId());
    return desk && GetUserObjectInformationW(desk, UOI_NAME, name, sizeof(name), &needed) &&
           _wcsicmp(name, L"Default") == 0;
}

bool dwmCompositionActive() {
    HMODULE lib = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!lib) return false;
    BOOL enabled = FALSE;
    auto check = loadProc<decltype(&DwmIsCompositionEnabled)>(lib, "DwmIsCompositionEnabled");
    const bool ok = check && SUCCEEDED(check(&enabled)) && enabled;
    FreeLibrary(lib);
    return ok;
}

bool setWindowBlurPolicy(HWND hwnd, int accentState) {
    HMODULE user = LoadLibraryExW(L"user32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!user) return false;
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
    auto setCompAttr = loadProc<SetCompAttrFn>(user, "SetWindowCompositionAttribute");
    AccentPolicy acc{accentState, 0, 0, 0};
    WindowCompAttrData data{19, &acc, sizeof(acc)};
    const bool ok = setCompAttr && setCompAttr(hwnd, &data) != FALSE;
    FreeLibrary(user);
    return ok;
}

bool configureDwmBlur(HWND hwnd, bool enable, bool& outWin11Rounded) {
    outWin11Rounded = false;
    HMODULE dwm = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dwm) return false;
    auto extend = loadProc<decltype(&DwmExtendFrameIntoClientArea)>(dwm, "DwmExtendFrameIntoClientArea");
    auto setAttr = loadProc<decltype(&DwmSetWindowAttribute)>(dwm, "DwmSetWindowAttribute");
    auto enableBlurBehind = loadProc<decltype(&DwmEnableBlurBehindWindow)>(dwm, "DwmEnableBlurBehindWindow");
    bool ok = false;
    if (enable) {
        MARGINS m{-1, -1, -1, -1};
        if (extend && SUCCEEDED(extend(hwnd, &m)) && setWindowBlurPolicy(hwnd, 3 /* ACCENT_ENABLE_BLURBEHIND */)) {
            if (setAttr) {
                const int round = 2; // DWMWCP_ROUND
                outWin11Rounded = SUCCEEDED(setAttr(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof(round)));
                if (outWin11Rounded) {
                    const DWORD noBorder = 0xFFFFFFFEu; // DWMWA_COLOR_NONE
                    setAttr(hwnd, 34 /* DWMWA_BORDER_COLOR */, &noBorder, sizeof(noBorder));
                }
            }
            ok = true;
        } else {
            m = {};
            if (extend) extend(hwnd, &m);
            setWindowBlurPolicy(hwnd, 0);
        }
    } else {
        setWindowBlurPolicy(hwnd, 0);
        MARGINS m{};
        if (extend) extend(hwnd, &m);
        if (enableBlurBehind) {
            DWM_BLURBEHIND bb{};
            bb.dwFlags = DWM_BB_ENABLE;
            bb.fEnable = FALSE;
            enableBlurBehind(hwnd, &bb);
        }
        if (setAttr) {
            const int defCorner = 0;
            setAttr(hwnd, 33, &defCorner, sizeof(defCorner));
        }
        SetWindowRgn(hwnd, nullptr, FALSE);
        ok = true;
    }
    FreeLibrary(dwm);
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
    HMODULE dwm = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dwm) return;
    if (auto enableBlurBehind = loadProc<decltype(&DwmEnableBlurBehindWindow)>(dwm, "DwmEnableBlurBehindWindow")) {
        const int r2 = std::max(2, static_cast<int>(std::lround(16.0f * scale)));
        HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, r2, r2);
        DWM_BLURBEHIND bb{};
        bb.dwFlags = DWM_BB_ENABLE | DWM_BB_BLURREGION;
        bb.fEnable = TRUE;
        bb.hRgnBlur = rgn;
        enableBlurBehind(hwnd, &bb);
        if (rgn) SetWindowRgn(hwnd, rgn, FALSE);
    }
    FreeLibrary(dwm);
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

void drawCheckbox(ui::Canvas& c, float cx, float cy, float scale, bool on, const Colors& col, unsigned alpha) {
    const float half = 5.5f * scale;
    const RECT box{
        static_cast<LONG>(std::lround(cx - half)),
        static_cast<LONG>(std::lround(cy - half)),
        static_cast<LONG>(std::lround(cx + half)),
        static_cast<LONG>(std::lround(cy + half))
    };
    if (on) {
        c.fillRound(box, 3.0f * scale, col.accent, alpha);
        c.line(cx - 2.9f * scale, cy + 0.1f * scale, cx - 0.7f * scale, cy + 2.3f * scale, 1.4f * scale, col.onAccent, alpha);
        c.line(cx - 0.7f * scale, cy + 2.3f * scale, cx + 3.1f * scale, cy - 2.2f * scale, 1.4f * scale, col.onAccent, alpha);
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
                float tailFraction, COLORREF headCol, COLORREF tailCol, float width, unsigned baseAlpha) {
    constexpr int segs = 22;
    const float step = tailFraction / static_cast<float>(segs);
    for (int i = 0; i < segs; ++i) {
        const float t0 = static_cast<float>(i) / static_cast<float>(segs);
        const float t1 = static_cast<float>(i + 1) / static_cast<float>(segs);
        const float u0 = headU - t0 * tailFraction;
        const float u1 = headU - t1 * tailFraction;
        float x0{}, y0{}, x1{}, y1{};
        pillPerimeterPoint(left, top, right, bottom, radius, u0, x0, y0);
        pillPerimeterPoint(left, top, right, bottom, radius, u1, x1, y1);
        const float fade = (1.0f - t0);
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
    std::wstring activeThemePack;
    theme::ModeOverride activeHudTheme{theme::ModeOverride::autoMode};
    static bool hasOptions(const overlay::Entry& e) {
        return e.group != TaskGroup::none || panel::compactManager(e.id);
    }
    int baseHeight() const {
        const int count = entries.empty()
            ? static_cast<int>(overlay::pageEntries(page, commands.debug).size())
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

    void syncBlurMode() {
        if (!window) return;
        const auto& cfg = theme::current();
        const auto sysPal = menu::palette();
        const bool wantBlur = !editing && !highContrast && !sysPal.highContrast &&
                              cfg.capsuleBlur && sysPal.transparency &&
                              isDefaultDesktop() && dwmCompositionActive();
        if (wantBlur == blurBehindActive) return;
        if (wantBlur) {
            resetLayeredMode(window);
            appliedLayeredAlpha = idleAlpha;
            SetLayeredWindowAttributes(window, 0, appliedLayeredAlpha, LWA_ALPHA);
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
            return {px(4), top + px(rotaryBarTop), std::max(px(4) + 1, right - px(4)), top + px(rotaryBarBottom)};
        }
        const int slot = id == closeId ? 0 : 1;
        return {right - px(4 + 21 * slot + 20), top + px(2), right - px(4 + 21 * slot), top + px(22)};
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

    bool taskHasError(int id) const {
        if (id == kGeneralRow) return *settingsSaveFailed;
        if (const auto* t = taskFor(id)) {
            if (tasks.*t->enabled && components::missingRow(t->id, options, commands) != 0) return true;
            if (t->id == kPickupId && tasks.pickup && options.collection.filterNames) {
                return collectionRuleError(options.collection.miningBlacklist) ||
                       collectionRuleError(options.collection.loggingBlacklist) ||
                       collectionRuleError(options.collection.pickupBlacklist);
            }
            return false;
        }
        if (id >= firstDailyId && id < firstDailyId + static_cast<int>(std::size(panel::dailyItems))) {
            return commands.runningOneTime == id - firstDailyId + 1 &&
                   components::missingRow(id, options, commands) != 0;
        }
        return false;
    }

    void computePageErrors(bool out[3]) const {
        out[0] = out[1] = out[2] = false;
        for (const auto& t : trayTasks) {
            if (taskHasError(t.id)) { out[0] = true; break; }
        }
        for (int i = 0; i < static_cast<int>(panel::dailyItemCount(commands.debug)); ++i) {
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
        return *settingsSaveFailed || *positionSaveFailed || !lockKey || !pauseKey ||
               (status && !status->empty()) || anyEnabledTaskError();
    }

    menu::LampState editorLampState(const bool pageErrors[3]) const {
        if (*settingsSaveFailed || *positionSaveFailed || !lockKey || !pauseKey ||
            (status && !status->empty() && !paused) || pageErrors[0] || pageErrors[1] || pageErrors[2])
            return menu::LampState::error;
        if (paused) return menu::LampState::paused;
        if (runningName()) return menu::LampState::job;
        if (tasks.any()) return menu::LampState::active;
        return menu::LampState::idle;
    }

    ~View() {
        help.hide();
        closeHudOptions(window);
        if (window) {
            for (UINT_PTR t : {animTimerId, idleTimerId, helpTimerId, expireHelpTimerId, submenuTimerId,
                               leaveTimerId, hudRotaryHoverTimer, hudRotaryLeaveTimer, hudRotaryDwellTimer})
                KillTimer(window, t);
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

    int measureCapsuleWidth() const {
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
        const auto fallbackEntries = entries.empty() ? overlay::pageEntries(page, commands.debug) : std::vector<overlay::Entry>{};
        const auto& refEntries = entries.empty() ? fallbackEntries : entries;
        for (const auto& entry : refEntries) {
            const int margin = 8 + (entry.kind == overlay::Kind::management ? 8 : 22) + (hasOptions(entry) ? 22 : 0);
            const int rightExtra = (entry.kind == overlay::Kind::daily && checked(entry.id)) ? 14 : 6;
            w = std::max(w, ui::textWidth(normal, entry.name) + px(margin + rightExtra));
        }
        const auto footer = std::max(ui::textWidth(normal, paused ? L"继续" : L"暂停"), ui::textWidth(normal, L"锁定"));
        w = std::max(w, 2 * (footer + px(28)));
        const int minHeaderW = px(18 + 8 + 7 + 8 + headerActionsWidth) + ui::textWidth(heading, L"ok-ap", true);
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

    bool fastAnimRunning(ULONGLONG now, const theme::Config& cfg) const {
        if (morphActive || capWidthAnim || idleFading) return true;
        if (animationsAllowed(highContrast)) {
            if (editing && rotaryAnimRunning(now, cfg)) return true;
            if (hot && now - hotSince < hoverMs) return true;
            for (int i = 0; i < taskCount; ++i)
                if (nameAnimActive[i] && now - nameAnimStart[i] < nameInMs) return true;
            if (pulseCount > 0 && now - pulseStart < static_cast<ULONGLONG>(pulseCount) * pulseMs) return true;
        }
        return false;
    }

    void syncAnimTimer() {
        if (!window) return;
        if (!IsWindowVisible(window) || !animationsAllowed(highContrast)) {
            KillTimer(window, animTimerId);
            return;
        }
        const ULONGLONG now = GetTickCount64();
        const auto& cfg = theme::current();
        if (fastAnimRunning(now, cfg)) {
            lastAnimTick = lastAnimTick ? lastAnimTick : now;
            SetTimer(window, animTimerId, 16, nullptr);
        } else if (capsuleIdleAnimating(cfg)) {
            lastAnimTick = lastAnimTick ? lastAnimTick : now;
            SetTimer(window, animTimerId, 33, nullptr);
        } else {
            lastAnimTick = 0;
            KillTimer(window, animTimerId);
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
            if (!add(overlay::categoryId, L"切换分类") || !selectPage(page, commands.debug, false))
                return false;
            if (!add(pauseId, L"暂停任务") || !add(lockId, L"锁定浮层")) return false;
        } else if (morphSource)
            entries = overlay::pageEntries(page, commands.debug);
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
        const int footY = panelHeight - px(footerHeight) + px(4), mid = w / 2;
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
            if (!squeezed && !ruleErr) return entry->help;
            contextualHelp.clear();
            if (entry->name && *entry->name) {
                contextualHelp += i18n::tr(entry->name);
                contextualHelp += L"\n";
            }
            if (ruleErr) {
                contextualHelp += i18n::tr(L"正则规则语法有误，请在黑名单中修正。");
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
            contextualHelp = i18n::tr(L"状态");
            contextualHelp += L"：";
            contextualHelp += i18n::tr(stateStr);
            if (!lockKey || !pauseKey) {
                contextualHelp += L" · ";
                contextualHelp += i18n::tr(L"快捷键被占用");
            }
            contextualHelp += L"\n";
            contextualHelp += i18n::tr(names[static_cast<int>(page)]);
            return contextualHelp.c_str();
        }
        if (id == pauseId) return L"暂停或继续全部任务。Ctrl+Alt+F11";
        if (id == lockId || id == headerLockId) return L"锁定面板并恢复操作游戏。Ctrl+Alt+F10";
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
    bool selectPage(PanelPage next, bool debug, bool focus) {
        if (static_cast<unsigned>(next) > 2)
            return false;
        auto replacement = overlay::pageEntries(next, debug);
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
        const auto next = static_cast<PanelPage>((static_cast<int>(page) + delta + 3) % 3);
        if (selectPage(next, commands.debug, true))
            SendMessageW(owner, kPanelPageChanged, static_cast<WPARAM>(next), 0);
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
            const COLORREF cloudCol = paused ? col.capAmber
                : (cfg.particleColor != CLR_INVALID ? cfg.particleColor : (col.lightCap ? RGB(255, 255, 255) : RGB(210, 232, 255)));
            const float cy = shape.top + bh * 0.54f;
            for (int k = 0; k < 3; ++k) {
                const float span = bw + 44.0f * s;
                const float drift = static_cast<float>(std::fmod(scenePhase * (10.0 + k * 4.5) + k * 37.0, static_cast<double>(span)));
                const float cx = shape.left - 22.0f * s + drift;
                const float y = cy + (k - 1) * 2.8f * s;
                const unsigned a = scA(col.lightCap ? (28u - k * 4u) : (26u - k * 4u));
                c.fillCircle(cx, y, (6.5f - k * 0.8f) * s, cloudCol, a);
                c.fillCircle(cx - 5.5f * s, y + 1.2f * s, (4.8f - k * 0.6f) * s, cloudCol, a);
                c.fillCircle(cx + 5.8f * s, y + 1.4f * s, (4.5f - k * 0.5f) * s, cloudCol, a);
            }
            const int stars = std::min(3, cfg.particleCount);
            for (int i = 0; i < stars; ++i) {
                const float sx = shape.left + (0.22f + i * 0.27f) * bw;
                const float sy = shape.top + (0.28f + (i % 2) * 0.38f) * bh;
                const float tw = 0.45f + 0.55f * static_cast<float>(0.5 + 0.5 * std::sin(scenePhase * 2.4 + i * 1.9));
                c.fillCircle(sx, sy, 1.3f * s, col.capAccent, scA(static_cast<unsigned>(95.0f * tw)));
            }
        } else if (scene == theme::SceneKind::fireflies) {
            const COLORREF moteCol = cfg.particleColor != CLR_INVALID ? cfg.particleColor : col.capAccent;
            const int count = std::max(1, std::min(8, cfg.particleCount));
            const float midY = shape.top + bh * 0.5f;
            for (int i = 0; i < count; ++i) {
                const float frac = static_cast<float>(std::fmod(scenePhase * 0.16 * (1.0 + i * 0.25) + i * 0.23, 1.0));
                const float mx = shape.left + px(8) + frac * std::max(4.0f, bw - px(16));
                const float my = midY + std::sin(static_cast<float>(scenePhase * 2.0 + i * 1.7)) * 4.5f * s;
                const float glow = 0.4f + 0.6f * static_cast<float>(0.5 + 0.5 * std::sin(scenePhase * 3.1 + i * 2.1));
                c.fillCircle(mx, my, 3.6f * s, moteCol, scA(static_cast<unsigned>(32.0f * glow)));
                c.fillCircle(mx, my, 1.4f * s, moteCol, scA(static_cast<unsigned>(135.0f * glow)));
            }
        } else if (scene == theme::SceneKind::silk) {
            const float span = bw + 40.0f * s;
            const float sx = shape.left - 20.0f * s + static_cast<float>(std::fmod(scenePhase * 16.0, static_cast<double>(span)));
            const COLORREF sheen = col.lightCap ? RGB(255, 255, 255) : RGB(220, 236, 255);
            c.line(sx - 6.0f * s, static_cast<float>(shape.bottom - px(3)),
                   sx + 8.0f * s, static_cast<float>(shape.top + px(3)),
                   7.0f * s, sheen, scA(col.lightCap ? 32u : 18u));
        }
    }

    void paintCapsuleBorder(ui::Canvas& c, RECT shape, float radius, const Colors& col, const theme::Config& cfg,
                            unsigned capAlpha) const {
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
        if (style == theme::BorderStyle::dualMarquee) {
            const COLORREF defaultViolet = col.lightCap ? RGB(124, 58, 237) : RGB(167, 139, 250);
            const COLORREF head = cfg.jobHead != CLR_INVALID ? cfg.jobHead : col.capAccent;
            const COLORREF tail = cfg.jobTail != CLR_INVALID ? cfg.jobTail : defaultViolet;
            paintComet(c, static_cast<float>(shape.left), static_cast<float>(shape.top),
                       static_cast<float>(shape.right), static_cast<float>(shape.bottom),
                       radius, u, 0.24f, head, tail, 1.7f * s, scA(235));
            paintComet(c, static_cast<float>(shape.left), static_cast<float>(shape.top),
                       static_cast<float>(shape.right), static_cast<float>(shape.bottom),
                       radius, u + 0.5f, 0.22f, tail, head, 1.6f * s, scA(215));
        } else {
            const COLORREF head = cfg.marqueeHead != CLR_INVALID ? cfg.marqueeHead : col.capGreen;
            const COLORREF tail = cfg.marqueeTail != CLR_INVALID ? cfg.marqueeTail : col.capAccent;
            paintComet(c, static_cast<float>(shape.left), static_cast<float>(shape.top),
                       static_cast<float>(shape.right), static_cast<float>(shape.bottom),
                       radius, u, 0.28f, head, tail, 1.7f * s, scA(235));
        }
    }

    void paintCapsuleContent(ui::Canvas& c, RECT box, const Colors& col, unsigned contentAlpha, ULONGLONG now) const {
        if (!contentAlpha) return;
        const int padX = px(12);
        const int xStart = box.left + padX;
        const int xLimit = std::max<int>(xStart, box.right - padX);
        const int y0 = box.top, y1 = box.bottom;
        const int n = selected();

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
        if (totalW + errReserve > xLimit - xStart) {
            std::wstring joined;
            bool first = true;
            for (const auto& t : trayTasks) {
                if (!(tasks.*t.enabled)) continue;
                if (!first) joined += L" · ";
                joined += i18n::tr(t.shortName);
                first = false;
            }
            const COLORREF colTxt = anyEnabledTaskError() ? col.capError : col.capInk;
            const int mainLim = std::max(xStart, xLimit - (hasErrText ? std::min(errReserve, (xLimit - xStart) / 2) : 0));
            c.text({xStart, y0, mainLim, y1}, joined.c_str(), normal, colTxt,
                   DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX, baseNameAlpha, true);
            if (hasErrText && mainLim + sepW < xLimit) {
                int ex = mainLim;
                c.text({ex, y0, std::min(ex + sepW + 2, xLimit), y1}, L" · ", normal, col.capMuted,
                       DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, contentAlpha);
                ex += sepW;
                c.text({ex, y0, xLimit, y1}, errTxt, normal, col.capError,
                       DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX, contentAlpha);
            }
            return;
        }

        int x = xStart;
        bool first = true;
        for (int i = 0; i < taskCount; ++i) {
            if (!(tasks.*trayTasks[i].enabled)) continue;
            if (!first) {
                const unsigned sepAlpha = (baseNameAlpha * 155u + 127u) / 255u;
                c.text({x, y0, std::min(x + sepW + 2, xLimit), y1}, L" · ", normal, col.capMuted,
                       DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, sepAlpha);
                x += sepW;
            }
            const wchar_t* label = trayTasks[i].shortName;
            const int w = ui::textWidth(normal, label);
            const bool errTask = taskHasError(trayTasks[i].id);
            COLORREF nameCol = errTask ? col.capError : col.capInk;
            unsigned nameAlpha = baseNameAlpha;
            if (!errTask && nameAnimActive[i] && animationsAllowed(highContrast)) {
                const ULONGLONG el = now - nameAnimStart[i];
                if (el < nameInMs) {
                    const float t = static_cast<float>(el) / static_cast<float>(nameInMs);
                    nameAlpha = static_cast<unsigned>(baseNameAlpha * t + 0.5f);
                    nameCol = lerpColor(col.highlight, col.capInk, t);
                }
            }
            c.text({x, y0, std::min(x + w + 2, xLimit), y1}, label, normal, nameCol,
                   DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, nameAlpha);
            x += w;
            first = false;
        }
        if (hasErrText && x + sepW < xLimit) {
            c.text({x, y0, std::min(x + sepW + 2, xLimit), y1}, L" · ", normal, col.capMuted,
                   DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, contentAlpha);
            x += sepW;
            c.text({x, y0, xLimit, y1}, errTxt, normal, col.capError,
                   DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX, contentAlpha);
        }
    }

    void compositeRotaryBar(ui::Canvas& c, const RECT& rotaryRc, const menu::Palette& hudPal, COLORREF panelBg,
                            const bool pageErrors[3], menu::LampState lamp, ULONGLONG now,
                            unsigned panAlpha) const {
        const int rw = rotaryRc.right - rotaryRc.left;
        const int rh = rotaryRc.bottom - rotaryRc.top;
        if (rw <= 0 || rh <= 0 || !c.pixels()) return;

        ui::Dib rTile(c.dc(), rw, rh);
        if (!rTile.pixels) return;
        menu::Palette rp = hudPal;
        rp.surface = panelBg;

        const wchar_t* labels[3]{i18n::tr(overlay::categories[0]),
                                 i18n::tr(overlay::categories[1]),
                                 i18n::tr(overlay::categories[2])};
        menu::RotaryState rot = hudRotary;
        rot.page = static_cast<int>(page);
        HWND catBtn = GetDlgItem(window, overlay::categoryId);
        const bool catFocused = keyboard && catBtn && GetFocus() == catBtn;
        menu::drawRotaryHeader(rTile.dc, {0, 0, rw, rh}, window, rp, false, labels, rot, lamp,
                               false, pageErrors, normal, smallFont ? smallFont : normal, catFocused, now,
                               animationsAllowed(highContrast), 1.0f);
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
                const ui::Pixel pxSrc = rTile.pixels[static_cast<std::size_t>(sy) * rw + sx];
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
                            unsigned contentAlpha, ULONGLONG now) const {
        if (!contentAlpha) return;
        squeezedRows.clear();
        const float s = scale();
        const int w = box.right - box.left;
        const int topH = px(topBarHeight);
        const int head = px(headHeight);
        const int hy0 = box.top;
        const int hy1 = hy0 + head;
        const int topY1 = hy0 + topH;

        bool pageErrors[3]{};
        computePageErrors(pageErrors);
        const menu::LampState lamp = editorLampState(pageErrors);

        // Tier 1: Top drag grip + "ok-ap" + Single global status lamp + lock/close icon buttons
        {
            const float gripX = box.left + 10.5f * s;
            const float topCy = (hy0 + topY1) * 0.5f;
            for (int r = -1; r <= 1; ++r) {
                for (int colIdx = 0; colIdx <= 1; ++colIdx) {
                    c.fillCircle(gripX + colIdx * 3.0f * s, topCy + r * 3.0f * s, 0.9f * s, col.muted, contentAlpha);
                }
            }
            const int titleL = box.left + px(18);
            const int titleW = ui::textWidth(heading, L"ok-ap", true);
            c.text({titleL, hy0, titleL + titleW + 2, topY1}, L"ok-ap", heading, col.ink,
                   DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, contentAlpha, true);

            const float dotR = 3.5f * s;
            const float dotCx = titleL + titleW + px(7) + dotR;
            COLORREF dotCol = col.muted;
            switch (lamp) {
                case menu::LampState::error: dotCol = col.error; break;
                case menu::LampState::paused: dotCol = col.amber; break;
                case menu::LampState::job: dotCol = col.accent; break;
                case menu::LampState::active: dotCol = col.green; break;
                case menu::LampState::idle: dotCol = col.muted; break;
            }
            c.fillCircle(dotCx, topCy, dotR, dotCol, contentAlpha);

            for (int id : {headerLockId, closeId}) {
                const RECT rect = headerAction(box.right, hy0, id);
                const auto button = GetDlgItem(window, id);
                const bool highlighted = button && (hot == button || (keyboard && GetFocus() == button));
                if (highlighted)
                    c.fillRound(rect, 4.f * s, col.hover, (col.hoverAlpha * contentAlpha + 127u) / 255u);
                const auto ink = col.highContrast && highlighted ? col.onAccent : col.muted;
                const float cx = (rect.left + rect.right) * .5f, cy = (rect.top + rect.bottom) * .5f;
                if (id == closeId) {
                    c.line(cx - 3.5f * s, cy - 3.5f * s, cx + 3.5f * s, cy + 3.5f * s, 1.3f * s, ink, contentAlpha);
                    c.line(cx + 3.5f * s, cy - 3.5f * s, cx - 3.5f * s, cy + 3.5f * s, 1.3f * s, ink, contentAlpha);
                } else {
                    drawPadlock(c, cx, cy, s, ink, contentAlpha);
                }
            }
        }

        // Tier 2: Full-width Rotary Ring Category Bar (no extra lamp inside)
        {
            const RECT rotaryLocal = headerAction(w, 0, overlay::categoryId);
            const RECT rotaryAbs{box.left + rotaryLocal.left, hy0 + rotaryLocal.top,
                                 box.left + rotaryLocal.right, hy0 + rotaryLocal.bottom};
            compositeRotaryBar(c, rotaryAbs, hudPal, col.panelBg, pageErrors, lamp, now, contentAlpha);
            c.fillRect({box.left + px(4), hy1 - 1, box.right - px(4), hy1}, col.edge,
                       (col.edgeAlpha * contentAlpha + 127u) / 255u);
        }

        const int bodyStart = hy1;
        RECT bodyClip{box.left, std::max<LONG>(box.top, bodyStart), box.right, box.bottom - px(footerHeight)};
        c.setClip(bodyClip);

        const int pad = px(4), row = px(rowHeight);
        int y = bodyStart + px(3) - scroll;
        HWND focused = GetFocus();

        for (const auto& t : entries) {
            HWND rowWin = GetDlgItem(window, t.id);
            const int rowRight = hasOptions(t) ? box.right - pad - px(22) : box.right - pad;
            const RECT r{box.left + pad, y, rowRight, y + row};
            const bool hov = rowWin && (hot == rowWin || hudOptionsOpen(window, t.id));
            const bool foc = keyboard && rowWin && focused == rowWin;
            if (hov || foc) {
                const float hAlpha = hov && animationsAllowed(highContrast)
                    ? clamp01(static_cast<float>(now - hotSince) / static_cast<float>(hoverMs)) : 1.0f;
                c.fillRound(r, 5.0f * s, col.hover,
                            static_cast<unsigned>((col.hoverAlpha * contentAlpha * hAlpha) / 255.0f + 0.5f));
            }
            const float cy = (r.top + r.bottom) * 0.5f;
            const float cx = r.left + 11.5f * s;
            int labelOffset = 22, trail = px(6);
            const bool unavailable = disabled(t);
            COLORREF textCol = (col.highContrast && (hov || foc)) ? col.onAccent
                                                                  : (unavailable ? col.muted : col.ink);

            menu::RightBadge badge = menu::RightBadge::none;
            if (t.kind == overlay::Kind::trigger) {
                drawCheckbox(c, cx, cy, s, checked(t.id), col, unavailable ? contentAlpha / 2 : contentAlpha);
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
                badgeConsumed = menu::drawRightBadge(c, r.right - px(6), cy, s, hudPal, badge, contentAlpha);
            }
            const int textL = r.left + px(labelOffset);
            const int textR = std::max<int>(textL, r.right - trail - badgeConsumed);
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
                if (chov || cfoc) {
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

        // Footer buttons
        c.setClip(box);
        const int footY = box.bottom - px(footerHeight) + px(4);
        const int mid = box.left + w / 2;
        const RECT pRect{box.left + px(6), footY, mid - px(2), footY + px(24)};
        const RECT lRect{mid + px(2), footY, box.right - px(6), footY + px(24)};

        HWND pBtn = GetDlgItem(window, pauseId);
        HWND lBtn = GetDlgItem(window, lockId);
        const bool phov = pBtn && (hot == pBtn || (keyboard && focused == pBtn));
        const bool lhov = lBtn && (hot == lBtn || (keyboard && focused == lBtn));

        auto paintFooterBg = [&](const RECT& rect, bool hov) {
            if (col.highContrast) {
                if (hov) c.fillRound(rect, 5.0f * s, col.hover, contentAlpha);
                else c.strokeRound(rect, 5.0f * s, 1.0f * s, col.edge, contentAlpha);
                return;
            }
            const unsigned base = std::min(255u, static_cast<unsigned>(std::lround(
                hov ? col.hoverAlpha * 1.8f : static_cast<float>(col.hoverAlpha))));
            c.fillRound(rect, 5.0f * s, col.hover, (base * contentAlpha + 127u) / 255u);
        };

        if (paused) {
            c.fillRound(pRect, 5.0f * s, col.warnBtn, contentAlpha);
            const int tw = ui::textWidth(normal, L"继续");
            const int totalW = px(12) + tw;
            const int startX = (pRect.left + pRect.right - totalW) / 2;
            drawPlayTri(c, startX + 4.0f * s, (pRect.top + pRect.bottom) * 0.5f, s, col.warnText, contentAlpha);
            c.text({startX + px(11), pRect.top, pRect.right, pRect.bottom}, L"继续", normal, col.warnText,
                   DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, contentAlpha);
        } else {
            paintFooterBg(pRect, phov);
            const COLORREF pc = (col.highContrast && phov) ? col.onAccent : col.ink;
            const int tw = ui::textWidth(normal, L"暂停");
            const int totalW = px(12) + tw;
            const int startX = (pRect.left + pRect.right - totalW) / 2;
            drawPauseBars(c, startX + 4.0f * s, (pRect.top + pRect.bottom) * 0.5f, s, pc, contentAlpha);
            c.text({startX + px(11), pRect.top, pRect.right, pRect.bottom}, L"暂停", normal, pc,
                   DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, contentAlpha);
        }

        paintFooterBg(lRect, lhov);
        const COLORREF lc = (col.highContrast && lhov) ? col.onAccent : col.ink;
        const int lw = ui::textWidth(normal, L"锁定");
        const int lTotalW = px(13) + lw;
        const int lStartX = (lRect.left + lRect.right - lTotalW) / 2;
        drawPadlock(c, lStartX + 4.5f * s, (lRect.top + lRect.bottom) * 0.5f, s * 0.92f, lc, contentAlpha);
        c.text({lStartX + px(12), lRect.top, lRect.right, lRect.bottom}, L"锁定", normal, lc,
               DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, contentAlpha);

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

    bool paint() {
        syncBlurMode();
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

        const auto sysPal = menu::palette();
        const auto& cfg = theme::current();
        const Colors col = themeColors(sysPal, cfg, blurBehindActive);
        const menu::Palette hudPal = toMenuPalette(col, sysPal, cfg);
        const float s = scale();
        const float capRadius = 8.0f * s;
        ui::Canvas c(dc, frame.pixels(), frame.width(), frame.height());
        c.setClip({0, 0, winW, winH});
        c.clear(0);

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
            bgAlpha = editing ? col.panelAlpha : col.capsuleAlpha;
            capAlpha = editing ? 0 : 255;
            panAlpha = editing ? 255 : 0;
        }

        const COLORREF bgCol = editing ? (morphActive ? lerpColor(col.capsuleBg, col.panelBg, clamp01(static_cast<float>(now - morphStart) / expandMs)) : col.panelBg)
                                       : (morphActive ? lerpColor(col.panelBg, col.capsuleBg, clamp01(static_cast<float>(now - morphStart) / collapseMs)) : col.capsuleBg);
        c.fillRound(shape, radius, bgCol, bgAlpha);

        c.setClip(shape);
        if (capAlpha) {
            paintCapsuleScene(c, shape, radius, col, cfg, capAlpha);
            paintCapsuleContent(c, shape, col, capAlpha, now);
        }
        if (panAlpha) {
            paintEditorContent(c, shape, col, hudPal, panAlpha, now);
        }
        c.clearClip();

        if (!editing && !morphActive) {
            paintCapsuleBorder(c, shape, radius, col, cfg, capAlpha);
        } else {
            c.strokeRound(shape, radius, 1.0f * s, (editing && dragging && !col.highContrast) ? col.accent : col.edge,
                          (editing && dragging && !col.highContrast) ? 160u : col.edgeAlpha);
        }

        GdiFlush();
        const BYTE globalAlpha = editing ? 255 : idleAlpha;
        if (blurBehindActive) {
            if (appliedLayeredAlpha != globalAlpha) {
                SetLayeredWindowAttributes(window, 0, globalAlpha, LWA_ALPHA);
                appliedLayeredAlpha = globalAlpha;
            }
            if (IsWindowVisible(window)) {
                RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
            }
            return true;
        }
        POINT dst{wr.left, wr.top}, src{};
        SIZE size{winW, winH};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, globalAlpha, AC_SRC_ALPHA};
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
            const auto res = CallWindowProcW(self->standardButton, row, msg, wp, lp);
            self->hudClickZone = 0;
            self->hudPressedExpanded = false;
            return res;
        }
        if (msg == WM_MOUSEMOVE) {
            const bool entered = self->keyboard || self->hot != row;
            self->keyboard = false;
            if (entered) {
                self->cancelHelp();
                self->hot = row;
                self->hotSince = GetTickCount64();
                KillTimer(self->window, leaveTimerId);
                if (!hudOptionsEditing(self->window))
                    SetTimer(self->window, submenuTimerId, 105, nullptr);
                TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, row, 0};
                TrackMouseEvent(&t);
                self->syncAnimTimer();
                self->invalidate();
                if (self->helpFor(id))
                    SetTimer(self->window, helpTimerId, 500, nullptr);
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
                        self->invalidate();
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
            if (self->editing && self->selectPage(PanelPage::manage, self->commands.debug, false)) {
                SendMessageW(self->owner, kPanelPageChanged, static_cast<WPARAM>(PanelPage::manage), 0);
                if (auto* entry = self->entryFor(static_cast<int>(wp)))
                    self->showOptions(*entry, true);
            }
            return 0;
        case repaint:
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
            if (self->dirty) { self->dirty = false; self->paint(); }
            self->frame.present(reinterpret_cast<HDC>(wp), r.right, r.bottom);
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
            if (p.y >= localShape.top && p.y < localShape.top + self->px(topBarHeight) &&
                p.x < localShape.right - self->px(headerActionsWidth))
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
        if (!view_->selectPage(PanelPage::triggers, view_->commands.debug, false))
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
    }
    update(tasks, options, paused, lockKeyAvailable, pauseKeyAvailable, commands);
    if (fresh && !view_->create(area, hasMorph ? &morphRect : nullptr)) { hide(); return false; }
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
    changed |= v.commands.runningOneTime != commands.runningOneTime || v.commands.launchingGame != commands.launchingGame;
    const bool hostPageChanged = commands.page != v.commands.page;
    const bool debugChanged = commands.debug != v.commands.debug;
    v.commands = commands;
    if (!v.window && static_cast<unsigned>(commands.page) < 3) {
        v.page = commands.page;
        v.hudRotary.page = static_cast<int>(v.page);
    }
    bool tasksChanged = false;
    const auto now = GetTickCount64();
    for (int i = 0; i < taskCount; ++i) {
        const bool nowOn = tasks.*trayTasks[i].enabled;
        const bool wasOn = v.tasks.*trayTasks[i].enabled;
        if (nowOn != wasOn) {
            changed = true;
            tasksChanged = true;
            if (v.window && !wasOn && nowOn && animationsAllowed(v.highContrast)) {
                v.nameAnimStart[i] = now;
                v.nameAnimActive[i] = true;
            }
        }
    }
    if (v.editing) {
        updateHudOptions(v.window, tasks, options, commands);
        if (v.options.collection.miningBlacklist != options.collection.miningBlacklist ||
            v.options.collection.loggingBlacklist != options.collection.loggingBlacklist ||
            v.options.collection.pickupBlacklist != options.collection.pickupBlacklist ||
            v.options.collection.filterNames != options.collection.filterNames)
            changed = true;
        v.options = options;
        if (v.window &&
            ((hostPageChanged && v.page != commands.page) || (debugChanged && v.page != PanelPage::triggers))) {
            v.selectPage(hostPageChanged ? commands.page : v.page, commands.debug, false);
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
    if (!changed || !v.window) return;

    v.setNames();
    if (v.editing && !IsRectEmpty(&v.work)) v.position(v.work, true);
    v.resetIdleTimer();
    if (becamePaused) v.triggerPulse(1);

    if (!v.editing && !IsRectEmpty(&v.work)) {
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

} // namespace lite
