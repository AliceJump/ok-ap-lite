#define OKAP_BUILD_OCR
#include "okap_ocr.h"
#include "okap_ocr_simd.h"

#include <windows.h>
#include <intrin.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace lite::collection::engine;

constexpr char kMagic[8] = {'O', 'K', 'A', 'P', 'N', 'N', '0', '1'};

enum DType : std::uint8_t { kF32 = 0, kI64 = 1 };
enum Storage : std::uint8_t { kStoreF32 = 0, kStoreF16 = 1, kStoreQ8Row = 2, kStoreI64 = 3 };

enum Opcode : std::uint8_t {
    kOpConv = 1,
    kOpConvTranspose = 2,
    kOpMaxPool = 3,
    kOpAveragePool = 4,
    kOpGlobalAveragePool = 5,
    kOpResize = 6,
    kOpMatMul = 7,
    kOpMatMulTransB = 8,
    kOpAdd = 9,
    kOpSub = 10,
    kOpMul = 11,
    kOpDiv = 12,
    kOpPow = 13,
    kOpRelu = 14,
    kOpSigmoid = 15,
    kOpHardSigmoid = 16,
    kOpSqrt = 17,
    kOpErf = 18,
    kOpReduceMean = 19,
    kOpSoftmax = 20,
    kOpConcat = 21,
    kOpReshape = 22,
    kOpTranspose = 23,
    kOpSqueeze = 24,
    kOpUnsqueeze = 25,
    kOpSlice = 26,
    kOpShape = 27,
    kOpBatchNorm = 28,
};

bool hasAvx2Fma() {
    static const bool supported = [] {
        int info[4]{};
        __cpuid(info, 0);
        if (info[0] < 7)
            return false;
        __cpuid(info, 1);
        const bool osxsave = (info[2] & (1 << 27)) != 0;
        const bool avx = (info[2] & (1 << 28)) != 0;
        const bool fma = (info[2] & (1 << 12)) != 0;
        if (!osxsave || !avx || !fma)
            return false;
#if defined(_MSC_VER)
        const std::uint64_t xcr0 = _xgetbv(0);
#else
        std::uint32_t eax = 0, edx = 0;
        __asm__ volatile("xgetbv" : "=a"(eax), "=d"(edx) : "c"(0));
        const std::uint64_t xcr0 = (static_cast<std::uint64_t>(edx) << 32) | eax;
#endif
        if ((xcr0 & 6) != 6)
            return false;
        __cpuidex(info, 7, 0);
        return (info[1] & (1 << 5)) != 0;
    }();
    return supported;
}

float fp16ToFp32(std::uint16_t h) {
    const std::uint32_t sign = static_cast<std::uint32_t>(h & 0x8000u) << 16;
    std::uint32_t exp = (h >> 10) & 0x1Fu;
    std::uint32_t mant = h & 0x03FFu;
    std::uint32_t bits = 0;
    if (exp == 0) {
        if (mant == 0) {
            bits = sign;
        } else {
            while ((mant & 0x0400u) == 0) {
                mant <<= 1;
                --exp;
            }
            ++exp;
            mant &= ~0x0400u;
            bits = sign | ((exp + 112u) << 23) | (mant << 13);
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (mant << 13);
    } else {
        bits = sign | ((exp + 112u) << 23) | (mant << 13);
    }
    float out{};
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

std::size_t elementCount(const std::vector<std::int64_t>& dims) {
    std::size_t n = 1;
    for (const auto d : dims) {
        if (d < 0)
            return 0;
        n *= static_cast<std::size_t>(d);
    }
    return n;
}

struct Tensor {
    DType dtype{kF32};
    Storage storage{kStoreF32};
    std::vector<std::int64_t> dims;
    std::vector<float> f32;
    std::vector<std::int64_t> i64;
    std::uint32_t qRows{}, qCols{};
    std::vector<float> qScales;
    std::vector<std::int8_t> qData;

    std::size_t numel() const { return elementCount(dims); }
    void reset() {
        dims.clear();
        std::vector<float>().swap(f32);
        std::vector<std::int64_t>().swap(i64);
        std::vector<float>().swap(qScales);
        std::vector<std::int8_t>().swap(qData);
        qRows = qCols = 0;
    }
};

struct Node {
    Opcode opcode{};
    std::vector<std::int32_t> inputs;
    std::vector<std::uint32_t> outputs;
    std::vector<std::int64_t> ints;
    std::vector<float> floats;
};

class WorkerPool {
  public:
    WorkerPool() : worker_(&WorkerPool::loop, this) {}
    ~WorkerPool() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            quit_ = true;
            ++epoch_;
        }
        cv_.notify_all();
        if (worker_.joinable())
            worker_.join();
    }
    WorkerPool(const WorkerPool&) = delete;

    template <class Fn> void run2(int total, int minPerTask, Fn&& fn) {
        if (total <= 1 || total < minPerTask * 2) {
            fn(0, total);
            return;
        }
        const int mid = total / 2;
        Task task{fn, mid, total};
        {
            std::lock_guard<std::mutex> lock(mutex_);
            pending_ = &task;
            done_ = false;
            ++epoch_;
        }
        cv_.notify_one();
        fn(0, mid);
        std::unique_lock<std::mutex> lock(mutex_);
        cvDone_.wait(lock, [&] { return done_; });
    }

  private:
    struct Task {
        void (*invoke)(void*, int, int);
        void* ctx;
        int start;
        int end;
        template <class F> Task(F& f, int a, int b)
            : invoke([](void* p, int s, int e) { (*static_cast<F*>(p))(s, e); }), ctx(&f), start(a), end(b) {}
    };

    void loop() {
        std::unique_lock<std::mutex> lock(mutex_);
        std::uint64_t seen = 0;
        for (;;) {
            cv_.wait(lock, [&] { return quit_ || epoch_ != seen; });
            if (quit_)
                return;
            seen = epoch_;
            Task* task = pending_;
            pending_ = nullptr;
            lock.unlock();
            if (task)
                task->invoke(task->ctx, task->start, task->end);
            lock.lock();
            done_ = true;
            cvDone_.notify_one();
        }
    }

    std::mutex mutex_;
    std::condition_variable cv_;
    std::condition_variable cvDone_;
    std::thread worker_;
    Task* pending_{};
    std::uint64_t epoch_{};
    bool done_{true}, quit_{};
};

struct ByteReader {
    const std::uint8_t* ptr{};
    std::size_t rem{};
    bool readRaw(void* dst, std::size_t n) {
        if (n > rem)
            return false;
        if (n)
            std::memcpy(dst, ptr, n);
        ptr += n;
        rem -= n;
        return true;
    }
    template <class T> bool read(T& out) { return readRaw(&out, sizeof(T)); }
    template <class T> bool readVec(std::vector<T>& out, std::size_t count) {
        out.resize(count);
        return readRaw(out.data(), count * sizeof(T));
    }
};

void setError(char* buf, unsigned cap, const char* msg) {
    if (!buf || !cap)
        return;
    const std::size_t n = std::min<std::size_t>(cap - 1, std::strlen(msg));
    std::memcpy(buf, msg, n);
    buf[n] = '\0';
}

void gemmRowQ8Range_scalar(int /*rows*/, int cols, int k, const float* a, const std::int8_t* qB, const float* scalesB,
                           const float* bias, float* c, int rowStart, int rowEnd) {
    for (int m = rowStart; m < rowEnd; ++m) {
        const float* aRow = a + std::ptrdiff_t(m) * k;
        float* cRow = c + std::ptrdiff_t(m) * cols;
        for (int n = 0; n < cols; ++n) {
            const std::int8_t* bRow = qB + std::ptrdiff_t(n) * k;
            float sum = 0.f;
            for (int i = 0; i < k; ++i)
                sum += aRow[i] * bRow[i];
            cRow[n] = sum * scalesB[n] + (bias ? bias[n] : 0.f);
        }
    }
}

void gemmRowF32Range(int /*rows*/, int cols, int k, const float* a, const float* bT, const float* bias, float* c,
                     int rowStart, int rowEnd) {
    for (int m = rowStart; m < rowEnd; ++m) {
        const float* aRow = a + std::ptrdiff_t(m) * k;
        float* cRow = c + std::ptrdiff_t(m) * cols;
        for (int n = 0; n < cols; ++n) {
            const float* bRow = bT + std::ptrdiff_t(n) * k;
            float sum = 0.f;
            for (int i = 0; i < k; ++i)
                sum += aRow[i] * bRow[i];
            cRow[n] = sum + (bias ? bias[n] : 0.f);
        }
    }
}

