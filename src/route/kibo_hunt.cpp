#include "kibo_hunt.h"
#include "../vision_color.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <emmintrin.h>
#include <fstream>
#include <numeric>
#include <vector>

namespace lite::route {
namespace {
using color::b;
using color::g;
using color::HSV;
using color::hsv;
using color::nearest;
using color::pi;
using color::r;

struct ComponentStats {
    int left{}, top{}, width{}, height{}, area{};
    double cx{}, cy{};
};

template <class Pred> std::vector<ComponentStats> connectedComponents(int w, int h, Pred pred) {
    struct Node {
        int parent{};
        int left{}, top{}, right{}, bottom{}, area{};
        long long sumX{}, sumY{};
    };
    if (w <= 0 || h <= 0)
        return {};
    std::vector<int> labels(static_cast<std::size_t>(w) * h, -1);
    std::vector<Node> nodes;
    auto findRoot = [&](int x) {
        while (nodes[x].parent != x) {
            nodes[x].parent = nodes[nodes[x].parent].parent;
            x = nodes[x].parent;
        }
        return x;
    };
    auto unite = [&](int a, int bIdx) {
        a = findRoot(a);
        bIdx = findRoot(bIdx);
        if (a == bIdx)
            return a;
        if (nodes[a].area < nodes[bIdx].area)
            std::swap(a, bIdx);
        nodes[bIdx].parent = a;
        nodes[a].left = std::min(nodes[a].left, nodes[bIdx].left);
        nodes[a].top = std::min(nodes[a].top, nodes[bIdx].top);
        nodes[a].right = std::max(nodes[a].right, nodes[bIdx].right);
        nodes[a].bottom = std::max(nodes[a].bottom, nodes[bIdx].bottom);
        nodes[a].area += nodes[bIdx].area;
        nodes[a].sumX += nodes[bIdx].sumX;
        nodes[a].sumY += nodes[bIdx].sumY;
        return a;
    };

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (!pred(x, y))
                continue;
            int id = -1;
            const auto attach = [&](int nx, int ny) {
                if (nx < 0 || ny < 0 || nx >= w || ny >= h)
                    return;
                const int other = labels[static_cast<std::size_t>(ny) * w + nx];
                if (other >= 0)
                    id = id < 0 ? findRoot(other) : unite(id, other);
            };
            attach(x - 1, y - 1);
            attach(x, y - 1);
            attach(x + 1, y - 1);
            attach(x - 1, y);
            if (id < 0) {
                id = static_cast<int>(nodes.size());
                nodes.push_back({id, x, y, x, y, 0, 0, 0});
            }
            auto& n = nodes[id];
            n.left = std::min(n.left, x);
            n.top = std::min(n.top, y);
            n.right = std::max(n.right, x);
            n.bottom = std::max(n.bottom, y);
            ++n.area;
            n.sumX += x;
            n.sumY += y;
            labels[static_cast<std::size_t>(y) * w + x] = id;
        }
    }

    std::vector<ComponentStats> out;
    for (int i = 0; i < static_cast<int>(nodes.size()); ++i) {
        if (nodes[i].parent != i)
            continue;
        const auto& n = nodes[i];
        out.push_back({n.left, n.top, n.right - n.left + 1, n.bottom - n.top + 1, n.area,
                       static_cast<double>(n.sumX) / n.area, static_cast<double>(n.sumY) / n.area});
    }
    return out;
}

double medianValue(std::vector<int>& v) {
    const auto n = v.size();
    const auto mid = v.begin() + n / 2;
    std::nth_element(v.begin(), mid, v.end());
    if (n % 2 != 0)
        return static_cast<double>(*mid);
    const auto prev = std::max_element(v.begin(), mid);
    return 0.5 * (static_cast<double>(*prev) + static_cast<double>(*mid));
}

bool hasStarRays(const std::array<int, 23 * 23>& green) {
    int rays = 0;
    auto rotAt = [&](int turns, int r, int c) -> double {
        int sr = r, sc = c;
        if (turns == 1) {
            sr = c;
            sc = 22 - r;
        } else if (turns == 2) {
            sr = 22 - r;
            sc = 22 - c;
        } else if (turns == 3) {
            sr = 22 - c;
            sc = r;
        }
        return static_cast<double>(green[sr * 23 + sc]);
    };
    for (int turns = 0; turns < 4; ++turns) {
        double diffSum = 0.0;
        for (int row = 6; row <= 8; ++row) {
            const double center =
                std::max({rotAt(turns, row, 10), rotAt(turns, row, 11), rotAt(turns, row, 12)});
            const double leftMean = 0.5 * (rotAt(turns, row, 8) + rotAt(turns, row, 9));
            const double rightMean = 0.5 * (rotAt(turns, row, 13) + rotAt(turns, row, 14));
            diffSum += center - std::max(leftMean, rightMean);
        }
        if (diffSum / 3.0 > 20.0)
            ++rays;
    }
    return rays >= 3;
}

