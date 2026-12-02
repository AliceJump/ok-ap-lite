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

namespace lite::ui { class Dib; }

namespace lite::menu {

struct Palette {
    COLORREF surface, ink, edge, hover, muted;
    bool highContrast, light, transparency;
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
};

enum class StatusTone { muted, warn, accent, connected };

void drawCategoryIcon(HDC dc, const RECT& bounds, HWND window, const Palette& colors, bool material,
                      int page, bool hot, bool focused, float opacity=1.f);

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
