#pragma once
#include "uid_overlay.h"
#include "vision.h"
#include <vector>

namespace lite::uid {
using Patch = std::vector<std::uint32_t>;
using Processor = int (*)(const Image*, const Rect*, int, std::uint32_t*, int);
Rect contextRect(Rect uid, int width, int height, bool inpaint);
bool changed(const Patch& previous, const Patch& patch);
struct Cache {
    int width{}, height{};
    Rect mask{};
    Patch pixels;
    bool sampled{};
    bool configure(int w, int h);
    bool publish(int w, int h, Patch patch);
};
// Requests pixels from this HWND's own renderer. It never reads from the display DC.
bool readWindowPatch(HWND game, Rect area, Patch& out);
class Window {
  public:
    Window() = default;
    ~Window();
    bool present(POINT origin, Rect bounds, const Patch& pixels, bool repaint);
    void hide();
    HWND handle() const { return hwnd_; }

  private:
    HWND hwnd_{};
};
} // namespace lite::uid