bool compactBadgeBody(const std::vector<HSV>& hsvBuf, int x, int y, double scale) {
    const int cx = x - static_cast<int>(std::llround(4.0 * scale));
    const int cy = y + static_cast<int>(std::llround(2.0 * scale));
    const int rad = std::max(1, static_cast<int>(std::llround(3.0 * scale)));
    const int cLeft = std::max(0, cx - rad);
    const int cTop = std::max(0, cy - rad);
    const int cRight = std::min(HuntView::kWidth, cx + rad + 1);
    const int cBottom = std::min(HuntView::kHeight, cy + rad + 1);
    if (cRight <= cLeft || cBottom <= cTop)
        return false;

    int violetCount = 0;
    const int centreArea = (cRight - cLeft) * (cBottom - cTop);
    for (int py = cTop; py < cBottom; ++py) {
        for (int px = cLeft; px < cRight; ++px) {
            const auto& c = hsvBuf[static_cast<std::size_t>(py) * HuntView::kWidth + px];
            violetCount += (c.h >= 110 && c.h <= 155 && c.s >= 16 && c.v >= 145);
        }
    }
    if (violetCount < 0.60 * centreArea)
        return false;

    const int radius = static_cast<int>(std::llround(22.0 * scale));
    const int left = std::max(0, x - radius);
    const int top = std::max(0, y - radius);
    const int right = std::min(HuntView::kWidth, x + radius + 1);
    const int bottom = std::min(HuntView::kHeight, y + radius + 1);
    const int cw = right - left, ch = bottom - top;
    const auto comps = connectedComponents(cw, ch, [&](int lx, int ly) {
        const auto& c = hsvBuf[static_cast<std::size_t>(top + ly) * HuntView::kWidth + (left + lx)];
        return c.h >= 94 && c.h <= 169 && c.s >= 16 && c.v >= 145;
    });
    for (const auto& c : comps) {
        const double dx = static_cast<double>(c.left + left - x);
        const double dy = static_cast<double>(c.top + top - y);
        if (-18.0 * scale <= dx && dx <= -5.0 * scale && -12.0 * scale <= dy && dy <= -scale &&
            -scale <= dx + c.width && dx + c.width <= 9.0 * scale && 5.0 * scale <= dy + c.height &&
            dy + c.height <= 17.0 * scale && c.area >= 0.42 * c.width * c.height)
            return true;
    }
    return false;
}
} // namespace

HuntView makeHuntView(const Image& frame) {
    HuntView view;
    if (!frame || frame.rect.w < 90 || frame.rect.h < 90 || frame.stride < frame.rect.w)
        return {};
    const int w = frame.rect.w, h = frame.rect.h;
    view.bgra.resize(static_cast<std::size_t>(HuntView::kWidth) * HuntView::kHeight);
    if (w == HuntView::kWidth && h == HuntView::kHeight) {
        for (int y = 0; y < h; ++y)
            std::copy_n(frame.pixels + static_cast<std::size_t>(y) * frame.stride, w,
                        view.bgra.data() + static_cast<std::size_t>(y) * w);
        return view;
    }
    if (w == HuntView::kWidth * 2 && h == HuntView::kHeight * 2) {
        for (int y = 0; y < HuntView::kHeight; ++y) {
            const auto* row0 = frame.pixels + static_cast<std::size_t>(2 * y) * frame.stride;
            const auto* row1 = row0 + frame.stride;
            auto* dst = view.bgra.data() + static_cast<std::size_t>(y) * HuntView::kWidth;
            for (int x = 0; x < HuntView::kWidth; ++x) {
                const auto p00 = row0[2 * x], p01 = row0[2 * x + 1], p10 = row1[2 * x], p11 = row1[2 * x + 1];
                const unsigned R = (r(p00) + r(p01) + r(p10) + r(p11) + 2) >> 2;
                const unsigned G = (g(p00) + g(p01) + g(p10) + g(p11) + 2) >> 2;
                const unsigned B = (b(p00) + b(p01) + b(p10) + b(p11) + 2) >> 2;
                dst[x] = 0xff000000u | (R << 16) | (G << 8) | B;
            }
        }
        return view;
    }
    for (int y = 0; y < HuntView::kHeight; ++y) {
        const double y0 = static_cast<double>(y) * h / HuntView::kHeight;
        const double y1 = static_cast<double>(y + 1) * h / HuntView::kHeight;
        const int iy0 = std::max(0, static_cast<int>(std::floor(y0)));
        const int iy1 = std::min(h, static_cast<int>(std::ceil(y1)));
        auto* dst = view.bgra.data() + static_cast<std::size_t>(y) * HuntView::kWidth;
        for (int x = 0; x < HuntView::kWidth; ++x) {
            const double x0 = static_cast<double>(x) * w / HuntView::kWidth;
            const double x1 = static_cast<double>(x + 1) * w / HuntView::kWidth;
            const int ix0 = std::max(0, static_cast<int>(std::floor(x0)));
            const int ix1 = std::min(w, static_cast<int>(std::ceil(x1)));
            double sumR = 0.0, sumG = 0.0, sumB = 0.0;
            for (int j = iy0; j < iy1; ++j) {
                const double wy = std::min(y1, static_cast<double>(j + 1)) - std::max(y0, static_cast<double>(j));
                const auto* row = frame.pixels + static_cast<std::size_t>(j) * frame.stride;
                for (int i = ix0; i < ix1; ++i) {
                    const double wx = std::min(x1, static_cast<double>(i + 1)) - std::max(x0, static_cast<double>(i));
                    const double weight = wx * wy;
                    const auto p = row[i];
                    sumR += weight * r(p);
                    sumG += weight * g(p);
                    sumB += weight * b(p);
                }
            }
            const double area = (x1 - x0) * (y1 - y0);
            dst[x] = 0xff000000u | (static_cast<unsigned>(nearest(sumR / area)) << 16) |
                     (static_cast<unsigned>(nearest(sumG / area)) << 8) | static_cast<unsigned>(nearest(sumB / area));
        }
    }
    return view;
}

