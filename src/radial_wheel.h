#pragma once

#include "ambient_colors.h"
#include "components/features.h"
#include "i18n/text.h"
#include "menu_surface.h"
#include "tray_panel.h"
#include "ui_canvas.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace lite {

// Click-through, per-pixel-alpha 6-sector Astral Radial Star-Wheel summoned by
// holding the configured Start/Stop key (F9-F12) for >= 180ms in-game.
class RadialWheel {
public:
    ~RadialWheel() { close(); }

    bool open(HWND owner, POINT anchorScreen, const TaskSwitches& tasks, const TaskOptions& options,
              const PanelCommands& commands, bool paused) {
        close();
        WNDCLASSW cls{};
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpfnWndProc = proc;
        cls.lpszClassName = L"OkApRadialWheel";
        if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

        MONITORINFO mon{};
        mon.cbSize = sizeof(mon);
        RECT work{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        if (GetMonitorInfoW(MonitorFromPoint(anchorScreen, MONITOR_DEFAULTTONEAREST), &mon)) work = mon.rcWork;

        window_ = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_LAYERED,
            cls.lpszClassName, L"", WS_POPUP, anchorScreen.x, anchorScreen.y, 1, 1,
            owner, nullptr, cls.hInstance, nullptr);
        if (!window_) return false;

        dpi_ = GetDpiForWindow(window_) ? GetDpiForWindow(window_) : 96u;
        const float sc = scale();
        const int half = static_cast<int>(std::ceil(104.0f * sc));
        center_.x = std::clamp<LONG>(anchorScreen.x, work.left + half, std::max<LONG>(work.left + half, work.right - half));
        center_.y = std::clamp<LONG>(anchorScreen.y, work.top + half, std::max<LONG>(work.top + half, work.bottom - half));
        winSize_ = half * 2;
        winLeft_ = center_.x - half;
        winTop_ = center_.y - half;

        auto lf = trayMenuFont(static_cast<int>(dpi_), options.uiLanguage);
        font_ = CreateFontIndirectW(&lf);
        lf.lfWeight = FW_SEMIBOLD;
        boldFont_ = CreateFontIndirectW(&lf);

        openAt_ = GetTickCount64();
        lastTick_ = openAt_;
        closing_ = false;
        confirmedIdx_ = -1;
        hotIdx_ = -1;
        cursor_ = center_;
        sectorExpand_.fill(0.0f);

        SetWindowPos(window_, HWND_TOPMOST, winLeft_, winTop_, winSize_, winSize_,
                     SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOREDRAW);
        paint(tasks, options, commands, paused, openAt_);
        return true;
    }

    void updateCursor(POINT screenCursor, const TaskSwitches& tasks, const TaskOptions& options,
                      const PanelCommands& commands, bool paused, ULONGLONG now) {
        if (!window_ || closing_) return;
        cursor_ = screenCursor;
        const float dx = static_cast<float>(screenCursor.x - center_.x);
        const float dy = static_cast<float>(screenCursor.y - center_.y);
        const float dist = std::hypot(dx, dy);
        if (dist >= 24.0f * scale()) {
            constexpr float twoPi = 6.283185307f;
            constexpr float halfPi = 1.570796327f;
            float ang = std::atan2(dy, dx) + halfPi + (twoPi / 12.0f);
            while (ang < 0.0f) ang += twoPi;
            hotIdx_ = static_cast<int>(std::floor(std::fmod(ang, twoPi) / (twoPi / 6.0f))) % 6;
        } else {
            hotIdx_ = -1;
        }
        paint(tasks, options, commands, paused, now);
    }

    int finish(ULONGLONG now) {
        if (!window_) return -1;
        const int chosen = hotIdx_;
        closing_ = true;
        closeAt_ = now;
        confirmedIdx_ = chosen;
        if (chosen < 0) {
            close();
            return -1;
        }
        return chosen;
    }

