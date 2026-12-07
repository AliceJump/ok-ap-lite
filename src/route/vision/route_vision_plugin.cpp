#include "abi.h"
#include <opencv2/calib3d.hpp>
#include <opencv2/features2d.hpp>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <utility>
#include <vector>

namespace {
constexpr double kPi = 3.14159265358979323846;

void configure() {
    static std::once_flag once;
    std::call_once(once, [] { cv::setNumThreads(1); });
}

cv::Mat terrainFilter(const cv::Mat& floatGray) {
    cv::Mat smooth, lowfreq;
    cv::GaussianBlur(floatGray, smooth, cv::Size(0, 0), 1.4);
    cv::GaussianBlur(smooth, lowfreq, cv::Size(0, 0), 5.0);
    cv::Mat detail = smooth - lowfreq;
    cv::Mat sq = detail.mul(detail);
    cv::Mat var;
    cv::GaussianBlur(sq, var, cv::Size(0, 0), 7.0);
    cv::Mat denom;
    cv::sqrt(var + 1.0f, denom);
    cv::Mat norm = detail / denom;
    cv::Mat clipped;
    cv::min(cv::max(norm, -2.0f), 2.0f, clipped);
    return clipped;
}

struct ConeMaps {
    cv::Mat mapX, mapY;
};
const ConeMaps& coneEdgeSamples() {
    static const ConeMaps maps = [] {
        constexpr int kAngles = 360;
        constexpr int kRadii = 39; // 14..52 inclusive
        ConeMaps m{cv::Mat(kAngles, kRadii * 2, CV_32FC1), cv::Mat(kAngles, kRadii * 2, CV_32FC1)};
        for (int a = 0; a < kAngles; ++a) {
            const double rad = a * (kPi / 180.0);
            const double s = std::sin(rad), c = std::cos(rad);
            float* px = m.mapX.ptr<float>(a);
            float* py = m.mapY.ptr<float>(a);
            for (int ri = 0; ri < kRadii; ++ri) {
                const double r = 14.0 + ri;
                const double x = 68.0 + r * s;
                const double y = 68.0 - r * c;
                px[ri] = static_cast<float>(x + 2.0 * c);
                py[ri] = static_cast<float>(y + 2.0 * s);
                px[ri + kRadii] = static_cast<float>(x - 2.0 * c);
                py[ri + kRadii] = static_cast<float>(y - 2.0 * s);
            }
        }
        return m;
    }();
    return maps;
}

struct ChevronShape {
    std::vector<unsigned short> pixels;
};
const std::array<ChevronShape, 180>& minimapChevrons() {
    static const auto shapes = [] {
        std::array<ChevronShape, 180> list;
        for (int idx = 0; idx < 180; ++idx) {
            const double rad = (2.0 * idx) * (kPi / 180.0);
            const double s = std::sin(rad), c = std::cos(rad);
            auto& entry = list[idx];
            for (int dy = -9; dy <= 9; ++dy) {
                for (int dx = -9; dx <= 9; ++dx) {
                    const double forward = dx * s - dy * c;
                    const double side = std::abs(dx * c + dy * s);
                    if (forward <= 8.0 - 2.2 * side && forward >= -1.1 - 0.75 * side)
                        entry.pixels.push_back(static_cast<unsigned short>((dy + 9) * 19 + (dx + 9)));
                }
            }
        }
        return list;
    }();
    return shapes;
}

const cv::Mat& locatorMask() {
    static const cv::Mat mask = [] {
        cv::Mat m(137, 137, CV_8UC1, cv::Scalar(0));
        for (int y = -68; y <= 68; ++y) {
            for (int x = -68; x <= 68; ++x) {
                const int r2 = x * x + y * y;
                if (r2 < 67 * 67 && r2 > 21 * 21)
                    m.at<unsigned char>(y + 68, x + 68) = 255;
            }
        }
        return m;
    }();
    return mask;
}

struct LocatorState {
    cv::Mat reference;
    int refW{}, refH{};
    int atlasW{}, atlasH{};
    double sceneWidth{}, offsetX{}, offsetY{}, rotationDeg{};
    double ratio{};
    bool hasScale{};
    double scale{};
    bool hasPos{};
    double worldX{}, worldZ{};