HuntView makeHuntView(Reader& reader) {
    return makeHuntView(reader.read({0, 0, 1920, 1080}));
}

bool hasKiboTargetLock(const HuntView& view) {
    if (!view)
        return false;
    constexpr int x0 = 108, y0 = 0, x1 = 850, y1 = 465;
    const auto comps = connectedComponents(x1 - x0, y1 - y0, [&](int lx, int ly) {
        const int gx = x0 + lx, gy = y0 + ly;
        // Flying targets can reach the top edge. Exclude the flanking HUD icons there.
        if (gy < 48 && (gx < 215 || gx >= 605))
            return false;
        const auto p = view.at(gx, gy);
        return b(p) >= 189 && g(p) >= 205 && r(p) >= 245;
    });
    std::vector<int> haloRed, haloGB, outsideRed;
    haloRed.reserve(160);
    haloGB.reserve(160);
    outsideRed.reserve(400);
    for (const auto& c : comps) {
        if (c.width < 3 || c.width > 10 || c.height < 3 || c.height > 10 || c.area < 7 || c.area > 42)
            continue;
        const int x = static_cast<int>(std::llround(c.cx)) + x0;
        const int y = static_cast<int>(std::llround(c.cy)) + y0;
        if (x < 11 || x + 11 >= HuntView::kWidth || y + 11 >= HuntView::kHeight)
            continue;
        std::array<int, 23 * 23> green{};
        haloRed.clear();
        haloGB.clear();
        outsideRed.clear();
        int haloStrong = 0;
        for (int dy = -11; dy <= 11; ++dy) {
            const int sy = std::max(0, y + dy);
            for (int dx = -11; dx <= 11; ++dx) {
                const auto p = view.at(x + dx, sy);
                const int B = b(p), G = g(p), R = r(p);
                green[(dy + 11) * 23 + (dx + 11)] = G;
                const int r2 = dx * dx + dy * dy;
                const int red = R - std::max((B + G) / 2, G);
                if (r2 >= 9 && r2 <= 49) {
                    haloRed.push_back(red);
                    haloGB.push_back(G - B);
                    haloStrong += (red > 22);
                } else if (r2 >= 100) {
                    outsideRed.push_back(red);
                }
            }
        }
        if (haloRed.empty() || outsideRed.empty())
            continue;
        if (static_cast<double>(haloStrong) < 0.70 * haloRed.size())
            continue;
        if (medianValue(haloGB) > 26.0)
            continue;
        if (medianValue(haloRed) - medianValue(outsideRed) <= 24.0)
            continue;
        if (hasStarRays(green))
            return true;
    }
    return false;
}

bool hasKiboTargetLock(const Image& frame) { return hasKiboTargetLock(makeHuntView(frame)); }

bool hasKiboTargetLock(Reader& reader) { return hasKiboTargetLock(makeHuntView(reader)); }

std::vector<MarkerPoint> specialKiboMarkers(const HuntView& view) {
    std::vector<MarkerPoint> result;
    if (!view)
        return result;
    constexpr int W = HuntView::kWidth, H = HuntView::kHeight;
    constexpr std::size_t total = static_cast<std::size_t>(W) * H;
    std::vector<HSV> hsvBuf(total);
    std::vector<unsigned char> purple(total), blue(total), gold(total), pale(total);
    for (std::size_t i = 0; i < total; ++i) {
        const HSV c = hsv(view.bgra[i]);
        hsvBuf[i] = c;
        purple[i] = (c.h >= 128 && c.h <= 167 && c.s >= 18 && c.s <= 163 && c.v >= 150) ? 1 : 0;
        blue[i] = (c.h >= 99 && c.h <= 128 && c.s >= 17 && c.s <= 174 && c.v >= 166) ? 1 : 0;
        gold[i] = (c.h >= 11 && c.h <= 46 && c.s >= 24 && c.s <= 177 && c.v >= 145) ? 1 : 0;
        pale[i] = (c.s <= 57 && c.v >= 193) ? 1 : 0;
    }

    auto ink = [&](const std::vector<unsigned char>& mask, double x, double y, double scale, int rad, int dx, int dy) {
        const int px = static_cast<int>(std::llround(x + dx * scale));
        const int py = static_cast<int>(std::llround(y + dy * scale));
        const int lx0 = std::max(0, px - rad), ly0 = std::max(0, py - rad);
        const int lx1 = std::min(W, px + rad + 1), ly1 = std::min(H, py + rad + 1);
        if (lx1 <= lx0 || ly1 <= ly0)
            return 0.0;
        int sum = 0;
        for (int yy = ly0; yy < ly1; ++yy)
            for (int xx = lx0; xx < lx1; ++xx)
                sum += mask[static_cast<std::size_t>(yy) * W + xx];
        return static_cast<double>(sum) / ((lx1 - lx0) * (ly1 - ly0));
    };

    struct RegionPass {
        int x0, y0, x1, y1;
        std::array<double, 3> scales;
        int scaleCount;
    };
    constexpr RegionPass passes[] = {
        {21, 11, 119, 111, {0.55, 0.70, 0.0}, 2},
        {14, 12, 947, 519, {0.85, 1.0, 1.18}, 3},
    };
    for (const auto& pass : passes) {
        const auto comps = connectedComponents(pass.x1 - pass.x0, pass.y1 - pass.y0, [&](int lx, int ly) {
            return purple[static_cast<std::size_t>(pass.y0 + ly) * W + (pass.x0 + lx)] != 0;
        });
        for (const auto& c : comps) {
            if (c.width < 2 || c.width > 13 || c.height < 2 || c.height > 16 || c.area < 4 || c.area > 100)
                continue;
            const double x = pass.x0 + c.cx;
            const double y = pass.y0 + c.cy;
            const int rx = static_cast<int>(std::llround(x));
            const int ry = static_cast<int>(std::llround(y));
            for (int si = 0; si < pass.scaleCount; ++si) {
                const double scale = pass.scales[si];
                const int rad = std::max(1, static_cast<int>(std::llround(2.0 * scale)));
                if (ink(blue, x, y, scale, rad, -5, -1) > 0.40 && ink(blue, x, y, scale, rad, -8, -5) > 0.24 &&
                    ink(blue, x, y, scale, rad, -4, 6) > 0.36 && ink(gold, x, y, scale, rad, -4, 12) > 0.38 &&
                    ink(pale, x, y, scale, rad, -4, 3) > 0.22 && ink(gold, x, y, scale, rad, 4, -4) > 0.10 &&
                    compactBadgeBody(hsvBuf, rx, ry, scale)) {
                    result.push_back({rx, ry});
                    break;
                }
            }
        }
    }
    return result;
}

