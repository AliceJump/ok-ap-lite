#include "hud.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace lite::jenga {
namespace {
struct Asset {
    const char* name;
    int w, h;
    const unsigned char* gray;
    const unsigned char* mask;
};
#include "jenga_hud.inc"

Image sub(Image image, Rect box) {
    if (!image || image.stride < image.rect.w || box.x < image.rect.x || box.y < image.rect.y ||
        box.x + box.w > image.rect.x + image.rect.w || box.y + box.h > image.rect.y + image.rect.h)
        return {};
    return {image.pixels + (box.y - image.rect.y) * image.stride + box.x - image.rect.x, image.stride, box};
}

bool star(Reader& reader, Rect box) {
    const Image image = sub(reader.read(box), box);
    if (!image) return false;
    int gold = 0, white = 0;
    for (int y = 0; y < box.h; ++y)
        for (int x = 0; x < box.w; ++x) {
            const auto value = image.pixels[y * image.stride + x];
            const int r = (value >> 16) & 255, g = (value >> 8) & 255, b = value & 255;
            const int hi = std::max({r, g, b});
            if (hi < 180) continue;
            const int delta = hi - std::min({r, g, b});
            const int sat = (delta * (((255 << 12) + hi / 2) / hi) + 2048) >> 12;
            if (sat <= 80 && hi >= 220) ++white;
            if (sat < 100) continue;
            const int hz = hi == r ? g - b : hi == g ? b - r + 2 * delta : r - g + 4 * delta;
            const int hueDiv = ((30 << 12) + delta / 2) / delta;
            int hue = (hz * hueDiv + 2048) >> 12;
            if (hue < 0) hue += 180;
            gold += hue >= 15 && hue <= 40;
        }
    const int n = box.w * box.h;
    return gold * 5 > n && white * 40 > n;
}

bool prompt(Reader& reader, Rect region, const char* name, double threshold) {
    const Image image = sub(reader.read(region), region);
    if (!image) return false;
    const Asset* asset = nullptr;
    for (const auto& ref : packedAssets)
        if (std::strcmp(ref.name, name) == 0) {
            asset = &ref;
            break;
        }
    if (!asset || asset->w > region.w || asset->h > region.h) return false;
    std::vector<unsigned char> gray(region.w * region.h);
    for (int y = 0; y < region.h; ++y)
        for (int x = 0; x < region.w; ++x) {
            const auto p = image.pixels[y * image.stride + x];
            gray[y * region.w + x] = static_cast<unsigned char>(
                (9798 * ((p >> 16) & 255) + 19235 * ((p >> 8) & 255) + 3735 * (p & 255) + 16384) >> 15);
        }
    int count = 0, tSum = 0, tSquares = 0;
    for (int i = 0; i < asset->w * asset->h; ++i) {
        if (asset->mask && !asset->mask[i]) continue;
        ++count;
        tSum += asset->gray[i];
        tSquares += asset->gray[i] * asset->gray[i];
    }
    if (!count) return false;
    const double tEnergy = count * double(tSquares) - double(tSum) * tSum;
    for (int y = 0; y + asset->h <= region.h; ++y)
        for (int x = 0; x + asset->w <= region.w; ++x) {
            int sum = 0, squares = 0, dot = 0;
            for (int j = 0; j < asset->h; ++j) {
                const auto* src = gray.data() + (y + j) * region.w + x;
                for (int i = 0; i < asset->w; ++i) {
                    const int idx = j * asset->w + i;
                    if (asset->mask && !asset->mask[idx]) continue;
                    const int v = src[i];
                    sum += v;
                    squares += v * v;
                    dot += v * asset->gray[idx];
                }
            }
            const double cov = count * double(dot) - double(tSum) * sum;
            const double energy = count * double(squares) - double(sum) * sum;
            if (energy > 0 && cov > 0 && cov * cov >= threshold * threshold * tEnergy * energy) return true;
        }
    return false;
}
} // namespace

bool hudVisible(Reader& reader) {
    if (star(reader, {48, 932, 90, 80}) && (prompt(reader, {1777, 98, 40, 70}, "counter_divider", 0.93) ||
                                            prompt(reader, {1780, 726, 132, 56}, "controls_right", 0.75)))
        return true;
    return star(reader, {1550, 932, 90, 80}) && prompt(reader, {826, 48, 94, 44}, "controls", 0.75);
}

bool hudVisible(Image frame) {
    struct View final : Reader {
        Image source;
        explicit View(Image image) : source(image) {}
        Image read(Rect region) override { return sub(source, region); }
    } view(frame);
    return hudVisible(view);
}

} // namespace lite::jenga
