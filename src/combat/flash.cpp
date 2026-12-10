#include "flash.h"
#include "image_util.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace lite::combat {
namespace {
using namespace image;

constexpr int kW = 960;
constexpr int kH = 540;
constexpr std::size_t kPixels = static_cast<std::size_t>(kW) * kH;

void dilateHorizontal(const std::vector<std::uint8_t>& src, std::vector<std::uint8_t>& dst, int half) {
    dst.resize(kPixels);
    for (int y = 0; y < kH; ++y) {
        const auto* row = src.data() + static_cast<std::size_t>(y) * kW;
        auto* out = dst.data() + static_cast<std::size_t>(y) * kW;
        int count = 0;
        const int initEnd = std::min(kW - 1, half);
        for (int x = 0; x <= initEnd; ++x)
            count += row[x] != 0;
        for (int x = 0; x < kW; ++x) {
            out[x] = count > 0 ? 1 : 0;
            const int leave = x - half;
            if (leave >= 0)
                count -= row[leave] != 0;
            const int enter = x + half + 1;
            if (enter < kW)
                count += row[enter] != 0;
        }
    }
}

void erodeHorizontal(const std::vector<std::uint8_t>& src, std::vector<std::uint8_t>& dst, int half) {
    dst.resize(kPixels);
    for (int y = 0; y < kH; ++y) {
        const auto* row = src.data() + static_cast<std::size_t>(y) * kW;
        auto* out = dst.data() + static_cast<std::size_t>(y) * kW;
        int zeros = 0;
        const int initEnd = std::min(kW - 1, half);
        for (int x = 0; x <= initEnd; ++x)
            zeros += row[x] == 0;
        for (int x = 0; x < kW; ++x) {
            out[x] = zeros == 0 ? 1 : 0;
            const int leave = x - half;
            if (leave >= 0)
                zeros -= row[leave] == 0;
            const int enter = x + half + 1;
            if (enter < kW)
                zeros += row[enter] == 0;
        }
    }
}

void dilateVertical(const std::vector<std::uint8_t>& src, std::vector<std::uint8_t>& dst, int half) {
    dst.resize(kPixels);
    std::vector<int> count(kW, 0);
    const int initEnd = std::min(kH - 1, half);
    for (int y = 0; y <= initEnd; ++y) {
        const auto* row = src.data() + static_cast<std::size_t>(y) * kW;
        for (int x = 0; x < kW; ++x)
            count[x] += row[x] != 0;
    }
    for (int y = 0; y < kH; ++y) {
        auto* out = dst.data() + static_cast<std::size_t>(y) * kW;
        for (int x = 0; x < kW; ++x)
            out[x] = count[x] > 0 ? 1 : 0;
        const int leave = y - half;
        if (leave >= 0) {
            const auto* row = src.data() + static_cast<std::size_t>(leave) * kW;
            for (int x = 0; x < kW; ++x)
                count[x] -= row[x] != 0;
        }
        const int enter = y + half + 1;
        if (enter < kH) {
            const auto* row = src.data() + static_cast<std::size_t>(enter) * kW;
            for (int x = 0; x < kW; ++x)
                count[x] += row[x] != 0;
        }
    }
}

void erodeVertical(const std::vector<std::uint8_t>& src, std::vector<std::uint8_t>& dst, int half) {
    dst.resize(kPixels);
    std::vector<int> zeros(kW, 0);
    const int initEnd = std::min(kH - 1, half);
    for (int y = 0; y <= initEnd; ++y) {
        const auto* row = src.data() + static_cast<std::size_t>(y) * kW;
        for (int x = 0; x < kW; ++x)
            zeros[x] += row[x] == 0;
    }
    for (int y = 0; y < kH; ++y) {
        auto* out = dst.data() + static_cast<std::size_t>(y) * kW;
        for (int x = 0; x < kW; ++x)
            out[x] = zeros[x] == 0 ? 1 : 0;
        const int leave = y - half;
        if (leave >= 0) {
            const auto* row = src.data() + static_cast<std::size_t>(leave) * kW;
            for (int x = 0; x < kW; ++x)
                zeros[x] -= row[x] == 0;
        }
        const int enter = y + half + 1;
        if (enter < kH) {
            const auto* row = src.data() + static_cast<std::size_t>(enter) * kW;
            for (int x = 0; x < kW; ++x)
                zeros[x] += row[x] == 0;
        }
    }
}

bool hasClippedYellowCross(const std::vector<std::uint8_t>& mask, int x, int y) {
    auto rowMax = [&](int col) -> int {
        const int y0 = std::max(0, y - 2), y1 = std::min(kH - 1, y + 2);
        for (int yy = y0; yy <= y1; ++yy)
            if (mask[static_cast<std::size_t>(yy) * kW + col])
                return 1;
        return 0;
    };
    auto colMax = [&](int row) -> int {
        const int x0 = std::max(0, x - 2), x1 = std::min(kW - 1, x + 2);
        for (int xx = x0; xx <= x1; ++xx)
            if (mask[static_cast<std::size_t>(row) * kW + xx])
                return 1;
        return 0;
    };

    struct ArmInfo {
        int len;
        int midSum;
        bool tailAny;
    };
    auto evalArm = [&](int len, auto at) -> ArmInfo {
        int sum = 0;
        const int stop = std::min(len, 63);
        for (int i = 23; i < stop; ++i)
            sum += at(i);
        bool tail = false;
        const int tailStart = std::max(0, len - 4);
        for (int i = tailStart; i < len; ++i)
            if (at(i)) {
                tail = true;
                break;
            }
        return {len, sum, tail};
    };

    const ArmInfo arms[4]{
        evalArm(x, [&](int i) { return rowMax(x - 1 - i); }),
        evalArm(kW - 1 - x, [&](int i) { return rowMax(x + 1 + i); }),
        evalArm(y, [&](int i) { return colMax(y - 1 - i); }),
        evalArm(kH - 1 - y, [&](int i) { return colMax(y + 1 + i); }),
    };
    int shortCount = 0;
    ArmInfo shortArm{};
    for (const auto& arm : arms) {
        if (arm.midSum < 28) {
            ++shortCount;
            shortArm = arm;
        }
    }
    if (shortCount == 0)
        return true;
    if (shortCount != 1)
        return false;
    return shortArm.len < 52 && (shortArm.len < 8 || shortArm.tailAny);
}

bool hasThinHorizontalArm(const std::vector<std::uint8_t>& mask, int x, int y) {
    const int top = std::max(0, y - 12);
    const int bottom = std::min(kH, y + 13);
    const int axisTop = std::max(0, y - 2);
    const int axisBottom = std::min(kH, y + 3);
    const std::pair<int, int> arms[2]{
        {std::max(0, x - 63), std::max(0, x - 23)},
        {std::min(kW, x + 24), std::min(kW, x + 64)},
    };
    for (auto [start, stop] : arms) {
        if (stop <= start)
            continue;
        int thinCols = 0;
        for (int col = start; col < stop; ++col) {
            bool onAxis = false;
            for (int row = axisTop; row < axisBottom; ++row) {
                if (mask[static_cast<std::size_t>(row) * kW + col]) {
                    onAxis = true;
                    break;
                }
            }
            if (!onAxis)
                continue;
            int colSum = 0;
            for (int row = top; row < bottom; ++row)
                colSum += mask[static_cast<std::size_t>(row) * kW + col] != 0;
            if (colSum <= 10)
                ++thinCols;
        }
        if (thinCols >= 12)
            return true;
    }
    return false;
}

bool hasThinVerticalArm(const std::vector<std::uint8_t>& mask, int x, int y) {
    const int left = std::max(0, x - 12);
    const int right = std::min(kW, x + 13);
    const int axisLeft = std::max(0, x - 2);
    const int axisRight = std::min(kW, x + 3);
    const std::pair<int, int> arms[2]{
        {std::max(0, y - 63), std::max(0, y - 23)},
        {std::min(kH, y + 24), std::min(kH, y + 64)},
    };
    for (auto [start, stop] : arms) {
        if (stop <= start)
            continue;
        int thinRows = 0;
        for (int row = start; row < stop; ++row) {
            const auto* rptr = mask.data() + static_cast<std::size_t>(row) * kW;
            bool onAxis = false;
            for (int col = axisLeft; col < axisRight; ++col) {
                if (rptr[col]) {
                    onAxis = true;
                    break;
                }
            }
            if (!onAxis)
                continue;
            int rowSum = 0;
            for (int col = left; col < right; ++col)
                rowSum += rptr[col] != 0;
            if (rowSum <= 10)
                ++thinRows;
        }
        if (thinRows >= 12)
            return true;
    }
    return false;
}

struct CenterBounds {
    bool active{};
    int xMin{}, xMax{}, yMin{}, yMax{};
};

bool hasCross(const std::vector<std::uint8_t>& mask, const std::vector<std::uint8_t>& brightness,
              bool allowClipped, CenterBounds bounds) {
    std::vector<std::uint8_t> tmp1, tmp2, horiz, vert, hDil, vDil;
    // Horizontal: close(1x9) then open(1x67)
    dilateHorizontal(mask, tmp1, 4);
    erodeHorizontal(tmp1, tmp2, 4);
    erodeHorizontal(tmp2, tmp1, 33);
    dilateHorizontal(tmp1, horiz, 33);
    // Vertical: close(9x1) then open(65x1)
    dilateVertical(mask, tmp1, 4);
    erodeVertical(tmp1, tmp2, 4);
    erodeVertical(tmp2, tmp1, 32);
    dilateVertical(tmp1, vert, 32);
    // 5x5 box dilate of each, then intersect
    dilateHorizontal(horiz, tmp1, 2);
    dilateVertical(tmp1, hDil, 2);
    dilateHorizontal(vert, tmp1, 2);
    dilateVertical(tmp1, vDil, 2);

    bool found = false;
    components(
        kW, kH,
        [&](int x, int y) {
            const std::size_t idx = static_cast<std::size_t>(y) * kW + x;
            return hDil[idx] && vDil[idx];
        },
        [&](const Component& c) {
            if (found || c.area <= 0)
                return;
            const int x = nearest(static_cast<double>(c.sumX) / c.area);
            const int y = nearest(static_cast<double>(c.sumY) / c.area);
            if (bounds.active && !(x >= bounds.xMin && x < bounds.xMax && y >= bounds.yMin && y < bounds.yMax))
                return;
            std::uint8_t maxV = 0;
            const int by0 = std::max(0, y - 8), by1 = std::min(kH - 1, y + 8);
            const int bx0 = std::max(0, x - 8), bx1 = std::min(kW - 1, x + 8);
            for (int yy = by0; yy <= by1; ++yy) {
                const auto* row = brightness.data() + static_cast<std::size_t>(yy) * kW;
                for (int xx = bx0; xx <= bx1; ++xx)
                    if (row[xx] > maxV)
                        maxV = row[xx];
            }
            if (maxV < 240)
                return;
            if (x >= 64 && x < kW - 64 && y >= 64 && y < kH - 64) {
                int leftSum = 0, rightSum = 0, upSum = 0, downSum = 0;
                for (int dx = 0; dx < 40; ++dx) {
                    bool hitL = false, hitR = false;
                    for (int dy = -2; dy <= 2; ++dy) {
                        const auto* row = mask.data() + static_cast<std::size_t>(y + dy) * kW;
                        hitL |= row[x - 64 + dx] != 0;
                        hitR |= row[x + 24 + dx] != 0;
                    }
                    leftSum += hitL;
                    rightSum += hitR;
                }
                for (int dy = 0; dy < 40; ++dy) {
                    bool hitU = false, hitD = false;
                    const auto* rowU = mask.data() + static_cast<std::size_t>(y - 64 + dy) * kW;
                    const auto* rowD = mask.data() + static_cast<std::size_t>(y + 24 + dy) * kW;
                    for (int dx = -2; dx <= 2; ++dx) {
                        hitU |= rowU[x + dx] != 0;
                        hitD |= rowD[x + dx] != 0;
                    }
                    upSum += hitU;
                    downSum += hitD;
                }
                if (std::min({leftSum, rightSum, upSum, downSum}) < 28)
                    return;
            } else if (!(allowClipped && hasClippedYellowCross(mask, x, y))) {
                return;
            }
            if (hasThinHorizontalArm(mask, x, y) && hasThinVerticalArm(mask, x, y))
                found = true;
        });
    return found;
}
} // namespace

