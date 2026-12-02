// This translation unit lives in the demand-loaded native vision module.
#include "runtime.h"
#include <opencv2/imgproc.hpp>

#include <array>
#include <cmath>
#include <cstring>

namespace {
using namespace lite;
using daily::Filter;
struct Pattern { const char* name; Rect box; const unsigned char* bgr; };
#include "daily_templates.inc"

const Pattern* patternFor(const char* name) {
    if (name) for (const auto& p : patterns) if (std::strcmp(p.name, name) == 0) return &p;
    return nullptr;
}

cv::Mat bgr(const Image& image) {
    cv::Mat packed(image.rect.h, image.rect.w, CV_8UC4, const_cast<std::uint32_t*>(image.pixels),
                   static_cast<std::size_t>(image.stride) * 4);
    cv::Mat color;
    cv::cvtColor(packed, color, cv::COLOR_BGRA2BGR);
    return color;
}

cv::Mat contrast(const cv::Mat& color) {
    cv::Mat gradient;
    cv::morphologyEx(color, gradient, cv::MORPH_GRADIENT, cv::Mat());
    std::array<cv::Mat, 3> channels;
    cv::split(gradient, channels.data());
    return cv::max(cv::max(channels[0], channels[1]), channels[2]);
}

cv::Mat templateMask(const cv::Mat& patch, Filter filter) {
    cv::Mat hsv, mask;
    cv::cvtColor(patch, hsv, cv::COLOR_BGR2HSV);
    if (filter == Filter::red) {
        cv::Mat other;
        cv::inRange(hsv, cv::Scalar(0,60,100), cv::Scalar(10,255,255), mask);
        cv::inRange(hsv, cv::Scalar(170,60,100), cv::Scalar(180,255,255), other);
        cv::bitwise_or(mask, other, mask);
    } else cv::inRange(hsv, cv::Scalar(0,0,200), cv::Scalar(180,50,255), mask);
    cv::morphologyEx(mask, mask, cv::MORPH_CLOSE, cv::Mat::ones(2, 2, CV_8U));
    if (filter == Filter::inverseWhite) cv::bitwise_not(mask, mask);
    return mask;
}
} // namespace

extern "C" __declspec(dllexport) int okap_daily_geometry(const char* name, lite::Rect* out) {
    const auto* p = patternFor(name);
    if (!p || !out) return 0;
    *out = p->box;
    return 1;
}

extern "C" __declspec(dllexport) int okap_daily_match(const char* name, const lite::Image* image,
                                                       int filterId, double threshold, lite::Rect* hit) {
    const auto* p = patternFor(name);
    if (!p || !image || !*image || !hit || image->stride < image->rect.w ||
        image->rect.w < p->box.w || image->rect.h < p->box.h) return 0;
    try {
        auto area = bgr(*image);
        cv::Mat patch(p->box.h, p->box.w, CV_8UC3, const_cast<unsigned char*>(p->bgr));
        cv::Mat mask;
        const auto filter = static_cast<Filter>(filterId);
        if (filter == Filter::gray) {
            cv::cvtColor(area, area, cv::COLOR_BGR2GRAY);
            cv::cvtColor(patch, patch, cv::COLOR_BGR2GRAY);
        } else if (filter == Filter::contrast) {
            area = contrast(area);
            patch = contrast(patch);
        } else if (filter != Filter::color) mask = templateMask(patch, filter);
        cv::Mat scores;
        cv::matchTemplate(area, patch, scores, cv::TM_CCOEFF_NORMED, mask);
        double best = -1.0;
        cv::Point point{};
        // Masked correlation returns NaN/Inf for regions with zero variance.
        for (int y = 0; y < scores.rows; ++y) {
            const float* row = scores.ptr<float>(y);
            for (int x = 0; x < scores.cols; ++x)
                if (std::isfinite(row[x]) && row[x] > best) { best = row[x]; point = {x,y}; }
        }
        if (best < threshold) return 0;
        *hit = {image->rect.x + point.x, image->rect.y + point.y, p->box.w, p->box.h};
        return 1;
    } catch (const std::exception&) { return 0; }
}

extern "C" __declspec(dllexport) int okap_daily_loading(const lite::Image* band) {
    if (!band || !*band || band->rect.w != 1920 || band->rect.h != 44 || band->stride < 1920) return 0;
    try {
        cv::Mat labels, stats, centers;
        const auto edges = contrast(bgr(*band)) > 10;
        const int components = cv::connectedComponentsWithStats(edges, labels, stats, centers);
        constexpr int starts[]{305,584,1054,1356}, ends[]{564,866,1336,1615};
        bool seen[4]{};
        for (int i = 1; i < components; ++i) {
            const auto* row = stats.ptr<int>(i);
            const int x=row[cv::CC_STAT_LEFT], y=row[cv::CC_STAT_TOP], w=row[cv::CC_STAT_WIDTH], h=row[cv::CC_STAT_HEIGHT];
            if (w < 220 || h > 24 || std::abs(y + .5*h - 22) > 8) continue;
            for (int j = 0; j < 4; ++j) if (std::abs(x-starts[j]) <= 12 && std::abs(x+w-ends[j]) <= 12) seen[j] = true;
        }
        return (seen[0]+seen[1]+seen[2]+seen[3]) >= 3;
    } catch (const std::exception&) { return 0; }
}
