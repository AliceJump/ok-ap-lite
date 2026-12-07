#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>
#include <cwctype>
#include <memory>
#include <string_view>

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

enum class RowMark { none, check, boxOff, boxOn, radioOff, radioOn, pause, play, overlay, back };
enum class RightBadge : std::uint8_t { none, errorDot, updateDot, runningDot, okDot, alarm };
enum class LampState : std::uint8_t { idle, active, job, paused, error };

struct SpringPill {
    float x{}, y{}, w{}, h{}, r{6.5f};
    float vx{}, vy{}, vw{}, vh{}, vr{};
    float tx{}, ty{}, tw{}, th{}, tr{6.5f};
    float alpha{}, targetAlpha{};
    bool initialized{};

    void setTarget(float nx, float ny, float nw, float nh, float nr, float na);
    bool step(float dtSeconds);
    void reset();
};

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
    bool suppressHoverFill{};
    int contentOffsetX{};
    const SpringPill* sharedPill{};
};

struct RotaryState {
    int page{};
    bool hovered{}, expanded{};
    int lockedZone{};
    int pendingZone{};
    int hotZone{};
    ULONGLONG hoverEnterAt{}, leaveAt{}, dwellStart{}, cooldownUntil{}, expandAnimStart{};
    float expandStartVal{};

    float currentExpand(ULONGLONG now, int transitionMs, bool animationsOk) const;
    int zoneAt(int clientX, int left, int right, float scale) const;
};

enum class StatusTone { muted, warn, accent, connected };

inline bool isErrorStatusText(std::wstring_view text) {
    if (text.empty()) return false;
    static constexpr std::wstring_view zhErrors[] = {
        L"失败", L"错误", L"异常", L"超时", L"时限", L"不可用", L"无法", L"16:9", L"管理员",
        L"校验", L"未找到", L"缺少", L"不存在", L"无效", L"不支持", L"未保存", L"冲突", L"占用"
    };
    for (const auto kw : zhErrors) {
        if (text.find(kw) != std::wstring_view::npos) return true;
    }
    auto containsAsciiI = [&](std::wstring_view needle) {
        if (needle.size() > text.size()) return false;
        for (std::size_t i = 0; i + needle.size() <= text.size(); ++i) {
            bool match = true;
            for (std::size_t j = 0; j < needle.size(); ++j) {
                if (std::towlower(text[i + j]) != needle[j]) { match = false; break; }
            }
            if (match) return true;
        }
        return false;
    };
    static constexpr std::wstring_view enErrors[] = {
        L"fail", L"error", L"timeout", L"unavailable", L"admin", L"invalid"
    };
    for (const auto kw : enErrors) {
        if (containsAsciiI(kw)) return true;
    }
    return false;
}

void drawCategoryIcon(HDC dc, const RECT& bounds, HWND window, const Palette& colors, bool material,
                      int page, bool hot, bool focused, float opacity=1.f);
void drawRotaryHeader(HDC dc, const RECT& bounds, HWND window, const Palette& colors, bool material,
                      const wchar_t* const labels[3], const RotaryState& rotary, LampState lamp,
                      bool drawLamp, const bool pageErrors[3], HFONT normalFont, HFONT smallFont,
                      bool focused, ULONGLONG now, bool animationsOk, float opacity = 1.0f,
                      float pageSlidePx = 0.0f, bool suppressSlotHover = false,
                      float crownSpark = 1.0f, int crownDir = 1, const SpringPill* sharedPill = nullptr);
void paintSpringPill(ui::Canvas& canvas, const SpringPill& pill, const Palette& colors, bool material,
                     float scale, float opacity = 1.0f);
void drawRevealBorder(ui::Canvas& canvas, RECT bounds, float radius, POINT clientCursor, const Palette& colors,
                      float scale, COLORREF glowColor = CLR_INVALID, float opacity = 1.0f);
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
