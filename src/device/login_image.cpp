#include "login_image.h"
#include "../daily/runtime.h"
#include <algorithm>
#include <cmath>
#include <string_view>
#include <vector>

namespace lite::device {
bool maskLoginPanel(const Image& src, const VisionModule& module) {
    if (!src || src.rect.x || src.rect.y || src.stride < src.rect.w || src.rect.w < 1 || src.rect.h < 1) return true;
    const auto geometry = module.symbol<int (*)(const char*, Rect*)>("okap_daily_geometry");
    const auto match = module.symbol<int (*)(const char*, const Image*, int, double, Rect*)>("okap_daily_match");
    if (!geometry || !match) return true;
    std::vector<std::uint32_t> normalized;
    for (const char* marker : {"account_switch", "login_in", "login_out"}) {
        Rect box{};
        if (!geometry(marker, &box)) return true;
        const int x = std::max(0, box.x - 4), y = std::max(0, box.y - 2);
        Rect area{x, y, std::min(1920, box.x + box.w + 4) - x, std::min(1080, box.y + box.h + 2) - y};
        if (area.w <= 0 || area.h <= 0) return true;
        Image patch{};
        if (src.rect.w == 1920 && src.rect.h == 1080) {
            patch = {src.pixels + y * src.stride + x, src.stride, area};
        } else {
            normalized.resize(std::size_t(area.w) * area.h);
            const double sx = src.rect.w / 1920.0, sy = src.rect.h / 1080.0;
            for (int r = 0; r < area.h; ++r)
                for (int c = 0; c < area.w; ++c) {
                    const double xx = std::clamp((area.x + c + .5) * sx - .5, 0., double(src.rect.w - 1));
                    const double yy = std::clamp((area.y + r + .5) * sy - .5, 0., double(src.rect.h - 1));
                    const int x0 = int(xx), y0 = int(yy), x1 = std::min(x0 + 1, src.rect.w - 1),
                              y1 = std::min(y0 + 1, src.rect.h - 1);
                    const double fx = xx - x0, fy = yy - y0;
                    std::uint32_t out{};
                    for (unsigned shift : {0u, 8u, 16u}) {
                        auto channel = [&](int px, int py) { return double((src.at(px, py) >> shift) & 255); };
                        const double top = channel(x0, y0) * (1 - fx) + channel(x1, y0) * fx;
                        const double bottom = channel(x0, y1) * (1 - fx) + channel(x1, y1) * fx;
                        out |= std::uint32_t(std::lround(top * (1 - fy) + bottom * fy)) << shift;
                    }
                    normalized[r * area.w + c] = out;
                }
            patch = {normalized.data(), area.w, area};
        }
        Rect hit{};
        const auto filter =
            std::string_view(marker) == "login_out" ? daily::Filter::inverseWhite : daily::Filter::color;
        if (match(marker, &patch, static_cast<int>(filter), .8, &hit) == 1) return true;
    }
    return false;
}
} // namespace lite::device
