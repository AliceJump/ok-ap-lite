#include "ui_canvas.h"
#include "i18n/text.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <new>

namespace lite::ui {
namespace {

float roundedSd(float x, float y, float left, float top, float right, float bottom, float radius) {
    const float w = right - left;
    const float h = bottom - top;
    const float r = std::clamp(radius, 0.0f, std::min(w, h) * 0.5f);
    const float hw = w * 0.5f;
    const float hh = h * 0.5f;
    const float cx = left + hw;
    const float cy = top + hh;
    const float px = std::abs(x - cx) - (hw - r);
    const float py = std::abs(y - cy) - (hh - r);
    const float qx = std::max(px, 0.0f);
    const float qy = std::max(py, 0.0f);
    return std::hypot(qx, qy) + std::min(std::max(px, py), 0.0f) - r;
}

} // namespace

Pixel premultiply(COLORREF color, unsigned a) {
    a = std::min(a, 255u);
    auto channel = [a](unsigned v) { return (v * a + 127) / 255; };
    return (a << 24) | (channel(GetRValue(color)) << 16) |
           (channel(GetGValue(color)) << 8) | channel(GetBValue(color));
}

Pixel over(Pixel bottom, COLORREF ink, unsigned opacity) {
    opacity = std::min(opacity, 255u);
    if (!opacity) return bottom;
    const unsigned inv = 255 - opacity;
    auto blend = [inv](unsigned v) { return (v * inv + 127) / 255; };
    return premultiply(ink, opacity) +
        ((blend(bottom >> 24) << 24) | (blend((bottom >> 16) & 255) << 16) |
         (blend((bottom >> 8) & 255) << 8) | blend(bottom & 255));
}

Pixel fade(Pixel pixel, Pixel base, unsigned amount) {
    Pixel result = 0;
    for (int shift = 0; shift <= 24; shift += 8) {
        const auto a = (pixel >> shift) & 255;
        const auto b = (base >> shift) & 255;
        result |= ((amount * a + (255 - amount) * b + 127) / 255) << shift;
    }
    return result;
}

unsigned alphaFromCoverage(float coverage) {
    return static_cast<unsigned>(std::clamp(coverage, 0.0f, 1.0f) * 255.0f + 0.5f);
}

Dib::Dib(HDC dst, int w, int h) : width(w), height(h) {
    if (w <= 0 || h <= 0) return;
    dc = CreateCompatibleDC(dst);
    if (!dc) return;
    BITMAPINFO format{};
    format.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    format.bmiHeader.biWidth = w;
    format.bmiHeader.biHeight = -h;
    format.bmiHeader.biPlanes = 1;
    format.bmiHeader.biBitCount = 32;
    format.bmiHeader.biCompression = BI_RGB;
    void* data = nullptr;
    bitmap = CreateDIBSection(dc, &format, DIB_RGB_COLORS, &data, nullptr, 0);
    if (bitmap) {
        old = SelectObject(dc, bitmap);
        if (old && old != HGDI_ERROR) pixels = static_cast<Pixel*>(data);
    }
}

Dib::~Dib() {
    if (old && old != HGDI_ERROR) SelectObject(dc, old);
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
}

void Dib::copyTo(HDC dst, int x, int y) const {
    if (dc && dst) BitBlt(dst, x, y, width, height, dc, 0, 0, SRCCOPY);
}

Canvas::Canvas(HDC dc, Pixel* pixels, int w, int h)
    : dc_(dc), pixels_(pixels), width_(w), height_(h), clip_{0, 0, w, h} {}

Canvas::~Canvas() = default;

void Canvas::setClip(RECT r) {
    clip_.left = std::clamp<LONG>(r.left, 0, width_);
    clip_.top = std::clamp<LONG>(r.top, 0, height_);
    clip_.right = std::clamp<LONG>(r.right, clip_.left, width_);
    clip_.bottom = std::clamp<LONG>(r.bottom, clip_.top, height_);
}

void Canvas::clearClip() {
    clip_ = {0, 0, width_, height_};
}

void Canvas::clear(Pixel fill) {
    if (!pixels_ || clip_.right <= clip_.left || clip_.bottom <= clip_.top) return;
    const int span = clip_.right - clip_.left;
    for (int y = clip_.top; y < clip_.bottom; ++y)
        std::fill_n(pixels_ + y * width_ + clip_.left, span, fill);
}

void Canvas::fillRect(RECT r, COLORREF color, unsigned alpha) {
    alpha = std::min(alpha, 255u);
    if (!pixels_ || !alpha) return;
    const int x0 = std::max<int>(clip_.left, r.left);
    const int y0 = std::max<int>(clip_.top, r.top);
    const int x1 = std::min<int>(clip_.right, r.right);
    const int y1 = std::min<int>(clip_.bottom, r.bottom);
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            auto& p = pixels_[y * width_ + x];
            p = over(p, color, alpha);
        }
    }
}