    bool stepClosing(const TaskSwitches& tasks, const TaskOptions& options,
                     const PanelCommands& commands, bool paused, ULONGLONG now) {
        if (!window_ || !closing_) return false;
        if (now < closeAt_ || now - closeAt_ >= 190) {
            close();
            return false;
        }
        paint(tasks, options, commands, paused, now);
        return true;
    }

    bool animating() const { return window_ != nullptr && closing_; }
    bool active() const { return window_ != nullptr && !closing_; }

    void close() {
        if (window_) DestroyWindow(window_);
        window_ = nullptr;
        if (font_) DeleteObject(font_);
        if (boldFont_) DeleteObject(boldFont_);
        font_ = boldFont_ = nullptr;
        closing_ = false;
        hotIdx_ = confirmedIdx_ = -1;
    }

private:
    static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCHITTEST) return HTTRANSPARENT;
        if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
        if (msg == WM_ERASEBKGND) return TRUE;
        return DefWindowProcW(w, msg, wp, lp);
    }

    float scale() const { return static_cast<float>(dpi_) / 96.0f; }

    static float easeOutBack(float t) {
        const float u = std::clamp(t, 0.0f, 1.0f) - 1.0f;
        return 1.0f + 2.1f * u * u * u + 1.1f * u * u;
    }

    static float easeOutCubic(float t) {
        const float u = 1.0f - std::clamp(t, 0.0f, 1.0f);
        return 1.0f - u * u * u;
    }

    void paint(const TaskSwitches& tasks, const TaskOptions& options, const PanelCommands& commands,
               bool paused, ULONGLONG now) {
        if (!window_ || winSize_ <= 0) return;
        const float dt = lastTick_ && now > lastTick_
            ? std::clamp(static_cast<float>(now - lastTick_) * 0.001f, 0.001f, 0.033f)
            : 0.016f;
        lastTick_ = now;

        for (int i = 0; i < 6; ++i) {
            const float target = (hotIdx_ == i) ? 1.0f : 0.0f;
            sectorExpand_[static_cast<std::size_t>(i)] +=
                (target - sectorExpand_[static_cast<std::size_t>(i)]) * std::min(1.0f, dt * 18.0f);
        }

        const float sc = scale();
        const float bloom = easeOutBack(static_cast<float>(now - openAt_) / 150.0f);
        const float closeFade = closing_ ? (1.0f - easeOutCubic(static_cast<float>(now - closeAt_) / 190.0f)) : 1.0f;
        if (closeFade <= 0.01f) return;

        COLORREF accent = RGB(74, 224, 186);
        COLORREF tailCol = RGB(63, 169, 245);
        if (!ambient::read(accent, tailCol)) {
            const auto pal = menu::palette();
            if (pal.accent != CLR_INVALID) accent = pal.accent;
        }
        (void)tailCol;

        HDC screenDc = GetDC(nullptr);
        if (!screenDc) return;
        ui::Dib dib(screenDc, winSize_, winSize_);
        ReleaseDC(nullptr, screenDc);
        if (!dib.pixels) return;

        ui::Canvas c(dib.dc, dib.pixels, winSize_, winSize_);
        c.setClip({0, 0, winSize_, winSize_});
        c.clear(0);

        const float cx = winSize_ * 0.5f;
        const float cy = winSize_ * 0.5f;
        const float rIn = 26.0f * sc * bloom;
        const float rOutBase = 76.0f * sc * bloom;
        constexpr float twoPi = 6.283185307f;
        constexpr float halfPi = 1.570796327f;
        constexpr float slice = twoPi / 6.0f;
        constexpr float gapRad = 0.048f;

        // Per-pixel SDF rendering of the 6 translucent frosted sectors
        ui::Pixel* dst = dib.pixels;
        const int rLimit = static_cast<int>(std::ceil(rOutBase + 10.0f * sc));
        const int x0 = std::max(0, static_cast<int>(std::floor(cx - rLimit)));
        const int x1 = std::min(winSize_, static_cast<int>(std::ceil(cx + rLimit)));
        const int y0 = std::max(0, static_cast<int>(std::floor(cy - rLimit)));
        const int y1 = std::min(winSize_, static_cast<int>(std::ceil(cy + rLimit)));

        bool enabled[6]{};
        bool missing[6]{};
        for (int i = 0; i < 6; ++i) {
            enabled[i] = tasks.*trayTasks[i].enabled;
            missing[i] = !enabled[i] && components::missingRow(trayTasks[i].id, options, commands) != 0;
        }

        for (int y = y0; y < y1; ++y) {
            const float dy = (y + 0.5f) - cy;
            const float dy2 = dy * dy;
            for (int x = x0; x < x1; ++x) {
                const float dx = (x + 0.5f) - cx;
                const float r = std::sqrt(dx * dx + dy2);
                if (r < rIn - 2.0f || r > rOutBase + 9.0f * sc) continue;

                float ang = std::atan2(dy, dx) + halfPi + slice * 0.5f;
                while (ang < 0.0f) ang += twoPi;
                const float wrapped = std::fmod(ang, twoPi);
                const int sec = static_cast<int>(wrapped / slice) % 6;
                const float inSlice = wrapped - sec * slice;
                const float edgeRad = std::min(inSlice, slice - inSlice);
                const float edgePx = (edgeRad - gapRad) * r;
                if (edgePx <= -1.0f) continue;

                const float rOut = rOutBase + sectorExpand_[static_cast<std::size_t>(sec)] * 6.0f * sc;
                const float dRad = std::min(r - rIn, rOut - r);
                if (dRad <= -1.0f) continue;

                const float cov = std::clamp(std::min(dRad, edgePx) + 0.5f, 0.0f, 1.0f);
                if (cov <= 0.01f) continue;

                const bool isHot = (hotIdx_ == sec) && !missing[sec];
                const bool isOn = enabled[sec];
                const bool onRim = (dRad < 1.35f * sc) || (edgePx < 1.15f * sc);

                const COLORREF fillCol = isHot ? accent : RGB(14, 20, 32);
                const unsigned fillA = static_cast<unsigned>(std::lround((isHot ? 96.0f : 206.0f) * cov * closeFade));
                auto& px = dst[static_cast<std::size_t>(y) * winSize_ + x];
                px = ui::over(px, RGB(14, 20, 32), static_cast<unsigned>(std::lround(190.0f * cov * closeFade)));
                if (isHot) px = ui::over(px, fillCol, fillA);

                if (onRim) {
                    const COLORREF rimCol = isHot ? RGB(230, 252, 255) : (isOn ? accent : RGB(210, 224, 240));
                    const float rimStrength = isHot ? 235.0f : (isOn ? 115.0f : 44.0f);
                    px = ui::over(px, rimCol, static_cast<unsigned>(std::lround(rimStrength * cov * closeFade)));
                }
            }
        }

        // Sector status dots & labels
        for (int i = 0; i < 6; ++i) {
            const float midA = -halfPi + i * slice;
            const float rOut = rOutBase + sectorExpand_[static_cast<std::size_t>(i)] * 6.0f * sc;
            const float labelR = (rIn + rOut) * 0.52f;
            const float lx = cx + std::cos(midA) * labelR;
            const float ly = cy + std::sin(midA) * labelR;
            const bool isHot = (hotIdx_ == i) && !missing[i];

            const COLORREF dotCol = missing[i] ? RGB(100, 112, 130)
                : (enabled[i] ? (paused ? RGB(242, 180, 90) : RGB(91, 214, 154)) : RGB(110, 126, 148));
            c.fillCircle(lx, ly - 9.0f * sc, 2.7f * sc, dotCol, static_cast<unsigned>(std::lround(240.0f * closeFade)));

            const COLORREF txtCol = missing[i] ? RGB(130, 142, 160) : (isHot ? RGB(255, 255, 255) : RGB(236, 243, 252));
            const RECT tr{
                static_cast<LONG>(std::lround(lx - 28.0f * sc)),
                static_cast<LONG>(std::lround(ly - 3.0f * sc)),
                static_cast<LONG>(std::lround(lx + 28.0f * sc)),
                static_cast<LONG>(std::lround(ly + 15.0f * sc))
            };
            c.text(tr, trayTasks[i].shortName, isHot ? boldFont_ : font_, txtCol,
                   DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX,
                   static_cast<unsigned>(std::lround(245.0f * closeFade)));
        }

        // Center directional needle toward hovered sector
        if (hotIdx_ >= 0 && !missing[hotIdx_] && !closing_) {
            const float dx = static_cast<float>(cursor_.x - center_.x);
            const float dy = static_cast<float>(cursor_.y - center_.y);
            const float ang = std::atan2(dy, dx);
            c.line(cx + std::cos(ang) * 7.0f * sc, cy + std::sin(ang) * 7.0f * sc,
                   cx + std::cos(ang) * std::max(8.0f * sc, rIn - 2.0f * sc),
                   cy + std::sin(ang) * std::max(8.0f * sc, rIn - 2.0f * sc),
                   2.0f * sc, RGB(235, 250, 255), 230);
        }

        // Center hub
        const float hubR = std::max(4.0f, rIn - 4.0f * sc);
        c.fillCircle(cx, cy, hubR, RGB(12, 18, 28), static_cast<unsigned>(std::lround(225.0f * closeFade)));
        const RECT hubRc{
            static_cast<LONG>(std::lround(cx - hubR)), static_cast<LONG>(std::lround(cy - hubR)),
            static_cast<LONG>(std::lround(cx + hubR)), static_cast<LONG>(std::lround(cy + hubR))
        };
        c.strokeRound(hubRc, hubR, 1.2f * sc, hotIdx_ >= 0 ? accent : RGB(148, 166, 190),
                      static_cast<unsigned>(std::lround((hotIdx_ >= 0 ? 210.0f : 72.0f) * closeFade)));
        c.text(hubRc, hotIdx_ >= 0 ? L"松开" : L"星盘", boldFont_ ? boldFont_ : font_,
               hotIdx_ >= 0 ? accent : RGB(180, 196, 216),
               DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX,
               static_cast<unsigned>(std::lround(235.0f * closeFade)));

        // Confirmation burst ring on selected sector while closing
        if (closing_ && confirmedIdx_ >= 0) {
            const float cp = std::clamp(static_cast<float>(now - closeAt_) / 190.0f, 0.0f, 1.0f);
            const float midA = -halfPi + confirmedIdx_ * slice;
            const float bx = cx + std::cos(midA) * 52.0f * sc;
            const float by = cy + std::sin(midA) * 52.0f * sc;
            const float br = (8.0f + easeOutCubic(cp) * 24.0f) * sc;
            const RECT bRc{
                static_cast<LONG>(std::lround(bx - br)), static_cast<LONG>(std::lround(by - br)),
                static_cast<LONG>(std::lround(bx + br)), static_cast<LONG>(std::lround(by + br))
            };
            c.strokeRound(bRc, br, std::max(1.0f, 2.0f * (1.0f - cp) * sc), accent,
                          static_cast<unsigned>(std::lround(235.0f * (1.0f - cp))));
        }

        c.clearClip();
        GdiFlush();

        POINT dstPt{winLeft_, winTop_}, srcPt{0, 0};
        SIZE sz{winSize_, winSize_};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UpdateLayeredWindow(window_, nullptr, &dstPt, &sz, dib.dc, &srcPt, 0, &blend, ULW_ALPHA);
    }

    HWND window_{};
    HFONT font_{}, boldFont_{};
    UINT dpi_{96};
    POINT center_{}, cursor_{};
    int winLeft_{}, winTop_{}, winSize_{};
    ULONGLONG openAt_{}, closeAt_{}, lastTick_{};
    bool closing_{};
    int hotIdx_{-1}, confirmedIdx_{-1};
    std::array<float, 6> sectorExpand_{};
};

} // namespace lite
