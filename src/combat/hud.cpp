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

bool hasHealthGradient(const Image& strip, double threshold) {
    const int w = strip.rect.w, h = strip.rect.h;
    if (w <= 0 || h <= 0)
        return false;
    int firstLight = -1, lastDark = -1;
    std::vector<unsigned char> seenLight(w, 0), paired(w, 0);
    for (int y = 0; y < h; ++y) {
        int lightCount = 0, darkCount = 0;
        for (int x = 0; x < w; ++x) {
            const auto p = strip.pixels[y * strip.stride + x];
            const int R = r(p), G = g(p), B = b(p);
            const bool isRed = std::abs(G - B) < 25 && R - G > 65;
            const bool light = isRed && R > 214 && G >= 105;
            const bool dark = isRed && R > 182 && G < 105 && R - G > 116;
            lightCount += light;
            darkCount += dark;
            if (light)
                seenLight[x] = 1;
            if (seenLight[x] && dark)
                paired[x] = 1;
        }
        if (static_cast<double>(lightCount) > threshold * w && firstLight < 0)
            firstLight = y;
        if (static_cast<double>(darkCount) > threshold * w)
            lastDark = y;
    }
    if (firstLight >= 0 && lastDark >= 0 && firstLight < lastDark)
        return true;
    int pairedCols = 0;
    for (int x = 0; x < w; ++x)
        pairedCols += paired[x] != 0;
    return 100 * pairedCols > 90 * w;
}

