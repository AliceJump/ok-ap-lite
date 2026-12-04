#include "okap_ocr_simd.h"
#include <algorithm>
#include <cstddef>
#include <immintrin.h>

namespace lite::collection::engine {
namespace {

inline float hsum256(__m256 v) {
    __m128 hi = _mm256_extractf128_ps(v, 1);
    __m128 lo = _mm256_castps256_ps128(v);
    __m128 sum = _mm_add_ps(lo, hi);
    sum = _mm_add_ps(sum, _mm_movehl_ps(sum, sum));
    sum = _mm_add_ss(sum, _mm_shuffle_ps(sum, sum, 1));
    return _mm_cvtss_f32(sum);
}

} // namespace

void gemmRowQ8Range_avx2(int rows, int cols, int k, const float* a, const std::int8_t* qB, const float* scalesB,
                         const float* bias, float* c, int colStart, int colEnd) {
    if (rows <= 0 || colStart >= colEnd)
        return;
    const int mTile = (std::ptrdiff_t(rows) * k <= 16384) ? rows : 32;
    for (int m0 = 0; m0 < rows; m0 += mTile) {
        const int m1 = std::min(rows, m0 + mTile);
        int n = colStart;
        for (; n + 3 < colEnd; n += 4) {
            const float s0 = scalesB[n], s1 = scalesB[n + 1], s2 = scalesB[n + 2], s3 = scalesB[n + 3];
            const float bias0 = bias ? bias[n] : 0.f;
            const float bias1 = bias ? bias[n + 1] : 0.f;
            const float bias2 = bias ? bias[n + 2] : 0.f;
            const float bias3 = bias ? bias[n + 3] : 0.f;
            const std::int8_t* b0 = qB + std::ptrdiff_t(n) * k;
            const std::int8_t* b1 = qB + std::ptrdiff_t(n + 1) * k;
            const std::int8_t* b2 = qB + std::ptrdiff_t(n + 2) * k;
            const std::int8_t* b3 = qB + std::ptrdiff_t(n + 3) * k;
            for (int m = m0; m < m1; ++m) {
                const float* aRow = a + std::ptrdiff_t(m) * k;
                float* cRow = c + std::ptrdiff_t(m) * cols;
                __m256 acc0 = _mm256_setzero_ps(), acc1 = _mm256_setzero_ps();
                __m256 acc2 = _mm256_setzero_ps(), acc3 = _mm256_setzero_ps();
                int i = 0;
                for (; i + 7 < k; i += 8) {
                    __m256 va = _mm256_loadu_ps(aRow + i);
                    __m256i q0 = _mm256_cvtepi8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(b0 + i)));
                    __m256i q1 = _mm256_cvtepi8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(b1 + i)));
                    __m256i q2 = _mm256_cvtepi8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(b2 + i)));
                    __m256i q3 = _mm256_cvtepi8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(b3 + i)));
                    acc0 = _mm256_fmadd_ps(va, _mm256_cvtepi32_ps(q0), acc0);
                    acc1 = _mm256_fmadd_ps(va, _mm256_cvtepi32_ps(q1), acc1);
                    acc2 = _mm256_fmadd_ps(va, _mm256_cvtepi32_ps(q2), acc2);
                    acc3 = _mm256_fmadd_ps(va, _mm256_cvtepi32_ps(q3), acc3);
                }
                float d0 = hsum256(acc0), d1 = hsum256(acc1), d2 = hsum256(acc2), d3 = hsum256(acc3);
                for (; i < k; ++i) {
                    const float av = aRow[i];
                    d0 += av * b0[i];
                    d1 += av * b1[i];
                    d2 += av * b2[i];
                    d3 += av * b3[i];
                }
                cRow[n] = d0 * s0 + bias0;
                cRow[n + 1] = d1 * s1 + bias1;
                cRow[n + 2] = d2 * s2 + bias2;
                cRow[n + 3] = d3 * s3 + bias3;
            }
        }
        for (; n < colEnd; ++n) {
            const float s = scalesB[n];
            const float bn = bias ? bias[n] : 0.f;
            const std::int8_t* bRow = qB + std::ptrdiff_t(n) * k;
            for (int m = m0; m < m1; ++m) {
                const float* aRow = a + std::ptrdiff_t(m) * k;
                float* cRow = c + std::ptrdiff_t(m) * cols;
                __m256 acc = _mm256_setzero_ps();
                int i = 0;
                for (; i + 7 < k; i += 8) {
                    __m256 va = _mm256_loadu_ps(aRow + i);
                    __m256i qi = _mm256_cvtepi8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(bRow + i)));
                    acc = _mm256_fmadd_ps(va, _mm256_cvtepi32_ps(qi), acc);
                }
                float sum = hsum256(acc);
                for (; i < k; ++i)
                    sum += aRow[i] * bRow[i];
                cRow[n] = sum * s + bn;
            }
        }
    }
}

