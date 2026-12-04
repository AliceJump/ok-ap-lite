#pragma once

#include <cstdint>

namespace lite::collection::engine {

void gemmRowQ8Range_avx2(int rows, int cols, int k, const float* a, const std::int8_t* qB, const float* scalesB,
                         const float* bias, float* c, int colStart, int colEnd);

void gemm1x1Q8Range_avx2(int oc, int hw, int ic, const std::int8_t* qW, const float* scalesW, const float* x,
                         const float* bias, float* y, int ocStart, int ocEnd);

void matmulNNRange_avx2(int m, int n, int k, const float* a, const float* b, float* c, int rowStart, int rowEnd);

void depthwiseConvS1Range_avx2(int ic, int ih, int iw, int oh, int ow, int kh, int kw, int pt, int pl, int dh, int dw,
                               const float* x, const float* w, const float* bias, float* y, int cStart, int cEnd);

} // namespace lite::collection::engine