void Canvas::fillRound(RECT r, float radius, COLORREF color, unsigned alpha) {
    alpha = std::min(alpha, 255u);
    if (!pixels_ || !alpha || r.right <= r.left || r.bottom <= r.top) return;
    const int x0 = std::max<int>(clip_.left, r.left);
    const int y0 = std::max<int>(clip_.top, r.top);
    const int x1 = std::min<int>(clip_.right, r.right);
    const int y1 = std::min<int>(clip_.bottom, r.bottom);
    if (x0 >= x1 || y0 >= y1) return;
    const float fl = static_cast<float>(r.left);
    const float ft = static_cast<float>(r.top);
    const float fr = static_cast<float>(r.right);
    const float fb = static_cast<float>(r.bottom);
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const float sd = roundedSd(x + 0.5f, y + 0.5f, fl, ft, fr, fb, radius);
            const unsigned cov = alphaFromCoverage(0.5f - sd);
            if (!cov) continue;
            const unsigned a = (cov * alpha + 127) / 255;
            if (!a) continue;
            auto& p = pixels_[y * width_ + x];
            p = over(p, color, a);
        }
    }
}

void Canvas::strokeRound(RECT r, float radius, float weight, COLORREF color, unsigned alpha) {
    alpha = std::min(alpha, 255u);
    if (!pixels_ || !alpha || weight <= 0 || r.right <= r.left || r.bottom <= r.top) return;
    const int x0 = std::max<int>(clip_.left, r.left);
    const int y0 = std::max<int>(clip_.top, r.top);
    const int x1 = std::min<int>(clip_.right, r.right);
    const int y1 = std::min<int>(clip_.bottom, r.bottom);
    if (x0 >= x1 || y0 >= y1) return;
    const float fl = static_cast<float>(r.left);
    const float ft = static_cast<float>(r.top);
    const float fr = static_cast<float>(r.right);
    const float fb = static_cast<float>(r.bottom);
    const float half = weight * 0.5f;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const float sd = roundedSd(x + 0.5f, y + 0.5f, fl, ft, fr, fb, radius);
            const unsigned cov = alphaFromCoverage(half + 0.5f - std::abs(sd + half));
            if (!cov) continue;
            const unsigned a = (cov * alpha + 127) / 255;
            if (!a) continue;
            auto& p = pixels_[y * width_ + x];
            p = over(p, color, a);
        }
    }
}

void Canvas::fillCircle(float cx, float cy, float radius, COLORREF color, unsigned alpha) {
    alpha = std::min(alpha, 255u);
    if (!pixels_ || !alpha || radius <= 0) return;
    const int x0 = std::max<int>(clip_.left, static_cast<int>(std::floor(cx - radius - 1)));
    const int y0 = std::max<int>(clip_.top, static_cast<int>(std::floor(cy - radius - 1)));
    const int x1 = std::min<int>(clip_.right, static_cast<int>(std::ceil(cx + radius + 1)));
    const int y1 = std::min<int>(clip_.bottom, static_cast<int>(std::ceil(cy + radius + 1)));
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const float dist = std::hypot(x + 0.5f - cx, y + 0.5f - cy);
            const unsigned cov = alphaFromCoverage(radius + 0.5f - dist);
            if (!cov) continue;
            const unsigned a = (cov * alpha + 127) / 255;
            if (!a) continue;
            auto& p = pixels_[y * width_ + x];
            p = over(p, color, a);
        }
    }
}