FlashColor readCombatFlash(Reader& reader) {
    const auto frame = crop(reader, {0, 0, 1920, 1080});
    if (!frame)
        return FlashColor::none;
    std::vector<std::uint8_t> red(kPixels, 0);
    std::vector<std::uint8_t> yellow(kPixels, 0);
    std::vector<std::uint8_t> brightness(kPixels, 0);
    int redPixels = 0, yellowPixels = 0;
    for (int y = 0; y < kH; ++y) {
        const auto* r0 = frame.src.pixels + static_cast<std::size_t>(2 * y) * frame.src.stride;
        const auto* r1 = r0 + frame.src.stride;
        const std::size_t rowOff = static_cast<std::size_t>(y) * kW;
        for (int x = 0; x < kW; ++x) {
            const auto p0 = r0[2 * x], p1 = r0[2 * x + 1], p2 = r1[2 * x], p3 = r1[2 * x + 1];
            const unsigned R = (r(p0) + r(p1) + r(p2) + r(p3) + 2) >> 2;
            const unsigned G = (g(p0) + g(p1) + g(p2) + g(p3) + 2) >> 2;
            const unsigned B = (b(p0) + b(p1) + b(p2) + b(p3) + 2) >> 2;
            const auto c = hsv(0xff000000u | (R << 16) | (G << 8) | B);
            brightness[rowOff + x] = static_cast<std::uint8_t>(c.v);
            if ((c.h <= 12 || c.h >= 166) && c.s >= 58 && c.v >= 150) {
                red[rowOff + x] = 1;
                ++redPixels;
            }
            if (c.h >= 12 && c.h <= 39 && c.s >= 30 && c.v >= 151) {
                yellow[rowOff + x] = 1;
                ++yellowPixels;
            }
        }
    }
    if (redPixels >= 120 && hasCross(red, brightness, false, {true, 112, 851, 65, 485}))
        return FlashColor::red;
    if (yellowPixels >= 100 && hasCross(yellow, brightness, true, {}))
        return FlashColor::yellow;
    return FlashColor::none;
}

