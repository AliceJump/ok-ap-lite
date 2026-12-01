#pragma once

#include "menu_surface.h"

namespace lite::menu {

class HoverTip {
public:
    HoverTip() = default;
    ~HoverTip() { hide(); }
    HoverTip(const HoverTip&) = delete;
    HoverTip& operator=(const HoverTip&) = delete;

    bool show(HWND row, HWND root, HWND side, const wchar_t* text, const Palette& colors);
    void hide();
    HWND window() const { return hwnd_; }

private:
    static LRESULT CALLBACK proc(HWND window, UINT message, WPARAM w, LPARAM l);
    HWND hwnd_{};
    SIZE size_{};
    FrameBuffer frame_;
};

} // namespace lite::menu
