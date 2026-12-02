#include "text_button.h"
#include "vision_color.h"
#include <vector>

namespace lite {
namespace {
enum Pixel : unsigned char { other = 0, text = 1, backdrop = 2 };
bool inRange(color::HSV c, const HsvRange& t) {
    return c.h >= t.hLow && c.s >= t.sLow && c.v >= t.vLow && c.h <= t.hHigh && c.s <= t.sHigh && c.v <= t.vHigh;
}
unsigned char classify(unsigned p, const TextButtonStyle& style) {
    const int v = color::bright(p);
    const bool maybeText = v >= style.text.vLow && v <= style.text.vHigh;
    const bool maybeBackground = style.minBackdrop > 0 && v >= style.backdrop.vLow && v <= style.backdrop.vHigh;
    if (!maybeText && !maybeBackground)
        return other;
    const auto c = color::hsv(p);
    return (maybeText && inRange(c, style.text) ? text : 0) |
           (maybeBackground && inRange(c, style.backdrop) ? backdrop : 0);
}
void closeTextGaps(unsigned char* row, int width) {
    int previous = -1;
    for (int x = 0; x < width; ++x)
        if (row[x] & text) {
            if (previous < 0 && x == 1)
                row[0] |= text;
            if (previous >= 0 && x - previous <= 3)
                for (int i = previous + 1; i < x; ++i)
                    row[i] |= text;
            previous = x;
        }
    if (previous == width - 2)
        row[width - 1] |= text;
}
void closeMask(unsigned char* mask, int w, int h, int halfX, int halfY) {
    if (!halfY) {
        if (halfX)
            for (int y = 0; y < h; ++y)
                closeTextGaps(mask + w * y, w);
        return;
    }
    // Rectangular closing, with OpenCV's neutral dilation/erosion border.
    std::vector<unsigned char> expanded(w * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            bool found = false;
            for (int yy = std::max(0, y - halfY); yy <= std::min(h - 1, y + halfY) && !found; ++yy)
                for (int xx = std::max(0, x - halfX); xx <= std::min(w - 1, x + halfX); ++xx)
                    if (mask[yy * w + xx] & text) {
                        found = true;
                        break;
                    }
            expanded[y * w + x] = found;
        }
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            bool filled = true;
            for (int yy = std::max(0, y - halfY); yy <= std::min(h - 1, y + halfY) && filled; ++yy)
                for (int xx = std::max(0, x - halfX); xx <= std::min(w - 1, x + halfX); ++xx)
                    if (!expanded[yy * w + xx]) {
                        filled = false;
                        break;
                    }
            if (filled)
                mask[y * w + x] |= text;
        }
}
} // namespace
std::optional<Point> findTextButton(Reader& reader, Rect box, const TextButtonStyle& style) {
    if (box.w < 6 || box.h < 6 || box.x < 0 || box.y < 0 || box.w > 1920 - box.x || box.h > 1080 - box.y)
        return {};
    const Image img = reader.read(box);
    if (!img || img.stride < box.w || img.rect.x != box.x || img.rect.y != box.y || img.rect.w != box.w ||
        img.rect.h != box.h)
        return {};
    const int w = box.w, h = box.h, area = w * h;
    std::array<unsigned char, 430 * 56> scratch;
    std::vector<unsigned char> large;
    if (area > static_cast<int>(scratch.size()))
        large.resize(area);
    auto* mask = large.empty() ? scratch.data() : large.data();
    const int halfX = color::nearest(w * .01) > 1 ? 1 : 0, halfY = color::nearest(h * .02) > 1 ? 1 : 0;
    const int left = std::clamp(color::nearest(w * style.left), 0, w - 1),
              right = std::clamp(color::nearest(w * style.right), left + 1, w);
    const int top = color::nearest(h * .22), bottom = color::nearest(h * .80);
    const int centerW = right - left, centerH = bottom - top, minRow = std::max(3, color::nearest(centerW * .05));
    int total = 0, central = 0, background = 0, height = 0, bandTop = 0, run = 0;
    auto loadRow = [&](int y) {
        auto* row = mask + y * w;
        const auto* src = img.pixels + y * img.stride;
        for (int x = 0; x < w; ++x)
            row[x] = classify(src[x], style);
    };
    if (halfY) {
        for (int y = 0; y < h; ++y)
            loadRow(y);
        closeMask(mask, w, h, halfX, halfY);
    }
    for (int y = 0; y < h; ++y) {
        auto* row = mask + y * w;
        if (!halfY) {
            loadRow(y);
            if (halfX)
                closeTextGaps(row, w);
        }
        int inRow = 0;
        for (int x = 0; x < w; ++x) {
            if (row[x] & text) {
                ++total;
                inRow += x >= left && x < right && y >= top && y < bottom;
            } else if (row[x] & backdrop)
                ++background;
        }
        if (background + (h - y - 1) * w < (area - total) * style.minBackdrop)
            return {};
        central += inRow;
        run = inRow >= minRow ? run + 1 : 0;
        if (run > height) {
            height = run;
            bandTop = y - run + 1;
        }
    }
    if (central < std::max(30, color::nearest(centerW * centerH * .012)) || central < .55 * total ||
        height < std::max(5, color::nearest(centerH * .15)))
        return {};
    int bandLeft = right, bandRight = left;
    for (int x = left; x < right; ++x) {
        int hits = 0;
        for (int y = bandTop; y < bandTop + height && hits < 2; ++y)
            hits += (mask[y * w + x] & text) != 0;
        if (hits == 2) {
            bandLeft = std::min(bandLeft, x);
            bandRight = x + 1;
        }
    }
    const int width = bandRight - bandLeft;
    if (width < color::nearest(centerW * .20) || width < style.minAspect * height || width > 40 * height)
        return {};
    int count = 0;
    long long sumX = 0, sumY = 0;
    for (int y = bandTop; y < bandTop + height; ++y)
        for (int x = bandLeft; x < bandRight; ++x)
            if (mask[y * w + x] & text) {
                ++count;
                sumX += x;
                sumY += y;
            }
    const int bandArea = width * height;
    if (100 * count < 8 * bandArea || 100 * count > 90 * bandArea || count == 0)
        return {};
    if (std::abs(double(sumX) / (double(count) * w) - .5) > .20 ||
        std::abs(double(sumY) / (double(count) * h) - .5) > .28)
        return {};
    return Point{box.x + w / 2, box.y + h / 2};
}
} // namespace lite
