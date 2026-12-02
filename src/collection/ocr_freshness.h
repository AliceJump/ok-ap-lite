#pragma once
#include "ocr.h"
#include <algorithm>
#include <cmath>

namespace lite::collection::freshness {
// Text from independently recognized images is interchangeable only at the same
// location. In particular, duplicate item names in different slots cannot trade places.
inline bool sameReading(const std::vector<OcrLine>& a, const std::vector<OcrLine>& b) {
    if (a.size() != b.size())
        return false;
    std::vector<bool> used(b.size());
    for (const auto& line : a) {
        std::size_t i = 0;
        for (; i < b.size(); ++i) {
            const auto& other = b[i];
            if (used[i] || line.text != other.text || (line.confidence >= .55) != (other.confidence >= .55) ||
                (line.confidence >= .80) != (other.confidence >= .80))
                continue;
            const auto& x = line.box;
            const auto& y = other.box;
            const int margin = std::max(2, std::min(x.h, y.h) / 8);
            if (std::abs(x.x - y.x) <= margin && std::abs(x.y - y.y) <= margin &&
                std::abs(x.x + x.w - y.x - y.w) <= margin && std::abs(x.y + x.h - y.y - y.h) <= margin)
                break;
        }
        if (i == b.size())
            return false;
        used[i] = true;
    }
    return true;
}

enum class Match { identical, sameInk, changedInk };
constexpr int glyphPadding = 6; // Four-pixel ridge samples plus their antialiasing border.
struct Exposure {
    int delta[3]{};
    Exposure(Image before, Image after) {
        int histogram[3][511]{}, total = 0;
        for (int y = 0; y < before.rect.h; y += std::max(1, before.rect.h / 20))
            for (int x = 0; x < before.rect.w; x += std::max(1, before.rect.w / 24)) {
                auto a = before.pixels[y * before.stride + x], b = after.pixels[y * after.stride + x];
                for (int c = 0; c < 3; ++c)
                    ++histogram[c][255 + int((b >> (8 * c)) & 255) - int((a >> (8 * c)) & 255)];
                ++total;
            }
        for (int c = 0; c < 3; ++c) {
            const auto* mode = std::max_element(histogram[c], histogram[c] + 511);
            if (*mode * 2 > total)
                delta[c] = int(mode - histogram[c]) - 255;
        }
    }
    bool same(std::uint32_t a, std::uint32_t b, bool reverse = false) const {
        if (!((a ^ b) & 0xffffff))
            return true;
        for (int i = 0; i < 3; ++i) {
            const int v = (a >> (i * 8)) & 255, w = (b >> (i * 8)) & 255;
            if (std::clamp(v + (reverse ? -delta[i] : delta[i]), 0, 255) != w)
                return false;
        }
        return true;
    }
};
// A light or dark stroke is an extremum between two opposing neighbors. Compare
// the ordering separately in all three channels: even a one-level, isoluminant
// change in a printed number has to be confirmed. Uniform lighting shifts keep
// the ordering, with no global RGB error budget that a changed digit can hide in.
inline int inkEvidence(const Image& before, const Image& after, int x, int y, int sufficient,
                       bool checkStrength) {
    const auto* a = before.pixels + y * before.stride + x;
    const auto* b = after.pixels + y * after.stride + x;
    int strongest = 0;
    for (const Point p : {Point{1, 0}, Point{0, 1}, Point{2, 0}, Point{0, 2}, Point{2, 2}, Point{2, -2},
                          Point{4, 0}, Point{0, 4}}) {
        if (x - p.x < 0 || x + p.x >= before.rect.w || y - p.y < 0 || y - p.y >= before.rect.h || y + p.y < 0 ||
            y + p.y >= before.rect.h)
            continue;
        const int da = p.y * before.stride + p.x, db = p.y * after.stride + p.x;
        for (unsigned shift : {0u, 8u, 16u}) {
            const auto ridge = [shift](const std::uint32_t* mid, int stride) {
                const int m = (*mid >> shift) & 255, first = (mid[-stride] >> shift) & 255,
                          last = (mid[stride] >> shift) & 255;
                return m > std::max(first, last)   ? m - std::max(first, last)
                       : m < std::min(first, last) ? m - std::min(first, last)
                                                   : 0;
            };
            const int old = ridge(a, da), now = ridge(b, db);
            if ((old > 0) != (now > 0) || (old < 0) != (now < 0) ||
                (checkStrength &&
                 std::min(std::abs(old), std::abs(now)) * 2 < std::max(std::abs(old), std::abs(now)))) {
                strongest = std::max({strongest, std::abs(old), std::abs(now)});
                if (strongest >= sufficient)
                    return strongest;
            }
        }
    }
    return strongest;
}
inline bool inkChanged(Image a, Image b, int x, int y) { return inkEvidence(a, b, x, y, 1, false) != 0; }
inline int inkScale(Image image, Rect word) {
    int histogram[256]{}, count = 0;
    for (int y = std::max(1, word.y - image.rect.y);
         y < std::min(image.rect.h - 1, word.y - image.rect.y + word.h); ++y)
        for (int x = std::max(1, word.x - image.rect.x);
             x < std::min(image.rect.w - 1, word.x - image.rect.x + word.w); ++x) {
            const auto* p = image.pixels + y * image.stride + x;
            int contrast = 0;
            for (const auto delta : {1, image.stride})
                for (unsigned shift : {0u, 8u, 16u}) {
                    const int a = (p[0] >> shift) & 255, b = (p[delta] >> shift) & 255;
                    contrast = std::max(contrast, std::abs(a - b));
                }
            if (contrast) {
                ++histogram[contrast];
                ++count;
            }
        }
    int seen = 0;
    for (int i = 1; i < 256; ++i) {
        seen += histogram[i];
        if (seen * 10 >= count * 9)
            return std::clamp(i / 6, 1, 24);
    }
    return 1;
}
inline bool printedChanged(Image original, Image live, const std::vector<OcrLine>& lines) {
    for (const auto& line : lines) {
        const auto r = line.box;
        const int scale = inkScale(original, r);
        for (int y = std::max(0, r.y - original.rect.y - glyphPadding);
             y < std::min(original.rect.h, r.y - original.rect.y + r.h + glyphPadding); ++y)
            for (int x = std::max(0, r.x - original.rect.x - glyphPadding);
                 x < std::min(original.rect.w, r.x - original.rect.x + r.w + glyphPadding); ++x)
                if (((original.pixels[y * original.stride + x] ^ live.pixels[y * live.stride + x]) &
                     0xffffff) &&
                    inkEvidence(original, live, x, y, scale, true) >= scale)
                    return true;
    }
    return false;
}
// Text-free scenery can scroll under a panel. Explain those changes only when
// the actual RGB patch (including a collar) exists in both captures. A new line
// cannot borrow a patch from any previously recognized line.
class MovingBackground {
  public:
    MovingBackground(Image before, Image after, const std::vector<OcrLine>& lines)
        : before_(before), after_(after), lines_(lines), cols_((before.rect.w + tile - 1) / tile),
          light_(before, after) {}
    bool sameExposure(int x, int y) const {
        return light_.same(before_.pixels[y * before_.stride + x], after_.pixels[y * after_.stride + x]);
    }
    bool tracked(int x, int y) const { return !tiles_.empty() && tiles_[(y / tile) * cols_ + x / tile]; }
    bool explains(int x, int y) {
        const int column = x / tile, row = y / tile, index = row * cols_ + column;
        if (tiles_.empty())
            tiles_.resize(std::size_t(cols_) * ((before_.rect.h + tile - 1) / tile));
        if (tiles_[index])
            return true;
        Rect r{std::max(0, column * tile - 3), std::max(0, row * tile - 3), 0, 0};
        r.w = std::min((column + 1) * tile + 3, before_.rect.w) - r.x;
        r.h = std::min((row + 1) * tile + 3, before_.rect.h) - r.y;
        if (overlapsText(r) || !findPatch(before_, after_, r, forward_) ||
            !findPatch(after_, before_, r, backward_))
            return false;
        tiles_[index] = true;
        return true;
    }
    bool novel(int x, int y) {
        if (overlapsText({x, y, 1, 1}))
            return false;
        if (novelty_.empty())
            novelty_.resize(std::size_t(before_.rect.w) * before_.rect.h);
        auto& saved = novelty_[std::size_t(y) * before_.rect.w + x];
        if (!saved)
            saved = relitBorder(x, y) ||
                            (knownContour(before_, after_, x, y) && knownContour(after_, before_, x, y))
                        ? 1
                        : 2;
        return saved == 2;
    }