    void worldToPixel(double wx, double wz, double& px, double& py) const {
        const double s = atlasW / sceneWidth;
        const double dx = wx - offsetX, dz = wz - offsetY;
        const double rad = rotationDeg * (kPi / 180.0);
        const double c = std::cos(rad), sn = std::sin(rad);
        px = atlasW / 2.0 + s * (c * dx + sn * dz);
        py = atlasH / 2.0 - s * (c * dz - sn * dx);
    }

    void pixelToWorld(double px, double py, double& wx, double& wz) const {
        const double units = sceneWidth / atlasW;
        const double rx = (px - atlasW / 2.0) * units;
        const double rz = (atlasH / 2.0 - py) * units;
        const double rad = rotationDeg * (kPi / 180.0);
        const double c = std::cos(rad), sn = std::sin(rad);
        wx = offsetX + c * rx - sn * rz;
        wz = offsetY + sn * rx + c * rz;
    }
};

struct Scenery {
    std::vector<cv::Point2f> xy;
    cv::Mat descriptors;
};

struct SceneMatch {
    std::vector<int> ids;
    std::vector<cv::Point2f> goal;
    std::vector<cv::Point2f> observed;
};

struct RotField {
    double fx0, fx1; // x row of 2x2: [1 + x*x, x*y]
    double fy0, fy1; // y row of 2x2: [x*y, 1 + y*y]
};

RotField rotationFieldAt(cv::Point2f pt) {
    const double x = (pt.x - 240.0) / 325.0;
    const double y = (pt.y - 135.0) / 325.0;
    return {1.0 + x * x, x * y, x * y, 1.0 + y * y};
}

bool solveLstsq2(const std::vector<cv::Point2f>& points, const std::vector<double>& rhsXY, double& r0, double& r1) {
    // Normal equations for 2x2 matrix F^T F r = F^T b
    double a00 = 0.0, a01 = 0.0, a11 = 0.0, b0 = 0.0, b1 = 0.0;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const RotField f = rotationFieldAt(points[i]);
        const double vx = rhsXY[i * 2];
        const double vy = rhsXY[i * 2 + 1];
        a00 += f.fx0 * f.fx0 + f.fy0 * f.fy0;
        a01 += f.fx0 * f.fx1 + f.fy0 * f.fy1;
        a11 += f.fx1 * f.fx1 + f.fy1 * f.fy1;
        b0 += f.fx0 * vx + f.fy0 * vy;
        b1 += f.fx1 * vx + f.fy1 * vy;
    }
    const double det = a00 * a11 - a01 * a01;
    if (std::abs(det) < 1e-12)
        return false;
    r0 = (a11 * b0 - a01 * b1) / det;
    r1 = (a00 * b1 - a01 * b0) / det;
    return std::isfinite(r0) && std::isfinite(r1);
}

double quantileLinear(std::vector<double> values, double q) {
    if (values.empty())
        return 0.0;
    std::sort(values.begin(), values.end());
    const double pos = q * static_cast<double>(values.size() - 1);
    const std::size_t lo = static_cast<std::size_t>(std::floor(pos));
    const std::size_t hi = std::min(values.size() - 1, lo + 1);
    const double frac = pos - static_cast<double>(lo);
    return values[lo] + frac * (values[hi] - values[lo]);
}
} // namespace

int okap_route_abi() { return 1; }

