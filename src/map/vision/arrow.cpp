#include "abi.h"
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace {
struct Shape {
    double sine{}, cosine{};
    std::vector<unsigned short> pixels;
};
const std::array<Shape, 360>& shapes() {
    static const auto values = [] {
        std::array<Shape, 360> result;
        for (int angle = 0; angle < 360; ++angle) {
            auto& s = result[angle];
            double radians = angle * CV_PI / 180;
            s.sine = std::sin(radians);
            s.cosine = std::cos(radians);
            for (int y = -19; y <= 19; ++y)
                for (int x = -19; x <= 19; ++x) {
                    const double along = s.sine * x - s.cosine * y, across = std::abs(s.cosine * x + s.sine * y);
                    if (along <= 16 - 2.12 * across && along >= -2.2 - .64 * across && across <= 11.7)
                        s.pixels.push_back(static_cast<unsigned short>((y + 19) * 39 + x + 19));
                }
        }
        return result;
    }();
    return values;
}
bool onRecenterButton(const cv::Mat& value, int x, int y, double unit) {
    // Outside the viewport the same arrow is painted on a dark circular button.
    // Compare the disk with the terrain just beyond its rim around its circumference.
    const int h = value.rows, w = value.cols;
    const int margin = std::min({x, y, w - 1 - x, h - 1 - y});
    if (margin < 47. * unit || margin > 155. * unit)
        return false;
    static constexpr double radii[]{27., 31., 44., 47.};
    int count = 0;
    for (int k = 0; k < 32; ++k) {
        const double angle = k * (2. * CV_PI / 32.);
        const double c = std::cos(angle), s = std::sin(angle);
        auto sample = [&](double r) {
            const int row = std::clamp(static_cast<int>(std::nearbyint(y + r * unit * s)), 0, h - 1);
            const int col = std::clamp(static_cast<int>(std::nearbyint(x + r * unit * c)), 0, w - 1);
            return static_cast<float>(value.at<unsigned char>(row, col));
        };
        const float inner = .5f * (sample(radii[0]) + sample(radii[1]));
        const float outer = .5f * (sample(radii[2]) + sample(radii[3]));
        if (outer - inner > 12.f)
            ++count;
    }
    return count >= 23;
}
} // namespace

int okap_map_arrow(const lite::Image* image, int offscreen, lite::map::Marker* out) {
    if (!image || !*image || !out || image->stride < image->rect.w || image->rect.w <= 0 || image->rect.h <= 0)
        return -1;
    try {
        const int h = image->rect.h, w = image->rect.w;
        const double u = h / 1080.;
        cv::Mat src(h, w, CV_8UC4, const_cast<std::uint32_t*>(image->pixels), std::size_t(image->stride) * 4);
        cv::Mat hsv, gold, labels, stats, centroids, brightness, dark;
        cv::cvtColor(src, hsv, cv::COLOR_BGR2HSV);
        cv::inRange(hsv, cv::Scalar(12, 55, 234), cv::Scalar(28, 255, 255), gold);
        const int count = cv::connectedComponentsWithStats(gold, labels, stats, centroids);
        cv::extractChannel(hsv, brightness, 2);
        cv::erode(brightness, dark, cv::Mat::ones(3, 3, CV_8U));
        bool found = false;
        for (int i = 1; i < count; ++i) {
            const auto* row = stats.ptr<int>(i);
            const int bw = row[cv::CC_STAT_WIDTH], bh = row[cv::CC_STAT_HEIGHT], area = row[cv::CC_STAT_AREA];
            if (area < 145 * u * u || area > 315 * u * u || std::min(bw, bh) < 17 * u || std::max(bw, bh) > 36 * u)
                continue;
            const auto* centroid = centroids.ptr<double>(i);
            const double cx = centroid[0], cy = centroid[1];
            const int radius = cvRound(19 * u), x = cvRound(cx), y = cvRound(cy);
            if (x < radius || y < radius || x + radius >= w || y + radius >= h)
                continue;
            cv::Mat component;
            cv::compare(labels(cv::Rect(x - radius, y - radius, 2 * radius + 1, 2 * radius + 1)), i, component,
                        cv::CMP_EQ);
            cv::resize(component, component, cv::Size(39, 39), 0, 0, cv::INTER_NEAREST);
            const unsigned num = cv::countNonZero(component);
            const auto* mask = component.ptr<unsigned char>();
            int yaw = 0;
            double best = 0;
            for (int angle = 0; angle < 360; ++angle) {
                const Shape& s = shapes()[angle];
                if (dark.at<unsigned char>(cvRound(cy + 10 * u * s.cosine), cvRound(cx - 10 * u * s.sine)) > 195)
                    continue;
                unsigned overlap = 0;
                for (auto idx : s.pixels)
                    overlap += mask[idx] != 0;
                const double score = double(overlap) / (s.pixels.size() + num - overlap);
                if (score > best) {
                    best = score;
                    yaw = angle;
                }
            }
            if (best < .60)
                continue;
            const auto& dir = shapes()[yaw];
            const int sx = cvRound(cx - 10 * u * dir.sine), sy = cvRound(cy + 10 * u * dir.cosine),
                      r = std::max(2, cvRound(5 * u));
            if (sx < r || sy < r || sx + r >= w || sy + r >= h)
                continue;
            bool hasDark = false;
            int pale = 0;
            for (int yy = sy - r; yy <= sy + r; ++yy)
                for (int xx = sx - r; xx <= sx + r; ++xx) {
                    auto p = hsv.at<cv::Vec3b>(yy, xx);
                    hasDark |= p[2] < 170;
                    pale += p[1] < 70 && p[2] > 215;
                }
            if (!hasDark || pale < 3 * u * u)
                continue;
            if (onRecenterButton(brightness, x, y, u) != (offscreen != 0))
                continue;
            if (found)
                return 0;
            *out = {cx + .5 - u * (dir.sine + .34 * dir.cosine), cy + .5 + u * (dir.cosine - .34 * dir.sine),
                    double(yaw)};
            found = true;
        }
        return found ? 1 : 0;
    } catch (...) {
        return -1;
    }
}
