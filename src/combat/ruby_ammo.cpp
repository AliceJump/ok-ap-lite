#include "ruby_ammo.h"
#include "image_util.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace lite::combat {
namespace {
using namespace image;

constexpr int kW = 340;
constexpr int kH = 345;

struct LabelStats {
    int left, top, right, bottom, area;
    int width() const { return right - left; }
    int height() const { return bottom - top; }
};

// 8-connected labeling returning full label map (1-based IDs) + per-label bounding box/area.
int labelComponents(const std::vector<std::uint8_t>& mask, std::vector<int>& labels, std::vector<LabelStats>& stats) {
    labels.assign(static_cast<std::size_t>(kW) * kH, 0);
    stats.clear();
    std::vector<int> q;
    int nextId = 0;
    for (int y = 0; y < kH; ++y) {
        for (int x = 0; x < kW; ++x) {
            const int idx = y * kW + x;
            if (!mask[idx] || labels[idx])
                continue;
            const int id = ++nextId;
            labels[idx] = id;
            q.assign(1, idx);
            LabelStats s{x, y, x + 1, y + 1, 0};
            for (std::size_t qi = 0; qi < q.size(); ++qi) {
                const int cur = q[qi];
                const int cx = cur % kW, cy = cur / kW;
                ++s.area;
                s.left = std::min(s.left, cx);
                s.top = std::min(s.top, cy);
                s.right = std::max(s.right, cx + 1);
                s.bottom = std::max(s.bottom, cy + 1);
                for (int dy = -1; dy <= 1; ++dy) {
                    const int ny = cy + dy;
                    if (ny < 0 || ny >= kH)
                        continue;
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = cx + dx;
                        if (nx < 0 || nx >= kW)
                            continue;
                        const int nidx = ny * kW + nx;
                        if (mask[nidx] && !labels[nidx]) {
                            labels[nidx] = id;
                            q.push_back(nidx);
                        }
                    }
                }
            }
            stats.push_back(s);
        }
    }
    return nextId;
}

struct HoleInfo {
    int top, bottom, height;
};