int okap_route_minimap_heading(const lite::Image* image, int camera, double* outHeading) {
    if (!image || !*image || !outHeading || image->stride < image->rect.w || image->rect.w <= 0 || image->rect.h <= 0)
        return -1;
    try {
        configure();
        const int h = image->rect.h, w = image->rect.w;
        cv::Mat bgra(h, w, CV_8UC4, const_cast<std::uint32_t*>(image->pixels), std::size_t(image->stride) * 4);
        if (camera != 0) {
            const int y0 = cvRound(55.0 * h / 1080.0), y1 = cvRound(192.0 * h / 1080.0);
            const int x0 = cvRound(77.0 * w / 1920.0), x1 = cvRound(214.0 * w / 1920.0);
            if (x0 < 0 || y0 < 0 || x1 <= x0 || y1 <= y0 || x1 > w || y1 > h)
                return 0;
            cv::Mat bgr, resized, gray, samples;
            cv::cvtColor(bgra(cv::Rect(x0, y0, x1 - x0, y1 - y0)), bgr, cv::COLOR_BGRA2BGR);
            cv::resize(bgr, resized, cv::Size(137, 137), 0, 0, cv::INTER_LINEAR);
            cv::cvtColor(resized, gray, cv::COLOR_BGR2GRAY);
            const ConeMaps& maps = coneEdgeSamples();
            cv::remap(gray, samples, maps.mapX, maps.mapY, cv::INTER_LINEAR);

            std::array<int, 360> edges{};
            std::array<int, 39> diffs{};
            for (int a = 0; a < 360; ++a) {
                const unsigned char* row = samples.ptr<unsigned char>(a);
                for (int ri = 0; ri < 39; ++ri)
                    diffs[ri] = static_cast<int>(row[ri]) - static_cast<int>(row[ri + 39]);
                std::nth_element(diffs.begin(), diffs.begin() + 19, diffs.end());
                edges[a] = diffs[19];
            }
            std::array<int, 360> scores{};
            int best = 0;
            for (int a = 0; a < 360; ++a) {
                scores[a] = std::min(edges[(a - 49 + 360) % 360], -edges[(a + 49) % 360]);
                if (scores[a] > scores[best])
                    best = a;
            }
            if (scores[best] < 8)
                return 0;
            int maxOther = scores[(best + 13) % 360];
            for (int k = 14; k <= 347; ++k)
                maxOther = std::max(maxOther, scores[(best + k) % 360]);
            if (scores[best] - maxOther < 4)
                return 0;
            *outHeading = static_cast<double>(best);
            return 1;
        }

        const int y0 = cvRound(105.0 * h / 1080.0), y1 = cvRound(142.0 * h / 1080.0);
        const int x0 = cvRound(127.0 * w / 1920.0), x1 = cvRound(164.0 * w / 1920.0);
        if (x0 < 0 || y0 < 0 || x1 <= x0 || y1 <= y0 || x1 > w || y1 > h)
            return 0;
        cv::Mat bgr, resized, hsv, ink, labels, stats, centroids;
        cv::cvtColor(bgra(cv::Rect(x0, y0, x1 - x0, y1 - y0)), bgr, cv::COLOR_BGRA2BGR);
        cv::resize(bgr, resized, cv::Size(37, 37), 0, 0, cv::INTER_LINEAR);
        cv::cvtColor(resized, hsv, cv::COLOR_BGR2HSV);
        cv::inRange(hsv, cv::Scalar(8, 76, 203), cv::Scalar(29, 255, 255), ink);
        const int count = cv::connectedComponentsWithStats(ink, labels, stats, centroids);

        int candidate = -1;
        for (int i = 1; i < count; ++i) {
            const int area = stats.at<int>(i, cv::CC_STAT_AREA);
            const double cx = centroids.at<double>(i, 0), cy = centroids.at<double>(i, 1);
            if (area >= 28 && area <= 90 && std::hypot(cx - 18.0, cy - 18.0) < 4.0) {
                if (candidate >= 0)
                    return 0;
                candidate = i;
            }
        }
        if (candidate < 0)
            return 0;

        const double cix = centroids.at<double>(candidate, 0);
        const double ciy = centroids.at<double>(candidate, 1);
        const int x = cvRound(cix), y = cvRound(ciy);
        if (x < 9 || y < 9 || x + 9 >= 37 || y + 9 >= 37)
            return 0;
        cv::Mat body;
        cv::compare(labels(cv::Rect(x - 9, y - 9, 19, 19)), candidate, body, cv::CMP_EQ);
        const unsigned bodySum = static_cast<unsigned>(cv::countNonZero(body));
        const unsigned char* bodyPtr = body.ptr<unsigned char>();

        const auto& chevrons = minimapChevrons();
        std::array<double, 180> scores{};
        for (int a = 0; a < 180; ++a) {
            const auto& px = chevrons[a].pixels;
            unsigned overlap = 0;
            for (unsigned short idx : px)
                overlap += bodyPtr[idx] != 0;
            scores[a] = static_cast<double>(overlap) / (px.size() + bodySum - overlap);
        }

        for (int j = 1; j < count; ++j) {
            const int area = stats.at<int>(j, cv::CC_STAT_AREA);
            const double cjx = centroids.at<double>(j, 0), cjy = centroids.at<double>(j, 1);
            const double d = std::hypot(cix - cjx, ciy - cjy);
            if (area <= 7 && d >= 3.0 && d <= 7.0) {
                const double bearing = std::atan2(cix - cjx, -(ciy - cjy)) * (180.0 / kPi);
                for (int a = 0; a < 180; ++a)
                    scores[a] += 0.10 * std::cos((2.0 * a - bearing) * (kPi / 180.0));
            }
        }

        const int best = static_cast<int>(std::max_element(scores.begin(), scores.end()) - scores.begin());
        if (scores[best] < 0.57)
            return 0;
        *outHeading = static_cast<double>(2 * best);
        return 1;
    } catch (...) {
        return -1;
    }
}

