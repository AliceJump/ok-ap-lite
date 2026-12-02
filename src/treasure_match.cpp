#include "treasure.h"
#include "treasure_pattern.h"

#include <algorithm>
#include <cmath>

namespace lite {
namespace {

using namespace treasure_patterns;

using Moments = std::array<std::int64_t, 4>;

Moments pixelMoments(std::uint32_t pixel) {
    const int r = int((pixel >> 16) & 255), g = int((pixel >> 8) & 255), b = int(pixel & 255);
    return {r, g, b, r * r + g * g + b * b};
}

void add(Moments& sum, const Moments& delta) {
    for (std::size_t i = 0; i < sum.size(); ++i) sum[i] += delta[i];
}

void subtract(Moments& sum, const Moments& delta) {
    for (std::size_t i = 0; i < sum.size(); ++i) sum[i] -= delta[i];
}

// The full color normalized correlation is 1 - squaredError / (2 * energy)
// after matching the source mean (per channel) and variance to the template.
// Tile errors are nonnegative. Exceeding the limit at any point rejects the
// candidate exactly, even for thresholds near the original OpenCV cutoff.
double correlation(const ColorPattern& pattern, const std::uint32_t* source, int stride,
                   const Moments& sums, double best) {
    const double count = pattern.box.w * pattern.box.h;
    const double means[]{sums[0] / count, sums[1] / count, sums[2] / count};
    const double energy = sums[3] - (sums[0] * means[0] + sums[1] * means[1] + sums[2] * means[2]);
    if (energy < 1e-6) return -1;
    const double scale = std::sqrt(pattern.energy / energy);
    const double red = pattern.means[0] - scale * means[0];
    const double green = pattern.means[1] - scale * means[1];
    const double blue = pattern.means[2] - scale * means[2];
    const double limit = 2 * pattern.energy * (1 - best);
    double error = 0;
    for (std::size_t i = 0; i < pattern.tileCount; ++i) {
        const Tile tile = pattern.tiles[i];
        for (int y = tile.y; y < tile.y + tile.h; ++y) {
            const auto* row = source + y * stride + tile.x;
            const auto* reference = pattern.rgb + 3 * (y * pattern.box.w + tile.x);
            for (int x = 0; x < tile.w; ++x) {
                const auto pixel = row[x];
                const double dr = ((pixel >> 16) & 255) * scale + red - reference[0];
                const double dg = ((pixel >> 8) & 255) * scale + green - reference[1];
                const double db = (pixel & 255) * scale + blue - reference[2];
                error += dr * dr + dg * dg + db * db;
                reference += 3;
            }
        }
        if (error > limit) return -1;
    }
    return 1 - error / (2 * pattern.energy);
}

} // namespace

std::optional<Rect> TreasureMatcher::find(Image region, TreasureTemplate target) {
    const auto& pattern = target == TreasureTemplate::chest ? treasure_patterns::treasure_icon
                                                            : treasure_patterns::treasure_key_icon;
    const int width = pattern.box.w, height = pattern.box.h;
    if (!region || region.stride < region.rect.w || width > region.rect.w || height > region.rect.h) return {};
    std::optional<Rect> result;
    double best = 0.8;
    auto evaluate = [&](int x, int y, const Moments& sums) {
        const auto* start = region.pixels + y * region.stride + x;
        const double score = correlation(pattern, start, region.stride, sums, best);
        if (score >= best) {
            result = Rect{region.rect.x + x, region.rect.y + y, width, height};
            best = score;
        }
        return best >= 1 - 1e-12;
    };

    // Chest and key are often exactly at their original annotated position.
    const int originalX = pattern.box.x - region.rect.x, originalY = pattern.box.y - region.rect.y;
    if (originalX >= 0 && originalY >= 0 && originalX + width <= region.rect.w && originalY + height <= region.rect.h) {
        Moments total{};
        for (int y = originalY; y < originalY + height; ++y) {
            const auto* row = region.pixels + y * region.stride + originalX;
            for (int x = 0; x < width; ++x) add(total, pixelMoments(row[x]));
        }
        if (evaluate(originalX, originalY, total)) return result;
    }

    columns_.assign(region.rect.w, {});
    for (int y = 0; y < height; ++y) {
        const auto* row = region.pixels + y * region.stride;
        for (int x = 0; x < region.rect.w; ++x) add(columns_[x], pixelMoments(row[x]));
    }
    for (int y = 0; y + height <= region.rect.h; ++y) {
        Moments total{};
        for (int x = 0; x < width; ++x) add(total, columns_[x]);
        for (int x = 0; x + width <= region.rect.w; ++x) {
            if (evaluate(x, y, total)) return result;
            if (x + width < region.rect.w) {
                subtract(total, columns_[x]);
                add(total, columns_[x + width]);
            }
        }
        if (y + height < region.rect.h) {
            const auto* oldRow = region.pixels + y * region.stride;
            const auto* newRow = oldRow + height * region.stride;
            for (int x = 0; x < region.rect.w; ++x) {
                subtract(columns_[x], pixelMoments(oldRow[x]));
                add(columns_[x], pixelMoments(newRow[x]));
            }
        }
    }
    return result;
}

} // namespace lite
