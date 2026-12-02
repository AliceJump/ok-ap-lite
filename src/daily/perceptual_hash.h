#pragma once
#include "vision.h"
#include "vision_color.h"

namespace lite::daily {
inline std::optional<std::uint64_t> perceptualHash(Reader& reader, Rect area) {
    // Upstream's 32x32 area reduction and median of the 8x8 low frequency DCT.
    const auto img = reader.read(area);
    if (!img || img.rect.x != area.x || img.rect.y != area.y || img.rect.w != area.w || img.rect.h != area.h)
        return {};
    double samples[32][32]{};
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 32; ++x) {
            const double x0 = double(x) * area.w / 32, x1 = double(x + 1) * area.w / 32,
                         y0 = double(y) * area.h / 32, y1 = double(y + 1) * area.h / 32;
            double sum = 0;
            for (int yy = static_cast<int>(y0); yy < static_cast<int>(std::ceil(y1)); ++yy) {
                const double dy = std::min(y1, yy + 1.) - std::max(y0, double(yy));
                for (int xx = static_cast<int>(x0); xx < static_cast<int>(std::ceil(x1)); ++xx) {
                    const double dx = std::min(x1, xx + 1.) - std::max(x0, double(xx));
                    sum += dx * dy * color::gray(img.pixels[yy * img.stride + xx]);
                }
            }
            samples[y][x] = color::nearest(sum / ((x1 - x0) * (y1 - y0)));
        }
    static const auto kernel = [] {
        std::array<std::array<double, 32>, 8> k{};
        for (int f = 0; f < 8; ++f)
            for (int i = 0; i < 32; ++i)
                k[f][i] = std::sqrt((f ? 2. : 1.) / 32) * std::cos(color::pi * (i + .5) * f / 32);
        return k;
    }();
    double rows[32][8]{};
    std::array<double, 64> low{};
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 8; ++x)
            for (int t = 0; t < 32; ++t)
                rows[y][x] += samples[y][t] * kernel[x][t];
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
            for (int t = 0; t < 32; ++t)
                low[y * 8 + x] += rows[t][x] * kernel[y][t];
    auto sorted = low;
    std::sort(sorted.begin(), sorted.end());
    const double median = (sorted[31] + sorted[32]) * .5;
    std::uint64_t hash = 0;
    for (auto c : low)
        hash = (hash << 1) | (c > median);
    return hash;
}
} // namespace lite::daily
