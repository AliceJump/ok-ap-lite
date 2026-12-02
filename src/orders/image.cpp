#include "image.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace lite::orders {
namespace {
constexpr int width = 1920, height = 1080;
using image::roundPixel;

int channel(std::uint32_t pixel, int shift) { return int(pixel >> shift) & 255; }
int gray(std::uint32_t p) {
    return (4899 * channel(p, 16) + 9617 * channel(p, 8) + 1868 * channel(p, 0) + 8192) >> 14;
}
struct Hsv {
    int h, s, v;
};
Hsv hsv(std::uint32_t p) {
    const int r = channel(p, 16), g = channel(p, 8), b = channel(p, 0);
    const int v = std::max({r, g, b}), d = v - std::min({r, g, b});
    if (!d)
        return {0, 0, v};
    // OpenCV's 8-bit HSV converter uses fixed point division with 12 fractional bits.
    const int hdiv = roundPixel(double(180 << 12) / (6 * d)), sdiv = roundPixel(double(255 << 12) / v);
    const int raw = v == r ? g - b : v == g ? b - r + 2 * d : r - g + 4 * d;
    int h = (raw * hdiv + 2048) >> 12;
    return {h < 0 ? h + 180 : h, (d * sdiv + 2048) >> 12, v};
}
bool covers(const Image& im, Rect r) {
    return im && im.rect.x <= r.x && im.rect.y <= r.y && im.rect.x + im.rect.w >= r.x + r.w &&
           im.rect.y + im.rect.h >= r.y + r.h && r.w > 0 && r.h > 0;
}
template <class Match> double fraction(const Image& im, Rect r, Match match) {
    if (!covers(im, r))
        return 0;
    int n = 0;
    for (int y = r.y; y < r.y + r.h; ++y)
        for (int x = r.x; x < r.x + r.w; ++x)
            n += match(im.at(x, y));
    return double(n) / (r.w * r.h);
}
template <std::size_t N> double percentile(const std::array<int, N>& histogram, int count, double percent) {
    const double rank = (count - 1) * percent;
    const int first = int(rank), second = int(std::ceil(rank));
    int total = 0, low = -1;
    for (std::size_t i = 0; i < N; ++i) {
        total += histogram[i];
        if (low < 0 && total > first)
            low = int(i);
        if (total > second)
            return low + (int(i) - low) * (rank - first);
    }
    return std::numeric_limits<double>::quiet_NaN();
}
double colorPercentile(const Image& im, Rect r, double percent) {
    if (!covers(im, r))
        return std::numeric_limits<double>::quiet_NaN();
    std::array<int, 256> histogram{};
    for (int y = r.y; y < r.y + r.h; ++y)
        for (int x = r.x; x < r.x + r.w; ++x) {
            const auto p = im.at(x, y);
            ++histogram[channel(p, 0)];
            ++histogram[channel(p, 8)];
            ++histogram[channel(p, 16)];
        }
    return percentile(histogram, r.w * r.h * 3, percent);
}
double level(Reader& reader, double x, double y) {
    const auto r = image::region(x - .002, y - .002, x + .002, y + .002);
    return colorPercentile(reader.read(r), r, .5);
}
Signature resizedArea(const Image& image, Rect r, int w, int h) {
    if (!covers(image, r))
        return {};
    Signature result(std::size_t(w) * h * 3);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            // Integer overlap weights give the exact box integral for INTER_AREA
            // even when the source width is not a multiple of 180.
            const int x0 = x * r.w, x1 = (x + 1) * r.w, y0 = y * r.h, y1 = (y + 1) * r.h;
            std::array<int, 3> sum{};
            for (int sy = y0 / h; sy * h < y1; ++sy) {
                const int wy = std::min(y1, (sy + 1) * h) - std::max(y0, sy * h);
                for (int sx = x0 / w; sx * w < x1; ++sx) {
                    const int weight = wy * (std::min(x1, (sx + 1) * w) - std::max(x0, sx * w));
                    const auto p = image.at(r.x + sx, r.y + sy);
                    for (int c = 0; c < 3; ++c)
                        sum[c] += channel(p, 8 * c) * weight;
                }
            }
            for (int c = 0; c < 3; ++c)
                result[(std::size_t(y) * w + x) * 3 + c] = std::uint8_t(roundPixel(double(sum[c]) / (r.w * r.h)));
        }
    return result;
}
Signature resizedLinear(const Image& image, Rect r, int w, int h) {
    if (!covers(image, r))
        return {};
    Signature result(std::size_t(w) * h * 3);
    for (int y = 0; y < h; ++y) {
        const float sy = static_cast<float>((y + .5) * r.h / h - .5);
        const int y0 = int(sy), fy = roundPixel((sy - y0) * 2048);
        for (int x = 0; x < w; ++x) {
            const float sx = static_cast<float>((x + .5) * r.w / w - .5);
            const int x0 = int(sx), fx = roundPixel((sx - x0) * 2048);
            const auto a = image.at(r.x + x0, r.y + y0), b = image.at(r.x + x0 + 1, r.y + y0);
            const auto c = image.at(r.x + x0, r.y + y0 + 1), d = image.at(r.x + x0 + 1, r.y + y0 + 1);
            for (int k = 0; k < 3; ++k) {
                const int top = channel(a, 8 * k) * (2048 - fx) + channel(b, 8 * k) * fx;
                const int bottom = channel(c, 8 * k) * (2048 - fx) + channel(d, 8 * k) * fx;
                // Match the two intermediate truncations in OpenCV's 8-bit
                // INTER_LINEAR path. The source-list stop threshold is only 0.8.
                const int upper = ((2048 - fy) * (top >> 4)) >> 16;
                const int lower = (fy * (bottom >> 4)) >> 16;
                result[(std::size_t(y) * w + x) * 3 + k] = std::uint8_t((upper + lower + 2) >> 2);
            }
        }
    }
    return result;
}
} // namespace
namespace image {
int roundPixel(double value) {
    const int lower = static_cast<int>(std::floor(value));
    const double fraction = value - lower;
    return lower + (fraction > .5 || (fraction == .5 && lower % 2));
}
// Framework relative_box rounds the extent separately; pixel-analysis crops round both ends.
Rect ocrRegion(double x1, double y1, double x2, double y2) {
    return {roundPixel(x1 * width), roundPixel(y1 * height), roundPixel((x2 - x1) * width),
            roundPixel((y2 - y1) * height)};
}
Rect region(double x1, double y1, double x2, double y2) {
    const int x = roundPixel(x1 * width), y = roundPixel(y1 * height);
    return {x, y, roundPixel(x2 * width) - x, roundPixel(y2 * height) - y};
}
std::optional<Tier> badge(Reader& reader, double x, double y) {
    const auto r = region(x - .014, y - .009, x + .014, y + .009);
    const auto im = reader.read(r);
    if (!covers(im, r))
        return {};
    std::array<int, 3> hits{};
    for (int row = r.y; row < r.y + r.h; ++row)
        for (int col = r.x; col < r.x + r.w; ++col) {
            const auto pixel = hsv(im.at(col, row));
            if (pixel.v <= 110)
                continue;
            hits[0] += pixel.h >= 106 && pixel.h <= 116 && pixel.s >= 65;
            hits[1] += pixel.h >= 124 && pixel.h <= 134 && pixel.s >= 55;
            hits[2] += pixel.h >= 13 && pixel.h <= 22 && pixel.s >= 135;
        }
    constexpr Tier tiers[]{Tier::normal, Tier::intermediate, Tier::advanced};
    for (std::size_t i = 0; i < hits.size(); ++i)
        if (hits[i] > .31 * r.w * r.h)
            return tiers[i];
    return {};
}
bool goldButton(Reader& reader, double x, double y) {
    const auto r = region(x - .046, y - .009, x - .028, y + .009);
    return fraction(reader.read(r), r, [](auto p) {
               const auto c = hsv(p);
               return c.h > 12 && c.h < 37 && c.s > 82;
           }) > .55;
}
bool occupiedSocket(Reader& reader, double x, double y) {
    const auto icon = region(x - .010, y - .014, x + .010, y + .014);
    if (fraction(reader.read(icon), icon, [](auto p) { return gray(p) < 175; }) > .07)
        return true;
    const auto numbers = region(x - .022, y + .026, x + .022, y + .053);
    return fraction(reader.read(numbers), numbers, [](auto p) { return gray(p) < 170; }) > .028;
}
bool occupiedQueue(Reader& reader, double y) {
    const auto r = region(.156, y - .013, .197, y + .012);
    return fraction(reader.read(r), r, [](auto p) {
               const auto c = hsv(p);
               return c.h < 43 && c.s > 50 && c.v > 152;
           }) > .028;
}
std::optional<Rect> detailTitle(Reader& reader) {
    const auto r = region(.424, .327, .770, .377);
    const auto im = reader.read(r);
    if (!covers(im, r))
        return {};
    for (int x = r.x + r.w - 1; x >= r.x; --x)
        for (int y = r.y; y < r.y + r.h; ++y) {
            const auto p = im.at(x, y);
            if (channel(p, 0) < 95 && channel(p, 8) < 95 && channel(p, 16) < 95) {
                const auto end = std::min(.770, .424 + double(x - r.x + 1) / width + .003);
                return ocrRegion(.424, .327, end, .377);
            }
        }
    return {};
}
std::vector<std::pair<int, bool>> sourceRows(Reader& reader) {
    const auto left = region(.419, .382, .423, .649), inside = region(.586, .382, .714, .649);
    const auto all = region(.419, .37, .753, .661);
    const auto im = reader.read(all);
    if (!covers(im, all))
        return {};
    std::vector<std::pair<int, bool>> result;
    int start = -1;
    for (int y = inside.y; y <= inside.y + inside.h; ++y) {
        bool pill = false;
        if (y < inside.y + inside.h) {
            int margin = 0;
            auto rgbSum = [](auto p) { return channel(p, 0) + channel(p, 8) + channel(p, 16); };
            for (int x = left.x; x < left.x + left.w; ++x)
                margin += rgbSum(im.at(x, y));
            std::array<int, 766> histogram{};
            for (int x = inside.x; x < inside.x + inside.w; ++x)
                ++histogram[rgbSum(im.at(x, y))];
            const double diff = (double(margin) / left.w - percentile(histogram, inside.w, .5)) / 3;
            pill = diff > 7 && diff < 21;
        }
        if (pill && start < 0)
            start = y;
        if (!pill && start >= 0) {
            if (y - start >= .024 * height && y - start <= .046 * height) {
                const double center = double(start + y) / (2 * height);
                result.emplace_back(roundPixel(center * height),
                                    colorPercentile(im, region(.738, center - .012, .751, center + .012), .05) <
                                        125);
            }
            start = -1;
        }
    }
    return result;
}
std::optional<std::uint64_t> digest(const Image& im, Rect r) {
    if (!covers(im, r))
        return {};
    std::uint64_t hash = 0xcbf29ce484222325ull;
    for (int y = r.y; y < r.y + r.h; ++y)
        for (int x = r.x; x < r.x + r.w; ++x) {
            hash ^= im.at(x, y) & 0xffffff;
            hash *= 0x100000001b3ull;
        }
    return hash;
}
} // namespace image