bool shinyBadgeRim(const HuntView& view, int x, int y) {
    if (!view)
        return false;
    constexpr int W = HuntView::kWidth, H = HuntView::kHeight;
    const double scale = (x < 119 && y < 111) ? 0.65 : 1.0;

    const int gy0 = std::max(0, y + static_cast<int>(std::llround(7.0 * scale)));
    const int gy1 = std::min(H, y + static_cast<int>(std::llround(15.0 * scale)));
    const int gx0 = std::max(0, x - static_cast<int>(std::llround(17.0 * scale)));
    const int gx1 = std::min(W, x - static_cast<int>(std::llround(9.0 * scale)));
    if (gy1 <= gy0 || gx1 <= gx0)
        return false;
    int goldCount = 0;
    for (int py = gy0; py < gy1; ++py)
        for (int px = gx0; px < gx1; ++px) {
            const HSV c = hsv(view.at(px, py));
            goldCount += (c.h >= 8 && c.h <= 46 && c.s >= 18 && c.s <= 188 && c.v >= 145);
        }
    if (goldCount < 0.15 * (gy1 - gy0) * (gx1 - gx0))
        return false;

    const int by0 = std::max(0, y - static_cast<int>(std::llround(6.0 * scale)));
    const int by1 = std::min(H, y + static_cast<int>(std::llround(9.0 * scale)));
    const int bx0 = std::max(0, x - static_cast<int>(std::llround(14.0 * scale)));
    const int bx1 = std::min(W, x + 1);
    if (by1 <= by0 || bx1 <= bx0)
        return false;
    int blueCount = 0;
    for (int py = by0; py < by1; ++py)
        for (int px = bx0; px < bx1; ++px) {
            const HSV c = hsv(view.at(px, py));
            blueCount += (c.h >= 97 && c.h <= 149 && c.s >= 22 && c.s <= 195 && c.v >= 175);
        }
    if (blueCount < 0.20 * (by1 - by0) * (bx1 - bx0))
        return false;

    const int py0 = std::max(0, y), py1 = std::min(H, y + 21);
    const int px0 = std::max(0, x - 11), px1 = std::min(W, x + 2);
    const int ph = py1 - py0;
    if (ph < 9 || px1 <= px0)
        return false;
    std::vector<int> coolRows(ph), amberRows(ph);
    for (int row = 0; row < ph; ++row) {
        int cool = 0, amber = 0;
        for (int px = px0; px < px1; ++px) {
            const HSV c = hsv(view.at(px, py0 + row));
            cool += (c.h >= 69 && c.h <= 118 && c.s >= 12 && c.v >= 205);
            amber += (c.h >= 8 && c.h <= 38 && c.s >= 40 && c.v >= 165);
        }
        coolRows[row] = cool;
        amberRows[row] = amber;
    }

    bool hasSeam = false;
    for (int row = 5; row < ph - 3; ++row) {
        const int maxCoolAbove = std::max({coolRows[row - 4], coolRows[row - 3], coolRows[row - 2], coolRows[row - 1]});
        if (amberRows[row] >= 4 && maxCoolAbove >= 4) {
            hasSeam = true;
            const int endCheck = std::min(row + 7, ph);
            if (row + 2 < endCheck) {
                int minAmber = amberRows[row + 2];
                for (int rIdx = row + 3; rIdx < endCheck; ++rIdx)
                    minAmber = std::min(minAmber, amberRows[rIdx]);
                if (minAmber <= 2)
                    return true;
            }
        }
    }

    const int cx = x - 3, cy = y + 2;
    if (hasSeam && cx >= 27 && cx < W - 27 && cy >= 27 && cy < H - 27) {
        constexpr int kRadii = 13; // 14..26
        constexpr int kAngles = 24;
        std::array<std::array<unsigned char, kAngles>, kRadii> ring{};
        for (int ri = 0; ri < kRadii; ++ri) {
            const double rad = 14.0 + ri;
            for (int ai = 0; ai < kAngles; ++ai) {
                const double angle = ai * (2.0 * pi / kAngles);
                const int px = cx + static_cast<int>(std::llround(rad * std::cos(angle)));
                const int py = cy + static_cast<int>(std::llround(rad * std::sin(angle)));
                const HSV c = hsv(view.at(px, py));
                ring[ri][ai] = (c.h >= 8 && c.h <= 46 && c.s >= 12 && c.s <= 204 && c.v >= 142) ? 1 : 0;
            }
        }
        for (int ri = 0; ri + 6 < kRadii; ++ri) {
            int drop = 0;
            for (int ai = 0; ai < kAngles; ++ai)
                drop += (ring[ri][ai] != 0 && ring[ri + 6][ai] == 0);
            if (drop >= 18)
                return true;
        }
    }
    return false;
}