void gemm1x1Q8Range_avx2(int /*oc*/, int hw, int ic, const std::int8_t* qW, const float* scalesW, const float* x,
                         const float* bias, float* y, int ocStart, int ocEnd) {
    for (int p0 = 0; p0 < hw; p0 += 32) {
        if (p0 + 31 < hw) {
            int o = ocStart;
            for (; o + 1 < ocEnd; o += 2) {
                const std::int8_t* w0 = qW + std::ptrdiff_t(o) * ic;
                const std::int8_t* w1 = qW + std::ptrdiff_t(o + 1) * ic;
                __m256 a00 = _mm256_setzero_ps(), a01 = _mm256_setzero_ps();
                __m256 a02 = _mm256_setzero_ps(), a03 = _mm256_setzero_ps();
                __m256 a10 = _mm256_setzero_ps(), a11 = _mm256_setzero_ps();
                __m256 a12 = _mm256_setzero_ps(), a13 = _mm256_setzero_ps();
                for (int c = 0; c < ic; ++c) {
                    const float* xp = x + std::ptrdiff_t(c) * hw + p0;
                    const __m256 xv0 = _mm256_loadu_ps(xp);
                    const __m256 xv1 = _mm256_loadu_ps(xp + 8);
                    const __m256 xv2 = _mm256_loadu_ps(xp + 16);
                    const __m256 xv3 = _mm256_loadu_ps(xp + 24);
                    const __m256 wc0 = _mm256_set1_ps(static_cast<float>(w0[c]));
                    const __m256 wc1 = _mm256_set1_ps(static_cast<float>(w1[c]));
                    a00 = _mm256_fmadd_ps(wc0, xv0, a00);
                    a01 = _mm256_fmadd_ps(wc0, xv1, a01);
                    a02 = _mm256_fmadd_ps(wc0, xv2, a02);
                    a03 = _mm256_fmadd_ps(wc0, xv3, a03);
                    a10 = _mm256_fmadd_ps(wc1, xv0, a10);
                    a11 = _mm256_fmadd_ps(wc1, xv1, a11);
                    a12 = _mm256_fmadd_ps(wc1, xv2, a12);
                    a13 = _mm256_fmadd_ps(wc1, xv3, a13);
                }
                const __m256 sv0 = _mm256_set1_ps(scalesW[o]);
                const __m256 bv0 = _mm256_set1_ps(bias ? bias[o] : 0.f);
                const __m256 sv1 = _mm256_set1_ps(scalesW[o + 1]);
                const __m256 bv1 = _mm256_set1_ps(bias ? bias[o + 1] : 0.f);
                float* y0 = y + std::ptrdiff_t(o) * hw + p0;
                float* y1 = y + std::ptrdiff_t(o + 1) * hw + p0;
                _mm256_storeu_ps(y0, _mm256_fmadd_ps(a00, sv0, bv0));
                _mm256_storeu_ps(y0 + 8, _mm256_fmadd_ps(a01, sv0, bv0));
                _mm256_storeu_ps(y0 + 16, _mm256_fmadd_ps(a02, sv0, bv0));
                _mm256_storeu_ps(y0 + 24, _mm256_fmadd_ps(a03, sv0, bv0));
                _mm256_storeu_ps(y1, _mm256_fmadd_ps(a10, sv1, bv1));
                _mm256_storeu_ps(y1 + 8, _mm256_fmadd_ps(a11, sv1, bv1));
                _mm256_storeu_ps(y1 + 16, _mm256_fmadd_ps(a12, sv1, bv1));
                _mm256_storeu_ps(y1 + 24, _mm256_fmadd_ps(a13, sv1, bv1));
            }
            if (o < ocEnd) {
                const std::int8_t* w = qW + std::ptrdiff_t(o) * ic;
                __m256 a0 = _mm256_setzero_ps(), a1 = _mm256_setzero_ps();
                __m256 a2 = _mm256_setzero_ps(), a3 = _mm256_setzero_ps();
                for (int c = 0; c < ic; ++c) {
                    const float* xp = x + std::ptrdiff_t(c) * hw + p0;
                    const __m256 wc = _mm256_set1_ps(static_cast<float>(w[c]));
                    a0 = _mm256_fmadd_ps(wc, _mm256_loadu_ps(xp), a0);
                    a1 = _mm256_fmadd_ps(wc, _mm256_loadu_ps(xp + 8), a1);
                    a2 = _mm256_fmadd_ps(wc, _mm256_loadu_ps(xp + 16), a2);
                    a3 = _mm256_fmadd_ps(wc, _mm256_loadu_ps(xp + 24), a3);
                }
                const __m256 sv = _mm256_set1_ps(scalesW[o]);
                const __m256 bv = _mm256_set1_ps(bias ? bias[o] : 0.f);
                float* yo = y + std::ptrdiff_t(o) * hw + p0;
                _mm256_storeu_ps(yo, _mm256_fmadd_ps(a0, sv, bv));
                _mm256_storeu_ps(yo + 8, _mm256_fmadd_ps(a1, sv, bv));
                _mm256_storeu_ps(yo + 16, _mm256_fmadd_ps(a2, sv, bv));
                _mm256_storeu_ps(yo + 24, _mm256_fmadd_ps(a3, sv, bv));
            }
        } else {
            for (int o = ocStart; o < ocEnd; ++o) {
                const float b = bias ? bias[o] : 0.f;
                const float s = scalesW[o];
                const __m256 sv = _mm256_set1_ps(s);
                const __m256 bv = _mm256_set1_ps(b);
                const std::int8_t* w = qW + std::ptrdiff_t(o) * ic;
                float* yo = y + std::ptrdiff_t(o) * hw;
                int p = p0;
                for (; p + 7 < hw; p += 8) {
                    __m256 a = _mm256_setzero_ps();
                    for (int c = 0; c < ic; ++c)
                        a = _mm256_fmadd_ps(_mm256_set1_ps(static_cast<float>(w[c])),
                                            _mm256_loadu_ps(x + std::ptrdiff_t(c) * hw + p), a);
                    _mm256_storeu_ps(yo + p, _mm256_fmadd_ps(a, sv, bv));
                }
                for (; p < hw; ++p) {
                    float r = 0.f;
                    for (int c = 0; c < ic; ++c)
                        r += static_cast<float>(w[c]) * x[std::ptrdiff_t(c) * hw + p];
                    yo[p] = r * s + b;
                }
            }
        }
    }
}