// Find enclosed 4-connected background holes inside a single binary glyph bitmap.
std::vector<HoleInfo> findHoles(const std::vector<std::uint8_t>& ink, int w, int h) {
    const int pw = w + 2, ph = h + 2;
    std::vector<std::uint8_t> visited(static_cast<std::size_t>(pw) * ph, 0);
    std::vector<int> q;
    auto isInk = [&](int px, int py) {
        if (px <= 0 || px > w || py <= 0 || py > h)
            return false;
        return ink[static_cast<std::size_t>(py - 1) * w + (px - 1)] != 0;
    };
    // Flood-fill exterior background from border (0, 0).
    visited[0] = 1;
    q.push_back(0);
    static constexpr int kDirs[4][2]{{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
    for (std::size_t qi = 0; qi < q.size(); ++qi) {
        const int cur = q[qi];
        const int cx = cur % pw, cy = cur / pw;
        for (const auto& d : kDirs) {
            const int nx = cx + d[0], ny = cy + d[1];
            if (nx < 0 || nx >= pw || ny < 0 || ny >= ph)
                continue;
            const int nidx = ny * pw + nx;
            if (!visited[nidx] && !isInk(nx, ny)) {
                visited[nidx] = 1;
                q.push_back(nidx);
            }
        }
    }
    std::vector<HoleInfo> holes;
    for (int py = 1; py <= h; ++py) {
        for (int px = 1; px <= w; ++px) {
            const int idx = py * pw + px;
            if (visited[idx] || isInk(px, py))
                continue;
            visited[idx] = 1;
            q.assign(1, idx);
            int minY = py - 1, maxY = py - 1;
            for (std::size_t qi = 0; qi < q.size(); ++qi) {
                const int cur = q[qi];
                const int cx = cur % pw, cy = cur / pw;
                minY = std::min(minY, cy - 1);
                maxY = std::max(maxY, cy - 1);
                for (const auto& d : kDirs) {
                    const int nx = cx + d[0], ny = cy + d[1];
                    if (nx < 1 || nx > w || ny < 1 || ny > h)
                        continue;
                    const int nidx = ny * pw + nx;
                    if (!visited[nidx] && !isInk(nx, ny)) {
                        visited[nidx] = 1;
                        q.push_back(nidx);
                    }
                }
            }
            holes.push_back({minY, maxY + 1, maxY - minY + 1});
        }
    }
    return holes;
}

bool isZeroHole(const std::vector<HoleInfo>& holes, int height) {
    if (holes.size() != 1)
        return false;
    const auto& hole = holes[0];
    return hole.height >= height * 0.63 && hole.top <= height * 0.23 && hole.bottom >= height * 0.77;
}

// Lightweight structural fallback classifier for crisp white HUD digits 0..9 when OCR is absent.
int classifyDigitFallback(const std::vector<std::uint8_t>& ink, int w, int h) {
    if (w <= 12)
        return 1;
    const auto holes = findHoles(ink, w, h);
    if (holes.size() >= 2)
        return 8;
    if (holes.size() == 1) {
        if (isZeroHole(holes, h))
            return 0;
        const double centerY = 0.5 * (holes[0].top + holes[0].bottom) / h;
        // Distinguish 4, 6, 9 by hole vertical position and lower-left opening.
        if (centerY > 0.54)
            return 6;
        if (centerY < 0.44)
            return 9;
        return 4;
    }
    // 0-hole digits: 1, 2, 3, 4(open), 5, 7.
    // Check bottom bar density vs top bar density and left/right edge ink in upper/lower halves.
    auto density = [&](int x0, int y0, int x1, int y1) {
        int hits = 0, total = 0;
        for (int y = std::max(0, y0); y < std::min(h, y1); ++y)
            for (int x = std::max(0, x0); x < std::min(w, x1); ++x) {
                hits += ink[static_cast<std::size_t>(y) * w + x] != 0;
                ++total;
            }
        return total > 0 ? static_cast<double>(hits) / total : 0.0;
    };
    const double topBar = density(0, 0, w, h / 5);
    const double botBar = density(0, h - h / 5, w, h);
    const double upperLeft = density(0, h / 6, w / 3, h / 2);
    const double upperRight = density(w - w / 3, h / 6, w, h / 2);
    const double lowerLeft = density(0, h / 2, w / 3, h - h / 6);
    const double lowerRight = density(w - w / 3, h / 2, w, h - h / 6);
    if (topBar > 0.45 && botBar < 0.25)
        return 7;
    if (upperLeft > upperRight + 0.12 && lowerRight > lowerLeft + 0.10)
        return 5;
    if (lowerLeft > lowerRight + 0.10 && upperRight > upperLeft + 0.10)
        return 2;
    if (upperRight > upperLeft + 0.15 && lowerRight > lowerLeft + 0.15)
        return 3;
    return 4;
}

std::optional<int> parseAmmoCount(const std::string& text, std::size_t expectedLen) {
    if (text.size() != expectedLen || text.empty() || text.size() > 2)
        return std::nullopt;
    int value = 0;
    for (char ch : text) {
        if (ch < '0' || ch > '9')
            return std::nullopt;
        value = value * 10 + (ch - '0');
    }
    if (value >= 1 && value <= 12)
        return value;
    return std::nullopt;
}
} // namespace

std::optional<int> readRubyAmmo(Reader& reader, const AmmoRecognizer& recognize) {
    const auto region = crop(reader, {1010, 545, kW, kH});
    if (!region)
        return std::nullopt;

    std::vector<std::uint8_t> white(static_cast<std::size_t>(kW) * kH, 0);
    for (int y = 0; y < kH; ++y) {
        for (int x = 0; x < kW; ++x) {
            const auto c = hsv(region(x, y));
            if (c.s <= 44 && c.v >= 211)
                white[static_cast<std::size_t>(y) * kW + x] = 1;
        }
    }

    std::vector<int> labels;
    std::vector<LabelStats> stats;
    labelComponents(white, labels, stats);

    auto countWhite = [&](int x0, int y0, int x1, int y1) {
        int n = 0;
        for (int y = std::max(0, y0); y < std::min(kH, y1); ++y)
            for (int x = std::max(0, x0); x < std::min(kW, x1); ++x)
                n += white[static_cast<std::size_t>(y) * kW + x] != 0;
        return n;
    };

    struct DigitRef {
        int id;
        LabelStats box;
    };
    std::vector<std::vector<DigitRef>> candidates;

    for (std::size_t gi = 0; gi < stats.size(); ++gi) {
        const auto& g = stats[gi];
        const int x = g.left, y = g.top, w = g.width(), h = g.height();
        if (!(w >= 21 && w <= 28 && h >= 18 && h <= 25 && g.area >= 160 && g.area <= 270))
            continue;
        if (x < 54 || y < 32 || x + 50 >= kW)
            continue;
        if (countWhite(x + 31, y - 5, x + 50, y + 9) < 17)
            continue;
        if (countWhite(x + 5, y - 28, x + 30, y - 13) < 13)
            continue;

        std::vector<DigitRef> digits;
        for (std::size_t di = 0; di < stats.size(); ++di) {
            const auto& d = stats[di];
            const int dw = d.width(), dh = d.height();
            if (d.left >= x - 53 && d.right <= x + 3 && d.bottom >= y - 1 && d.bottom <= y + 9 &&
                dw >= 5 && dw <= 26 && dh >= 25 && dh <= 33 && d.area >= (dw <= 12 ? 45 : 70)) {
                digits.push_back({static_cast<int>(di + 1), d});
            }
        }
        if (digits.size() == 1) {
            if (digits[0].box.left >= x - 29 && digits[0].box.left <= x - 12)
                candidates.push_back(std::move(digits));
            continue;
        }
        if (digits.size() != 2)
            continue;
        std::sort(digits.begin(), digits.end(),
                  [](const DigitRef& a, const DigitRef& b) { return a.box.left < b.box.left; });
        const auto& L = digits[0].box;
        const auto& R = digits[1].box;
        const int gap = R.left - L.right;
        if (L.width() <= 15 && std::abs(L.top - R.top) <= 4 && gap >= 0 && gap <= 8 &&
            R.left >= x - 25 && R.left <= x - 2) {
            candidates.push_back(std::move(digits));
        }
    }

    if (candidates.size() != 1)
        return std::nullopt;
    const auto& digits = candidates[0];
    int left = kW, top = kH, right = 0, bottom = 0;
    for (const auto& d : digits) {
        left = std::min(left, d.box.left);
        top = std::min(top, d.box.top);
        right = std::max(right, d.box.right);
        bottom = std::max(bottom, d.box.bottom);
    }
    const int gw = right - left, gh = bottom - top;
    std::vector<std::uint8_t> ink(static_cast<std::size_t>(gw) * gh, 0);
    for (int y = 0; y < gh; ++y) {
        for (int x = 0; x < gw; ++x) {
            const int lbl = labels[static_cast<std::size_t>(top + y) * kW + (left + x)];
            for (const auto& d : digits)
                if (lbl == d.id) {
                    ink[static_cast<std::size_t>(y) * gw + x] = 1;
                    break;
                }
        }
    }

    if (digits.size() == 1) {
        if (isZeroHole(findHoles(ink, gw, gh), gh))
            return 0;
    }

    if (recognize) {
        const int bw = gw + 10, bh = gh + 8;
        std::vector<std::uint32_t> padded(static_cast<std::size_t>(bw) * bh, 0xffffffffu);
        for (int y = 0; y < gh; ++y)
            for (int x = 0; x < gw; ++x)
                if (ink[static_cast<std::size_t>(y) * gw + x])
                    padded[static_cast<std::size_t>(y + 4) * bw + (x + 5)] = 0xff000000u;
        const Image glyphImg{padded.data(), bw, {0, 0, bw, bh}};
        const auto [text, confidence] = recognize(glyphImg);
        if (confidence >= 0.85f)
            return parseAmmoCount(text, digits.size());
        return std::nullopt;
    }

    // Fallback built-in structural classifier for 1..12 when no OCR recognizer is supplied.
    auto extractSingleInk = [&](const DigitRef& d) {
        const int dw = d.box.width(), dh = d.box.height();
        std::vector<std::uint8_t> single(static_cast<std::size_t>(dw) * dh, 0);
        for (int y = 0; y < dh; ++y)
            for (int x = 0; x < dw; ++x)
                if (labels[static_cast<std::size_t>(d.box.top + y) * kW + (d.box.left + x)] == d.id)
                    single[static_cast<std::size_t>(y) * dw + x] = 1;
        return single;
    };
    if (digits.size() == 1) {
        const int val = classifyDigitFallback(ink, gw, gh);
        return (val >= 1 && val <= 9) ? std::optional<int>{val} : std::nullopt;
    }
    // Two-digit ammo in 10..12 always starts with '1'.
    const int d0 = classifyDigitFallback(extractSingleInk(digits[0]), digits[0].box.width(), digits[0].box.height());
    const int d1 = classifyDigitFallback(extractSingleInk(digits[1]), digits[1].box.width(), digits[1].box.height());
    const int val = d0 * 10 + d1;
    if (val >= 10 && val <= 12)
        return val;
    return std::nullopt;
}

} // namespace lite::combat