void gemm1x1Q8Range_scalar(int /*oc*/, int hw, int ic, const std::int8_t* qW, const float* scalesW, const float* x,
                           const float* bias, float* y, int ocStart, int ocEnd) {
    for (int o = ocStart; o < ocEnd; ++o) {
        const float b = bias ? bias[o] : 0.f;
        const float s = scalesW[o];
        const std::int8_t* w = qW + std::ptrdiff_t(o) * ic;
        float* yo = y + std::ptrdiff_t(o) * hw;
        for (int p = 0; p < hw; ++p)
            yo[p] = b;
        for (int c = 0; c < ic; ++c) {
            const float wc = w[c] * s;
            const float* xc = x + std::ptrdiff_t(c) * hw;
            for (int p = 0; p < hw; ++p)
                yo[p] += wc * xc[p];
        }
    }
}

void gemm1x1F32Range(int /*oc*/, int hw, int ic, const float* w, const float* x, const float* bias, float* y,
                     int yStride, int ocStart, int ocEnd) {
    for (int o = ocStart; o < ocEnd; ++o) {
        const float b = bias ? bias[o] : 0.f;
        const float* wo = w + std::ptrdiff_t(o) * ic;
        float* yo = y + std::ptrdiff_t(o) * yStride;
        for (int p = 0; p < hw; ++p)
            yo[p] = b;
        for (int c = 0; c < ic; ++c) {
            const float wc = wo[c];
            const float* xc = x + std::ptrdiff_t(c) * hw;
            for (int p = 0; p < hw; ++p)
                yo[p] += wc * xc[p];
        }
    }
}

void matmulNNRange_scalar(int /*m*/, int n, int k, const float* a, const float* b, float* c, int rowStart, int rowEnd) {
    for (int i = rowStart; i < rowEnd; ++i) {
        const float* aRow = a + std::ptrdiff_t(i) * k;
        float* cRow = c + std::ptrdiff_t(i) * n;
        for (int j = 0; j < n; ++j)
            cRow[j] = 0.f;
        for (int p = 0; p < k; ++p) {
            const float av = aRow[p];
            const float* bRow = b + std::ptrdiff_t(p) * n;
            for (int j = 0; j < n; ++j)
                cRow[j] += av * bRow[j];
        }
    }
}

} // namespace

struct OkapOcrModel {
    std::uint32_t numTensors{};
    std::uint32_t inputId{};
    std::uint32_t outputId{};
    std::vector<Tensor> inits;
    std::vector<bool> isInit;
    std::vector<std::int32_t> lastUse;
    std::vector<Node> nodes;
    std::vector<float> lastOutput;
    bool avx2{};
    WorkerPool pool;

    std::vector<Tensor> values;
    std::vector<float> im2colBuf;
    std::vector<float> stripOutBuf;

    const Tensor& tensor(std::int32_t id) const {
        return isInit[id] ? inits[id] : values[id];
    }
    bool stopped(const std::atomic<bool>* cancel) const {
        return cancel && cancel->load(std::memory_order_relaxed);
    }

    int execConv(const Node& node, const std::atomic<bool>* cancel, char* err, unsigned errCap) {
        if (node.inputs.size() < 2 || node.ints.size() < 10) {
            setError(err, errCap, "Malformed Conv node");
            return -1;
        }
        const Tensor& x = tensor(node.inputs[0]);
        const Tensor& w = tensor(node.inputs[1]);
        const Tensor* b = (node.inputs.size() >= 3 && node.inputs[2] >= 0) ? &tensor(node.inputs[2]) : nullptr;
        if (x.dims.size() != 4 || w.dims.size() != 4) {
            setError(err, errCap, "Conv expects 4D tensors");
            return -1;
        }
        const int n = static_cast<int>(x.dims[0]);
        const int ic = static_cast<int>(x.dims[1]);
        const int ih = static_cast<int>(x.dims[2]);
        const int iw = static_cast<int>(x.dims[3]);
        const int oc = static_cast<int>(w.dims[0]);
        const int wc = static_cast<int>(w.dims[1]);
        const int kh = static_cast<int>(w.dims[2]);
        const int kw = static_cast<int>(w.dims[3]);
        const int group = static_cast<int>(node.ints[0]);
        const bool sameUpper = node.ints[1] != 0;
        const int sh = static_cast<int>(node.ints[2]);
        const int sw = static_cast<int>(node.ints[3]);
        const int dh = static_cast<int>(node.ints[4]);
        const int dw = static_cast<int>(node.ints[5]);
        int pt = static_cast<int>(node.ints[6]);
        int pl = static_cast<int>(node.ints[7]);
        int pb = static_cast<int>(node.ints[8]);
        int pr = static_cast<int>(node.ints[9]);
        const int effKh = (kh - 1) * dh + 1;
        const int effKw = (kw - 1) * dw + 1;
        int oh{}, ow{};
        if (sameUpper) {
            oh = (ih + sh - 1) / sh;
            ow = (iw + sw - 1) / sw;
            const int ph = std::max(0, (oh - 1) * sh + effKh - ih);
            const int pw = std::max(0, (ow - 1) * sw + effKw - iw);
            pt = ph / 2;
            pb = ph - pt;
            pl = pw / 2;
            pr = pw - pl;
        } else {
            oh = (ih + pt + pb - effKh) / sh + 1;
            ow = (iw + pl + pr - effKw) / sw + 1;
        }
        Tensor& y = values[node.outputs[0]];
        y.dtype = kF32;
        y.storage = kStoreF32;
        y.dims = {n, oc, oh, ow};
        y.f32.resize(static_cast<std::size_t>(n) * oc * oh * ow);
        const float* biasPtr = b ? b->f32.data() : nullptr;

        if (n == 1 && group == ic && group == oc && wc == 1) {
            // Fast path: depthwise separable Conv
            const float* wPtr = w.f32.data();
            pool.run2(oc, 8, [&](int c0, int c1) {
                for (int c = c0; c < c1; ++c) {
                    if (stopped(cancel))
                        return;
                    const float bv = biasPtr ? biasPtr[c] : 0.f;
                    const float* wcPtr = wPtr + std::ptrdiff_t(c) * kh * kw;
                    const float* xcPtr = x.f32.data() + std::ptrdiff_t(c) * ih * iw;
                    float* ycPtr = y.f32.data() + std::ptrdiff_t(c) * oh * ow;
                    for (int oy = 0; oy < oh; ++oy) {
                        for (int ox = 0; ox < ow; ++ox) {
                            float acc = bv;
                            for (int ky = 0; ky < kh; ++ky) {
                                const int iy = oy * sh - pt + ky * dh;
                                if (iy < 0 || iy >= ih)
                                    continue;
                                for (int kx = 0; kx < kw; ++kx) {
                                    const int ix = ox * sw - pl + kx * dw;
                                    if (ix >= 0 && ix < iw)
                                        acc += wcPtr[ky * kw + kx] * xcPtr[iy * iw + ix];
                                }
                            }
                            ycPtr[oy * ow + ox] = acc;
                        }
                    }
                }
            });
            return stopped(cancel) ? 0 : 1;
        }

        if (n == 1 && group == 1 && kh == 1 && kw == 1 && sh == 1 && sw == 1 && pt == 0 && pl == 0 && pb == 0 &&
            pr == 0) {
            // Fast path: pointwise 1x1 Conv without im2col
            const int hw = oh * ow;
            if (w.storage == kStoreQ8Row) {
                auto fn = avx2 ? gemm1x1Q8Range_avx2 : gemm1x1Q8Range_scalar;
                pool.run2(oc, 8, [&](int o0, int o1) {
                    fn(oc, hw, ic, w.qData.data(), w.qScales.data(), x.f32.data(), biasPtr, y.f32.data(), o0, o1);
                });
            } else {
                pool.run2(oc, 8, [&](int o0, int o1) {
                    gemm1x1F32Range(oc, hw, ic, w.f32.data(), x.f32.data(), biasPtr, y.f32.data(), hw, o0, o1);
                });
            }
            return stopped(cancel) ? 0 : 1;
        }

        const int icPerG = ic / group;
        const int ocPerG = oc / group;
        const int kDim = icPerG * kh * kw;
        const int hw = oh * ow;
        constexpr int kStrip = 256;

        for (int batch = 0; batch < n; ++batch) {
            const float* xBatch = x.f32.data() + std::ptrdiff_t(batch) * ic * ih * iw;
            float* yBatch = y.f32.data() + std::ptrdiff_t(batch) * oc * hw;
            for (int g = 0; g < group; ++g) {
                const float* xGrp = xBatch + std::ptrdiff_t(g) * icPerG * ih * iw;
                float* yGrp = yBatch + std::ptrdiff_t(g) * ocPerG * hw;
                const float* gBias = biasPtr ? biasPtr + g * ocPerG : nullptr;
                const std::ptrdiff_t wRowOff = std::ptrdiff_t(g) * ocPerG;

                if (hw <= kStrip || !avx2 || w.storage != kStoreQ8Row) {
                    im2colBuf.resize(std::size_t(kDim) * hw);
                    for (int oy = 0; oy < oh; ++oy) {
                        if (stopped(cancel))
                            return 0;
                        for (int ox = 0; ox < ow; ++ox) {
                            const int p = oy * ow + ox;
                            int kr = 0;
                            for (int c = 0; c < icPerG; ++c) {
                                const float* xc = xGrp + std::ptrdiff_t(c) * ih * iw;
                                for (int ky = 0; ky < kh; ++ky) {
                                    const int iy = oy * sh - pt + ky * dh;
                                    for (int kx = 0; kx < kw; ++kx) {
                                        const int ix = ox * sw - pl + kx * dw;
                                        im2colBuf[std::ptrdiff_t(kr) * hw + p] =
                                            (iy >= 0 && iy < ih && ix >= 0 && ix < iw) ? xc[iy * iw + ix] : 0.f;
                                        ++kr;
                                    }
                                }
                            }
                        }
                    }
                    if (w.storage == kStoreQ8Row) {
                        auto fn = avx2 ? gemm1x1Q8Range_avx2 : gemm1x1Q8Range_scalar;
                        const std::int8_t* qW = w.qData.data() + wRowOff * kDim;
                        const float* sc = w.qScales.data() + wRowOff;
                        pool.run2(ocPerG, 8, [&](int o0, int o1) {
                            fn(ocPerG, hw, kDim, qW, sc, im2colBuf.data(), gBias, yGrp, o0, o1);
                        });
                    } else {
                        const float* fW = w.f32.data() + wRowOff * kDim;
                        pool.run2(ocPerG, 8, [&](int o0, int o1) {
                            gemm1x1F32Range(ocPerG, hw, kDim, fW, im2colBuf.data(), gBias, yGrp, hw, o0, o1);
                        });
                    }
                } else {
                    // Cache-resident strip im2col + Q8 AVX2 GEMM for large spatial maps
                    im2colBuf.resize(std::size_t(kDim) * kStrip);
                    stripOutBuf.resize(std::size_t(ocPerG) * kStrip);
                    const std::int8_t* qW = w.qData.data() + wRowOff * kDim;
                    const float* sc = w.qScales.data() + wRowOff;
                    for (int p0 = 0; p0 < hw; p0 += kStrip) {
                        if (stopped(cancel))
                            return 0;
                        const int chunk = std::min(kStrip, hw - p0);
                        for (int localP = 0; localP < chunk; ++localP) {
                            const int p = p0 + localP;
                            const int oy = p / ow;
                            const int ox = p - oy * ow;
                            int kr = 0;
                            for (int c = 0; c < icPerG; ++c) {
                                const float* xc = xGrp + std::ptrdiff_t(c) * ih * iw;
                                for (int ky = 0; ky < kh; ++ky) {
                                    const int iy = oy * sh - pt + ky * dh;
                                    for (int kx = 0; kx < kw; ++kx) {
                                        const int ix = ox * sw - pl + kx * dw;
                                        im2colBuf[std::ptrdiff_t(kr) * chunk + localP] =
                                            (iy >= 0 && iy < ih && ix >= 0 && ix < iw) ? xc[iy * iw + ix] : 0.f;
                                        ++kr;
                                    }
                                }
                            }
                        }
                        pool.run2(ocPerG, 8, [&](int o0, int o1) {
                            gemm1x1Q8Range_avx2(ocPerG, chunk, kDim, qW, sc, im2colBuf.data(), gBias,
                                                stripOutBuf.data(), o0, o1);
                        });
                        for (int o = 0; o < ocPerG; ++o) {
                            std::memcpy(yGrp + std::ptrdiff_t(o) * hw + p0,
                                        stripOutBuf.data() + std::ptrdiff_t(o) * chunk,
                                        static_cast<std::size_t>(chunk) * sizeof(float));
                        }
                    }
                }
            }
        }
        return stopped(cancel) ? 0 : 1;
    }

