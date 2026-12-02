#pragma once
#include "combat/hud.h"
#include <algorithm>
#include <filesystem>
#include <stdexcept>
#include <vector>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

namespace combat_test {
using namespace lite;
struct Frame : Reader {
    std::vector<unsigned> pixels = std::vector<unsigned>(1920 * 1080);
    Image read(Rect r) override {
        if (r.x < 0 || r.y < 0 || r.x + r.w > 1920 || r.y + r.h > 1080)
            return {};
        return {pixels.data() + 1920 * r.y + r.x, 1920, r};
    }
    void place(const std::filesystem::path& filename, int parts, int part, int left, int top) {
        Gdiplus::Bitmap bitmap(filename.c_str());
        if (bitmap.GetLastStatus() != Gdiplus::Ok)
            throw std::runtime_error("fixture PNG missing");
        const int w = bitmap.GetWidth(), h = static_cast<int>(bitmap.GetHeight()) / parts;
        Gdiplus::Rect rect(0, part * h, w, h);
        Gdiplus::BitmapData data{};
        if (bitmap.LockBits(&rect, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &data) != Gdiplus::Ok)
            throw std::runtime_error("could not decode fixture PNG");
        for (int y = 0; y < h; ++y) {
            const auto src =
                reinterpret_cast<const unsigned*>(static_cast<const char*>(data.Scan0) + y * data.Stride);
            std::copy_n(src, w, pixels.begin() + 1920 * (top + y) + left);
        }
        bitmap.UnlockBits(&data);
    }
    void clear() { std::fill(pixels.begin(), pixels.end(), 0); }
};
} // namespace combat_test