void* okap_route_locator_create(const unsigned char* refGray, int refW, int refH, int atlasW, int atlasH,
                                double sceneWidth, double offsetX, double offsetY, double rotationDeg) {
    if (!refGray || refW <= 0 || refH <= 0 || refW > 16384 || refH > 16384 || atlasW <= 0 || atlasH <= 0 ||
        sceneWidth <= 0.0)
        return nullptr;
    try {
        configure();
        auto state = std::make_unique<LocatorState>();
        cv::Mat(refH, refW, CV_8UC1, const_cast<unsigned char*>(refGray)).copyTo(state->reference);
        state->refW = refW;
        state->refH = refH;
        state->atlasW = atlasW;
        state->atlasH = atlasH;
        state->sceneWidth = sceneWidth;
        state->offsetX = offsetX;
        state->offsetY = offsetY;
        state->rotationDeg = rotationDeg;
        state->ratio = static_cast<double>(refW) / atlasW;
        return state.release();
    } catch (...) {
        return nullptr;
    }
}

void okap_route_locator_destroy(void* state) { delete static_cast<LocatorState*>(state); }

void okap_route_locator_reset(void* state, double worldX, double worldZ, int clearScale) {
    auto* s = static_cast<LocatorState*>(state);
    if (!s)
        return;
    s->hasPos = true;
    s->worldX = worldX;
    s->worldZ = worldZ;
    if (clearScale) {
        s->hasScale = false;
        s->scale = 0.0;
    }
}