void Canvas::line(float x1, float y1, float x2, float y2, float weight, COLORREF color, unsigned alpha) {
    alpha = std::min(alpha, 255u);
    if (!pixels_ || !alpha || weight <= 0) return;
    const float radius = weight * 0.5f;
    const float dx = x2 - x1;
    const float dy = y2 - y1;
    const float length2 = dx * dx + dy * dy;
    if (length2 == 0) return;
    const int left = std::max<int>(clip_.left, static_cast<int>(std::floor(std::min(x1, x2) - radius - 1)));
    const int top = std::max<int>(clip_.top, static_cast<int>(std::floor(std::min(y1, y2) - radius - 1)));
    const int right = std::min<int>(clip_.right, static_cast<int>(std::ceil(std::max(x1, x2) + radius + 1)));
    const int bottom = std::min<int>(clip_.bottom, static_cast<int>(std::ceil(std::max(y1, y2) + radius + 1)));
    for (int y = top; y < bottom; ++y) {
        for (int x = left; x < right; ++x) {
            float vx = x + 0.5f - x1;
            float vy = y + 0.5f - y1;
            const float t = std::clamp((vx * dx + vy * dy) / length2, 0.0f, 1.0f);
            vx -= t * dx;
            vy -= t * dy;
            const unsigned cov = alphaFromCoverage(radius + 0.5f - std::sqrt(vx * vx + vy * vy));
            if (!cov) continue;
            const unsigned a = (cov * alpha + 127) / 255;
            if (!a) continue;
            auto& p = pixels_[y * width_ + x];
            p = over(p, color, a);
        }
    }
}

void Canvas::text(RECT r, const wchar_t* str, HFONT font, COLORREF color, UINT dtFlags, unsigned alpha,bool literal) {
    const i18n::Label label(str,literal);
    str=label.get();
    alpha = std::min(alpha, 255u);
    if (!pixels_ || !alpha || !str || !*str) return;
    const int rw = r.right - r.left;
    const int rh = r.bottom - r.top;
    if (rw <= 0 || rh <= 0) return;
    const int x0 = std::max<int>(clip_.left, r.left);
    const int y0 = std::max<int>(clip_.top, r.top);
    const int x1 = std::min<int>(clip_.right, r.right);
    const int y1 = std::min<int>(clip_.bottom, r.bottom);
    if (x0 >= x1 || y0 >= y1) return;

    if (!scratch_ || scratch_->width < rw || scratch_->height < rh) {
        const int nextW = std::max(rw, scratch_ ? scratch_->width : 0);
        const int nextH = std::max(rh, scratch_ ? scratch_->height : 0);
        std::unique_ptr<Dib> next(new(std::nothrow) Dib(dc_, nextW, nextH));
        if (!next || !next->pixels) return;
        scratch_ = std::move(next);
    }
    for (int sy = 0; sy < rh; ++sy)
        std::fill_n(scratch_->pixels + sy * scratch_->width, rw, 0);

    HGDIOBJ old = SelectObject(scratch_->dc, font ? static_cast<HGDIOBJ>(font) : GetStockObject(DEFAULT_GUI_FONT));
    SetTextColor(scratch_->dc, RGB(255, 255, 255));
    SetBkMode(scratch_->dc, TRANSPARENT);
    RECT local{0, 0, rw, rh};
    DrawTextW(scratch_->dc, str, -1, &local, dtFlags);
    SelectObject(scratch_->dc, old);
    GdiFlush();

    for (int y = y0; y < y1; ++y) {
        const Pixel* srcRow = scratch_->pixels + (y - r.top) * scratch_->width;
        Pixel* dstRow = pixels_ + y * width_;
        for (int x = x0; x < x1; ++x) {
            const Pixel sp = srcRow[x - r.left];
            const unsigned glyphCov = (77 * ((sp >> 16) & 255) + 150 * ((sp >> 8) & 255) + 29 * (sp & 255) + 128) >> 8;
            if (!glyphCov) continue;
            const unsigned a = (glyphCov * alpha + 127) / 255;
            if (!a) continue;
            dstRow[x] = over(dstRow[x], color, a);
        }
    }
}

int textWidth(HFONT font, const wchar_t* str,bool literal) {
    const i18n::Label label(str,literal);
    str=label.get();
    if (!str || !*str) return 0;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return 0;
    HGDIOBJ old = SelectObject(dc, font ? static_cast<HGDIOBJ>(font) : GetStockObject(DEFAULT_GUI_FONT));
    SIZE sz{};
    GetTextExtentPoint32W(dc, str, static_cast<int>(std::wcslen(str)), &sz);
    SelectObject(dc, old);
    DeleteDC(dc);
    return sz.cx;
}

} // namespace lite::ui
