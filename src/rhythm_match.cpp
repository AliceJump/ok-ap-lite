#include "rhythm_match.h"

#include <algorithm>
#include <cmath>

namespace lite::rhythm {
namespace {
using Complex = std::complex<float>;
constexpr int tileW = 256, tileH = 128, tileArea = tileW * tileH;

template<int N>
class Fourier {
public:
    Fourier() {
        for (int i = 0, j = 0; i < N; ++i) {
            reversed_[i] = j;
            for (int bit = N / 2; bit && !((j ^= bit) & bit); bit /= 2) {}
        }
        for (int i = 0; i < N / 2; ++i) {
            const double phase = -6.28318530717958647692 * i / N;
            roots_[i] = {static_cast<float>(std::cos(phase)), static_cast<float>(std::sin(phase))};
        }
    }
    void apply(Complex* line) const {
        for (int i = 0; i < N; ++i) if (i < reversed_[i]) std::swap(line[i], line[reversed_[i]]);
        for (int size = 2; size <= N; size *= 2) {
            for (int block = 0; block < N; block += size) {
                for (int j = 0; j < size / 2; ++j) {
                    const auto even = line[block + j];
                    const auto odd = roots_[j * (N / size)] * line[block + j + size / 2];
                    line[block + j] = even + odd;
                    line[block + j + size / 2] = even - odd;
                }
            }
        }
    }
private:
    std::array<int, N> reversed_{};
    std::array<Complex, N / 2> roots_{};
};

void transform(std::vector<Complex>& tile) {
    static const Fourier<tileW> rows;
    static const Fourier<tileH> columns;
    for (int y = 0; y < tileH; ++y) rows.apply(tile.data() + tileW * y);
    std::array<Complex, tileH> column;
    for (int x = 0; x < tileW; ++x) {
        for (int y = 0; y < tileH; ++y) column[y] = tile[y * tileW + x];
        columns.apply(column.data());
        for (int y = 0; y < tileH; ++y) tile[y * tileW + x] = column[y];
    }
}

int reflect101(int x, int size) {
    if (x < 0) return -x;
    if (x >= size) return 2 * size - x - 2;
    return x;
}
} // namespace

std::vector<float> highPass(const std::vector<unsigned char>& gray, int width, int height) {
    // GaussianBlur(float, sigma=4) uses a 33-tap separable Gaussian with
    // REFLECT_101 borders.
    static constexpr int radius = 16;
    static const auto weights = [] {
        std::array<float, 2 * radius + 1> w{};
        double total = 0;
        for (int k = -radius; k <= radius; ++k) total += std::exp(-k*k / 32.);
        for (int k = -radius; k <= radius; ++k) w[k+radius] = static_cast<float>(std::exp(-k*k / 32.) / total);
        return w;
    }();
    std::vector<float> temp(gray.size()), high(gray.size());
    for (int y = 0; y < height; ++y) {
        const auto* source = gray.data() + y * width;
        float* dest = temp.data() + y * width;
        for (int k = -radius; k <= radius; ++k) {
            const float weight = weights[k+radius];
            const int begin = std::max(0,-k), end = std::min(width,width-k);
            for (int x = 0; x < begin; ++x) dest[x] += source[reflect101(x+k,width)] * weight;
            for (int x = begin; x < end; ++x) dest[x] += source[x+k] * weight;
            for (int x = end; x < width; ++x) dest[x] += source[reflect101(x+k,width)] * weight;
        }
    }
    for (int y = 0; y < height; ++y) {
        float* dst = high.data() + y * width;
        for (int k = -radius; k <= radius; ++k) {
            const float* row = temp.data() + reflect101(y+k,height) * width;
            const float weight = weights[k+radius];
            for (int x = 0; x < width; ++x) dst[x] += row[x] * weight;
        }
        for (int x = 0; x < width; ++x) dst[x] = gray[y*width+x] - dst[x];
    }
    return high;
}

void learnGlyph(Glyph& glyph, const std::vector<float>& high, int width, int x, int y) {
    double mean = 0, sum2 = 0;
    for (int dy = 0; dy < glyphSize; ++dy) for (int dx = 0; dx < glyphSize; ++dx)
        mean += high[(y+dy)*width+x+dx];
    mean /= glyphSize * glyphSize;
    std::vector<Complex> tile(tileArea);
    for (int dy = 0; dy < glyphSize; ++dy) {
        for (int dx = 0; dx < glyphSize; ++dx) {
            const double sample = high[(y+dy)*width+x+dx] - mean;
            sum2 += sample * sample;
            tile[dy*tileW+dx] = static_cast<float>(sample);
        }
    }
    if (sum2 <= 1.e-8) return;
    transform(tile);
    glyph.norm = static_cast<float>(std::sqrt(sum2));
    glyph.spectrum = std::move(tile);
}

std::array<std::vector<float>, 3> matchGlyphs(const GlyphSet& glyphs, const std::vector<float>& high,
                                             int width, int height) {
    const int validW = width - glyphSize + 1, validH = height - glyphSize + 1;
    std::array<std::vector<float>, 3> scores;
    if (std::none_of(glyphs.begin(),glyphs.end(),[](const Glyph& g) { return g.norm > 0; })) return scores;
    for (unsigned i = 0; i < scores.size(); ++i)
        if (glyphs[i].norm > 0) scores[i].resize(validW * validH);
    std::vector<float> inverseNorm(validW * validH);
    std::vector<double> sums(width), squares(width);
    auto addRow = [&](int y, double sign) {
        for (int x = 0; x < width; ++x) {
            const double v = high[y*width+x];
            sums[x] += v * sign;
            squares[x] += v * v * sign;
        }
    };
    for (int y = 0; y < glyphSize; ++y) addRow(y, 1);
    for (int y = 0; y < validH; ++y) {
        if (y) { addRow(y-1,-1); addRow(y+glyphSize-1,1); }
        double sum = 0, sum2 = 0;
        for (int x = 0; x < glyphSize; ++x) { sum += sums[x]; sum2 += squares[x]; }
        for (int x = 0; x < validW; ++x) {
            if (x) { sum += sums[x+glyphSize-1]-sums[x-1]; sum2 += squares[x+glyphSize-1]-squares[x-1]; }
            const double variance = sum2 - sum*sum/(glyphSize*glyphSize);
            if (variance > 1.e-5) inverseNorm[y*validW+x] = static_cast<float>(1./std::sqrt(variance));
        }
    }
    std::vector<Complex> tile(tileArea), corr(tileArea);
    constexpr int stepX = tileW - glyphSize + 1, stepY = tileH - glyphSize + 1;
    for (int y = 0; y < validH; y += stepY) for (int x = 0; x < validW; x += stepX) {
        std::fill(tile.begin(),tile.end(),Complex{});
        const int h = std::min(tileH,height-y), w = std::min(tileW,width-x);
        for (int dy = 0; dy < h; ++dy)
            std::copy_n(high.data()+(y+dy)*width+x,w,tile.data()+dy*tileW);
        transform(tile);
        for (unsigned g = 0; g < glyphs.size(); ++g) if (!scores[g].empty()) {
            for (int i = 0; i < tileArea; ++i) corr[i] = std::conj(tile[i]) * glyphs[g].spectrum[i];
            transform(corr); // real part of inverse(FFT(image) * conj(FFT(glyph)))
            const float factor = 1.f / (tileArea * glyphs[g].norm);
            for (int dy = 0; dy < std::min(stepY,validH-y); ++dy)
                for (int dx = 0; dx < std::min(stepX,validW-x); ++dx) {
                    const int j = (y+dy)*validW+x+dx;
                    scores[g][j] = corr[dy*tileW+dx].real() * factor * inverseNorm[j];
                }
        }
    }
    return scores;
}

} // namespace lite::rhythm
