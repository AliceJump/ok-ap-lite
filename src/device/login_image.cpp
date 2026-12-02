#include "login_image.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace lite::device {
namespace {
struct Marker {
    Rect box;
    const unsigned char* rgb;
    const unsigned char* inverseWhite;
};
#include "login_markers.inc"

Rect searchArea(const Marker& marker) {
    const auto b = marker.box;
    return {b.x - 4, b.y - 2, b.w + 8, b.h + 4};
}

// RGB TM_CCOEFF_NORMED subtracts a separate mean per channel. A binary
// template mask excludes both reference and source pixels at that location.
std::optional<Rect> match(Image patch, const Marker& marker, bool masked) {
    const int w = marker.box.w, h = marker.box.h;
    if (!patch || patch.stride < patch.rect.w || patch.rect.w < w || patch.rect.h < h) return {};
    const auto* mask = masked ? marker.inverseWhite : nullptr;
    int count = 0;
    std::array<int, 3> ref{};
    std::int64_t squares = 0;
    for (int i = 0; i < w * h; ++i) {
        if (mask && !mask[i]) continue;
        ++count;
        for (int c = 0; c < 3; ++c) {
            const int v = marker.rgb[3 * i + c];
            ref[c] += v;
            squares += v * v;
        }
    }
    const double refEnergy =
        count * double(squares) - double(ref[0]) * ref[0] - double(ref[1]) * ref[1] - double(ref[2]) * ref[2];
    if (refEnergy <= 0) return {};
    double best = .8 * .8;
    std::optional<Rect> hit;
    for (int top = 0; top + h <= patch.rect.h; ++top)
        for (int left = 0; left + w <= patch.rect.w; ++left) {
            std::array<int, 3> sums{};
            std::int64_t energy = 0, dot = 0;
            for (int y = 0; y < h; ++y) {
                const auto* row = patch.pixels + (top + y) * patch.stride + left;
                for (int x = 0; x < w; ++x) {
                    const int i = y * w + x;
                    if (mask && !mask[i]) continue;
                    const auto color = row[x];
                    for (int c = 0; c < 3; ++c) {
                        const int v = (color >> (16 - c * 8)) & 255;
                        sums[c] += v;
                        energy += v * v;
                        dot += v * marker.rgb[i * 3 + c];
                    }
                }
            }
            double source = count * double(energy), covariance = count * double(dot);
            for (int c = 0; c < 3; ++c) {
                source -= double(sums[c]) * sums[c];
                covariance -= double(sums[c]) * ref[c];
            }
            if (source <= 0 || covariance <= 0) continue;
            const double score = covariance * covariance / (source * refEnergy);
            if (score >= best && (!hit || score > best)) {
                hit = Rect{patch.rect.x + left, patch.rect.y + top, w, h};
                if (score >= 1. - 1e-12) return hit;
                best = score;
            }
        }
    return hit;
}

Image region(const Image& src, Rect area, std::vector<std::uint32_t>& normalized) {
    if (src.rect.w == 1920 && src.rect.h == 1080)
        return {src.pixels + area.y * src.stride + area.x, src.stride, area};
    normalized.resize(std::size_t(area.w) * area.h);
    const double sx = src.rect.w / 1920.0, sy = src.rect.h / 1080.0;
    for (int row = 0; row < area.h; ++row)
        for (int col = 0; col < area.w; ++col) {
            const double x = std::clamp((area.x + col + .5) * sx - .5, 0., double(src.rect.w - 1));
            const double y = std::clamp((area.y + row + .5) * sy - .5, 0., double(src.rect.h - 1));
            const int x0 = int(x), y0 = int(y), x1 = std::min(x0 + 1, src.rect.w - 1),
                      y1 = std::min(y0 + 1, src.rect.h - 1);
            const double fx = x - x0, fy = y - y0;
            std::uint32_t rgb{};
            for (unsigned shift : {0u, 8u, 16u}) {
                auto v = [&](int px, int py) { return double((src.at(px, py) >> shift) & 255); };
                const double top = v(x0, y0) * (1 - fx) + v(x1, y0) * fx,
                             bottom = v(x0, y1) * (1 - fx) + v(x1, y1) * fx;
                rgb |= static_cast<std::uint32_t>(std::lround(top * (1 - fy) + bottom * fy)) << shift;
            }
            normalized[row * area.w + col] = rgb;
        }
    return {normalized.data(), area.w, area};
}
std::optional<Rect> readMarker(Reader& reader, const Marker& marker, bool* captured) {
    const auto roi = searchArea(marker);
    const auto patch = reader.read(roi);
    const bool complete = patch && patch.rect.x == roi.x && patch.rect.y == roi.y && patch.rect.w == roi.w &&
                          patch.rect.h == roi.h && patch.stride >= roi.w;
    if (captured) *captured = complete;
    return complete ? match(patch, marker, false) : std::nullopt;
}
} // namespace
bool loginPageVisible(Reader& reader, bool* captured) { return readMarker(reader, login_out, captured).has_value(); }
std::optional<Rect> findAccountSwitch(Reader& reader) { return readMarker(reader, account_switch, nullptr); }

bool maskLoginPanel(const Image& image) {
    if (!image || image.rect.x || image.rect.y || image.stride < image.rect.w || image.rect.w < 1 || image.rect.h < 1)
        return true;
    std::vector<std::uint32_t> normalized;
    for (const Marker* m : {&account_switch, &login_in, &login_out})
        if (match(region(image, searchArea(*m), normalized), *m, m == &login_out)) return true;
    return false;
}
} // namespace lite::device