    int execConvTranspose(const Node& node, const std::atomic<bool>* cancel, char* err, unsigned errCap) {
        const Tensor& x = tensor(node.inputs[0]);
        const Tensor& w = tensor(node.inputs[1]);
        const Tensor* b = (node.inputs.size() >= 3 && node.inputs[2] >= 0) ? &tensor(node.inputs[2]) : nullptr;
        if (x.dims.size() != 4 || w.dims.size() != 4 || node.ints.size() < 9) {
            setError(err, errCap, "Malformed ConvTranspose node");
            return -1;
        }
        const int n = static_cast<int>(x.dims[0]);
        const int ic = static_cast<int>(x.dims[1]);
        const int ih = static_cast<int>(x.dims[2]);
        const int iw = static_cast<int>(x.dims[3]);
        const int group = static_cast<int>(node.ints[0]);
        const int oc = static_cast<int>(w.dims[1]) * group;
        const int kh = static_cast<int>(w.dims[2]);
        const int kw = static_cast<int>(w.dims[3]);
        const int sh = static_cast<int>(node.ints[1]);
        const int sw = static_cast<int>(node.ints[2]);
        const int dh = static_cast<int>(node.ints[3]);
        const int dw = static_cast<int>(node.ints[4]);
        const int pt = static_cast<int>(node.ints[5]);
        const int pl = static_cast<int>(node.ints[6]);
        const int pb = static_cast<int>(node.ints[7]);
        const int pr = static_cast<int>(node.ints[8]);
        const int oh = sh * (ih - 1) + (kh - 1) * dh + 1 - pt - pb;
        const int ow = sw * (iw - 1) + (kw - 1) * dw + 1 - pl - pr;
        Tensor& y = values[node.outputs[0]];
        y.dtype = kF32;
        y.storage = kStoreF32;
        y.dims = {n, oc, oh, ow};
        y.f32.resize(static_cast<std::size_t>(n) * oc * oh * ow);
        for (int batch = 0; batch < n; ++batch) {
            for (int c = 0; c < oc; ++c) {
                const float bv = b ? b->f32[c] : 0.f;
                std::fill_n(y.f32.data() + (std::ptrdiff_t(batch) * oc + c) * oh * ow, oh * ow, bv);
            }
            const int icPerG = ic / group;
            const int ocPerG = oc / group;
            for (int g = 0; g < group; ++g) {
                for (int icIdx = 0; icIdx < icPerG; ++icIdx) {
                    if (stopped(cancel))
                        return 0;
                    const int cIn = g * icPerG + icIdx;
                    const float* xPtr = x.f32.data() + (std::ptrdiff_t(batch) * ic + cIn) * ih * iw;
                    for (int ocIdx = 0; ocIdx < ocPerG; ++ocIdx) {
                        const int cOut = g * ocPerG + ocIdx;
                        const float* wPtr = w.f32.data() + (std::ptrdiff_t(cIn) * ocPerG + ocIdx) * kh * kw;
                        float* yPtr = y.f32.data() + (std::ptrdiff_t(batch) * oc + cOut) * oh * ow;
                        for (int iy = 0; iy < ih; ++iy) {
                            for (int ix = 0; ix < iw; ++ix) {
                                const float xv = xPtr[iy * iw + ix];
                                for (int ky = 0; ky < kh; ++ky) {
                                    const int oy = iy * sh - pt + ky * dh;
                                    if (oy < 0 || oy >= oh)
                                        continue;
                                    for (int kx = 0; kx < kw; ++kx) {
                                        const int ox = ix * sw - pl + kx * dw;
                                        if (ox >= 0 && ox < ow)
                                            yPtr[oy * ow + ox] += xv * wPtr[ky * kw + kx];
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        return 1;
    }

    int execPool(const Node& node, bool isMax, char* err, unsigned errCap) {
        const Tensor& x = tensor(node.inputs[0]);
        if (x.dims.size() != 4 || node.ints.size() < 10) {
            setError(err, errCap, "Malformed Pool node");
            return -1;
        }
        const int n = static_cast<int>(x.dims[0]);
        const int c = static_cast<int>(x.dims[1]);
        const int ih = static_cast<int>(x.dims[2]);
        const int iw = static_cast<int>(x.dims[3]);
        const bool sameUpper = isMax && node.ints[0] != 0;
        const bool countIncludePad = !isMax && node.ints[0] != 0;
        const int ceilMode = static_cast<int>(node.ints[1]);
        const int kh = static_cast<int>(node.ints[2]);
        const int kw = static_cast<int>(node.ints[3]);
        const int sh = static_cast<int>(node.ints[4]);
        const int sw = static_cast<int>(node.ints[5]);
        int pt = static_cast<int>(node.ints[6]);
        int pl = static_cast<int>(node.ints[7]);
        int pb = static_cast<int>(node.ints[8]);
        int pr = static_cast<int>(node.ints[9]);
        int oh{}, ow{};
        if (sameUpper) {
            oh = (ih + sh - 1) / sh;
            ow = (iw + sw - 1) / sw;
            const int ph = std::max(0, (oh - 1) * sh + kh - ih);
            const int pw = std::max(0, (ow - 1) * sw + kw - iw);
            pt = ph / 2;
            pb = ph - pt;
            pl = pw / 2;
            pr = pw - pl;
        } else if (ceilMode) {
            oh = (ih + pt + pb - kh + sh - 1) / sh + 1;
            ow = (iw + pl + pr - kw + sw - 1) / sw + 1;
        } else {
            oh = (ih + pt + pb - kh) / sh + 1;
            ow = (iw + pl + pr - kw) / sw + 1;
        }
        Tensor& y = values[node.outputs[0]];
        y.dtype = kF32;
        y.storage = kStoreF32;
        y.dims = {n, c, oh, ow};
        y.f32.resize(static_cast<std::size_t>(n) * c * oh * ow);
        for (int b = 0; b < n; ++b) {
            for (int ch = 0; ch < c; ++ch) {
                const float* xp = x.f32.data() + (std::ptrdiff_t(b) * c + ch) * ih * iw;
                float* yp = y.f32.data() + (std::ptrdiff_t(b) * c + ch) * oh * ow;
                for (int oy = 0; oy < oh; ++oy) {
                    for (int ox = 0; ox < ow; ++ox) {
                        if (isMax) {
                            float best = -std::numeric_limits<float>::infinity();
                            for (int ky = 0; ky < kh; ++ky) {
                                const int iy = oy * sh - pt + ky;
                                if (iy < 0 || iy >= ih)
                                    continue;
                                for (int kx = 0; kx < kw; ++kx) {
                                    const int ix = ox * sw - pl + kx;
                                    if (ix >= 0 && ix < iw)
                                        best = std::max(best, xp[iy * iw + ix]);
                                }
                            }
                            yp[oy * ow + ox] = best;
                        } else {
                            float sum = 0.f;
                            int cnt = 0;
                            for (int ky = 0; ky < kh; ++ky) {
                                const int iy = oy * sh - pt + ky;
                                for (int kx = 0; kx < kw; ++kx) {
                                    const int ix = ox * sw - pl + kx;
                                    if (iy >= 0 && iy < ih && ix >= 0 && ix < iw) {
                                        sum += xp[iy * iw + ix];
                                        ++cnt;
                                    } else if (countIncludePad) {
                                        ++cnt;
                                    }
                                }
                            }
                            yp[oy * ow + ox] = cnt > 0 ? sum / cnt : 0.f;
                        }
                    }
                }
            }
        }
        return 1;
    }

    int execMatMulTransB(const Node& node, const std::atomic<bool>* cancel, char* err, unsigned errCap) {
        const Tensor& a = tensor(node.inputs[0]);
        const Tensor& b = tensor(node.inputs[1]);
        const Tensor* bias = (node.inputs.size() >= 3 && node.inputs[2] >= 0) ? &tensor(node.inputs[2]) : nullptr;
        if (a.dims.empty() || b.dims.size() != 2) {
            setError(err, errCap, "Malformed MatMulTransB");
            return -1;
        }
        const int k = static_cast<int>(a.dims.back());
        const int n = static_cast<int>(b.dims[0]);
        if (k != b.dims[1]) {
            setError(err, errCap, "MatMulTransB K mismatch");
            return -1;
        }
        int rows = 1;
        for (std::size_t i = 0; i + 1 < a.dims.size(); ++i)
            rows *= static_cast<int>(a.dims[i]);
        Tensor& y = values[node.outputs[0]];
        y.dtype = kF32;
        y.storage = kStoreF32;
        y.dims = a.dims;
        y.dims.back() = n;
        y.f32.resize(static_cast<std::size_t>(rows) * n);
        const float* biasPtr = bias ? bias->f32.data() : nullptr;
        if (b.storage == kStoreQ8Row) {
            auto fn = avx2 ? gemmRowQ8Range_avx2 : gemmRowQ8Range_scalar;
            pool.run2(rows, 16, [&](int r0, int r1) {
                fn(rows, n, k, a.f32.data(), b.qData.data(), b.qScales.data(), biasPtr, y.f32.data(), r0, r1);
            });
        } else {
            pool.run2(rows, 16, [&](int r0, int r1) {
                gemmRowF32Range(rows, n, k, a.f32.data(), b.f32.data(), biasPtr, y.f32.data(), r0, r1);
            });
        }
        return stopped(cancel) ? 0 : 1;
    }

    int execMatMul(const Node& node, const std::atomic<bool>* cancel, char* err, unsigned errCap) {
        const Tensor& a = tensor(node.inputs[0]);
        const Tensor& b = tensor(node.inputs[1]);
        if (a.dims.size() < 2 || b.dims.size() < 2) {
            setError(err, errCap, "MatMul rank < 2");
            return -1;
        }
        const int ar = static_cast<int>(a.dims.size());
        const int br = static_cast<int>(b.dims.size());
        const int outRank = std::max(ar, br);
        const int m = static_cast<int>(a.dims[ar - 2]);
        const int k = static_cast<int>(a.dims[ar - 1]);
        const int bk = static_cast<int>(b.dims[br - 2]);
        const int n = static_cast<int>(b.dims[br - 1]);
        if (k != bk) {
            setError(err, errCap, "MatMul K mismatch");
            return -1;
        }
        std::vector<std::int64_t> outDims(outRank, 1);
        std::vector<std::int64_t> aBatch(outRank - 2, 1), bBatch(outRank - 2, 1);
        for (int i = 0; i < outRank - 2; ++i) {
            const int ai = ar - 2 - (outRank - 2 - i);
            const int bi = br - 2 - (outRank - 2 - i);
            const std::int64_t ad = ai >= 0 ? a.dims[ai] : 1;
            const std::int64_t bd = bi >= 0 ? b.dims[bi] : 1;
            if (ad != bd && ad != 1 && bd != 1) {
                setError(err, errCap, "MatMul batch broadcast mismatch");
                return -1;
            }
            aBatch[i] = ad;
            bBatch[i] = bd;
            outDims[i] = std::max(ad, bd);
        }
        outDims[outRank - 2] = m;
        outDims[outRank - 1] = n;
        Tensor& y = values[node.outputs[0]];
        y.dtype = kF32;
        y.storage = kStoreF32;
        y.dims = outDims;
        y.f32.resize(elementCount(outDims));

        std::size_t batches = 1;
        for (int i = 0; i < outRank - 2; ++i)
            batches *= static_cast<std::size_t>(outDims[i]);
        const std::size_t aMatSize = static_cast<std::size_t>(m) * k;
        const std::size_t bMatSize = static_cast<std::size_t>(k) * n;
        const std::size_t cMatSize = static_cast<std::size_t>(m) * n;

        auto fn = avx2 ? matmulNNRange_avx2 : matmulNNRange_scalar;
        for (std::size_t idx = 0; idx < batches; ++idx) {
            if (stopped(cancel))
                return 0;
            std::size_t rem = idx, aIdx = 0, bIdx = 0, aMul = 1, bMul = 1;
            for (int i = outRank - 3; i >= 0; --i) {
                const std::size_t coord = rem % static_cast<std::size_t>(outDims[i]);
                rem /= static_cast<std::size_t>(outDims[i]);
                aIdx += (aBatch[i] == 1 ? 0 : coord) * aMul;
                bIdx += (bBatch[i] == 1 ? 0 : coord) * bMul;
                aMul *= static_cast<std::size_t>(aBatch[i]);
                bMul *= static_cast<std::size_t>(bBatch[i]);
            }
            const float* ap = a.f32.data() + aIdx * aMatSize;
            const float* bp = b.f32.data() + bIdx * bMatSize;
            float* cp = y.f32.data() + idx * cMatSize;
            pool.run2(m, 16, [&](int r0, int r1) { fn(m, n, k, ap, bp, cp, r0, r1); });
        }
        return 1;
    }

    int execBinary(const Node& node, Opcode op, char* err, unsigned errCap) {
        const Tensor& a = tensor(node.inputs[0]);
        const Tensor& b = tensor(node.inputs[1]);
        const int ar = static_cast<int>(a.dims.size()), br = static_cast<int>(b.dims.size());
        const int rank = std::max(ar, br);
        std::vector<std::int64_t> outDims(rank, 1);
        std::vector<std::int64_t> aDims(rank, 1), bDims(rank, 1);
        for (int i = 0; i < rank; ++i) {
            const int ai = ar - rank + i, bi = br - rank + i;
            aDims[i] = ai >= 0 ? a.dims[ai] : 1;
            bDims[i] = bi >= 0 ? b.dims[bi] : 1;
            if (aDims[i] != bDims[i] && aDims[i] != 1 && bDims[i] != 1) {
                setError(err, errCap, "Binary broadcast mismatch");
                return -1;
            }
            outDims[i] = std::max(aDims[i], bDims[i]);
        }
        const std::size_t total = elementCount(outDims);
        Tensor& y = values[node.outputs[0]];
        y.dims = outDims;
        y.dtype = (a.dtype == kI64 && b.dtype == kI64) ? kI64 : kF32;
        y.storage = (y.dtype == kI64) ? kStoreI64 : kStoreF32;

        if (y.dtype == kI64) {
            y.i64.resize(total);
            std::vector<std::size_t> aStr(rank, 0), bStr(rank, 0);
            std::size_t sa = 1, sb = 1;
            for (int i = rank - 1; i >= 0; --i) {
                aStr[i] = (aDims[i] == 1) ? 0 : sa;
                bStr[i] = (bDims[i] == 1) ? 0 : sb;
                sa *= static_cast<std::size_t>(aDims[i]);
                sb *= static_cast<std::size_t>(bDims[i]);
            }
            for (std::size_t idx = 0; idx < total; ++idx) {
                std::size_t rem = idx, ia = 0, ib = 0;
                for (int i = rank - 1; i >= 0; --i) {
                    const std::size_t d = static_cast<std::size_t>(outDims[i]);
                    const std::size_t c = rem % d;
                    rem /= d;
                    ia += c * aStr[i];
                    ib += c * bStr[i];
                }
                const std::int64_t av = a.i64[ia], bv = b.i64[ib];
                if (op == kOpAdd) y.i64[idx] = av + bv;
                else if (op == kOpSub) y.i64[idx] = av - bv;
                else if (op == kOpMul) y.i64[idx] = av * bv;
                else if (op == kOpDiv) y.i64[idx] = bv ? av / bv : 0;
                else y.i64[idx] = static_cast<std::int64_t>(std::pow(double(av), double(bv)));
            }
            return 1;
        }

        y.f32.resize(total);
        // Fast path: identical shapes
        if (aDims == bDims) {
            const float* ap = a.f32.data();
            const float* bp = b.f32.data();
            float* yp = y.f32.data();
            if (op == kOpAdd) { for (std::size_t i = 0; i < total; ++i) yp[i] = ap[i] + bp[i]; }
            else if (op == kOpSub) { for (std::size_t i = 0; i < total; ++i) yp[i] = ap[i] - bp[i]; }
            else if (op == kOpMul) { for (std::size_t i = 0; i < total; ++i) yp[i] = ap[i] * bp[i]; }
            else if (op == kOpDiv) { for (std::size_t i = 0; i < total; ++i) yp[i] = ap[i] / bp[i]; }
            else { for (std::size_t i = 0; i < total; ++i) yp[i] = std::pow(ap[i], bp[i]); }
            return 1;
        }
        // Fast path: scalar RHS
        if (b.numel() == 1) {
            const float* ap = a.f32.data();
            const float bv = b.f32[0];
            float* yp = y.f32.data();
            if (op == kOpAdd) { for (std::size_t i = 0; i < total; ++i) yp[i] = ap[i] + bv; }
            else if (op == kOpSub) { for (std::size_t i = 0; i < total; ++i) yp[i] = ap[i] - bv; }
            else if (op == kOpMul) { for (std::size_t i = 0; i < total; ++i) yp[i] = ap[i] * bv; }
            else if (op == kOpDiv) { for (std::size_t i = 0; i < total; ++i) yp[i] = ap[i] / bv; }
            else { for (std::size_t i = 0; i < total; ++i) yp[i] = std::pow(ap[i], bv); }
            return 1;
        }
        std::vector<std::size_t> aStr(rank, 0), bStr(rank, 0);
        std::size_t sa = 1, sb = 1;
        for (int i = rank - 1; i >= 0; --i) {
            aStr[i] = (aDims[i] == 1) ? 0 : sa;
            bStr[i] = (bDims[i] == 1) ? 0 : sb;
            sa *= static_cast<std::size_t>(aDims[i]);
            sb *= static_cast<std::size_t>(bDims[i]);
        }
        for (std::size_t idx = 0; idx < total; ++idx) {
            std::size_t rem = idx, ia = 0, ib = 0;
            for (int i = rank - 1; i >= 0; --i) {
                const std::size_t d = static_cast<std::size_t>(outDims[i]);
                const std::size_t c = rem % d;
                rem /= d;
                ia += c * aStr[i];
                ib += c * bStr[i];
            }
            const float av = a.f32[ia], bv = b.f32[ib];
            if (op == kOpAdd) y.f32[idx] = av + bv;
            else if (op == kOpSub) y.f32[idx] = av - bv;
            else if (op == kOpMul) y.f32[idx] = av * bv;
            else if (op == kOpDiv) y.f32[idx] = av / bv;
            else y.f32[idx] = std::pow(av, bv);
        }
        return 1;
    }

    int execNode(const Node& node, const std::atomic<bool>* cancel, char* err, unsigned errCap) {
        switch (node.opcode) {
        case kOpConv:
            return execConv(node, cancel, err, errCap);
        case kOpConvTranspose:
            return execConvTranspose(node, cancel, err, errCap);
        case kOpMaxPool:
            return execPool(node, true, err, errCap);
        case kOpAveragePool:
            return execPool(node, false, err, errCap);
        case kOpGlobalAveragePool: {
            const Tensor& x = tensor(node.inputs[0]);
            if (x.dims.size() != 4) {
                setError(err, errCap, "GlobalAveragePool expects 4D tensor");
                return -1;
            }
            const int n = static_cast<int>(x.dims[0]), c = static_cast<int>(x.dims[1]);
            const int hw = static_cast<int>(x.dims[2] * x.dims[3]);
            Tensor& y = values[node.outputs[0]];
            y.dtype = kF32;
            y.storage = kStoreF32;
            y.dims = {n, c, 1, 1};
            y.f32.resize(static_cast<std::size_t>(n) * c);
            const float inv = hw > 0 ? 1.f / hw : 0.f;
            for (int i = 0; i < n * c; ++i) {
                const float* p = x.f32.data() + std::ptrdiff_t(i) * hw;
                float s = 0.f;
                for (int j = 0; j < hw; ++j)
                    s += p[j];
                y.f32[i] = s * inv;
            }
            return 1;
        }
        case kOpResize: {
            const Tensor& x = tensor(node.inputs[0]);
            if (x.dims.size() != 4) {
                setError(err, errCap, "Resize expects 4D tensor");
                return -1;
            }
            const int n = static_cast<int>(x.dims[0]), c = static_cast<int>(x.dims[1]);
            const int ih = static_cast<int>(x.dims[2]), iw = static_cast<int>(x.dims[3]);
            int oh = ih, ow = iw;
            double sh = 1., sw = 1.;
            if (node.inputs.size() >= 4 && node.inputs[3] >= 0 && tensor(node.inputs[3]).i64.size() == 4) {
                oh = static_cast<int>(tensor(node.inputs[3]).i64[2]);
                ow = static_cast<int>(tensor(node.inputs[3]).i64[3]);
                sh = double(oh) / ih;
                sw = double(ow) / iw;
            } else if (node.inputs.size() >= 3 && node.inputs[2] >= 0 && tensor(node.inputs[2]).f32.size() == 4) {
                sh = tensor(node.inputs[2]).f32[2];
                sw = tensor(node.inputs[2]).f32[3];
                oh = static_cast<int>(std::floor(ih * sh));
                ow = static_cast<int>(std::floor(iw * sw));
            }
            Tensor& y = values[node.outputs[0]];
            y.dtype = kF32;
            y.storage = kStoreF32;
            y.dims = {n, c, oh, ow};
            y.f32.resize(static_cast<std::size_t>(n) * c * oh * ow);
            for (int b = 0; b < n * c; ++b) {
                const float* xp = x.f32.data() + std::ptrdiff_t(b) * ih * iw;
                float* yp = y.f32.data() + std::ptrdiff_t(b) * oh * ow;
                for (int oy = 0; oy < oh; ++oy) {
                    const int iy = std::min(ih - 1, std::max(0, static_cast<int>(std::floor(oy / sh))));
                    for (int ox = 0; ox < ow; ++ox) {
                        const int ix = std::min(iw - 1, std::max(0, static_cast<int>(std::floor(ox / sw))));
                        yp[oy * ow + ox] = xp[iy * iw + ix];
                    }
                }
            }
            return 1;
        }
        case kOpMatMul:
            return execMatMul(node, cancel, err, errCap);
        case kOpMatMulTransB:
            return execMatMulTransB(node, cancel, err, errCap);
        case kOpAdd:
        case kOpSub:
        case kOpMul:
        case kOpDiv:
        case kOpPow:
            return execBinary(node, node.opcode, err, errCap);
        case kOpRelu: {
            const Tensor& x = tensor(node.inputs[0]);
            Tensor& y = values[node.outputs[0]];
            y.dtype = kF32;
            y.storage = kStoreF32;
            y.dims = x.dims;
            y.f32.resize(x.f32.size());
            for (std::size_t i = 0; i < x.f32.size(); ++i)
                y.f32[i] = x.f32[i] > 0.f ? x.f32[i] : 0.f;
            return 1;
        }
        case kOpSigmoid: {
            const Tensor& x = tensor(node.inputs[0]);
            Tensor& y = values[node.outputs[0]];
            y.dtype = kF32;
            y.storage = kStoreF32;
            y.dims = x.dims;
            y.f32.resize(x.f32.size());
            for (std::size_t i = 0; i < x.f32.size(); ++i)
                y.f32[i] = 1.f / (1.f + std::exp(-x.f32[i]));
            return 1;
        }
        case kOpHardSigmoid: {
            const float alpha = node.floats.size() > 0 ? node.floats[0] : 0.2f;
            const float beta = node.floats.size() > 1 ? node.floats[1] : 0.5f;
            const Tensor& x = tensor(node.inputs[0]);
            Tensor& y = values[node.outputs[0]];
            y.dtype = kF32;
            y.storage = kStoreF32;
            y.dims = x.dims;
            y.f32.resize(x.f32.size());
            for (std::size_t i = 0; i < x.f32.size(); ++i)
                y.f32[i] = std::min(1.f, std::max(0.f, alpha * x.f32[i] + beta));
            return 1;
        }
        case kOpSqrt: {
            const Tensor& x = tensor(node.inputs[0]);
            Tensor& y = values[node.outputs[0]];
            y.dtype = kF32;
            y.storage = kStoreF32;
            y.dims = x.dims;
            y.f32.resize(x.f32.size());
            for (std::size_t i = 0; i < x.f32.size(); ++i)
                y.f32[i] = std::sqrt(x.f32[i]);
            return 1;
        }
        case kOpErf: {
            const Tensor& x = tensor(node.inputs[0]);
            Tensor& y = values[node.outputs[0]];
            y.dtype = kF32;
            y.storage = kStoreF32;
            y.dims = x.dims;
            y.f32.resize(x.f32.size());
            for (std::size_t i = 0; i < x.f32.size(); ++i)
                y.f32[i] = std::erff(x.f32[i]);
            return 1;
        }
        case kOpReduceMean: {
            const Tensor& x = tensor(node.inputs[0]);
            const int rank = static_cast<int>(x.dims.size());
            const bool keepdims = node.ints.empty() || node.ints[0] != 0;
            std::vector<bool> reduce(rank, false);
            for (std::size_t i = 1; i < node.ints.size(); ++i) {
                int ax = static_cast<int>(node.ints[i]);
                if (ax < 0)
                    ax += rank;
                if (ax < 0 || ax >= rank) {
                    setError(err, errCap, "ReduceMean axis out of range");
                    return -1;
                }
                reduce[ax] = true;
            }
            if (node.ints.size() <= 1)
                std::fill(reduce.begin(), reduce.end(), true);
            std::vector<std::int64_t> keptDims, outDims;
            std::size_t reduceCount = 1;
            for (int i = 0; i < rank; ++i) {
                if (reduce[i]) {
                    reduceCount *= static_cast<std::size_t>(x.dims[i]);
                    if (keepdims)
                        outDims.push_back(1);
                    keptDims.push_back(1);
                } else {
                    outDims.push_back(x.dims[i]);
                    keptDims.push_back(x.dims[i]);
                }
            }
            Tensor& y = values[node.outputs[0]];
            y.dtype = kF32;
            y.storage = kStoreF32;
            y.dims = outDims;
            y.f32.assign(elementCount(keptDims), 0.f);
            std::vector<std::size_t> outStr(rank, 0);
            std::size_t s = 1;
            for (int i = rank - 1; i >= 0; --i) {
                outStr[i] = reduce[i] ? 0 : s;
                s *= static_cast<std::size_t>(keptDims[i]);
            }
            const std::size_t inTotal = x.f32.size();
            for (std::size_t idx = 0; idx < inTotal; ++idx) {
                std::size_t rem = idx, oi = 0;
                for (int i = rank - 1; i >= 0; --i) {
                    const std::size_t d = static_cast<std::size_t>(x.dims[i]);
                    const std::size_t c = rem % d;
                    rem /= d;
                    oi += c * outStr[i];
                }
                y.f32[oi] += x.f32[idx];
            }
            const float inv = reduceCount > 0 ? 1.f / reduceCount : 0.f;
            for (float& v : y.f32)
                v *= inv;
            return 1;
        }
        case kOpSoftmax: {
            const Tensor& x = tensor(node.inputs[0]);
            const int rank = static_cast<int>(x.dims.size());
            int axis = node.ints.empty() ? -1 : static_cast<int>(node.ints[0]);
            if (axis < 0)
                axis += rank;
            if (axis < 0 || axis >= rank) {
                setError(err, errCap, "Softmax axis out of range");
                return -1;
            }
            std::size_t outer = 1, inner = 1;
            const std::size_t dim = static_cast<std::size_t>(x.dims[axis]);
            for (int i = 0; i < axis; ++i)
                outer *= static_cast<std::size_t>(x.dims[i]);
            for (int i = axis + 1; i < rank; ++i)
                inner *= static_cast<std::size_t>(x.dims[i]);
            Tensor& y = values[node.outputs[0]];
            y.dtype = kF32;
            y.storage = kStoreF32;
            y.dims = x.dims;
            y.f32.resize(x.f32.size());
            for (std::size_t o = 0; o < outer; ++o) {
                for (std::size_t in = 0; in < inner; ++in) {
                    const std::size_t base = o * dim * inner + in;
                    float mx = -std::numeric_limits<float>::infinity();
                    for (std::size_t d = 0; d < dim; ++d)
                        mx = std::max(mx, x.f32[base + d * inner]);
                    float sum = 0.f;
                    for (std::size_t d = 0; d < dim; ++d) {
                        const float e = std::exp(x.f32[base + d * inner] - mx);
                        y.f32[base + d * inner] = e;
                        sum += e;
                    }
                    const float inv = 1.f / sum;
                    for (std::size_t d = 0; d < dim; ++d)
                        y.f32[base + d * inner] *= inv;
                }
            }
            return 1;
        }
        case kOpConcat: {
            const Tensor& first = tensor(node.inputs[0]);
            const int rank = static_cast<int>(first.dims.size());
            int axis = node.ints.empty() ? 0 : static_cast<int>(node.ints[0]);
            if (axis < 0)
                axis += rank;
            std::vector<std::int64_t> outDims = first.dims;
            outDims[axis] = 0;
            for (auto tid : node.inputs)
                outDims[axis] += tensor(tid).dims[axis];
            Tensor& y = values[node.outputs[0]];
            y.dtype = first.dtype;
            y.storage = first.dtype == kI64 ? kStoreI64 : kStoreF32;
            y.dims = outDims;
            std::size_t outer = 1, inner = 1;
            for (int i = 0; i < axis; ++i)
                outer *= static_cast<std::size_t>(outDims[i]);
            for (int i = axis + 1; i < rank; ++i)
                inner *= static_cast<std::size_t>(outDims[i]);
            const std::size_t total = elementCount(outDims);
            if (y.dtype == kI64) {
                y.i64.resize(total);
                for (std::size_t o = 0; o < outer; ++o) {
                    std::size_t axOff = 0;
                    for (auto tid : node.inputs) {
                        const auto& src = tensor(tid);
                        const std::size_t chunk = static_cast<std::size_t>(src.dims[axis]) * inner;
                        std::memcpy(y.i64.data() + (o * static_cast<std::size_t>(outDims[axis]) * inner + axOff),
                                    src.i64.data() + o * chunk, chunk * sizeof(std::int64_t));
                        axOff += chunk;
                    }
                }
            } else {
                y.f32.resize(total);
                for (std::size_t o = 0; o < outer; ++o) {
                    std::size_t axOff = 0;
                    for (auto tid : node.inputs) {
                        const auto& src = tensor(tid);
                        const std::size_t chunk = static_cast<std::size_t>(src.dims[axis]) * inner;
                        std::memcpy(y.f32.data() + (o * static_cast<std::size_t>(outDims[axis]) * inner + axOff),
                                    src.f32.data() + o * chunk, chunk * sizeof(float));
                        axOff += chunk;
                    }
                }
            }
            return 1;
        }
        case kOpReshape: {
            const Tensor& x = tensor(node.inputs[0]);
            const Tensor& s = tensor(node.inputs[1]);
            const bool allowZero = !node.ints.empty() && node.ints[0] != 0;
            std::vector<std::int64_t> outDims = s.i64;
            int negIdx = -1;
            std::int64_t known = 1;
            const std::int64_t total = static_cast<std::int64_t>(x.numel());
            for (int i = 0; i < static_cast<int>(outDims.size()); ++i) {
                if (outDims[i] == 0 && !allowZero)
                    outDims[i] = x.dims[i];
                if (outDims[i] == -1) {
                    negIdx = i;
                } else {
                    known *= outDims[i];
                }
            }
            if (negIdx >= 0 && known > 0)
                outDims[negIdx] = total / known;
            Tensor& y = values[node.outputs[0]];
            y.dtype = x.dtype;
            y.storage = x.storage;
            y.dims = std::move(outDims);
            if (x.dtype == kI64)
                y.i64 = x.i64;
            else
                y.f32 = x.f32;
            return 1;
        }
        case kOpTranspose: {
            const Tensor& x = tensor(node.inputs[0]);
            const int rank = static_cast<int>(x.dims.size());
            std::vector<int> perm(rank);
            for (int i = 0; i < rank; ++i)
                perm[i] = node.ints.empty() ? (rank - 1 - i) : static_cast<int>(node.ints[i]);
            std::vector<std::int64_t> outDims(rank);
            std::vector<std::size_t> inStr(rank, 1), outToIn(rank);
            for (int i = rank - 2; i >= 0; --i)
                inStr[i] = inStr[i + 1] * static_cast<std::size_t>(x.dims[i + 1]);
            for (int i = 0; i < rank; ++i) {
                outDims[i] = x.dims[perm[i]];
                outToIn[i] = inStr[perm[i]];
            }
            Tensor& y = values[node.outputs[0]];
            y.dtype = kF32;
            y.storage = kStoreF32;
            y.dims = outDims;
            const std::size_t total = x.f32.size();
            y.f32.resize(total);
            if (rank == 4 && perm[0] == 0) {
                const int d0 = static_cast<int>(outDims[0]), d1 = static_cast<int>(outDims[1]),
                          d2 = static_cast<int>(outDims[2]), d3 = static_cast<int>(outDims[3]);
                const std::size_t s0 = outToIn[0], s1 = outToIn[1], s2 = outToIn[2], s3 = outToIn[3];
                for (int i0 = 0; i0 < d0; ++i0)
                    for (int i1 = 0; i1 < d1; ++i1)
                        for (int i2 = 0; i2 < d2; ++i2) {
                            const std::size_t base = i0 * s0 + i1 * s1 + i2 * s2;
                            float* dst = y.f32.data() + ((std::size_t(i0) * d1 + i1) * d2 + i2) * d3;
                            for (int i3 = 0; i3 < d3; ++i3)
                                dst[i3] = x.f32[base + i3 * s3];
                        }
                return 1;
            }
            for (std::size_t idx = 0; idx < total; ++idx) {
                std::size_t rem = idx, ii = 0;
                for (int i = rank - 1; i >= 0; --i) {
                    const std::size_t d = static_cast<std::size_t>(outDims[i]);
                    const std::size_t c = rem % d;
                    rem /= d;
                    ii += c * outToIn[i];
                }
                y.f32[idx] = x.f32[ii];
            }
            return 1;
        }
        case kOpSqueeze: {
            const Tensor& x = tensor(node.inputs[0]);
            const int rank = static_cast<int>(x.dims.size());
            std::vector<bool> drop(rank, false);
            const auto& axes = (node.inputs.size() >= 2 && node.inputs[1] >= 0) ? tensor(node.inputs[1]).i64 : node.ints;
            if (axes.empty()) {
                for (int i = 0; i < rank; ++i)
                    if (x.dims[i] == 1)
                        drop[i] = true;
            } else {
                for (auto a : axes) {
                    int ax = static_cast<int>(a);
                    if (ax < 0)
                        ax += rank;
                    if (ax >= 0 && ax < rank)
                        drop[ax] = true;
                }
            }
            Tensor& y = values[node.outputs[0]];
            y.dtype = x.dtype;
            y.storage = x.storage;
            y.dims.clear();
            for (int i = 0; i < rank; ++i)
                if (!drop[i])
                    y.dims.push_back(x.dims[i]);
            if (x.dtype == kI64)
                y.i64 = x.i64;
            else
                y.f32 = x.f32;
            return 1;
        }
        case kOpUnsqueeze: {
            const Tensor& x = tensor(node.inputs[0]);
            const auto& axes = (node.inputs.size() >= 2 && node.inputs[1] >= 0) ? tensor(node.inputs[1]).i64 : node.ints;
            const int outRank = static_cast<int>(x.dims.size() + axes.size());
            std::vector<bool> insert(outRank, false);
            for (auto a : axes) {
                int ax = static_cast<int>(a);
                if (ax < 0)
                    ax += outRank;
                if (ax < 0 || ax >= outRank) {
                    setError(err, errCap, "Unsqueeze axis out of range");
                    return -1;
                }
                insert[ax] = true;
            }
            Tensor& y = values[node.outputs[0]];
            y.dtype = x.dtype;
            y.storage = x.storage;
            y.dims.resize(outRank);
            std::size_t xi = 0;
            for (int i = 0; i < outRank; ++i)
                y.dims[i] = insert[i] ? 1 : x.dims[xi++];
            if (x.dtype == kI64)
                y.i64 = x.i64;
            else
                y.f32 = x.f32;
            return 1;
        }
        case kOpSlice: {
            const Tensor& x = tensor(node.inputs[0]);
            const int rank = static_cast<int>(x.dims.size());
            const auto& startsIn = tensor(node.inputs[1]).i64;
            const auto& endsIn = tensor(node.inputs[2]).i64;
            std::vector<std::int64_t> axes, steps(startsIn.size(), 1);
            if (node.inputs.size() >= 4 && node.inputs[3] >= 0)
                axes = tensor(node.inputs[3]).i64;
            else
                for (std::size_t i = 0; i < startsIn.size(); ++i)
                    axes.push_back(static_cast<std::int64_t>(i));
            if (node.inputs.size() >= 5 && node.inputs[4] >= 0)
                steps = tensor(node.inputs[4]).i64;

            std::vector<std::int64_t> begin(rank, 0), step(rank, 1), outDims = x.dims;
            for (std::size_t i = 0; i < axes.size(); ++i) {
                int ax = static_cast<int>(axes[i]);
                if (ax < 0)
                    ax += rank;
                const std::int64_t dim = x.dims[ax];
                std::int64_t st = steps[i];
                std::int64_t s = startsIn[i], e = endsIn[i];
                if (s < 0) s += dim;
                if (e < 0) e += dim;
                if (st > 0) {
                    s = std::clamp<std::int64_t>(s, 0, dim);
                    e = std::clamp<std::int64_t>(e, 0, dim);
                    outDims[ax] = e > s ? (e - s + st - 1) / st : 0;
                } else {
                    s = std::clamp<std::int64_t>(s, 0, dim - 1);
                    e = std::clamp<std::int64_t>(e, -1, dim - 1);
                    outDims[ax] = s > e ? (s - e - st - 1) / (-st) : 0;
                }
                begin[ax] = s;
                step[ax] = st;
            }
            Tensor& y = values[node.outputs[0]];
            y.dtype = x.dtype;
            y.storage = x.storage;
            y.dims = outDims;
            std::vector<std::size_t> inStr(rank, 1);
            for (int i = rank - 2; i >= 0; --i)
                inStr[i] = inStr[i + 1] * static_cast<std::size_t>(x.dims[i + 1]);
            const std::size_t total = elementCount(outDims);
            if (x.dtype == kI64)
                y.i64.resize(total);
            else
                y.f32.resize(total);
            for (std::size_t idx = 0; idx < total; ++idx) {
                std::size_t rem = idx, ii = 0;
                for (int i = rank - 1; i >= 0; --i) {
                    const std::size_t d = static_cast<std::size_t>(outDims[i]);
                    const std::size_t c = rem % d;
                    rem /= d;
                    ii += static_cast<std::size_t>(begin[i] + static_cast<std::int64_t>(c) * step[i]) * inStr[i];
                }
                if (x.dtype == kI64)
                    y.i64[idx] = x.i64[ii];
                else
                    y.f32[idx] = x.f32[ii];
            }
            return 1;
        }
        case kOpShape: {
            const Tensor& x = tensor(node.inputs[0]);
            Tensor& y = values[node.outputs[0]];
            y.dtype = kI64;
            y.storage = kStoreI64;
            y.dims = {static_cast<std::int64_t>(x.dims.size())};
            y.i64 = x.dims;
            return 1;
        }
        case kOpBatchNorm: {
            const Tensor& x = tensor(node.inputs[0]);
            const Tensor& gamma = tensor(node.inputs[1]);
            const Tensor& beta = tensor(node.inputs[2]);
            const Tensor& mean = tensor(node.inputs[3]);
            const Tensor& var = tensor(node.inputs[4]);
            const float eps = node.floats.empty() ? 1e-5f : node.floats[0];
            const int n = static_cast<int>(x.dims[0]);
            const int c = static_cast<int>(x.dims[1]);
            const std::size_t hw = x.numel() / (std::size_t(n) * c);
            Tensor& y = values[node.outputs[0]];
            y.dtype = kF32;
            y.storage = kStoreF32;
            y.dims = x.dims;
            y.f32.resize(x.f32.size());
            for (int b = 0; b < n; ++b) {
                for (int ch = 0; ch < c; ++ch) {
                    const float sc = gamma.f32[ch] / std::sqrt(var.f32[ch] + eps);
                    const float sh = beta.f32[ch] - mean.f32[ch] * sc;
                    const float* xp = x.f32.data() + (std::ptrdiff_t(b) * c + ch) * hw;
                    float* yp = y.f32.data() + (std::ptrdiff_t(b) * c + ch) * hw;
                    for (std::size_t i = 0; i < hw; ++i)
                        yp[i] = xp[i] * sc + sh;
                }
            }
            return 1;
        }
        default:
            setError(err, errCap, "Unknown opcode in .oknn");
            return -1;
        }
    }
};

OKAP_OCR_API int okap_ocr_abi() {
    return 1;
}

OKAP_OCR_API OkapOcrModel* okap_ocr_load(const wchar_t* path, char* error, unsigned errorCapacity) {
    if (!path) {
        setError(error, errorCapacity, "Null model path");
        return nullptr;
    }
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        setError(error, errorCapacity, "Cannot open .oknn model file");
        return nullptr;
    }
    LARGE_INTEGER fsize{};
    if (!GetFileSizeEx(h, &fsize) || fsize.QuadPart < 24 || fsize.QuadPart > 512LL * 1024 * 1024) {
        CloseHandle(h);
        setError(error, errorCapacity, "Invalid .oknn model size");
        return nullptr;
    }
    std::vector<std::uint8_t> raw(static_cast<std::size_t>(fsize.QuadPart));
    DWORD got = 0;
    const bool readOk = ReadFile(h, raw.data(), static_cast<DWORD>(raw.size()), &got, nullptr) && got == raw.size();
    CloseHandle(h);
    if (!readOk) {
        setError(error, errorCapacity, "Failed to read .oknn model file");
        return nullptr;
    }

    try {
        ByteReader rd{raw.data(), raw.size()};
        char magic[8]{};
        if (!rd.readRaw(magic, 8) || std::memcmp(magic, kMagic, 8) != 0) {
            setError(error, errorCapacity, "Bad .oknn magic");
            return nullptr;
        }
        auto m = std::make_unique<OkapOcrModel>();
        m->avx2 = hasAvx2Fma();
        std::uint32_t numNodes = 0, numInits = 0;
        if (!rd.read(m->numTensors) || !rd.read(m->inputId) || !rd.read(m->outputId) || !rd.read(numNodes) ||
            !rd.read(numInits)) {
            setError(error, errorCapacity, "Truncated .oknn header");
            return nullptr;
        }
        if (!m->numTensors || m->inputId >= m->numTensors || m->outputId >= m->numTensors) {
            setError(error, errorCapacity, "Invalid tensor ids in .oknn");
            return nullptr;
        }
        m->inits.resize(m->numTensors);
        m->isInit.assign(m->numTensors, false);
        for (std::uint32_t i = 0; i < numInits; ++i) {
            std::uint32_t tid = 0;
            std::uint8_t dt = 0, st = 0, rank = 0, pad = 0;
            if (!rd.read(tid) || !rd.read(dt) || !rd.read(st) || !rd.read(rank) || !rd.read(pad) ||
                tid >= m->numTensors) {
                setError(error, errorCapacity, "Malformed .oknn initializer header");
                return nullptr;
            }
            Tensor t;
            t.dtype = static_cast<DType>(dt);
            t.storage = static_cast<Storage>(st);
            if (!rd.readVec(t.dims, rank)) {
                setError(error, errorCapacity, "Truncated .oknn initializer dims");
                return nullptr;
            }
            const std::size_t n = t.numel();
            if (st == kStoreF32) {
                if (!rd.readVec(t.f32, n))
                    return nullptr;
            } else if (st == kStoreF16) {
                std::vector<std::uint16_t> u16;
                if (!rd.readVec(u16, n))
                    return nullptr;
                t.f32.resize(n);
                for (std::size_t j = 0; j < n; ++j)
                    t.f32[j] = fp16ToFp32(u16[j]);
                t.storage = kStoreF32;
            } else if (st == kStoreQ8Row) {
                if (!rd.read(t.qRows) || !rd.read(t.qCols) ||
                    std::size_t(t.qRows) * t.qCols != n ||
                    !rd.readVec(t.qScales, t.qRows) ||
                    !rd.readVec(t.qData, n)) {
                    setError(error, errorCapacity, "Malformed Q8 initializer");
                    return nullptr;
                }
            } else if (st == kStoreI64) {
                if (!rd.readVec(t.i64, n))
                    return nullptr;
            } else {
                setError(error, errorCapacity, "Unknown .oknn storage type");
                return nullptr;
            }
            m->inits[tid] = std::move(t);
            m->isInit[tid] = true;
        }
        if (!rd.readVec(m->lastUse, m->numTensors)) {
            setError(error, errorCapacity, "Truncated .oknn lifetime table");
            return nullptr;
        }
        m->nodes.resize(numNodes);
        for (std::uint32_t i = 0; i < numNodes; ++i) {
            std::uint8_t op = 0, ni = 0, no = 0, nint = 0, nf = 0;
            if (!rd.read(op) || !rd.read(ni) || !rd.read(no) || !rd.read(nint) || !rd.read(nf)) {
                setError(error, errorCapacity, "Truncated .oknn node header");
                return nullptr;
            }
            Node& node = m->nodes[i];
            node.opcode = static_cast<Opcode>(op);
            if (!rd.readVec(node.inputs, ni) || !rd.readVec(node.outputs, no) || !rd.readVec(node.ints, nint) ||
                !rd.readVec(node.floats, nf)) {
                setError(error, errorCapacity, "Truncated .oknn node payload");
                return nullptr;
            }
            for (auto inp : node.inputs)
                if (inp >= static_cast<std::int32_t>(m->numTensors))
                    return nullptr;
            for (auto out : node.outputs)
                if (out >= m->numTensors)
                    return nullptr;
        }
        if (rd.rem != 0) {
            setError(error, errorCapacity, "Trailing bytes in .oknn file");
            return nullptr;
        }
        return m.release();
    } catch (const std::exception& ex) {
        setError(error, errorCapacity, ex.what());
        return nullptr;
    } catch (...) {
        setError(error, errorCapacity, "Unknown error loading .oknn");
        return nullptr;
    }
}

OKAP_OCR_API void okap_ocr_free(OkapOcrModel* model) {
    delete model;
}

OKAP_OCR_API int okap_ocr_run(OkapOcrModel* model, const float* input, int n, int c, int h, int w,
                              const std::atomic<bool>* cancel, const float** outData, std::int64_t* outDims,
                              int* outRank, char* error, unsigned errorCapacity) {
    if (!model || !input || !outData || !outDims || !outRank || n <= 0 || c <= 0 || h <= 0 || w <= 0) {
        setError(error, errorCapacity, "Invalid okap_ocr_run arguments");
        return -1;
    }
    try {
        if (model->stopped(cancel))
            return 0;
        model->values.resize(model->numTensors);
        for (std::uint32_t i = 0; i < model->numTensors; ++i) {
            if (!model->isInit[i])
                model->values[i].reset();
        }
        Tensor& in = model->values[model->inputId];
        in.dtype = kF32;
        in.storage = kStoreF32;
        in.dims = {n, c, h, w};
        const std::size_t inCount = static_cast<std::size_t>(n) * c * h * w;
        in.f32.assign(input, input + inCount);

        const int totalNodes = static_cast<int>(model->nodes.size());
        for (int ni = 0; ni < totalNodes; ++ni) {
            if (model->stopped(cancel))
                return 0;
            const Node& node = model->nodes[ni];
            const int rc = model->execNode(node, cancel, error, errorCapacity);
            if (rc <= 0)
                return rc;
            for (const auto inp : node.inputs) {
                if (inp >= 0 && !model->isInit[inp] && model->lastUse[inp] == ni)
                    model->values[inp].reset();
            }
        }
        if (model->stopped(cancel))
            return 0;
        Tensor& out = model->values[model->outputId];
        if (out.dtype != kF32 || out.dims.size() > 8) {
            setError(error, errorCapacity, "Unexpected output tensor type or rank");
            return -1;
        }
        model->lastOutput = std::move(out.f32);
        *outData = model->lastOutput.data();
        *outRank = static_cast<int>(out.dims.size());
        for (std::size_t i = 0; i < out.dims.size(); ++i)
            outDims[i] = out.dims[i];
        return 1;
    } catch (const std::exception& ex) {
        setError(error, errorCapacity, ex.what());
        return -1;
    } catch (...) {
        setError(error, errorCapacity, "Unhandled inference error");
        return -1;
    }
}
