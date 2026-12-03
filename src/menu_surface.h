#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>
#include <memory>

namespace lite::ui { class Dib; class Canvas; }

namespace lite::menu {

struct Palette {
    COLORREF surface, ink, edge, hover, muted;
    bool highContrast, light, transparency;
    COLORREF accent{CLR_INVALID}, ok{CLR_INVALID}, warn{CLR_INVALID}, error{CLR_INVALID}, idle{CLR_INVALID};
};

// A popup paints its entire scene offscreen, then publishes it with one blit.
// Reserving its final size avoids reallocating a DIB as the window opens.
class FrameBuffer {
public:
    FrameBuffer();
    ~FrameBuffer();
    FrameBuffer(FrameBuffer&&) noexcept;
    FrameBuffer& operator=(FrameBuffer&&) noexcept;
    HDC begin(HDC target, int reserveWidth, int reserveHeight);
    HDC dc() const;
    std::uint32_t* pixels() const;
    int width() const;
    int height() const;
    void present(HDC target, int width, int height) const;
    void reset();
private:
    std::unique_ptr<ui::Dib> tile_;
};

enum class RowMark { none, check, boxOff, boxOn, pause, play, overlay, back };
enum class RightBadge : std::uint8_t { none, errorDot, updateDot, runningDot, okDot, alarm };
enum class LampState : std::uint8_t { idle, active, job, paused, error };

struct RowLook {
    const wchar_t* label{};
    RowMark mark{RowMark::none};
    COLORREF markColor{CLR_INVALID};
    const wchar_t* trailing{};
    bool split{}, splitHot{};
    bool selected{};
    float selectedAlpha{1.0f};
    bool keyboardFocus{}, disabled{};
    float markScale{1.0f}, markFill{1.0f};
    HFONT trailingFont{};
    COLORREF trailingColor{CLR_INVALID};
    bool literal{}; // Data labels (such as account names) have already been resolved by their provider.
    int editInset{}; // Available right-side pixels reserved for an active inline field.
    RightBadge rightBadge{RightBadge::none};
    bool showSqueezedExclaim{true};
    bool* outSqueezed{};
    bool fullLeft{}; // Notes/footers with no left gutter icon.
    const std::uint32_t* avatarPixels{};
    int avatarW{}, avatarH{};
};

struct RotaryState {
    int page{};
    bool hovered{}, expanded{};
    int lockedZone{};
    int pendingZone{};
    ULONGLONG hoverEnterAt{}, leaveAt{}, dwellStart{}, cooldownUntil{}, expandAnimStart{};
    float expandStartVal{};

    float currentExpand(ULONGLONG now, int transitionMs, bool animationsOk) const;
    int zoneAt(int clientX, int left, int right, float scale) const;
};

enum class StatusTone { muted, warn, accent, connected };

void drawCategoryIcon(HDC dc, const RECT& bounds, HWND window, const Palette& colors, bool material,
                      int page, bool hot, bool focused, float opacity=1.f);
void drawRotaryHeader(HDC dc, const RECT& bounds, HWND window, const Palette& colors, bool material,
                      const wchar_t* const labels[3], const RotaryState& rotary, LampState lamp,
                      bool drawLamp, const bool pageErrors[3], HFONT normalFont, HFONT smallFont,
                      bool focused, ULONGLONG now, bool animationsOk, float opacity = 1.0f);
int drawRightBadge(ui::Canvas& canvas, int cursorRight, float cy, float scale, const Palette& p,
                   RightBadge badge, unsigned alpha = 255);
void drawSqueezedExclaim(ui::Canvas& canvas, float cx, float cy, float scale, const Palette& p,
                         bool onMark, unsigned alpha = 255);

Palette palette();
bool applyMaterial(HWND window, const Palette& colors);
bool cloak(HWND window, bool hidden);
void flushComposition();
void paintSurface(HWND window, HDC dc, const Palette& colors, bool material, bool printing,
                  float opacity = 1.0f);
void paintRule(HDC dc, const RECT& bounds, const Palette& colors, bool material,
               float opacity = 1.0f);
void drawMenuRow(const DRAWITEMSTRUCT& item, const Palette& colors, bool material,
                 const RowLook& look, HFONT font, float opacity = 1.0f);
void drawStatusRow(HDC dc, const RECT& bounds, HWND window, const Palette& colors, bool material,
                   const wchar_t* text, StatusTone tone, HFONT font, float opacity = 1.0f);

} // namespace lite::menu