bool isPartySlotFalsePositive(int x, int y, const std::array<double, 3>& contrasts) {
    if (x < 917 || x > 944)
        return false;
    for (int slot = 0; slot < 3; ++slot) {
        if (contrasts[slot] > 0.0 && std::abs(y - (116.75 + 42.5 * slot)) <= 12.0)
            return true;
    }
    return false;
}

Rect markerDistanceBox(int x, int y) {
    const int left = std::max(0, x - 37) * 2;
    const int top = std::max(0, y + 10) * 2;
    const int right = std::min(HuntView::kWidth, x + 30) * 2;
    const int bottom = std::min(HuntView::kHeight, y + 48) * 2;
    return {left, top, std::max(0, right - left), std::max(0, bottom - top)};
}

namespace {

float fp16ToF32(std::uint16_t h) {
    const std::uint32_t sign = static_cast<std::uint32_t>(h >> 15) << 31;
    std::uint32_t exp = (h >> 10) & 0x1fu;
    std::uint32_t frac = h & 0x3ffu;
    std::uint32_t bits = 0;
    if (exp == 0) {
        if (frac != 0) {
            exp = 113;
            while ((frac & 0x400u) == 0) {
                frac <<= 1;
                --exp;
            }
            bits = sign | (exp << 23) | ((frac & 0x3ffu) << 13);
        } else {
            bits = sign;
        }
    } else if (exp == 31) {
        bits = sign | (0xffu << 23) | (frac << 13);
    } else {
        bits = sign | ((exp + 112u) << 23) | (frac << 13);
    }
    float out{};
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

bool onMinimapCircle(double x, double y) {
    const double dx = x - 2.6 - 72.5;
    const double dy = y + 1.3 - 61.5;
    return dx * dx + dy * dy <= 47.0 * 47.0;
}

void bgraToBgrNormalized(const std::uint32_t* bgra, int w, int h, std::vector<float>& out) {
    out.resize(static_cast<std::size_t>(w) * h * 3);
    constexpr float kScale = 1.0f / 127.5f;
    float* dst = out.data();
    const std::size_t n = static_cast<std::size_t>(w) * h;
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint32_t p = bgra[i];
        dst[3 * i + 0] = (static_cast<float>(b(p)) - 127.5f) * kScale;
        dst[3 * i + 1] = (static_cast<float>(g(p)) - 127.5f) * kScale;
        dst[3 * i + 2] = (static_cast<float>(r(p)) - 127.5f) * kScale;
    }
}

void resizeBilinearBgra(const Image& src, int cropW, int cropH, int dstW, int dstH, std::vector<std::uint32_t>& dst) {
    dst.resize(static_cast<std::size_t>(dstW) * dstH);
    for (int y = 0; y < dstH; ++y) {
        const double sy = std::clamp((y + 0.5) * cropH / dstH - 0.5, 0.0, static_cast<double>(cropH - 1));
        const int y0 = static_cast<int>(std::floor(sy));
        const int y1 = std::min(cropH - 1, y0 + 1);
        const double fy = sy - y0;
        const std::uint32_t* row0 = src.pixels + static_cast<std::size_t>(y0) * src.stride;
        const std::uint32_t* row1 = src.pixels + static_cast<std::size_t>(y1) * src.stride;
        std::uint32_t* outRow = dst.data() + static_cast<std::size_t>(y) * dstW;
        for (int x = 0; x < dstW; ++x) {
            const double sx = std::clamp((x + 0.5) * cropW / dstW - 0.5, 0.0, static_cast<double>(cropW - 1));
            const int x0 = static_cast<int>(std::floor(sx));
            const int x1 = std::min(cropW - 1, x0 + 1);
            const double fx = sx - x0;
            const std::uint32_t p00 = row0[x0], p01 = row0[x1], p10 = row1[x0], p11 = row1[x1];
            const auto mix = [&](int shift) -> unsigned {
                const double v00 = (p00 >> shift) & 255u, v01 = (p01 >> shift) & 255u;
                const double v10 = (p10 >> shift) & 255u, v11 = (p11 >> shift) & 255u;
                const double v = (v00 + fx * (v01 - v00)) * (1.0 - fy) + (v10 + fx * (v11 - v10)) * fy;
                return static_cast<unsigned>(std::clamp(static_cast<int>(std::llround(v)), 0, 255));
            };
            outRow[x] = 0xff000000u | (mix(16) << 16) | (mix(8) << 8) | mix(0);
        }
    }
}

void warpTileNormalized(const std::uint32_t* bgra, int imgW, int imgH, double cx, double cy, double scale, int dx,
                        int dy, float* outNHWC) {
    constexpr int kTile = 64;
    constexpr float kInv = 1.0f / 127.5f;
    const double invScale = 1.0 / scale;
    const double tx = 32.0 + dx - cx * scale;
    const double ty = 32.0 + dy - cy * scale;
    for (int y = 0; y < kTile; ++y) {
        const double sy = std::clamp((y - ty) * invScale, 0.0, static_cast<double>(imgH - 1));
        const int y0 = static_cast<int>(std::floor(sy));
        const int y1 = std::min(imgH - 1, y0 + 1);
        const double fy = sy - y0;
        const std::uint32_t* row0 = bgra + static_cast<std::size_t>(y0) * imgW;
        const std::uint32_t* row1 = bgra + static_cast<std::size_t>(y1) * imgW;
        float* dst = outNHWC + static_cast<std::size_t>(y) * kTile * 3;
        for (int x = 0; x < kTile; ++x) {
            const double sx = std::clamp((x - tx) * invScale, 0.0, static_cast<double>(imgW - 1));
            const int x0 = static_cast<int>(std::floor(sx));
            const int x1 = std::min(imgW - 1, x0 + 1);
            const double fx = sx - x0;
            const std::uint32_t p00 = row0[x0], p01 = row0[x1], p10 = row1[x0], p11 = row1[x1];
            const auto sampleCh = [&](int shift) -> float {
                const double v00 = (p00 >> shift) & 255u, v01 = (p01 >> shift) & 255u;
                const double v10 = (p10 >> shift) & 255u, v11 = (p11 >> shift) & 255u;
                const double v = (v00 + fx * (v01 - v00)) * (1.0 - fy) + (v10 + fx * (v11 - v10)) * fy;
                return (static_cast<float>(v) - 127.5f) * kInv;
            };
            dst[3 * x + 0] = sampleCh(0);
            dst[3 * x + 1] = sampleCh(8);
            dst[3 * x + 2] = sampleCh(16);
        }
    }
}

} // namespace