int okap_route_locator_locate(void* state, const lite::Image* image, int radius, double* outWorldX, double* outWorldZ) {
    auto* s = static_cast<LocatorState*>(state);
    if (!s || !s->hasPos || !image || !*image || !outWorldX || !outWorldZ || image->stride < image->rect.w ||
        image->rect.w <= 0 || image->rect.h <= 0 || radius < 1 || radius > 256)
        return -1;
    try {
        configure();
        const int h = image->rect.h, w = image->rect.w;
        const int y0 = cvRound(55.0 * h / 1080.0), y1 = cvRound(192.0 * h / 1080.0);
        const int x0 = cvRound(77.0 * w / 1920.0), x1 = cvRound(214.0 * w / 1920.0);
        if (x0 < 0 || y0 < 0 || x1 <= x0 || y1 <= y0 || x1 > w || y1 > h)
            return 0;

        cv::Mat bgra(h, w, CV_8UC4, const_cast<std::uint32_t*>(image->pixels), std::size_t(image->stride) * 4);
        cv::Mat bgr, gray, resized, query32;
        cv::cvtColor(bgra(cv::Rect(x0, y0, x1 - x0, y1 - y0)), bgr, cv::COLOR_BGRA2BGR);
        cv::cvtColor(bgr, gray, cv::COLOR_BGR2GRAY);
        cv::resize(gray, resized, cv::Size(137, 137), 0, 0, cv::INTER_LINEAR);
        resized.convertTo(query32, CV_32F);
        cv::Mat query = terrainFilter(query32);

        const cv::Mat& mask = locatorMask();
        cv::Mat querySq;
        cv::multiply(query, query, querySq);
        const cv::Scalar m = cv::mean(querySq, mask);
        if (m[0] < 0.10)
            return 0;

        double px = 0.0, py = 0.0;
        s->worldToPixel(s->worldX, s->worldZ, px, py);
        const double centerX = px * s->ratio - 0.5;
        const double centerY = py * s->ratio - 0.5;

        std::vector<double> scales;
        if (s->hasScale) {
            scales.push_back(s->scale);
        } else {
            const double def = 0.58 * (static_cast<double>(s->atlasW) / s->sceneWidth) * s->ratio;
            scales.reserve(19);
            for (int k = 0; k < 19; ++k)
                scales.push_back(def * 0.64 * std::pow(1.55 / 0.64, static_cast<double>(k) / 18.0));
        }

        const int r = 68 + radius;
        const int dim = 2 * r + 1;
        cv::Mat mapX(dim, dim, CV_32FC1), mapY(dim, dim, CV_32FC1);

        bool hasBest = false;
        double bestScore = -1.0, bestScale = 0.0, bestWx = 0.0, bestWz = 0.0;
        for (double scale : scales) {
            const float fScale = static_cast<float>(scale);
            const float fCx = static_cast<float>(centerX), fCy = static_cast<float>(centerY);
            for (int dy = -r; dy <= r; ++dy) {
                float* mx = mapX.ptr<float>(dy + r);
                float* my = mapY.ptr<float>(dy + r);
                const float yCoord = dy * fScale + fCy;
                for (int dx = -r; dx <= r; ++dx) {
                    mx[dx + r] = dx * fScale + fCx;
                    my[dx + r] = yCoord;
                }
            }
            cv::Mat tile, tile32, scores;
            cv::remap(s->reference, tile, mapX, mapY, cv::INTER_LINEAR);
            tile.convertTo(tile32, CV_32F);
            cv::matchTemplate(terrainFilter(tile32), query, scores, cv::TM_CCORR_NORMED, mask);
            for (int row = 0; row < scores.rows; ++row) {
                float* ptr = scores.ptr<float>(row);
                for (int col = 0; col < scores.cols; ++col) {
                    if (!std::isfinite(ptr[col]))
                        ptr[col] = -1.0f;
                }
            }
            double maxVal = -1.0;
            cv::Point maxLoc{};
            cv::minMaxLoc(scores, nullptr, &maxVal, nullptr, &maxLoc);
            if (maxVal < 0.36 || (hasBest && maxVal <= bestScore))
                continue;
            cv::Mat other = scores.clone();
            const int sx0 = std::max(0, maxLoc.x - 6), sy0 = std::max(0, maxLoc.y - 6);
            const int sx1 = std::min(other.cols, maxLoc.x + 7), sy1 = std::min(other.rows, maxLoc.y + 7);
            other(cv::Rect(sx0, sy0, sx1 - sx0, sy1 - sy0)).setTo(-1.0f);
            double otherMax = -1.0;
            cv::minMaxLoc(other, nullptr, &otherMax);
            if (maxVal - otherMax < 0.065)
                continue;

            double shiftX = static_cast<double>(maxLoc.x - radius);
            double shiftY = static_cast<double>(maxLoc.y - radius);
            if (maxLoc.x > 0 && maxLoc.x < 2 * radius && maxLoc.y > 0 && maxLoc.y < 2 * radius) {
                const float cxLo = scores.at<float>(maxLoc.y, maxLoc.x - 1);
                const float cxHi = scores.at<float>(maxLoc.y, maxLoc.x + 1);
                const float curvX = static_cast<float>(2.0 * maxVal - cxLo - cxHi);
                if (curvX > 1e-5f)
                    shiftX += std::clamp((cxHi - cxLo) / (2.0f * curvX), -0.5f, 0.5f);

                const float cyLo = scores.at<float>(maxLoc.y - 1, maxLoc.x);
                const float cyHi = scores.at<float>(maxLoc.y + 1, maxLoc.x);
                const float curvY = static_cast<float>(2.0 * maxVal - cyLo - cyHi);
                if (curvY > 1e-5f)
                    shiftY += std::clamp((cyHi - cyLo) / (2.0f * curvY), -0.5f, 0.5f);
            }
            const double nativeX = (centerX + shiftX * scale + 0.5) / s->ratio;
            const double nativeY = (centerY + shiftY * scale + 0.5) / s->ratio;
            bestScore = maxVal;
            bestScale = scale;
            s->pixelToWorld(nativeX, nativeY, bestWx, bestWz);
            hasBest = true;
        }
        if (!hasBest)
            return 0;
        s->hasScale = true;
        s->scale = bestScale;
        s->worldX = bestWx;
        s->worldZ = bestWz;
        *outWorldX = bestWx;
        *outWorldZ = bestWz;
        return 1;
    } catch (...) {
        return -1;
    }
}