  private:
    static constexpr int tile = 12;
    Image before_, after_;
    const std::vector<OcrLine>& lines_;
    int cols_;
    Exposure light_;
    std::vector<bool> tiles_;
    std::vector<unsigned char> novelty_;
    bool relitBorder(int x, int y) const {
        // A weak moving highlight across the corner of a persistent button or
        // panel changes the rank of a few backdrop pixels. Verify the original
        // high-contrast boundary still exists in the same place and polarity.
        const int change = inkEvidence(before_, after_, x, y, 255, true);
        if (!change)
            return true;
        const auto a = before_.pixels[y * before_.stride + x], b = after_.pixels[y * after_.stride + x];
        for (const Point p : {Point{-4, 0}, Point{4, 0}, Point{0, -4}, Point{0, 4}, Point{-4, -4}, Point{4, -4},
                              Point{-4, 4}, Point{4, 4}}) {
            const int xx = x + p.x, yy = y + p.y;
            if (xx < 0 || yy < 0 || xx >= before_.rect.w || yy >= before_.rect.h)
                continue;
            const auto c = before_.pixels[yy * before_.stride + xx], d = after_.pixels[yy * after_.stride + xx];
            for (unsigned shift : {0u, 8u, 16u}) {
                const int ac = int((a >> shift) & 255) - int((c >> shift) & 255),
                          bd = int((b >> shift) & 255) - int((d >> shift) & 255);
                if ((ac > 0) == (bd > 0) && std::min(std::abs(ac), std::abs(bd)) >= change * 8)
                    return true;
            }
        }
        return false;
    }
    Point forward_{}, backward_{};
    bool overlapsText(Rect patch) const {
        patch.x += before_.rect.x;
        patch.y += before_.rect.y;
        return std::any_of(lines_.begin(), lines_.end(), [&](const OcrLine& line) {
            const auto& t = line.box;
            return patch.x < t.x + t.w + glyphPadding && patch.x + patch.w > t.x - glyphPadding &&
                   patch.y < t.y + t.h + glyphPadding && patch.y + patch.h > t.y - glyphPadding;
        });
    }
    struct Contour {
        std::uint32_t rgb[3]{};
        bool operator==(const Contour& b) const {
            return rgb[0] == b.rgb[0] && rgb[1] == b.rgb[1] && rgb[2] == b.rgb[2];
        }
    };
    static Contour contour(Image im, int x, int y) {
        Contour result;
        const auto pixel = im.pixels[y * im.stride + x];
        for (const Point p :
             {Point{-1, 0}, Point{1, 0}, Point{0, -1}, Point{0, 1}, Point{-1, -1}, Point{-1, 1}, Point{1, -1},
              Point{1, 1}, Point{-3, 0}, Point{3, 0}, Point{0, -3}, Point{0, 3}}) {
            const auto near = im.pixels[std::clamp(y + p.y, 0, im.rect.h - 1) * im.stride +
                                        std::clamp(x + p.x, 0, im.rect.w - 1)];
            for (int c = 0; c < 3; ++c) {
                const auto a = (pixel >> (8 * c)) & 255, b = (near >> (8 * c)) & 255;
                result.rgb[c] = (result.rgb[c] << 2) | (a < b ? 1u : a > b ? 2u : 0u);
            }
        }
        return result;
    }
    bool knownContour(Image image, Image other, int x, int y) const {
        const auto original = contour(image, x, y);
        const auto matches = [&](int xx, int yy) {
            return xx >= 0 && yy >= 0 && xx < other.rect.w && yy < other.rect.h &&
                   original == contour(other, xx, yy) && !overlapsText({xx, yy, 1, 1});
        };
        if (matches(x, y))
            return true;
        for (int d = 1; d <= 16; ++d) {
            for (int i = -d; i <= d; ++i)
                if (matches(x + i, y - d) || matches(x + i, y + d) || matches(x - d, y + i) ||
                    matches(x + d, y + i))
                    return true;
        }
        return false;
    }
    bool findPatch(Image source, Image other, Rect patch, Point& last) const {
        // Neighbor order is invariant to a relighting of the underlying image.
        // Require equal structure independently in R/G/B, including faint text.
        const auto contours = [](Image image, int x, int y) {
            const auto* c = image.pixels + y * image.stride + x;
            std::uint32_t packed = 0;
            const int offsets[]{x ? -1 : 0, x + 1 < image.rect.w ? 1 : 0, y ? -image.stride : 0,
                                y + 1 < image.rect.h ? image.stride : 0};
            for (const int step : offsets) {
                for (unsigned shift : {0u, 8u, 16u}) {
                    const auto center = (*c >> shift) & 255, side = (c[step] >> shift) & 255;
                    packed = (packed << 2) | (center < side ? 1u : center > side ? 2u : 0u);
                }
            }
            return packed;
        };
        auto matches = [&](int dx, int dy) {
            Rect candidate{patch.x + dx, patch.y + dy, patch.w, patch.h};
            if (candidate.x < 0 || candidate.y < 0 || candidate.x + patch.w > other.rect.w ||
                candidate.y + patch.h > other.rect.h)
                return false;
            auto same = [&](int x, int y) {
                const auto original = source.pixels[(patch.y + y) * source.stride + patch.x + x];
                const auto fixed = other.pixels[(patch.y + y) * other.stride + patch.x + x];
                const auto translated = other.pixels[(candidate.y + y) * other.stride + candidate.x + x];
                const bool reverse = source.pixels != before_.pixels;
                return light_.same(original, fixed, reverse) || light_.same(original, translated, reverse) ||
                       contours(source, patch.x + x, patch.y + y) ==
                           contours(other, candidate.x + x, candidate.y + y);
            };
            if (!same(patch.w / 2, patch.h / 2) || !same(0, 0) || !same(patch.w - 1, patch.h - 1) ||
                overlapsText(candidate))
                return false;
            for (int row = 0; row < patch.h; ++row)
                for (int col = 0; col < patch.w; ++col)
                    if (!same(col, row))
                        return false;
            return true;
        };
        if (matches(last.x, last.y))
            return true;
        // Try nearby translations first; adjacent tiles usually share a single
        // displacement. Restrict the search to local non-text background.
        for (int distance = 1; distance <= 32; ++distance) {
            for (int d = -distance; d <= distance; ++d) {
                for (const Point p :
                     {Point{d, -distance}, Point{d, distance}, Point{-distance, d}, Point{distance, d}}) {
                    if (matches(p.x, p.y)) {
                        last = p;
                        return true;
                    }
                }
            }
        }
        return false;
    }
};
inline Match compare(const Image& before, const Image& after, const std::vector<OcrLine>& lines,
                     bool checkPrinted = true) {
    if (!before || !after || before.rect.x != after.rect.x || before.rect.y != after.rect.y ||
        before.rect.w != after.rect.w || before.rect.h != after.rect.h)
        return Match::changedInk;
    if (checkPrinted && printedChanged(before, after, lines))
        return Match::changedInk;
    MovingBackground moving(before, after, lines);
    bool changed = false;
    auto pixelChanged = [&](int x, int y) {
        return ((before.pixels[y * before.stride + x] ^ after.pixels[y * after.stride + x]) & 0xffffff) != 0;
    };
    for (int y = 0; y < before.rect.h; ++y)
        for (int x = 0; x < before.rect.w; ++x) {
            if (!pixelChanged(x, y))
                continue;
            changed = true;
            if (moving.sameExposure(x, y))
                continue;
            if (moving.tracked(x, y))
                continue;
            if (!inkChanged(before, after, x, y))
                continue;
            const int ax = before.rect.x + x, ay = before.rect.y + y;
            bool printed = false;
            for (const auto& line : lines) {
                const auto& r = line.box;
                if (ax >= r.x - glyphPadding && ax < r.x + r.w + glyphPadding && ay >= r.y - glyphPadding &&
                    ay < r.y + r.h + glyphPadding) {
                    printed = true;
                    break;
                }
            }
            if (printed)
                continue;
            // Outside old text boxes, look for a new (or disappearing) connected
            // stroke, even in a previously empty OCR region. A lone background pixel
            // isn't a glyph. Check neighbors without grouping unrelated distant changes.
            bool connected = false;
            for (int j = std::max(0, y - 1); !connected && j <= std::min(y + 1, before.rect.h - 1); ++j)
                for (int i = std::max(0, x - 1); i <= std::min(x + 1, before.rect.w - 1); ++i) {
                    if ((i != x || j != y) && pixelChanged(i, j) && inkChanged(before, after, i, j)) {
                        connected = true;
                        break;
                    }
                }
            if (connected && !moving.explains(x, y) && moving.novel(x, y)) {
                // The text detector discards boxes with a short side at most
                // three pixels. Corners exposed while clipping a moving surface
                // can leave a few unmatched pixels but cannot form a new word.
                Point cluster[5]{{x, y}};
                int count = 1;
                for (int k = 0; k < count; ++k) {
                    const auto p = cluster[k];
                    for (int j = std::max(0, p.y - 1); j <= std::min(p.y + 1, before.rect.h - 1); ++j)
                        for (int i = std::max(0, p.x - 1); i <= std::min(p.x + 1, before.rect.w - 1); ++i) {
                            if (!pixelChanged(i, j) || !inkChanged(before, after, i, j) ||
                                std::any_of(cluster, cluster + count,
                                            [&](Point q) { return q.x == i && q.y == j; }) ||
                                !moving.novel(i, j))
                                continue;
                            cluster[count++] = {i, j};
                            if (count == 5)
                                return Match::changedInk;
                        }
                }
            }
        }
    return changed ? Match::sameInk : Match::identical;
}
} // namespace lite::collection::freshness