void depthwiseConvS1Range_avx2(int /*ic*/, int ih, int iw, int oh, int ow, int kh, int kw, int pt, int pl, int dh,
                               int dw, const float* x, const float* w, const float* bias, float* y, int cStart,
                               int cEnd) {
    (void)dh;
    (void)dw;
    for (int c = cStart; c < cEnd; ++c) {
        const float bv = bias ? bias[c] : 0.f;
        const __m256 bvec = _mm256_set1_ps(bv);
        const float* wcPtr = w + std::ptrdiff_t(c) * kh * kw;
        const float* xcPtr = x + std::ptrdiff_t(c) * ih * iw;
        float* ycPtr = y + std::ptrdiff_t(c) * oh * ow;
        for (int oy = 0; oy < oh; ++oy) {
            float* yRow = ycPtr + std::ptrdiff_t(oy) * ow;
            int oz = 0;
            for (; oz + 7 < ow; oz += 8)
                _mm256_storeu_ps(yRow + oz, bvec);
            for (; oz < ow; ++oz)
                yRow[oz] = bv;
            for (int ky = 0; ky < kh; ++ky) {
                const int iy = oy - pt + ky;
                if (iy < 0 || iy >= ih)
                    continue;
                const float* xRow = xcPtr + std::ptrdiff_t(iy) * iw;
                const float* wRow = wcPtr + std::ptrdiff_t(ky) * kw;
                for (int kx = 0; kx < kw; ++kx) {
                    const int ox0 = std::max(0, pl - kx);
                    const int ox1 = std::min(ow, iw + pl - kx);
                    if (ox0 >= ox1)
                        continue;
                    const float wc = wRow[kx];
                    const __m256 wv = _mm256_set1_ps(wc);
                    const float* xp = xRow + (ox0 - pl + kx);
                    int ox = ox0;
                    for (; ox + 7 < ox1; ox += 8) {
                        const __m256 xv = _mm256_loadu_ps(xp + (ox - ox0));
                        const __m256 yv = _mm256_loadu_ps(yRow + ox);
                        _mm256_storeu_ps(yRow + ox, _mm256_fmadd_ps(wv, xv, yv));
                    }
                    for (; ox < ox1; ++ox)
                        yRow[ox] += wc * xp[ox - ox0];
                }
            }
        }
    }
}

void matmulNNRange_avx2(int /*m*/, int n, int k, const float* a, const float* b, float* c, int rowStart, int rowEnd) {
    for (int i = rowStart; i < rowEnd; ++i) {
        const float* aRow = a + std::ptrdiff_t(i) * k;
        float* cRow = c + std::ptrdiff_t(i) * n;
        for (int j = 0; j < n; ++j)
            cRow[j] = 0.f;
        for (int p = 0; p < k; ++p) {
            const __m256 av = _mm256_set1_ps(aRow[p]);
            const float* bRow = b + std::ptrdiff_t(p) * n;
            int j = 0;
            for (; j + 7 < n; j += 8) {
                __m256 cv = _mm256_loadu_ps(cRow + j);
                cv = _mm256_fmadd_ps(av, _mm256_loadu_ps(bRow + j), cv);
                _mm256_storeu_ps(cRow + j, cv);
            }
            const float as = aRow[p];
            for (; j < n; ++j)
                cRow[j] += as * bRow[j];
        }
    }
}

} // namespace lite::collection::engine