bool hasEnemyElement(Reader& reader, int left, int top, int right) {
    // Single or dual element badges sit directly above the enemy HP bar's left end.
    const int searchLeft = std::max(0, left - 18);
    const int searchTop = std::max(0, top - 60);
    const int searchRight = std::min(1920, std::min(right + 8, left + 60));
    const int rw = searchRight - searchLeft, rh = top - searchTop;
    if (rw < 8 || rh < 8)
        return false;
    const auto tile = crop(reader, {searchLeft, searchTop, rw, rh});
    if (!tile)
        return false;
    std::vector<HSV> pixels(static_cast<std::size_t>(rw) * rh);
    for (int y = 0; y < rh; ++y)
        for (int x = 0; x < rw; ++x)
            pixels[static_cast<std::size_t>(y) * rw + x] = hsv(tile(x, y));

    struct Range {
        int low, high, minV;
    };
    static constexpr Range kElementColors[]{
        {0, 8, 145},     {8, 36, 145},    {38, 50, 145},   {63, 86, 145},  {82, 108, 145},
        {106, 142, 145}, {170, 179, 145}, {8, 36, 205},    {91, 106, 215},
    };
    std::vector<unsigned char> mask(static_cast<std::size_t>(rw) * rh);
    std::vector<unsigned char> dilated(static_cast<std::size_t>(rw) * rh);
    std::vector<unsigned char> closed(static_cast<std::size_t>(rw) * rh);
    std::vector<unsigned char> vis;
    std::vector<int> q;

    for (const auto& range : kElementColors) {
        for (std::size_t i = 0; i < pixels.size(); ++i) {
            const auto& c = pixels[i];
            mask[i] = (c.s >= 58 && c.v >= range.minV && c.h >= range.low && c.h <= range.high) ? 1 : 0;
        }
        // 3x3 ellipse (5-pixel cross) morphological close.
        for (int y = 0; y < rh; ++y) {
            for (int x = 0; x < rw; ++x) {
                unsigned char m = mask[static_cast<std::size_t>(y) * rw + x];
                if (!m && x > 0) m |= mask[static_cast<std::size_t>(y) * rw + (x - 1)];
                if (!m && x + 1 < rw) m |= mask[static_cast<std::size_t>(y) * rw + (x + 1)];
                if (!m && y > 0) m |= mask[static_cast<std::size_t>(y - 1) * rw + x];
                if (!m && y + 1 < rh) m |= mask[static_cast<std::size_t>(y + 1) * rw + x];
                dilated[static_cast<std::size_t>(y) * rw + x] = m;
            }
        }
        for (int y = 0; y < rh; ++y) {
            for (int x = 0; x < rw; ++x) {
                unsigned char m = dilated[static_cast<std::size_t>(y) * rw + x];
                if (m && x > 0) m &= dilated[static_cast<std::size_t>(y) * rw + (x - 1)];
                if (m && x + 1 < rw) m &= dilated[static_cast<std::size_t>(y) * rw + (x + 1)];
                if (m && y > 0) m &= dilated[static_cast<std::size_t>(y - 1) * rw + x];
                if (m && y + 1 < rh) m &= dilated[static_cast<std::size_t>(y + 1) * rw + x];
                closed[static_cast<std::size_t>(y) * rw + x] = m;
            }
        }
        bool found = false;
        components(
            rw, rh,
            [&](int x, int y) { return closed[static_cast<std::size_t>(y) * rw + x] != 0; },
            [&](const Component& c) {
                if (found)
                    return;
                const int w = c.width(), h = c.height();
                const int diameter = std::max(w, h);
                if (diameter < 8 || diameter > 46 || std::min(w, h) < 0.68 * diameter)
                    return;
                const int gap = rh - c.bottom;
                if (gap < 1 || gap > 1.15 * diameter)
                    return;
                // Compute exterior-filled area (matches RETR_EXTERNAL contour area with interior white glyph hole).
                const int bw = w + 2, bh = h + 2;
                vis.assign(static_cast<std::size_t>(bw) * bh, 0);
                q.clear();
                vis[0] = 1;
                q.push_back(0);
                int outside = 0;
                for (std::size_t qi = 0; qi < q.size(); ++qi) {
                    const int idx = q[qi];
                    const int bx = idx % bw, by = idx / bw;
                    if (bx >= 1 && bx <= w && by >= 1 && by <= h)
                        ++outside;
                    static constexpr int kDirs[4][2]{{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
                    for (const auto& d : kDirs) {
                        const int nx = bx + d[0], ny = by + d[1];
                        if (nx < 0 || nx >= bw || ny < 0 || ny >= bh)
                            continue;
                        const int nidx = ny * bw + nx;
                        if (vis[static_cast<std::size_t>(nidx)])
                            continue;
                        if (nx >= 1 && nx <= w && ny >= 1 && ny <= h &&
                            closed[static_cast<std::size_t>(c.top + ny - 1) * rw + (c.left + nx - 1)])
                            continue;
                        vis[static_cast<std::size_t>(nidx)] = 1;
                        q.push_back(nidx);
                    }
                }
                const double fillRatio = static_cast<double>(w * h - outside) / static_cast<double>(w * h);
                if (fillRatio < 0.49 || fillRatio > 0.91)
                    return;
                const int cx0 = c.left + w / 4, cx1 = c.left + w - w / 4;
                const int cy0 = c.top + h / 4, cy1 = c.top + h - h / 4;
                if (cx1 <= cx0 || cy1 <= cy0)
                    return;
                int glyph = 0, total = (cx1 - cx0) * (cy1 - cy0);
                for (int y = cy0; y < cy1; ++y)
                    for (int x = cx0; x < cx1; ++x) {
                        const auto& p = pixels[static_cast<std::size_t>(y) * rw + x];
                        glyph += (p.v >= 174 && p.s < 85);
                    }
                if (static_cast<double>(glyph) / static_cast<double>(total) >= 0.16)
                    found = true;
            });
        if (found)
            return true;
    }
    return false;
}

int enemyBarEnd(Reader& reader, int right, int top, int bottom) {
    // Low-HP short bars must connect smoothly into the empty bar track's bright-over-dark top edge.
    const int trackEnd = right + 52;
    if (trackEnd > 1680)
        return right;
    const int y0 = std::max(0, top - 2), y1 = std::min(850, bottom + 4);
    const int h = y1 - y0;
    if (h < 4)
        return right;
    const auto tile = crop(reader, {120 + right, 50 + y0, 52, h});
    if (!tile)
        return right;
    for (int y = 0; y + 3 < h; ++y) {
        bool seamOk = true;
        for (int x = 0; x < 4; ++x) {
            const auto pb = tile(x, y), pd = tile(x, y + 3);
            const int bright = std::min({r(pb), g(pb), b(pb)});
            const int dark = std::min({r(pd), g(pd), b(pd)});
            if (!(bright >= 112 && bright - dark >= 32)) {
                seamOk = false;
                break;
            }
        }
        if (!seamOk)
            continue;
        int match = 0;
        for (int x = 4; x < 52; ++x) {
            const auto pb = tile(x, y), pd = tile(x, y + 3);
            const int bright = std::min({r(pb), g(pb), b(pb)});
            const int dark = std::min({r(pd), g(pd), b(pd)});
            match += (bright >= 112 && bright - dark >= 32);
        }
        if (match * 100 >= 80 * 48)
            return trackEnd;
    }
    return right;
}

bool enemyBars(Reader& reader, double barThreshold, double redThreshold) {
    // The upstream detector averages 2x2 blocks and opens 3-pixel red runs,
    // verifying either the boss top bar tint or enemy bar gradient + nearby element badge.
    const double rgLimit = 98.0 * redThreshold;
    const double rbLimit = 95.0 * redThreshold;
    Components bars;
    int checkedBefore = 0;
    auto completeBar = [&](int boundary) {
        bool seen = false;
        bars.each([&](const Component& c) {
            if (seen || c.bottom < checkedBefore || c.bottom >= boundary)
                return;
            const bool shortBar = c.width() < std::max(24, 5 * c.height());
            if (shortBar && (c.width() < 4 || c.height() > 5 || c.width() < c.height()))
                return;
            const int left = 2 * c.left, top = 2 * c.top, right = 2 * c.right, bottom = 2 * c.bottom;
            if (!shortBar && 90 <= 50 + top && 50 + top <= 108 && 640 <= 120 + left && 120 + left <= 1265) {
                const auto box = crop(reader, {120 + left, 50 + top, right - left, bottom - top});
                if (box) {
                    std::vector<int> tint;
                    tint.reserve(static_cast<std::size_t>(c.width()) * c.height());
                    for (int y = 0; y < c.height(); ++y)
                        for (int x = 0; x < c.width(); ++x) {
                            const auto p = box(2 * x, 2 * y), q = box(2 * x + 1, 2 * y),
                                       t = box(2 * x, 2 * y + 1), u = box(2 * x + 1, 2 * y + 1);
                            const int G = (g(p) + g(q) + g(t) + g(u) + 2) / 4;
                            const int B = (b(p) + b(q) + b(t) + b(u) + 2) / 4;
                            tint.push_back(G - B);
                        }
                    if (!tint.empty()) {
                        const auto n = tint.size();
                        const auto mid = tint.begin() + n / 2;
                        std::nth_element(tint.begin(), mid, tint.end());
                        const double median =
                            (n % 2) ? double(*mid)
                                    : 0.5 * (double(*std::max_element(tint.begin(), mid)) + double(*mid));
                        if (median > 10.0) {
                            seen = true;
                            return;
                        }
                    }
                }
            }
            const int stripTop = std::max(0, top - 2), stripBottom = std::min(850, bottom + 2);
            const auto strip = crop(reader, {120 + left, 50 + stripTop, right - left, stripBottom - stripTop});
            if (!strip || !hasHealthGradient(strip.src, barThreshold))
                return;
            const int badgeRight = shortBar ? enemyBarEnd(reader, right, top, bottom) : right;
            if (shortBar && badgeRight == right)
                return;
            const int badgeBottom = (bottom - top >= 10) ? std::min(1080, 50 + top + 2) : (50 + top);
            if (hasEnemyElement(reader, 120 + left, badgeBottom, 120 + badgeRight))
                seen = true;
        });
        checkedBefore = boundary;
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
                    red = R > 177 && static_cast<double>(R - G) > rgLimit &&
                          static_cast<double>(R - B) > rbLimit && std::abs(G - B) < 34;
                }
                if (red) {
                    if (begin < 0)
                        begin = x;
                } else if (begin >= 0) {
                    if (x - begin >= 3)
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
double barEdgeCoverage(const Tile& bar, int rimTop, int rimRows, int insideTop, int insideRows, int contrast) {
    auto pickRow = [&](int top, int rows, bool pickMax) {
        int bestRow = top;
        long long bestSum = pickMax ? -1 : 1LL << 60;
        for (int y = top; y < top + rows; ++y) {
            long long sum = 0;
            for (int x = 0; x < 610; ++x)
                sum += gray(bar(x, y));
            if (pickMax ? (sum > bestSum) : (sum < bestSum)) {
                bestSum = sum;
                bestRow = y;
            }
        }
        return bestRow;
    };
    const int bestRim = pickRow(rimTop, rimRows, true);
    const int bestInside = pickRow(insideTop, insideRows, false);
    int hits = 0;
    for (int x = 0; x < 610; ++x)
        hits += gray(bar(x, bestRim)) - gray(bar(x, bestInside)) > contrast;
    return static_cast<double>(hits) / 610.0;
}

Tile bossBar(Reader& reader) {
    const auto bar = crop(reader, {655, 75, 610, 75});
    if (!bar)
        return {};
    if (barEdgeCoverage(bar, 13, 3, 16, 2, 10) < .42)
        return {};
    int red = 0;
    for (int x = 0; x < 60; ++x) {
        const auto p = bar(x, 22);
        red += r(p) > 180 && r(p) - g(p) > 80 && r(p) - b(p) > 90;
    }
    const bool redFill = 100 * red > 70 * 60;
    if (!redFill && barEdgeCoverage(bar, 31, 3, 28, 3, 12) < .64)
        return {};
    return bar;
}
} // namespace

bool battleVisible(Reader& reader, BattleEvidenceOptions options) {
    const double barThreshold = std::clamp(options.barThreshold, 0.0, 1.0);
    const double redThreshold = std::max(0.1, options.redThreshold);
    return static_cast<bool>(bossBar(reader)) || (options.detectTimer && timer(reader)) ||
           enemyBars(reader, barThreshold, redThreshold);
}

bool onFootAttackVisible(Reader& reader) {
    const auto icon = crop(reader, {1444, 1035, 14, 15});
    if (!icon)
        return false;
    int leftWhite = 0, bottomWhite = 0;
    for (int y = 3; y < 10; ++y)
        for (int x = 2; x < 5; ++x)
            leftWhite += dark(icon(x, y));
    for (int y = 10; y < 13; ++y)
        for (int x = 3; x < 11; ++x)
            bottomWhite += dark(icon(x, y));
    int sumB = 0, sumG = 0, sumR = 0;
    for (int y = 2; y < 7; ++y)
        for (int x = 8; x < 12; ++x) {
            const auto p = icon(x, y);
            sumB += b(p);
            sumG += g(p);
            sumR += r(p);
        }
    const double leftMean = static_cast<double>(leftWhite) / (7 * 3);
    const double bottomMean = static_cast<double>(bottomWhite) / (3 * 8);
    const double meanB = static_cast<double>(sumB) / (5 * 4);
    const double meanG = static_cast<double>(sumG) / (5 * 4);
    const double meanR = static_cast<double>(sumR) / (5 * 4);
    return leftMean > 185.0 && bottomMean > 185.0 && meanB > 175.0 && (meanB - meanR) > 45.0 &&
           meanG > (meanR + 20.0);
}

std::optional<int> bossHealthWidth(Reader& reader) {
    const auto bar = bossBar(reader);
    if (!bar)
        return std::nullopt;
    int width = 0;
    for (int x = 0; x < kBossBarWidth; ++x) {
        int redRows = 0;
        for (int y = 20; y < 26; ++y) {
            const auto p = bar(x, y);
            redRows += r(p) > 180 && (r(p) - g(p)) > 80 && (r(p) - b(p)) > 90;
        }
        width += redRows >= 4; // > 0.5 of 6 rows
    }
    return width > 0 ? std::optional<int>{width} : std::nullopt;
}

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
    const auto bar = bossBar(reader);
    if (!bar)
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
    state.present = true;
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
