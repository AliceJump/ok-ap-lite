#include "detector.h"
#include "../vision_api.h"
#include <opencv2/imgproc.hpp>
#include <cmath>

namespace {
using namespace lite::jenga;

cv::Mat frameOf(const std::uint32_t* pixels, int w, int h, int stride) {
    if (!pixels || stride < w || std::min(w, h) < 120 || std::abs(double(w) / h - 16.0 / 9.0) > 0.04) return {};
    cv::Mat raw(h, w, CV_8UC4, const_cast<std::uint32_t*>(pixels), std::size_t(stride) * sizeof(*pixels));
    if (w == 1920 && h == 1080) return raw;
    cv::Mat frame;
    cv::resize(raw, frame, cv::Size(1920, 1080));
    return frame;
}
} // namespace

#define OKAP_EXPORT extern "C" __declspec(dllexport)

OKAP_EXPORT void* okap_jenga_create() noexcept {
    try {
        return new Detector;
    } catch (...) {
        return nullptr;
    }
}

OKAP_EXPORT void okap_jenga_destroy(void* object) noexcept { delete static_cast<Detector*>(object); }

OKAP_EXPORT void okap_jenga_reset(void* object, int clearLearned) noexcept {
    if (auto* d = static_cast<Detector*>(object)) d->reset(clearLearned != 0);
}

OKAP_EXPORT void okap_jenga_set_scale(void* object, double pixels) noexcept {
    if (auto* d = static_cast<Detector*>(object)) d->pixelsPerUnit = pixels;
}

OKAP_EXPORT int okap_jenga_detect(void* object, const std::uint32_t* pixels, int width, int height, int stride,
                                  Observation* output) noexcept {
    if (!object || !output) return -1;
    try {
        const auto frame = frameOf(pixels, width, height, stride);
        if (frame.empty()) return 0;
        auto found = static_cast<Detector*>(object)->detect(frame);
        if (!found) return 0;
        *output = *found;
        return 1;
    } catch (...) {
        return -1;
    }
}

OKAP_EXPORT int okap_jenga_placement(void* object, const std::uint32_t* pixels, int width, int height,
                                     int stride) noexcept {
    if (!object) return -1;
    try {
        const auto frame = frameOf(pixels, width, height, stride);
        if (frame.empty()) return static_cast<int>(Result::none);
        return static_cast<int>(static_cast<Detector*>(object)->placementResult(frame));
    } catch (...) {
        return -1;
    }
}

OKAP_EXPORT int okap_jenga_remember(void* object, const std::uint32_t* pixels, int width, int height, int stride,
                                    const Piece* piece) noexcept {
    if (!object || !piece) return -1;
    try {
        const auto frame = frameOf(pixels, width, height, stride);
        if (frame.empty()) return -1;
        static_cast<Detector*>(object)->remember(frame, *piece);
        return 1;
    } catch (...) {
        return -1;
    }
}

OKAP_EXPORT int okap_jenga_learn(void* object, int confirmed) noexcept {
    if (!object) return -1;
    try {
        static_cast<Detector*>(object)->learn(confirmed != 0);
        return 1;
    } catch (...) {
        return -1;
    }
}