int okap_route_scene_image(const lite::Image* frame, unsigned char* outGray480x270) {
    if (!frame || !*frame || !outGray480x270 || frame->stride < frame->rect.w || frame->rect.w <= 0 ||
        frame->rect.h <= 0)
        return 0;
    try {
        configure();
        cv::Mat bgra(frame->rect.h, frame->rect.w, CV_8UC4, const_cast<std::uint32_t*>(frame->pixels),
                     std::size_t(frame->stride) * 4);
        cv::Mat bgr, gray, scene;
        cv::cvtColor(bgra, bgr, cv::COLOR_BGRA2BGR);
        cv::cvtColor(bgr, gray, cv::COLOR_BGR2GRAY);
        cv::resize(gray, scene, cv::Size(480, 270), 0, 0, cv::INTER_AREA);
        scene.rowRange(0, 44).setTo(0);
        scene.rowRange(232, 270).setTo(0);
        scene.colRange(0, 85).setTo(0);
        scene.colRange(410, 480).setTo(0);
        scene(cv::Rect(183, 105, 297 - 183, 270 - 105)).setTo(0);
        for (int y = 0; y < 270; ++y)
            std::memcpy(outGray480x270 + std::size_t(y) * 480, scene.ptr<unsigned char>(y), 480);
        return 1;
    } catch (...) {
        return 0;
    }
}

void* okap_route_scenery_create(const unsigned char* gray480x270) {
    if (!gray480x270)
        return nullptr;
    try {
        configure();
        cv::Mat gray(270, 480, CV_8UC1, const_cast<unsigned char*>(gray480x270));
        cv::Mat mask;
        cv::erode(gray > 0, mask, cv::Mat::ones(9, 9, CV_8U));
        auto sift = cv::SIFT::create(500, 3, 0.014);
        std::vector<cv::KeyPoint> kps;
        auto sc = std::make_unique<Scenery>();
        sift->detectAndCompute(gray, mask, kps, sc->descriptors);
        cv::KeyPoint::convert(kps, sc->xy);
        return sc.release();
    } catch (...) {
        return nullptr;
    }
}

void okap_route_scenery_destroy(void* scenery) { delete static_cast<Scenery*>(scenery); }

void* okap_route_scenery_match(const void* referenceScenery, const void* currentScenery, double* outRotX,
                               double* outRotY, double* outParallax) {
    const auto* ref = static_cast<const Scenery*>(referenceScenery);
    const auto* cur = static_cast<const Scenery*>(currentScenery);
    if (!ref || !cur || ref->xy.size() < 10 || cur->xy.size() < 10 || ref->descriptors.empty() ||
        cur->descriptors.empty())
        return nullptr;
    try {
        configure();
        cv::BFMatcher matcher(cv::NORM_L2);
        std::vector<std::vector<cv::DMatch>> pairs;
        matcher.knnMatch(ref->descriptors, cur->descriptors, pairs, 2);
        std::vector<cv::DMatch> ratioHits;
        for (const auto& pair : pairs) {
            if (pair.size() >= 2 && pair[0].distance < 0.76f * pair[1].distance)
                ratioHits.push_back(pair[0]);
        }
        std::stable_sort(ratioHits.begin(), ratioHits.end(),
                         [](const cv::DMatch& a, const cv::DMatch& b) { return a.distance > b.distance; });
        std::map<std::pair<float, float>, cv::DMatch> dedup;
        for (const auto& m : ratioHits) {
            const auto pt = ref->xy[m.queryIdx];
            dedup[std::make_pair(pt.x, pt.y)] = m;
        }
        if (dedup.size() < 9)
            return nullptr;
        std::vector<int> ids;
        std::vector<cv::Point2f> observed, goal;
        ids.reserve(dedup.size());
        observed.reserve(dedup.size());
        goal.reserve(dedup.size());
        for (const auto& [_, m] : dedup) {
            ids.push_back(m.queryIdx);
            observed.push_back(cur->xy[m.trainIdx]);
            goal.push_back(ref->xy[m.queryIdx]);
        }
        cv::Mat inlierMask;
        cv::findHomography(observed, goal, cv::RANSAC, 6.0, inlierMask);
        if (inlierMask.empty())
            return nullptr;

        auto match = std::make_unique<SceneMatch>();
        for (std::size_t i = 0; i < observed.size(); ++i) {
            if (inlierMask.at<unsigned char>(static_cast<int>(i), 0)) {
                match->ids.push_back(ids[i]);
                match->goal.push_back(goal[i]);
                match->observed.push_back(observed[i]);
            }
        }
        if (match->goal.size() < 9)
            return nullptr;
        std::vector<cv::Point2f> hull;
        cv::convexHull(match->goal, hull);
        if (cv::contourArea(hull) < 850.0)
            return nullptr;

        std::vector<double> delta(match->observed.size() * 2);
        for (std::size_t i = 0; i < match->observed.size(); ++i) {
            delta[i * 2] = match->goal[i].x - match->observed[i].x;
            delta[i * 2 + 1] = match->goal[i].y - match->observed[i].y;
        }
        double rx = 0.0, ry = 0.0;
        if (!solveLstsq2(match->observed, delta, rx, ry))
            return nullptr;
        std::vector<double> norms(match->observed.size());
        for (std::size_t i = 0; i < match->observed.size(); ++i) {
            const RotField f = rotationFieldAt(match->observed[i]);
            const double resX = delta[i * 2] - (f.fx0 * rx + f.fx1 * ry);
            const double resY = delta[i * 2 + 1] - (f.fy0 * rx + f.fy1 * ry);
            norms[i] = std::hypot(resX, resY);
        }
        if (outRotX)
            *outRotX = rx;
        if (outRotY)
            *outRotY = ry;
        if (outParallax)
            *outParallax = quantileLinear(std::move(norms), 0.70);
        return match.release();
    } catch (...) {
        return nullptr;
    }
}

