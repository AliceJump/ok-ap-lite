#pragma once

#include "capture.h"
#include <vector>

namespace lite {
struct DebugBox { Rect rect; COLORREF color; };

class DebugBoxes {
public:
    ~DebugBoxes() { clear(); }
    void show(HWND owner, const ScreenReader& screen, const std::vector<DebugBox>& boxes);
    void clear();
private:
    struct Border { RECT area; COLORREF color; };
    HWND window_{};
    std::vector<Border> borders_;
    RECT bounds_{};
    static LRESULT CALLBACK proc(HWND window, UINT message, WPARAM w, LPARAM l);
};
} // namespace lite
