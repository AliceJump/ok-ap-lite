#include "hud.h"
#include "image_util.h"

namespace lite::combat {
namespace {
using namespace image;
template <class T> double median(T* a, int n) {
    const int m = n / 2;
    std::nth_element(a, a + m, a + n);
    if (n % 2)
        return a[m];
    return .5 * (a[m] + *std::max_element(a, a + m));
}
int orbColor(Tile frame, int x, int y, int radius) {
    std::array<HSV, 289> pixels;
    std::array<int, 289> sats, hues;
    std::array<double, 289> deviations;
    int n = 0;
    for (int j = -radius; j <= radius; ++j)
        for (int i = -radius; i <= radius; ++i)
            if (i * i + j * j <= radius * radius) {
                const auto c = hsv(frame(x + i, y + j));
                if (c.v >= 125) {
                    pixels[n] = c;
                    sats[n] = c.s;
                    ++n;
                }
            }
    if (n < radius * radius)
        return -1;
    const double threshold = std::max(53., median(sats.data(), n));
    int m = 0;
    for (int i = 0; i < n; ++i)
        if (pixels[i].s >= threshold)
            hues[m++] = (pixels[i].h + 20) % 180 - 20;
    if (m < radius * radius / 2)
        return -1;
    const double hue = median(hues.data(), m);
    for (int j = 0; j < m; ++j)
        deviations[j] = std::abs(hues[j] - hue);
    if (hue < -10 || hue > 150 || median(deviations.data(), m) > 5)
        return -1;
    constexpr int limits[]{7, 12, 19, 36, 73, 90, 108, 124};
    constexpr Element mapping[]{Element::fire, Element::earth, Element::wind,      Element::light, Element::wood,
                                Element::ice,  Element::water, Element::lightning, Element::dark};
    return static_cast<int>(mapping[std::upper_bound(std::begin(limits), std::end(limits), hue) - limits]);
}

bool brightDisc(Tile frame, int x, int y, int radius, bool large) {
    int light = 0, edge = 0, n = 0;
    for (int i = large ? 4 : 0; i < 16; ++i) {
        const auto a = i * pi / 8;
        auto p = [&](int rad) { return frame(x + nearest(rad * std::cos(a)), y + nearest(rad * std::sin(a))); };
        const auto in = p(radius), out = p(radius + 5);
        light += bright(in);
        edge += std::max({std::abs(r(in) - r(out)), std::abs(g(in) - g(out)), std::abs(b(in) - b(out))}) > 22;
        ++n;
    }
    return light > 178 * n && edge * 2 > n;
}
bool five(Tile frame, int x) {
    int hits = 0;
    for (int i = 0; i < 15; ++i) {
        const int y = 27 + i, col = x + nearest(10.0 + i * 5. / 14);
        const int stroke = std::max(dark(frame(col, y)), dark(frame(col + 1, y)));
        const int border = std::min(dark(frame(col - 3, y)), dark(frame(col + 4, y)));
        hits += stroke > 169 && stroke - border > 52;
    }
    if (hits < 12)
        return false;
    hits = 0;
    for (int i = 0; i < 10; ++i) {
        const int y = 26 + i, col = x + nearest(22 - i / 3.);
        const int stroke = std::max({dark(frame(col - 1, y)), dark(frame(col, y)), dark(frame(col + 1, y))});
        const int bg = std::max(std::min(dark(frame(col - 2, y)), dark(frame(col - 3, y))),
                                std::min(dark(frame(col + 2, y)), dark(frame(col + 3, y))));
        hits += stroke - bg > 38;
    }
    return hits >= 6 && brightDisc(frame, x, 23, 13, true);
}
} // namespace
Marks readMarks(Reader& reader) {
    const auto frame = image::crop(reader, {470, 943, 1036, 48});
    if (!frame)
        return {};
    struct Orb {
        int color = -1, count = 0;
    };
    std::array<Orb, 73> orbs{};
    std::array<double, 75> chroma{};
    std::array<int, 73> cx{};
    using namespace image;
    for (int i = 0; i < 73; ++i) {
        const int x = cx[i] = nearest(518 + (i - 36) * 13.5);
        int sum = 0;
        for (int y = 25; y <= 29; ++y)
            for (int dx = -2; dx <= 2; ++dx) {
                const auto p = frame(x + dx, y);
                sum += bright(p) - dark(p);
            }
        chroma[i + 1] = sum / 25.;
    }
    for (int i = 0; i < 73; ++i) {
        const int x = cx[i];
        const bool big = five(frame, x);
        if (!big) {
            if (chroma[i + 1] + 18 < std::min(chroma[i], chroma[i + 2]))
                continue;
            int sum = 0, glint = 255;
            for (int y = 25; y <= 29; ++y)
                sum += hsv(frame(x, y)).s;
            for (int y = 21; y <= 24; ++y)
                glint = std::min(glint, hsv(frame(x - 5, y)).s);
            for (int y = 29; y <= 33; ++y)
                glint = std::min(glint, hsv(frame(x + 5, y)).s);
            if (sum / 5. - glint <= 24 || !brightDisc(frame, x, 27, 8, false))
                continue;
        }
        const int color = orbColor(frame, x, big ? 23 : 27, big ? 8 : 6);
        if (color >= 0)
            orbs[i] = {color, big ? 5 : 1};
    }
    Marks result{};
    std::pair<int, int> best{0, 0};
    for (int left = -38; left <= 0; ++left) {
        const auto present = [&](int x) { return x >= -36 && x <= 36 && orbs[x + 36].count; };
        if (!present(left) && !present(left + 2))
            continue;
        int i = left, gaps = 0, count = 0;
        Marks line{};
        while (i <= -left && gaps <= 1) {
            if (present(i)) {
                const auto& orb = orbs[i + 36];
                line[orb.color] += orb.count;
                ++count;
                i += orb.count == 5 ? 4 : 2;
            } else {
                ++gaps;
                i += 2;
            }
        }
        const std::pair<int, int> score{count - gaps, -gaps};
        if (i == 2 - left && gaps <= 1 && score > best) {
            best = score;
            result = line;
        }
    }
    return result;
}
} // namespace lite::combat