FlashResponse::FlashResponse(int hz) { setHz(hz); }

void FlashResponse::setHz(int hz) {
    hz_ = std::clamp(hz, 1, 120);
    intervalMs_ = std::max<std::int64_t>(1, 1000 / hz_);
    windowMs_ = std::max<std::int64_t>(200, (intervalMs_ * 3 + 1) / 2);
}

void FlashResponse::resetConfirmation() { confirmed_ = false; }

void FlashResponse::reset() {
    sampledAt_ = -1000000000;
    color_ = FlashColor::none;
    seenAt_ = -1000000000;
    confirmed_ = false;
}

FlashColor FlashResponse::observe(FlashColor color, std::int64_t nowMs) {
    if (nowMs - sampledAt_ < intervalMs_)
        return FlashColor::none;
    sampledAt_ = nowMs;
    if (color == FlashColor::none) {
        if (nowMs - seenAt_ > windowMs_) {
            color_ = FlashColor::none;
            confirmed_ = false;
        }
        return FlashColor::none;
    }
    if (color != color_ || nowMs - seenAt_ > windowMs_) {
        color_ = color;
        confirmed_ = false;
    }
    seenAt_ = nowMs;
    if (confirmed_)
        return FlashColor::none;
    confirmed_ = true;
    return color;
}

} // namespace lite::combat