int okap_route_match_vertical_steps(const void* anchorMatch, const void* afterMatch, double* outFraction) {
    const auto* a = static_cast<const SceneMatch*>(anchorMatch);
    const auto* b = static_cast<const SceneMatch*>(afterMatch);
    if (!a || !b || !outFraction)
        return 0;
    try {
        std::map<int, std::size_t> bIndex;
        for (std::size_t j = 0; j < b->ids.size(); ++j)
            bIndex.emplace(b->ids[j], j);

        std::vector<cv::Point2f> afterObs;
        std::vector<double> probeVec, targetVec;
        for (std::size_t i = 0; i < a->ids.size(); ++i) {
            const auto it = bIndex.find(a->ids[i]);
            if (it == bIndex.end())
                continue;
            const std::size_t j = it->second;
            afterObs.push_back(b->observed[j]);
            probeVec.push_back(b->observed[j].x - a->observed[i].x);
            probeVec.push_back(b->observed[j].y - a->observed[i].y);
            targetVec.push_back(b->goal[j].x - b->observed[j].x);
            targetVec.push_back(b->goal[j].y - b->observed[j].y);
        }
        const std::size_t n = afterObs.size();
        if (n < 8)
            return 0;

        auto projectOutRotation = [&](const std::vector<double>& v, std::vector<double>& out) -> bool {
            double r0 = 0.0, r1 = 0.0;
            if (!solveLstsq2(afterObs, v, r0, r1))
                return false;
            out.resize(v.size());
            for (std::size_t i = 0; i < n; ++i) {
                const RotField f = rotationFieldAt(afterObs[i]);
                out[i * 2] = v[i * 2] - (f.fx0 * r0 + f.fx1 * r1);
                out[i * 2 + 1] = v[i * 2 + 1] - (f.fy0 * r0 + f.fy1 * r1);
            }
            return true;
        };

        std::vector<double> step, target;
        if (!projectOutRotation(probeVec, step) || !projectOutRotation(targetVec, target))
            return 0;

        double stepSq = 0.0, dot = 0.0;
        for (std::size_t k = 0; k < step.size(); ++k) {
            stepSq += step[k] * step[k];
            dot += step[k] * target[k];
        }
        if (std::sqrt(stepSq) < 0.55 * std::sqrt(static_cast<double>(n)) || stepSq <= 1e-12)
            return 0;

        const double fraction = dot / stepSq;
        std::vector<double> absResidual(target.size()), absTarget(target.size());
        for (std::size_t k = 0; k < target.size(); ++k) {
            absResidual[k] = std::abs(target[k] - fraction * step[k]);
            absTarget[k] = std::abs(target[k]);
        }
        const double medResidual = quantileLinear(std::move(absResidual), 0.5);
        const double medTarget = quantileLinear(std::move(absTarget), 0.5);
        if (medResidual > std::max(1.6, 0.65 * medTarget))
            return 0;
        *outFraction = fraction;
        return 1;
    } catch (...) {
        return 0;
    }
}

void okap_route_match_destroy(void* match) { delete static_cast<SceneMatch*>(match); }