void ShinyCnn::reset() { layers_.clear(); }

bool ShinyCnn::load(const std::filesystem::path& path) {
    reset();
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return false;
    char magic[8]{};
    std::uint32_t count{};
    if (!in.read(magic, 8) || std::memcmp(magic, "OKSHNY1", 8) != 0 ||
        !in.read(reinterpret_cast<char*>(&count), sizeof(count)) || count == 0 || count > 16)
        return false;
    std::vector<Layer> loaded;
    loaded.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint16_t inC{}, outC{}, k{}, stride{};
        std::uint8_t pad{}, dilation{}, relu{}, reserved[3]{};
        if (!in.read(reinterpret_cast<char*>(&inC), 2) || !in.read(reinterpret_cast<char*>(&outC), 2) ||
            !in.read(reinterpret_cast<char*>(&k), 2) || !in.read(reinterpret_cast<char*>(&stride), 2) ||
            !in.read(reinterpret_cast<char*>(&pad), 1) || !in.read(reinterpret_cast<char*>(&dilation), 1) ||
            !in.read(reinterpret_cast<char*>(&relu), 1) || !in.read(reinterpret_cast<char*>(reserved), 3))
            return false;
        if (inC == 0 || outC == 0 || outC > 64 || (k != 1 && k != 3) || stride == 0 || dilation == 0)
            return false;
        Layer layer;
        layer.inC = inC;
        layer.outC = outC;
        layer.k = k;
        layer.stride = stride;
        layer.pad = pad;
        layer.dilation = dilation;
        layer.relu = relu != 0;
        layer.bias.resize(outC);
        if (!in.read(reinterpret_cast<char*>(layer.bias.data()), static_cast<std::streamsize>(outC * sizeof(float))))
            return false;
        const std::size_t nWeights = static_cast<std::size_t>(outC) * inC * k * k;
        std::vector<std::uint16_t> raw(nWeights);
        if (!in.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(nWeights * sizeof(std::uint16_t))))
            return false;
        // Reorder [outC, inC, kH, kW] -> [kH * kW * inC, outC] for sequential SIMD reads.
        layer.weight.resize(nWeights);
        const std::size_t kk = static_cast<std::size_t>(k) * k;
        for (int oc = 0; oc < outC; ++oc) {
            for (int ic = 0; ic < inC; ++ic) {
                for (int ky = 0; ky < k; ++ky) {
                    for (int kx = 0; kx < k; ++kx) {
                        const std::size_t srcIdx =
                            ((static_cast<std::size_t>(oc) * inC + ic) * kk) + static_cast<std::size_t>(ky) * k + kx;
                        const std::size_t dstRow = (static_cast<std::size_t>(ky) * k + kx) * inC + ic;
                        layer.weight[dstRow * outC + oc] = fp16ToF32(raw[srcIdx]);
                    }
                }
            }
        }
        loaded.push_back(std::move(layer));
    }
    if (loaded.back().outC != 1)
        return false;
    layers_ = std::move(loaded);
    return true;
}

