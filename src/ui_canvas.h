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

namespace lite::ui {

using Pixel = std::uint32_t; // Premultiplied BGRA in a top-down 32-bit DIB.

Pixel premultiply(COLORREF color, unsigned a);
Pixel over(Pixel bottom, COLORREF ink, unsigned opacity);
Pixel fade(Pixel pixel, Pixel base, unsigned amount);
unsigned alphaFromCoverage(float coverage);

class Dib {
public:
    Dib(HDC dst, int w, int h);
    ~Dib();
    Dib(const Dib&) = delete;
    Dib& operator=(const Dib&) = delete;

    void copyTo(HDC dst, int x, int y) const;

    HDC dc{};
    Pixel* pixels{};
    const int width{};
    const int height{};

private:
    HBITMAP bitmap{};
    HGDIOBJ old{};
};

class Canvas {
public:
    Canvas(HDC dc, Pixel* pixels, int w, int h);
    ~Canvas();
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

    HDC dc() const { return dc_; }
    Pixel* pixels() const { return pixels_; }
    int width() const { return width_; }
    int height() const { return height_; }

    void setClip(RECT r);
    void clearClip();

    void clear(Pixel fill);
    void fillRect(RECT r, COLORREF color, unsigned alpha = 255);
    void fillRound(RECT r, float radius, COLORREF color, unsigned alpha = 255);
    void strokeRound(RECT r, float radius, float weight, COLORREF color, unsigned alpha = 255);
    void fillCircle(float cx, float cy, float radius, COLORREF color, unsigned alpha = 255);
    void line(float x1, float y1, float x2, float y2, float weight, COLORREF color, unsigned alpha = 255);
    void text(RECT r, const wchar_t* str, HFONT font, COLORREF color,
              UINT dtFlags = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX,
              unsigned alpha = 255, bool literal = false);

private:
    HDC dc_{};
    Pixel* pixels_{};
    int width_{};
    int height_{};
    RECT clip_{};
    std::unique_ptr<Dib> scratch_;
};

int textWidth(HFONT font, const wchar_t* str, bool literal=false);

} // namespace lite::ui
