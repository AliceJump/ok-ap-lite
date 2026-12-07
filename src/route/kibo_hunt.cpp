#include "kibo_hunt.h"
#include "../vision_color.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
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
    constexpr int x0 = 108, y0 = 48, x1 = 850, y1 = 465;
    const auto comps = connectedComponents(x1 - x0, y1 - y0, [&](int lx, int ly) {
        const auto p = view.at(x0 + lx, y0 + ly);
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
        if (x < 11 || y < 11 || x + 11 >= HuntView::kWidth || y + 11 >= HuntView::kHeight)
            continue;
        std::array<int, 23 * 23> green{};
        haloRed.clear();
        haloGB.clear();
        outsideRed.clear();
        int haloStrong = 0;
        for (int dy = -11; dy <= 11; ++dy) {
            for (int dx = -11; dx <= 11; ++dx) {
                const auto p = view.at(x + dx, y + dy);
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

} // namespace lite::route