void ShinyCnn::inferHeatmap(const float* inNHWC, int inW, int inH, std::vector<float>& out, int& outW,
                            int& outH) const {
    std::vector<float> bufA, bufB;
    const float* cur = inNHWC;
    int cw = inW, ch = inH;
    for (std::size_t li = 0; li < layers_.size(); ++li) {
        const auto& L = layers_[li];
        const int ow = (cw + 2 * L.pad - L.dilation * (L.k - 1) - 1) / L.stride + 1;
        const int oh = (ch + 2 * L.pad - L.dilation * (L.k - 1) - 1) / L.stride + 1;
        std::vector<float>& dstBuf = (li + 1 == layers_.size()) ? out : ((li & 1u) ? bufB : bufA);
        dstBuf.resize(static_cast<std::size_t>(ow) * oh * L.outC);
        float* dst = dstBuf.data();
        const float* bias = L.bias.data();
        const float* weight = L.weight.data();
        const int inC = L.inC, outC = L.outC, k = L.k, stride = L.stride, pad = L.pad, dil = L.dilation;

        if (outC == 1 && k == 1 && stride == 1 && pad == 0) {
            const float b0 = bias[0];
            const std::size_t n = static_cast<std::size_t>(ow) * oh;
            for (std::size_t idx = 0; idx < n; ++idx) {
                const float* p = cur + idx * inC;
                __m128 sum = _mm_setzero_ps();
                int ic = 0;
                for (; ic + 4 <= inC; ic += 4)
                    sum = _mm_add_ps(sum, _mm_mul_ps(_mm_loadu_ps(p + ic), _mm_loadu_ps(weight + ic)));
                float tmp[4]{};
                _mm_storeu_ps(tmp, sum);
                float acc = b0 + tmp[0] + tmp[1] + tmp[2] + tmp[3];
                for (; ic < inC; ++ic)
                    acc += p[ic] * weight[ic];
                dst[idx] = L.relu ? std::max(0.0f, acc) : acc;
            }
        } else if ((outC & 3) == 0 && outC <= 64) {
            const int blocks = outC / 4;
            const __m128 zero = _mm_setzero_ps();
            for (int oy = 0; oy < oh; ++oy) {
                const int iyBase = oy * stride - pad;
                for (int ox = 0; ox < ow; ++ox) {
                    const int ixBase = ox * stride - pad;
                    __m128 acc[16];
                    for (int bIdx = 0; bIdx < blocks; ++bIdx)
                        acc[bIdx] = _mm_loadu_ps(bias + bIdx * 4);
                    for (int ky = 0; ky < k; ++ky) {
                        const int iy = iyBase + ky * dil;
                        if (static_cast<unsigned>(iy) >= static_cast<unsigned>(ch))
                            continue;
                        const float* rowBase = cur + static_cast<std::size_t>(iy) * cw * inC;
                        const std::size_t kyRow = static_cast<std::size_t>(ky) * k;
                        for (int kx = 0; kx < k; ++kx) {
                            const int ix = ixBase + kx * dil;
                            if (static_cast<unsigned>(ix) >= static_cast<unsigned>(cw))
                                continue;
                            const float* pix = rowBase + static_cast<std::size_t>(ix) * inC;
                            const float* wBase = weight + (kyRow + kx) * inC * outC;
                            for (int ic = 0; ic < inC; ++ic) {
                                const __m128 v = _mm_set1_ps(pix[ic]);
                                const float* wRow = wBase + static_cast<std::size_t>(ic) * outC;
                                for (int bIdx = 0; bIdx < blocks; ++bIdx)
                                    acc[bIdx] = _mm_add_ps(acc[bIdx], _mm_mul_ps(v, _mm_loadu_ps(wRow + bIdx * 4)));
                            }
                        }
                    }
                    float* outPix = dst + (static_cast<std::size_t>(oy) * ow + ox) * outC;
                    if (L.relu) {
                        for (int bIdx = 0; bIdx < blocks; ++bIdx)
                            _mm_storeu_ps(outPix + bIdx * 4, _mm_max_ps(zero, acc[bIdx]));
                    } else {
                        for (int bIdx = 0; bIdx < blocks; ++bIdx)
                            _mm_storeu_ps(outPix + bIdx * 4, acc[bIdx]);
                    }
                }
            }
        } else {
            for (int oy = 0; oy < oh; ++oy) {
                const int iyBase = oy * stride - pad;
                for (int ox = 0; ox < ow; ++ox) {
                    const int ixBase = ox * stride - pad;
                    float* outPix = dst + (static_cast<std::size_t>(oy) * ow + ox) * outC;
                    std::copy_n(bias, outC, outPix);
                    for (int ky = 0; ky < k; ++ky) {
                        const int iy = iyBase + ky * dil;
                        if (static_cast<unsigned>(iy) >= static_cast<unsigned>(ch))
                            continue;
                        for (int kx = 0; kx < k; ++kx) {
                            const int ix = ixBase + kx * dil;
                            if (static_cast<unsigned>(ix) >= static_cast<unsigned>(cw))
                                continue;
                            const float* pix = cur + (static_cast<std::size_t>(iy) * cw + ix) * inC;
                            const float* wBase = weight + ((static_cast<std::size_t>(ky) * k + kx) * inC) * outC;
                            for (int ic = 0; ic < inC; ++ic) {
                                const float v = pix[ic];
                                const float* wRow = wBase + static_cast<std::size_t>(ic) * outC;
                                for (int oc = 0; oc < outC; ++oc)
                                    outPix[oc] += v * wRow[oc];
                            }
                        }
                    }
                    if (L.relu)
                        for (int oc = 0; oc < outC; ++oc)
                            outPix[oc] = std::max(0.0f, outPix[oc]);
                }
            }
        }
        cur = dst;
        cw = ow;
        ch = oh;
    }
    outW = cw;
    outH = ch;
}

