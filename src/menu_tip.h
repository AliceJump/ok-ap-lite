#pragma once

#include "menu_surface.h"
#include <string>

namespace lite::menu {

class HoverTip {
public:
    HoverTip() = default;
    ~HoverTip() { hide(); }
    HoverTip(const HoverTip&) = delete;
    HoverTip& operator=(const HoverTip&) = delete;

    bool show(HWND row, POINT cursor, const wchar_t* text, const Palette& colors, bool fadeIn = true,
              const RECT* excludeRect = nullptr);
    void moveTo(POINT cursor, const RECT* excludeRect = nullptr);
    void hide();
    HWND window() const { return hwnd_; }

private:
    static LRESULT CALLBACK proc(HWND window, UINT message, WPARAM w, LPARAM l);
    void stepFade();

    HWND hwnd_{};
    HWND row_{};
    std::wstring text_;
    Palette colors_{};
    POINT position_{};
    SIZE size_{};
    UINT dpi_{};
    ULONGLONG fadeStart_{};
    bool fading_{};
    FrameBuffer frame_;
};

} // namespace lite::menu
