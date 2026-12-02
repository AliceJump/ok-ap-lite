#pragma once
#include "project.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace lite::diagnostics::templates {
inline constexpr UINT selectBox = WM_APP + 0x271, drawnBox = WM_APP + 0x272, exportFinished = WM_APP + 0x273;
class Canvas {
public:
    bool create(HWND parent);
    void source(const Pixels* pixels);
    void annotations(const std::vector<Box>* boxes, int selected);
    void draft(std::optional<Rect> rect);
    HWND window{};

private:
    const Pixels* image_{};
    const std::vector<Box>* boxes_{};
    std::optional<Rect> draft_;
    int selected_ = -1;
    double zoom_ = 1, panX_{}, panY_{};
    POINT anchor_{}, last_{};
    bool drawing_{}, panning_{};
    struct Transform {
        double x, y, scale;
    };
    Transform transform() const;
    POINT pixel(POINT client, bool edge) const;
    void paint(HDC dc);
    void reset();
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
};
} // namespace lite::diagnostics::templates