bool Observation::detail() const {
    auto& reader = frame_.pixels();
    const auto bottom = level(reader, .500, .669);
    return bottom > 194 && bottom < 228 && level(reader, .300, .325) < 90 && level(reader, .720, .321) > 228;
}
bool Observation::workshop() const {
    auto& r = frame_.pixels();
    return level(r, .687, .840) < 105 && level(r, .827, .852) < 110 && level(r, .625, .165) > 170 &&
           level(r, .636, .736) > 155 && level(r, .720, .774) > 166;
}
std::optional<Point> Observation::choiceInfo() const {
    auto& reader = frame_.pixels();
    const auto grey = level(reader, .624, .680);
    if (!(grey > 194 && grey < 236 && level(reader, .198, .257) > 228 && level(reader, .797, .287) > 228 &&
          level(reader, .775, .691) < 95))
        return {};
    const auto r = image::region(.321, .469, .788, .520);
    const auto im = reader.read(r);
    if (!covers(im, r))
        return {};
    std::vector<std::uint8_t> dark(std::size_t(r.w) * r.h);
    for (int y = 0; y < r.h; ++y)
        for (int x = 0; x < r.w; ++x)
            dark[std::size_t(y) * r.w + x] = gray(im.at(r.x + x, r.y + y)) < 167;
    std::optional<Point> found;
    std::vector<int> component;
    for (int i = 0; i < r.w * r.h; ++i) {
        if (!dark[i])
            continue;
        component.assign(1, i);
        dark[i] = 0;
        int minX = i % r.w, maxX = minX, minY = i / r.w, maxY = minY;
        for (std::size_t j = 0; j < component.size(); ++j) {
            const int x = component[j] % r.w, y = component[j] / r.w;
            minX = std::min(minX, x);
            maxX = std::max(maxX, x);
            minY = std::min(minY, y);
            maxY = std::max(maxY, y);
            for (int yy = std::max(0, y - 1); yy <= std::min(r.h - 1, y + 1); ++yy)
                for (int xx = std::max(0, x - 1); xx <= std::min(r.w - 1, x + 1); ++xx) {
                    const int next = yy * r.w + xx;
                    if (dark[next]) {
                        dark[next] = 0;
                        component.push_back(next);
                    }
                }
        }
        const int w = maxX - minX + 1, h = maxY - minY + 1;
        const double aspect = double(w) / h, fill = double(component.size()) / (w * h);
        if (h <= .025 * height || h >= .036 * height || aspect <= .88 || aspect >= 1.12 || fill <= .58 ||
            fill >= .87)
            continue;
        if (found)
            return {};
        found = Point{roundPixel(.321 * width + minX + w / 2.), roundPixel(.469 * height + minY + h / 2.)};
    }
    return found;
}
bool Observation::sourceScroll() const {
    const auto r = image::region(.776, .389, .781, .638);
    const auto im = frame_.pixels().read(r);
    if (!covers(im, r))
        return false;
    for (int x = r.x; x < r.x + r.w; ++x) {
        int n = 0;
        for (int y = r.y; y < r.y + r.h; ++y) {
            const auto p = im.at(x, y);
            n += (channel(p, 0) + channel(p, 8) + channel(p, 16) < 540);
        }
        if (n > .25 * r.h)
            return true;
    }
    return false;
}
Signature Observation::signature(ScanArea which) const {
    auto& reader = frame_.pixels();
    if (which == ScanArea::board) {
        const auto r = image::region(.325, .15, .962, .853);
        return resizedArea(reader.read(r), r, 180, 80);
    }
    if (which == ScanArea::sources) {
        const auto r = image::region(.429, .388, .765, .644);
        return resizedLinear(reader.read(r), r, 145, 72);
    }
    const auto r = image::ocrRegion(.20, .316, .770, .378);
    const auto im = reader.read(r);
    if (!covers(im, r))
        return {};
    Signature pixels;
    pixels.reserve(std::size_t(r.w) * r.h * 3);
    for (int y = r.y; y < r.y + r.h; ++y)
        for (int x = r.x; x < r.x + r.w; ++x) {
            const auto p = im.at(x, y);
            for (int shift : {0, 8, 16})
                pixels.push_back(std::uint8_t(channel(p, shift)));
        }
    return pixels;
}
double difference(const Signature& a, const Signature& b) {
    if (a.empty() || a.size() != b.size())
        return std::numeric_limits<double>::infinity();
    std::uint64_t sum = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
        sum += std::abs(int(a[i]) - int(b[i]));
    return double(sum) / a.size();
}
} // namespace lite::orders
