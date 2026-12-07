#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace lite::ambient {

inline std::atomic<std::uint64_t> g_packedColors{0};
inline std::atomic<ULONGLONG> g_lastSampleTick{0};

inline COLORREF hsvToRgb(float hDeg, float s, float v) {
    float h = std::fmod(hDeg, 360.0f);
    if (h < 0.0f) h += 360.0f;
    const float c = v * s;
    const float x = c * (1.0f - std::abs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
    const float m = v - c;
    float r = 0.0f, g = 0.0f, b = 0.0f;
    if (h < 60.0f) { r = c; g = x; }
    else if (h < 120.0f) { r = x; g = c; }
    else if (h < 180.0f) { g = c; b = x; }
    else if (h < 240.0f) { g = x; b = c; }
    else if (h < 300.0f) { r = x; b = c; }
    else { r = c; b = x; }
    const auto ch = [](float f) -> BYTE {
        return static_cast<BYTE>(std::clamp(static_cast<int>(std::lround(f * 255.0f)), 0, 255));
    };
    return RGB(ch(r + m), ch(g + m), ch(b + m));
}

inline void sampleTile(const std::uint32_t* pixels, int stride, int w, int h) {
    if (!pixels || stride <= 0 || w < 16 || h < 16) return;
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG prev = g_lastSampleTick.load(std::memory_order_relaxed);
    if (prev && now >= prev && now - prev < 220) return;
    g_lastSampleTick.store(now, std::memory_order_relaxed);

    constexpr int cols = 8, rows = 4;
    double sumR = 0.0, sumG = 0.0, sumB = 0.0, sumW = 0.0;
    for (int gy = 0; gy < rows; ++gy) {
        const int y = (gy * 2 + 1) * h / (rows * 2);
        const std::uint32_t* row = pixels + static_cast<std::size_t>(y) * stride;
        for (int gx = 0; gx < cols; ++gx) {
            const int x = (gx * 2 + 1) * w / (cols * 2);
            const std::uint32_t px = row[x];
            const int r = static_cast<int>((px >> 16) & 0xFFu);
            const int g = static_cast<int>((px >> 8) & 0xFFu);
            const int b = static_cast<int>(px & 0xFFu);
            const int mx = std::max({r, g, b});
            const int mn = std::min({r, g, b});
            if (mx < 18 || mn > 246) continue;
            const double weight = static_cast<double>(mx - mn) + 24.0;
            sumR += r * weight;
            sumG += g * weight;
            sumB += b * weight;
            sumW += weight;
        }
    }
    if (sumW <= 1.0) return;
    const float rf = static_cast<float>((sumR / sumW) / 255.0);
    const float gf = static_cast<float>((sumG / sumW) / 255.0);
    const float bf = static_cast<float>((sumB / sumW) / 255.0);
    const float mx = std::max({rf, gf, bf});
    const float mn = std::min({rf, gf, bf});
    const float delta = mx - mn;

    float hue = 195.0f; // Default astral cyan when scene is near-monochrome
    if (delta > 0.03f) {
        if (mx == rf) hue = 60.0f * std::fmod((gf - bf) / delta, 6.0f);
        else if (mx == gf) hue = 60.0f * ((bf - rf) / delta + 2.0f);
        else hue = 60.0f * ((rf - gf) / delta + 4.0f);
        if (hue < 0.0f) hue += 360.0f;
    }
    // Strictly keep hue clear of pure crimson error red ([346°, 18°]) to preserve error-state clarity.
    if (hue < 18.0f) hue = 24.0f;
    else if (hue > 346.0f) hue = 338.0f;

    const float sat = std::clamp(mx > 0.01f ? (delta / mx) * 1.15f + 0.32f : 0.62f, 0.58f, 0.88f);
    const float val = std::clamp(mx * 0.4f + 0.68f, 0.84f, 0.98f);
    const COLORREF head = hsvToRgb(hue, sat, val);
    float tailHue = std::fmod(hue + 38.0f, 360.0f);
    if (tailHue < 18.0f) tailHue = 26.0f;
    else if (tailHue > 346.0f) tailHue = 338.0f;
    const COLORREF tail = hsvToRgb(tailHue, std::clamp(sat * 0.92f, 0.52f, 0.85f), std::clamp(val * 0.96f, 0.80f, 0.96f));

    const std::uint64_t packed = (1ULL << 63) |
                                 (static_cast<std::uint64_t>(tail & 0x00FFFFFFu) << 32) |
                                 static_cast<std::uint64_t>(head & 0x00FFFFFFu);
    g_packedColors.store(packed, std::memory_order_relaxed);
}

inline bool read(COLORREF& outHead, COLORREF& outTail) {
    const std::uint64_t packed = g_packedColors.load(std::memory_order_relaxed);
    if ((packed & (1ULL << 63)) == 0) return false;
    outHead = static_cast<COLORREF>(packed & 0x00FFFFFFu);
    outTail = static_cast<COLORREF>((packed >> 32) & 0x00FFFFFFu);
    return true;
}

inline void clear() {
    g_packedColors.store(0, std::memory_order_relaxed);
    g_lastSampleTick.store(0, std::memory_order_relaxed);
}

} // namespace lite::ambient