float ShinyCnn::verificationScore(const std::uint32_t* bgra, int imgW, int imgH, int cx, int cy) const {
    static constexpr double kScales[3]{0.88, 1.0, 1.14};
    static constexpr int kShifts[3][2]{{0, 0}, {2, 1}, {1, 3}};
    std::array<float, 9> peaks{};
    std::vector<float> tile(64 * 64 * 3), logits;
    int idx = 0;
    for (double scale : kScales) {
        for (const auto& shift : kShifts) {
            warpTileNormalized(bgra, imgW, imgH, cx, cy, scale, shift[0], shift[1], tile.data());
            int lw = 0, lh = 0;
            inferHeatmap(tile.data(), 64, 64, logits, lw, lh);
            float peak = -1e30f;
            for (int y = 7; y < std::min(10, lh); ++y)
                for (int x = 7; x < std::min(10, lw); ++x)
                    peak = std::max(peak, logits[static_cast<std::size_t>(y) * lw + x]);
            peaks[static_cast<std::size_t>(idx++)] = peak;
        }
    }
    std::nth_element(peaks.begin(), peaks.begin() + 4, peaks.end());
    return peaks[4];
}

void ShinyCnn::badgePeaks(const std::uint32_t* bgra, int imgW, int imgH, bool minimap,
                          std::vector<std::pair<double, double>>& accepted) const {
    constexpr int kStride = 4;
    const float threshold = minimap ? 1.00f : 1.20f;
    const float medianGate = minimap ? 1.80f : 2.00f;
    std::vector<float> input, logits;
    bgraToBgrNormalized(bgra, imgW, imgH, input);
    int lw = 0, lh = 0;
    inferHeatmap(input.data(), imgW, imgH, logits, lw, lh);
    struct Peak {
        float score;
        int x, y;
    };
    std::vector<Peak> cands;
    for (int y = 0; y < lh; ++y) {
        for (int x = 0; x < lw; ++x) {
            const float val = logits[static_cast<std::size_t>(y) * lw + x];
            if (val < threshold)
                continue;
            bool isMax = true;
            for (int dy = -1; dy <= 1 && isMax; ++dy) {
                const int ny = y + dy;
                if (ny < 0 || ny >= lh)
                    continue;
                for (int dx = -1; dx <= 1; ++dx) {
                    const int nx = x + dx;
                    if (nx < 0 || nx >= lw)
                        continue;
                    if (logits[static_cast<std::size_t>(ny) * lw + nx] > val) {
                        isMax = false;
                        break;
                    }
                }
            }
            if (isMax)
                cands.push_back({val, x, y});
        }
    }
    std::sort(cands.begin(), cands.end(), [](const Peak& a, const Peak& b) { return a.score > b.score; });
    accepted.clear();
    for (const auto& c : cands) {
        if (verificationScore(bgra, imgW, imgH, c.x * kStride, c.y * kStride) < medianGate)
            continue;
        const int left = std::max(c.x - 1, 0), right = std::min(c.x + 2, lw);
        const int top = std::max(c.y - 1, 0), bottom = std::min(c.y + 2, lh);
        double m00 = 0.0, m10 = 0.0, m01 = 0.0;
        for (int ny = top; ny < bottom; ++ny) {
            for (int nx = left; nx < right; ++nx) {
                const double w = std::exp(static_cast<double>(logits[static_cast<std::size_t>(ny) * lw + nx] - c.score));
                m00 += w;
                m10 += w * (nx - left);
                m01 += w * (ny - top);
            }
        }
        const double px = kStride * (left + (m00 > 0.0 ? m10 / m00 : 0.0));
        const double py = kStride * (top + (m00 > 0.0 ? m01 / m00 : 0.0));
        bool dup = false;
        for (const auto& [u, v] : accepted) {
            if ((px - u) * (px - u) + (py - v) * (py - v) <= 144.0) {
                dup = true;
                break;
            }
        }
        if (!dup)
            accepted.emplace_back(px, py);
    }
}

std::vector<MarkerPoint> ShinyCnn::detect(const Image& frame) const {
    std::vector<MarkerPoint> out;
    if (layers_.empty() || !frame || frame.rect.w < 90 || frame.rect.h < 90 || frame.stride < frame.rect.w)
        return out;
    const int cornerW = std::max(1, static_cast<int>(std::llround(frame.rect.w * 128.0 / 960.0)));
    const int cornerH = std::max(1, static_cast<int>(std::llround(frame.rect.h * 116.0 / 540.0)));
    std::vector<std::uint32_t> minimap;
    resizeBilinearBgra(frame, std::min(frame.rect.w, cornerW), std::min(frame.rect.h, cornerH), 256, 232, minimap);
    std::vector<std::pair<double, double>> peaks;
    badgePeaks(minimap.data(), 256, 232, true, peaks);
    for (const auto& [x, y] : peaks) {
        if (onMinimapCircle(x * 0.5, y * 0.5))
            out.push_back({static_cast<int>(std::llround(x * 0.5)), static_cast<int>(std::llround(y * 0.5))});
    }
    const HuntView field = makeHuntView(frame);
    if (field) {
        badgePeaks(field.bgra.data(), HuntView::kWidth, HuntView::kHeight, false, peaks);
        for (const auto& [x, y] : peaks) {
            if (!onMinimapCircle(x, y))
                out.push_back({static_cast<int>(std::llround(x)), static_cast<int>(std::llround(y))});
        }
    }
    return out;
}

} // namespace lite::route
