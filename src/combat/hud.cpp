#include "hud.h"
#include "image_util.h"
#include <utility>

namespace lite::combat {
namespace {
using namespace image;

bool timer(Reader& reader) {
    const auto frame = crop(reader, {835, 146, 250, 51});
    if (!frame)
        return false;
    std::vector<std::pair<int, int>> digits;
    components(
        250, 51,
        [&](int x, int y) {
            const auto c = hsv(frame(x, y));
            return c.s <= 62 && c.v >= 177;
        },
        [&](const Component& c) {
            if (c.top >= 14 && c.top <= 21 && c.width() >= 3 && c.width() <= 14 && c.height() >= 13 &&
                c.height() <= 20 && c.area >= 16)
                digits.emplace_back(c.left, c.right);
        });
    std::sort(digits.begin(), digits.end());
    for (size_t i = 3; i < digits.size(); ++i) {
        const int a = digits[i - 2].first - digits[i - 3].second, b = digits[i - 1].first - digits[i - 2].second;
        const int c = digits[i].first - digits[i - 1].second;
        if (a >= 1 && a <= 8 && b >= 7 && b <= 17 && c >= 1 && c <= 8)
            return true;
    }
    return false;
}

bool enemyBars(Reader& reader) {
    // The upstream detector averages 2x2 blocks and opens 22-pixel red
    // runs. Keep the connected components across strips while reusing GDI's DIB.
    Components bars;
    auto completeBar = [&](int boundary) {
        bool seen = false;
        bars.each([&](const Component& c) {
            if (c.bottom < boundary && c.height() <= 8 && c.width() >= std::max(24, 10 * c.height()) &&
                100 * c.area >= 68 * c.width() * c.height())
                seen = true;
        });
        return seen;
    };
    for (int top = 0; top < 425; top += 32) {
        const int rows = std::min(32, 425 - top);
        const auto frame = crop(reader, {120, 50 + 2 * top, 1680, 2 * rows});
        if (!frame)
            return false;
        for (int y = 0; y < rows; ++y) {
            int begin = -1;
            for (int x = 0; x <= 840; ++x) {
                bool red = false;
                if (x < 840) {
                    const auto p = frame(2 * x, 2 * y), q = frame(2 * x + 1, 2 * y), t = frame(2 * x, 2 * y + 1),
                               u = frame(2 * x + 1, 2 * y + 1);
                    const int R = (r(p) + r(q) + r(t) + r(u) + 2) / 4, G = (g(p) + g(q) + g(t) + g(u) + 2) / 4,
                              B = (b(p) + b(q) + b(t) + b(u) + 2) / 4;
                    red = R > 177 && R - G > 98 && R - B > 95 && std::abs(G - B) < 34;
                }
                if (red) {
                    if (begin < 0)
                        begin = x;
                } else if (begin >= 0) {
                    if (x - begin >= 22)
                        bars.run(top + y, begin, x);
                    begin = -1;
                }
            }
            bars.nextRow();
        }
        // Once a component ends above this boundary, remaining strips cannot
        // extend or merge it. Boss bars normally finish in the first strip.
        if (completeBar(top + rows + (top + rows == 425 ? 1 : 0)))
            return true;
    }
    return false;
}

bool shield(Reader& reader) {
    const auto icon = crop(reader, {1033, 420, 60, 60});
    if (!icon)
        return false;
    int white = 0, gold = 0;
    for (int y = 0; y < 60; ++y)
        for (int x = 0; x < 60; ++x) {
            const auto p = icon(x, y);
            const auto c = hsv(p);
            white += dark(p) > 194;
            gold += c.h >= 2 && c.h <= 34 && c.s >= 65 && c.v >= 83;
        }
    if (white < 720 || gold < 828)
        return false;
    const auto key = crop(reader, {1052, 500, 24, 19});
    if (!key)
        return false;
    auto mean = [&](int x, int y, int w, int h) {
        int n = 0;
        for (int j = y; j < y + h; ++j)
            for (int i = x; i < x + w; ++i)
                n += dark(key(i, j));
        return double(n) / (w * h);
    };
    double upper = 0, middle = 0;
    for (int y = 0; y < 4; ++y) {
        upper = std::max(upper, mean(10, 3 + y, 5, 1));
        middle = std::max(middle, mean(10, 8 + y, 4, 1));
    }
    const double strokes = std::min({upper, middle, mean(8, 6, 2, 10)});
    const double backdrop = (mean(11, 7, 4, 2) + mean(11, 12, 4, 4)) / 2;
    return strokes > 177 && strokes - backdrop > 14;
}
} // namespace

bool battleVisible(Reader& reader) { return timer(reader) || enemyBars(reader); }

std::array<double, 3> badgeContrasts(Reader& reader) {
    using namespace image;
    const auto tiles = crop(reader, {1842, 216, 35, 205});
    if (!tiles)
        return {};
    std::array<double, 3> contrasts{};
    for (int slot = 0; slot < 3; ++slot) {
        int rim = 0, inside = 0, nr = 0, ni = 0, nd = 0;
        std::array<int, 109> digit{};
        for (int y = -17; y <= 17; ++y)
            for (int x = -17; x <= 17; ++x) {
                const int d = x * x + y * y, v = gray(tiles(x + 17, y + 17 + 85 * slot));
                if (d >= 100 && d <= 144) {
                    rim += v;
                    ++nr;
                }
                if (d >= 36 && d <= 81) {
                    inside += v;
                    ++ni;
                }
                if (d < 36)
                    digit[nd++] = v;
            }
        const double background = double(inside) / ni;
        if (double(rim) / nr - background <= 20)
            continue;
        std::sort(digit.begin(), digit.begin() + nd);
        const double idx = .95 * (nd - 1);
        const int lo = static_cast<int>(idx);
        const double contrast = digit[lo] + (idx - lo) * (digit[lo + 1] - digit[lo]) - background;
        if (contrast > 25)
            contrasts[slot] = contrast;
    }
    return contrasts;
}

TeamHud readTeam(Reader& reader) {
    const auto contrasts = badgeContrasts(reader);
    int count = 0;
    while (count < 3 && contrasts[count] > 0)
        ++count;
    if (!count || std::any_of(contrasts.begin() + count, contrasts.end(), [](double v) { return v != 0; }))
        return {};
    return {static_cast<int>(std::min_element(contrasts.begin(), contrasts.begin() + count) - contrasts.begin()),
            count};
}

BossHud readBoss(Reader& reader) {
    using namespace image;
    const auto bar = crop(reader, {655, 75, 610, 75});
    if (!bar)
        return {};
    int top = 0, bottom = 0, red = 0;
    for (int x = 0; x < 610; ++x) {
        top += std::max({gray(bar(x, 13)), gray(bar(x, 14)), gray(bar(x, 15))}) -
                   std::min(gray(bar(x, 16)), gray(bar(x, 17))) >
               10;
        bottom += std::max({gray(bar(x, 31)), gray(bar(x, 32)), gray(bar(x, 33))}) -
                      std::min({gray(bar(x, 28)), gray(bar(x, 29)), gray(bar(x, 30))}) >
                  12;
        if (x < 60) {
            const auto p = bar(x, 22);
            red += r(p) > 180 && r(p) - g(p) > 80 && r(p) - b(p) > 90;
        }
    }
    if (100 * top < 42 * 610 || (100 * bottom < 64 * 610 && red <= 42))
        return {};
    auto orange = [&](int left, int top, int w, int h) {
        int count = 0;
        for (int y = top; y < top + h; ++y)
            for (int x = left; x < left + w; ++x) {
                const auto c = hsv(bar(x, y));
                count += c.h <= 32 && c.s >= 94 && c.v >= 151;
            }
        return double(count) / (w * h);
    };
    BossHud state{};
    state.fury = orange(280, 55, 15, 17) > .18 && orange(295, 55, 14, 17) > .18 && orange(309, 55, 14, 17) > .18 &&
                 orange(323, 55, 14, 17) > .18 && orange(0, 0, 155, 15) > .13 && orange(455, 0, 155, 15) > .13;
    int left = 71, right = 0, letters = 0;
    components(
        71, 11,
        [&](int x, int y) {
            const auto c = hsv(bar(x + 270, y + 38));
            return c.h >= 2 && c.h <= 32 && c.s >= 95 && c.v >= 162;
        },
        [&](const Component& c) {
            if (c.top <= 2 && c.width() >= 4 && c.width() <= 20 && c.height() >= 7 && c.area >= 16 &&
                c.area <= 145) {
                left = std::min(left, c.left);
                right = std::max(right, c.right);
                ++letters;
            }
        });
    state.broken = letters >= 3 && right - left >= 34;
    state.breakPrompt = !state.broken && shield(reader);
    return state;
}

bool skillReady(Reader& reader, Skill skill, bool smallClient) {
    using namespace image;
    if (skill != Skill::e) {
        const auto frame = crop(reader, {(skill == Skill::r ? 1840 : 1644) - 40, 946, 81, 81});
        if (!frame)
            return false;
        int lit = 0;
        for (int i = 0; i < 32; ++i) {
            const double a = 2 * pi * i / 32;
            lit += dark(frame(nearest(40 + 36.5 * std::cos(a)), nearest(40 + 36.5 * std::sin(a)))) > 166;
        }
        return lit >= 23;
    }
    const auto frame = crop(reader, {1719, 968, 47, 37});
    if (!frame)
        return false;
    // White top hat = original - dilation(erosion). OpenCV's 7x7 ellipse
    // has row half-widths 0,2,3,3,3,2,0 and neutral morphology borders.
    constexpr int sizes[]{0, 2, 3, 3, 3, 2, 0};
    std::array<unsigned char, 47 * 37> eroded{}, src{}, mask{};
    for (int y = 0; y < 37; ++y)
        for (int x = 0; x < 47; ++x)
            src[y * 47 + x] = static_cast<unsigned char>(dark(frame(x, y)));
    auto visit = [&](int x, int y, auto sample) {
        for (int dy = -3; dy <= 3; ++dy)
            if (y + dy >= 0 && y + dy < 37) {
                const int half = sizes[dy + 3];
                for (int xx = std::max(0, x - half); xx <= std::min(46, x + half); ++xx)
                    sample((y + dy) * 47 + xx);
            }
    };
    for (int y = 0; y < 37; ++y)
        for (int x = 0; x < 47; ++x) {
            int value = 255;
            visit(x, y, [&](int i) { value = std::min<int>(value, src[i]); });
            eroded[y * 47 + x] = static_cast<unsigned char>(value);
        }
    for (int y = 0; y < 37; ++y)
        for (int x = 0; x < 47; ++x) {
            int value = 0;
            visit(x, y, [&](int i) { value = std::max<int>(value, eroded[i]); });
            const int p = src[y * 47 + x];
            mask[y * 47 + x] = p - value > (smallClient ? 40 : 60) && p > (smallClient ? 175 : 155);
        }
    bool cooldown = false;
    components(
        47, 37, [&](int x, int y) { return mask[y * 47 + x] != 0; },
        [&](const Component& c) {
            cooldown |= c.left >= 9 && c.left <= 25 && c.top >= 9 && c.top <= 14 && c.width() >= 3 &&
                        c.width() <= 14 && c.height() >= 13 && c.height() <= 19;
        });
    return !cooldown;
}
} // namespace lite::combat
