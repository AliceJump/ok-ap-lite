#include "ocr_boxes.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace lite::collection {
namespace {
using P = OcrPoint;
double turn(P a, P b, P c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}
std::vector<P> hull(std::vector<P>& points) {
    if (points.size() < 3)
        return points;
    std::sort(points.begin(), points.end(), [](P a, P b) { return a.x == b.x ? a.y < b.y : a.x < b.x; });
    std::vector<P> out;
    for (auto p : points) {
        while (out.size() >= 2 && turn(out[out.size() - 2], out.back(), p) <= 0)
            out.pop_back();
        out.push_back(p);
    }
    const auto lower = out.size();
    for (std::size_t i = points.size() - 1; i-- > 0;) {
        const auto p = points[i];
        while (out.size() > lower && turn(out[out.size() - 2], out.back(), p) <= 0)
            out.pop_back();
        out.push_back(p);
    }
    out.pop_back();
    return out;
}
struct Oriented {
    double x{}, y{}, uMin{}, uMax{}, vMin{}, vMax{};
    std::array<P, 4> corners(double expand) const {
        const double l = uMin - expand, r = uMax + expand, t = vMin - expand, b = vMax + expand;
        auto p = [this](double u, double v) { return P{x * u - y * v, y * u + x * v}; };
        return {p(l, t), p(r, t), p(r, b), p(l, b)};
    }
};
Oriented bounds(const std::vector<P>& contour) {
    Oriented best{};
    double minArea = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < contour.size(); ++i) {
        const auto a = contour[i], b = contour[(i + 1) % contour.size()];
        const double dx = b.x - a.x, dy = b.y - a.y, len = std::hypot(dx, dy);
        if (!len)
            continue;
        Oriented box{dx / len, dy / len};
        box.uMin = box.vMin = std::numeric_limits<double>::infinity();
        box.uMax = box.vMax = -box.uMin;
        for (auto p : contour) {
            const double u = p.x * box.x + p.y * box.y, v = -p.x * box.y + p.y * box.x;
            box.uMin = std::min(box.uMin, u);
            box.uMax = std::max(box.uMax, u);
            box.vMin = std::min(box.vMin, v);
            box.vMax = std::max(box.vMax, v);
        }
        double area = (box.uMax - box.uMin) * (box.vMax - box.vMin);
        if (area < minArea) {
            best = box;
            minArea = area;
        }
    }
    return best;
}
Rect extents(const std::array<P, 4>& pts) {
    double left = pts[0].x, right = left, top = pts[0].y, bottom = top;
    for (auto p : pts) {
        left = std::min(left, p.x);
        right = std::max(right, p.x);
        top = std::min(top, p.y);
        bottom = std::max(bottom, p.y);
    }
    const int x = static_cast<int>(std::floor(left)), y = static_cast<int>(std::floor(top));
    return {x, y, static_cast<int>(std::ceil(right)) - x + 1, static_cast<int>(std::ceil(bottom)) - y + 1};
}
bool acceptScore(const Oriented& b, const float* map, int w, int h) {
    const Rect r = extents(b.corners(0));
    double sum = 0;
    int count = 0;
    for (int y = std::max(0, r.y); y < std::min(h, r.y + r.h); ++y)
        for (int x = std::max(0, r.x); x < std::min(w, r.x + r.w); ++x) {
            const double u = x * b.x + y * b.y, v = -x * b.y + y * b.x;
            if (u < b.uMin - .5 || u > b.uMax + .5 || v < b.vMin - .5 || v > b.vMax + .5)
                continue;
            sum += map[y * w + x];
            ++count;
        }
    return count && sum >= .5 * count;
}
} // namespace

std::vector<TextBox> textBoxes(const float* scores, int w, int h, int sourceW, int sourceH) {
    if (!scores || w <= 0 || h <= 0)
        return {};
    std::vector<unsigned char> active(w * h);
    for (int i = 0; i < w * h; ++i)
        active[i] = scores[i] > .3f;
    std::vector<int> pending;
    std::vector<P> outline;
    std::vector<TextBox> out;
    for (int index = 0; index < w * h; ++index) {
        if (!active[index])
            continue;
        active[index] = 0;
        pending.clear();
        pending.push_back(index);
        outline.clear();
        for (std::size_t i = 0; i < pending.size(); ++i) {
            const int pos = pending[i], x = pos % w, y = pos / w;
            bool edge = false;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int xx = x + dx, yy = y + dy;
                    if (xx < 0 || yy < 0 || xx >= w || yy >= h || scores[yy * w + xx] <= .3f) {
                        edge = true;
                        continue;
                    }
                    if (active[yy * w + xx]) {
                        active[yy * w + xx] = 0;
                        pending.push_back(yy * w + xx);
                    }
                }
            if (edge)
                outline.push_back({double(x), double(y)});
        }
        if (outline.size() < 4)
            continue;
        const auto box = bounds(hull(outline));
        const double sideA = box.uMax - box.uMin, sideB = box.vMax - box.vMin;
        if (std::min(sideA, sideB) < 3 || !acceptScore(box, scores, w, h))
            continue;
        // For a rotated rectangle the minimum bounding rectangle of the
        // rounded parallel offset grows by the same distance on every side.
        const double expand = sideA * sideB * 1.6 / (2 * (sideA + sideB));
        if (std::min(sideA, sideB) + 2 * expand < 5)
            continue;
        auto pts = box.corners(expand);
        for (auto& p : pts) {
            p.x = std::clamp(std::nearbyint(p.x / w * sourceW), 0., double(sourceW - 1));
            p.y = std::clamp(std::nearbyint(p.y / h * sourceH), 0., double(sourceH - 1));
        }
        auto start = std::min_element(pts.begin(), pts.end(), [](P a, P b) { return a.x + a.y < b.x + b.y; });
        std::rotate(pts.begin(), start, pts.end());
        if (std::hypot(pts[1].x - pts[0].x, pts[1].y - pts[0].y) <= 3 ||
            std::hypot(pts[3].x - pts[0].x, pts[3].y - pts[0].y) <= 3)
            continue;
        out.push_back({pts, extents(pts)});
        if (out.size() >= 1000)
            break;
    }
    std::stable_sort(out.begin(), out.end(), [](const TextBox& a, const TextBox& b) {
        const auto x = a.corners[0], y = b.corners[0];
        return x.y == y.y ? x.x < y.x : x.y < y.y;
    });
    for (std::size_t i = 1; i < out.size(); ++i)
        for (std::size_t j = i; j > 0 && std::abs(out[j].corners[0].y - out[j - 1].corners[0].y) < 10 &&
                                out[j].corners[0].x < out[j - 1].corners[0].x;
             --j)
            std::swap(out[j], out[j - 1]);
    return out;
}
} // namespace lite::collection
