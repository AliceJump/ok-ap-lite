#include "hud.h"
#include "image_util.h"
#include <limits>

namespace lite::combat {
std::optional<Fan> readFan(Reader& reader) {
    using namespace image;
    const auto frame = crop(reader, {925, 420, 610, 520});
    if (!frame)
        return {};
    auto white = [&](int x, int y) {
        const auto p = frame(x, y);
        // Most pixels are dark; skip HSV division unless the value passes.
        return bright(p) >= 195 && hsv(p).s <= 45;
    };
    struct Spoke {
        int dx, dy;
    };
    using Geometry = std::array<std::array<std::array<Spoke, 6>, 5>, 31>;
    static const Geometry geometry = [] {
        Geometry rays{};
        constexpr int offsets[]{-1, 0, 1, 4, 6}, radii[]{25, 30, 36, 42, 48, 52};
        for (int i = 0; i < 31; ++i) {
            const double a = (4 + 2 * i) * pi / 180, sn = std::sin(a), cs = std::cos(a);
            for (int j = 0; j < 5; ++j)
                for (int k = 0; k < 6; ++k)
                    rays[i][j][k] = {nearest(sn * radii[k] + cs * offsets[j]),
                                     nearest(cs * radii[k] - sn * offsets[j])};
        }
        return rays;
    }();
    double best = -std::numeric_limits<double>::infinity();
    int bestX = 0, bestY = 0, bestAngle = 0;
    components(610, 520, white, [&](const Component& c) {
        const int w = c.width(), h = c.height();
        if (w < 3 || w > 15 || h < 8 || h > 16 || 100 * c.area < 48 * w * h || 100 * c.area >= 87 * w * h ||
            c.left <= 58 || c.right >= 552 || c.top <= 58 || c.bottom + 2 >= 520)
            return;
        const int cx = nearest(double(c.sumX) / c.area), cy = c.bottom + 1, tip = c.bottom - 2,
                  leg = std::max(1, w / 4);
        if (!white(cx, c.top + h / 2) || white(cx, c.top - 1) || white(cx, tip) || white(cx, cy) ||
            !(white(cx - leg, tip) || white(cx + leg, tip)))
            return;
        for (int i = 0; i < 31; ++i) {
            int edges = 0, outside = 0;
            for (int k = 0; k < 6; ++k) {
                auto sample = [&](int j) {
                    const auto v = geometry[i][j][k];
                    return std::min(dark(frame(cx - v.dx, cy - v.dy)), dark(frame(cx + v.dx, cy - v.dy)));
                };
                edges += std::max({sample(0), sample(1), sample(2)});
                outside += sample(3) + sample(4);
            }
            const double score = std::min(edges / 6.0 - 184, edges / 6.0 - outside / 12.0);
            if (score > best) {
                best = score;
                bestX = cx;
                bestY = cy;
                bestAngle = 4 + 2 * i;
            }
        }
    });
    if (best < 32)
        return {};
    int pink = 0;
    for (const double f : {-.45, 0., .45})
        for (const int rad : {39, 45, 50, 53}) {
            const double a = bestAngle * f * pi / 180;
            const auto p = frame(bestX + nearest(std::sin(a) * rad), bestY - nearest(std::cos(a) * rad));
            pink += b(p) > 162 && r(p) > 155 && std::min(b(p), r(p)) > g(p) + 8;
        }
    return Fan{bestAngle, pink >= 7};
}
} // namespace lite::combat
