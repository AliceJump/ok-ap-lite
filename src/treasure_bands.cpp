#include "treasure.h"

#include <algorithm>
#include <cmath>

namespace lite {
namespace {

constexpr auto saturationDivisors() {
    // OpenCV's 8-bit BGR->HSV conversion uses a rounded 12-bit reciprocal.
    std::array<int, 256> table{};
    for (int i = 1; i < 256; ++i) table[i] = ((255 << 12) + i / 2) / i;
    return table;
}
constexpr auto saturationTable = saturationDivisors();

bool bandPixel(std::uint32_t pixel, const TreasureBandThresholds& thresholds) {
    const int r = (pixel >> 16) & 255, g = (pixel >> 8) & 255, b = pixel & 255;
    const int high = std::max({r, g, b});
    if (high < thresholds.minValue) return false;
    const int range = high - std::min({r, g, b});
    const int saturation = (range * saturationTable[high] + 2048) >> 12;
    return saturation <= thresholds.maxSaturation;
}

template<bool erode>
std::uint8_t morph(std::uint8_t left, std::uint8_t center, std::uint8_t right) {
    if constexpr (erode) return left & center & right;
    else return left | center | right;
}

template<bool erode>
void filter3x3(std::vector<std::uint8_t>& mask, std::vector<std::uint8_t>& horizontal,
               int width, int height) {
    for (int y = 0; y < height; ++y) {
        const auto* row = mask.data() + y * width;
        auto* out = horizontal.data() + y * width;
        for (int x = 0; x < width; ++x)
            out[x] = morph<erode>(row[std::max(0, x - 1)], row[x], row[std::min(width - 1, x + 1)]);
    }
    for (int y = 0; y < height; ++y) {
        const auto* top = horizontal.data() + std::max(0, y - 1) * width;
        const auto* row = horizontal.data() + y * width;
        const auto* bottom = horizontal.data() + std::min(height - 1, y + 1) * width;
        for (int x = 0; x < width; ++x) mask[y * width + x] = morph<erode>(top[x], row[x], bottom[x]);
    }
}

TreasureBandReason classify(Rect box, int roiWidth, const TreasureBandThresholds& t) {
    if (box.w * box.h < t.minArea) return TreasureBandReason::area;
    if (box.w > t.maxWidth) return TreasureBandReason::tooWide;
    if (box.h < t.minHeight) return TreasureBandReason::tooShort;
    if (box.h < t.minAspect * box.w) return TreasureBandReason::notVertical;
    if (box.x <= t.edgeMargin || box.x + box.w >= roiWidth - t.edgeMargin) return TreasureBandReason::onEdge;
    return TreasureBandReason::matched;
}

} // namespace

void TreasureBandDetector::openMask(Image roi, const TreasureBandThresholds& t) {
    mask_.clear();
    if (!roi || roi.rect.w <= 0 || roi.rect.h <= 0 || roi.stride < roi.rect.w) return;
    const int w = roi.rect.w, h = roi.rect.h;
    mask_.resize(std::size_t(w) * h);
    scratch_.resize(mask_.size());
    for (int y = 0; y < h; ++y) {
        const auto* row = roi.pixels + y * roi.stride;
        for (int x = 0; x < w; ++x) mask_[y * w + x] = bandPixel(row[x], t);
    }
    filter3x3<true>(mask_, scratch_, w, h);
    filter3x3<false>(mask_, scratch_, w, h);
}

double TreasureBandDetector::presence(Image box, const TreasureBandThresholds& thresholds) {
    openMask(box, thresholds);
    if (mask_.empty()) return 0;
    const auto count = std::count(mask_.begin(), mask_.end(), std::uint8_t{1});
    return std::nearbyint(10000.0 * count / mask_.size()) / 10000.0;
}

std::vector<TreasureBand> TreasureBandDetector::analyze(Image roi, const TreasureBandThresholds& thresholds) {
    openMask(roi, thresholds);
    if (std::find(mask_.begin(), mask_.end(), std::uint8_t{1}) == mask_.end()) return {};
    const int w = roi.rect.w, h = roi.rect.h;

    // RETR_EXTERNAL ignores foreground islands inside a closed contour.
    // A contour is external if it touches the frame or the 4-connected
    // background reached from its edge. Foreground connectivity is 8-way.
    frontier_.clear();
    auto exterior = [&](int index) {
        if (mask_[index] == 0) {
            mask_[index] = 2;
            frontier_.push_back(index);
        }
    };
    for (int x = 0; x < w; ++x) { exterior(x); exterior((h - 1) * w + x); }
    for (int y = 0; y < h; ++y) { exterior(y * w); exterior(y * w + w - 1); }
    while (!frontier_.empty()) {
        const int i = frontier_.back();
        frontier_.pop_back();
        const int x = i % w, y = i / w;
        if (x > 0) exterior(i - 1);
        if (x + 1 < w) exterior(i + 1);
        if (y > 0) exterior(i - w);
        if (y + 1 < h) exterior(i + w);
    }

    std::vector<TreasureBand> result;
    for (int first = 0; first < w * h; ++first) {
        if (mask_[first] != 1) continue;
        mask_[first] = 3;
        frontier_.push_back(first);
        int left = first % w, right = left, top = first / w, bottom = top;
        bool external = false;
        while (!frontier_.empty()) {
            const int i = frontier_.back();
            frontier_.pop_back();
            const int x = i % w, y = i / w;
            left = std::min(left, x);
            right = std::max(right, x);
            top = std::min(top, y);
            bottom = std::max(bottom, y);
            if (!x || !y || x == w - 1 || y == h - 1) external = true;
            for (int ny = std::max(0, y - 1); ny <= std::min(h - 1, y + 1); ++ny) {
                for (int nx = std::max(0, x - 1); nx <= std::min(w - 1, x + 1); ++nx) {
                    const int j = ny * w + nx;
                    if (mask_[j] == 2 && (nx == x || ny == y)) external = true;
                    if (mask_[j] != 1) continue;
                    mask_[j] = 3;
                    frontier_.push_back(j);
                }
            }
        }
        if (!external) continue;
        Rect box{left, top, right - left + 1, bottom - top + 1};
        const auto reason = classify(box, w, thresholds);
        box.x += roi.rect.x;
        box.y += roi.rect.y;
        double confidence = 0;
        if (reason == TreasureBandReason::matched) {
            const double aspectScore = std::min(1.0, box.h / (4.0 * box.w));
            const double heightScore = std::min(1.0, box.h / 80.0);
            confidence = std::nearbyint((0.5 + 0.25 * (aspectScore + heightScore)) * 10000.0) / 10000.0;
        }
        result.push_back({box, reason, confidence});
    }
    // findContours lists contours in reverse scan order. Keep its order for
    // equal-Y bands: it determines which overlapping band gets clicked first.
    std::reverse(result.begin(), result.end());
    std::stable_sort(result.begin(), result.end(), [](const TreasureBand& a, const TreasureBand& b) {
        return a.box.y < b.box.y;
    });
    return result;
}

} // namespace lite
