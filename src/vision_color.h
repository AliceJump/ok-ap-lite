#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace lite::color {
inline int r(unsigned p) { return (p >> 16) & 255; }
inline int g(unsigned p) { return (p >> 8) & 255; }
inline int b(unsigned p) { return p & 255; }
inline int dark(unsigned p) { return std::min({r(p), g(p), b(p)}); }
inline int bright(unsigned p) { return std::max({r(p), g(p), b(p)}); }
inline int gray(unsigned p) { return (4899 * r(p) + 9617 * g(p) + 1868 * b(p) + 8192) >> 14; }
inline int nearest(double n) { return static_cast<int>(std::nearbyint(n)); }
inline constexpr double pi = 3.14159265358979323846;

struct HSV {
    int h, s, v;
};
inline HSV hsv(unsigned p) {
    // Integer tables reproduce OpenCV's 8-bit BGR->HSV division/rounding.
    struct Divisors {
        std::array<int, 256> sat{}, hue{};
        Divisors() {
            for (int i = 1; i < 256; ++i) {
                sat[i] = nearest(255.0 * 4096 / i);
                hue[i] = nearest(180.0 * 4096 / (6 * i));
            }
        }
    };
    static const Divisors div;
    const int v = bright(p), d = v - dark(p);
    const int base = v == r(p) ? g(p) - b(p) : v == g(p) ? b(p) - r(p) + 2 * d : r(p) - g(p) + 4 * d;
    int h = (base * div.hue[d] + 2048) >> 12;
    return {h < 0 ? h + 180 : h, (d * div.sat[v] + 2048) >> 12, v};
}

} // namespace lite::color
