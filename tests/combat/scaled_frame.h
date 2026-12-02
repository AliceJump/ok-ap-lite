#pragma once
#include "frame.h"
#include <cstring>
#include <memory>

namespace combat_test {
struct TestDib {
    HDC dc{};
    HBITMAP bitmap{};
    HGDIOBJ previous{};
    unsigned* pixels{};
    int width{}, height{};
    TestDib(int w, int h) : width(w), height(h) {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = w;
        info.bmiHeader.biHeight = -h;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        dc = CreateCompatibleDC(nullptr);
        void* data = nullptr;
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &data, nullptr, 0);
        pixels = static_cast<unsigned*>(data);
        if (!dc || !bitmap || !pixels) {
            if (bitmap)
                DeleteObject(bitmap);
            if (dc)
                DeleteDC(dc);
            throw std::runtime_error("scaled fixture DIB");
        }
        previous = SelectObject(dc, bitmap);
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
    }
    TestDib(const TestDib&) = delete;
    ~TestDib() {
        SelectObject(dc, previous);
        DeleteObject(bitmap);
        DeleteDC(dc);
    }
};
// Exercise the same HALFTONE and per-ROI MulDiv transform used by ScreenReader.
struct ScaledFrame : Frame {
    const int width, height;
    bool changed = true;
    std::unique_ptr<TestDib> original, client, tile;
    explicit ScaledFrame(int w) : width(w), height(w * 9 / 16) {}
    void place(const std::filesystem::path& file, int parts, int part, int x, int y) {
        Frame::place(file, parts, part, x, y);
        changed = true;
    }
    void clear() {
        Frame::clear();
        changed = true;
    }
    Image read(Rect r) override {
        if (width == 1920)
            return Frame::read(r);
        if (!original) {
            original = std::make_unique<TestDib>(1920, 1080);
            client = std::make_unique<TestDib>(width, height);
        }
        if (changed) {
            GdiFlush();
            std::memcpy(original->pixels, pixels.data(), pixels.size() * sizeof(unsigned));
            if (!StretchBlt(client->dc, 0, 0, width, height, original->dc, 0, 0, 1920, 1080, SRCCOPY) ||
                !GdiFlush())
                return {};
            changed = false;
        }
        if (!tile || r.w > tile->width || r.h > tile->height)
            tile = std::make_unique<TestDib>(r.w, r.h);
        const int x = MulDiv(r.x, width, 1920), y = MulDiv(r.y, height, 1080);
        const int w = MulDiv(r.x + r.w, width, 1920) - x, h = MulDiv(r.y + r.h, height, 1080) - y;
        if (!StretchBlt(tile->dc, 0, 0, r.w, r.h, client->dc, x, y, w, h, SRCCOPY) || !GdiFlush())
            return {};
        return {tile->pixels, tile->width, r};
    }
};
} // namespace combat_test
