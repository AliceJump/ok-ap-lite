#include "okap_ocr_simd.h"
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

inline void dequant_row_8(__m256 scale, const std::int8_t* src, __m256& v) {
    __m128i q8 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(src));
    __m256i i32 = _mm256_cvtepi8_epi32(q8);
    v = _mm256_mul_ps(_mm256_cvtepi32_ps(i32), scale);
}

} // namespace

void gemmRowQ8Range_avx2(int /*rows*/, int cols, int k, const float* a, const std::int8_t* qB, const float* scalesB,
                         const float* bias, float* c, int rowStart, int rowEnd) {
    for (int m = rowStart; m < rowEnd; ++m) {
        const float* aRow = a + std::ptrdiff_t(m) * k;
        float* cRow = c + std::ptrdiff_t(m) * cols;
        int n = 0;
        for (; n + 3 < cols; n += 4) {
            const float s0 = scalesB[n], s1 = scalesB[n + 1], s2 = scalesB[n + 2], s3 = scalesB[n + 3];
            const std::int8_t* b0 = qB + std::ptrdiff_t(n) * k;
            const std::int8_t* b1 = qB + std::ptrdiff_t(n + 1) * k;
            const std::int8_t* b2 = qB + std::ptrdiff_t(n + 2) * k;
            const std::int8_t* b3 = qB + std::ptrdiff_t(n + 3) * k;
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
            cRow[n] = d0 * s0 + (bias ? bias[n] : 0.f);
            cRow[n + 1] = d1 * s1 + (bias ? bias[n + 1] : 0.f);
            cRow[n + 2] = d2 * s2 + (bias ? bias[n + 2] : 0.f);
            cRow[n + 3] = d3 * s3 + (bias ? bias[n + 3] : 0.f);
        }
        for (; n < cols; ++n) {
            const float s = scalesB[n];
            const std::int8_t* bRow = qB + std::ptrdiff_t(n) * k;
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
            cRow[n] = sum * s + (bias ? bias[n] : 0.f);
        }
    }
}

void gemm1x1Q8Range_avx2(int /*oc*/, int hw, int ic, const std::int8_t* qW, const float* scalesW, const float* x,
                         const float* bias, float* y, int ocStart, int ocEnd) {
    int o = ocStart;
    for (; o + 3 < ocEnd; o += 4) {
        const float b0 = bias ? bias[o] : 0.f;
        const float b1 = bias ? bias[o + 1] : 0.f;
        const float b2 = bias ? bias[o + 2] : 0.f;
        const float b3 = bias ? bias[o + 3] : 0.f;
        float* y0 = y + std::ptrdiff_t(o) * hw;
        float* y1 = y + std::ptrdiff_t(o + 1) * hw;
        float* y2 = y + std::ptrdiff_t(o + 2) * hw;
        float* y3 = y + std::ptrdiff_t(o + 3) * hw;
        const float s0 = scalesW[o], s1 = scalesW[o + 1], s2 = scalesW[o + 2], s3 = scalesW[o + 3];
        const std::int8_t* w0 = qW + std::ptrdiff_t(o) * ic;
        const std::int8_t* w1 = qW + std::ptrdiff_t(o + 1) * ic;
        const std::int8_t* w2 = qW + std::ptrdiff_t(o + 2) * ic;
        const std::int8_t* w3 = qW + std::ptrdiff_t(o + 3) * ic;
        int p = 0;
        for (; p + 7 < hw; p += 8) {
            __m256 a0 = _mm256_set1_ps(b0), a1 = _mm256_set1_ps(b1);
            __m256 a2 = _mm256_set1_ps(b2), a3 = _mm256_set1_ps(b3);
            for (int c = 0; c < ic; ++c) {
                const __m256 xv = _mm256_loadu_ps(x + std::ptrdiff_t(c) * hw + p);
                a0 = _mm256_fmadd_ps(_mm256_set1_ps(w0[c] * s0), xv, a0);
                a1 = _mm256_fmadd_ps(_mm256_set1_ps(w1[c] * s1), xv, a1);
                a2 = _mm256_fmadd_ps(_mm256_set1_ps(w2[c] * s2), xv, a2);
                a3 = _mm256_fmadd_ps(_mm256_set1_ps(w3[c] * s3), xv, a3);
            }
            _mm256_storeu_ps(y0 + p, a0);
            _mm256_storeu_ps(y1 + p, a1);
            _mm256_storeu_ps(y2 + p, a2);
            _mm256_storeu_ps(y3 + p, a3);
        }
        for (; p < hw; ++p) {
            float r0 = b0, r1 = b1, r2 = b2, r3 = b3;
            for (int c = 0; c < ic; ++c) {
                const float xv = x[std::ptrdiff_t(c) * hw + p];
                r0 += (w0[c] * s0) * xv;
                r1 += (w1[c] * s1) * xv;
                r2 += (w2[c] * s2) * xv;
                r3 += (w3[c] * s3) * xv;
            }
            y0[p] = r0;
            y1[p] = r1;
            y2[p] = r2;
            y3[p] = r3;
        }
    }
    for (; o < ocEnd; ++o) {
        const float b = bias ? bias[o] : 0.f;
        const float s = scalesW[o];
        const std::int8_t* w = qW + std::ptrdiff_t(o) * ic;
        float* yo = y + std::ptrdiff_t(o) * hw;
        int p = 0;
        for (; p + 7 < hw; p += 8) {
            __m256 a = _mm256_set1_ps(b);
            for (int c = 0; c < ic; ++c)
                a = _mm256_fmadd_ps(_mm256_set1_ps(w[c] * s), _mm256_loadu_ps(x + std::ptrdiff_t(c) * hw + p), a);
            _mm256_storeu_ps(yo + p, a);
        }
        for (; p < hw; ++p) {
            float r = b;
            for (int c = 0; c < ic; ++c)
                r += (w[c] * s) * x[std::ptrdiff_t(c) * hw + p];
            yo[p] = r;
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
