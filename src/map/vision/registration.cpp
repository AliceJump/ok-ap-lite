#include "abi.h"
#include <opencv2/calib3d.hpp>
#include <opencv2/features2d.hpp>
#include <opencv2/flann/miniflann.hpp>
#include <opencv2/imgproc.hpp>
#include <zlib.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace {
using lite::Image;
using lite::map::View;
struct Reference {
    int id{};
    cv::Mat packed;
    std::vector<cv::Point2f> points;
    cv::Ptr<cv::flann::Index> index;
};
// Inflate straight into the index. Only the current lane fragment is scattered
// from scratch, so loading a second full decoded reference is unnecessary.
class ReferenceInflater {
  public:
    ReferenceInflater(const unsigned char* data, unsigned size) {
        stream_.next_in = const_cast<Bytef*>(data);
        stream_.avail_in = size;
        opened_ = inflateInit(&stream_) == Z_OK;
    }
    ~ReferenceInflater() {
        if (opened_)
            inflateEnd(&stream_);
    }
    ReferenceInflater(const ReferenceInflater&) = delete;
    bool read(unsigned char* output, unsigned size) {
        if (!opened_ || status_ == Z_STREAM_END)
            return false;
        stream_.next_out = output;
        stream_.avail_out = size;
        while (stream_.avail_out && status_ != Z_STREAM_END) {
            status_ = inflate(&stream_, Z_NO_FLUSH);
            if (status_ != Z_OK && status_ != Z_STREAM_END)
                return false;
        }
        return stream_.avail_out == 0;
    }
    bool finished() {
        if (status_ != Z_STREAM_END) {
            Bytef extra{};
            stream_.next_out = &extra;
            stream_.avail_out = 1;
            if (inflate(&stream_, Z_FINISH) != Z_STREAM_END || !stream_.avail_out)
                return false;
        }
        return stream_.avail_in == 0;
    }

  private:
    z_stream stream_{};
    bool opened_{};
    int status_ = Z_OK;
};
bool unpackReference(Reference& ref, const unsigned char* data, unsigned size, unsigned points) {
    ReferenceInflater stream(data, size);
    if (!stream.read(reinterpret_cast<unsigned char*>(ref.points.data()), points * sizeof(cv::Point2f)))
        return false;
    constexpr unsigned lanes = 32;
    const unsigned perLane = points * (128 / lanes);
    std::array<unsigned char, 4096> scratch;
    for (unsigned lane = 0; lane < lanes; ++lane) {
        for (unsigned i = 0; i < perLane;) {
            const unsigned n = std::min<unsigned>(static_cast<unsigned>(scratch.size()), perLane - i);
            if (!stream.read(scratch.data(), n))
                return false;
            for (unsigned j = 0; j < n; ++j)
                ref.packed.data[(i + j) * lanes + lane] = scratch[j];
            i += n;
        }
    }
    return stream.finished();
}
struct Atlas {
    std::map<int, Reference> references;
    bool (*cancelled)(void*){};
    void* user{};
};

cv::Mat grayscale(const Image& image) {
    if (!image || image.rect.w <= 0 || image.rect.h <= 0 || image.stride < image.rect.w)
        return {};
    cv::Mat bgra(image.rect.h, image.rect.w, CV_8UC4, const_cast<std::uint32_t*>(image.pixels),
                 std::size_t(image.stride) * 4);
    cv::Mat gray;
    cv::cvtColor(bgra, gray, cv::COLOR_BGRA2GRAY);
    return gray;
}
cv::Mat features(const cv::Mat& gray, int limit, const cv::Mat& mask, std::vector<cv::Point2f>& points) {
    auto sift = cv::SIFT::create(limit, 3, .015, 10, 1.6, true);
    std::vector<cv::KeyPoint> keys;
    cv::Mat descriptors;
    sift->detectAndCompute(gray, mask, keys, descriptors);
    cv::KeyPoint::convert(keys, points);
    return descriptors;
}
void prepare(Reference& r) {
    if (r.index)
        return;
    cv::Mat desc;
    r.packed.convertTo(desc, CV_32F);
    r.packed.release();
    // Each atlas is a single train set. Index owns its own float data; constructing
    // FlannBasedMatcher would also retain the original and merged training matrices.
    r.index = cv::makePtr<cv::flann::Index>(desc, cv::flann::KDTreeIndexParams(4));
}
double median(std::vector<double>& v) {
    const auto middle = v.begin() + v.size() / 2;
    std::nth_element(v.begin(), middle, v.end());
    if (v.size() % 2)
        return *middle;
    return (*middle + *std::max_element(v.begin(), middle)) * .5;
}
std::optional<View> fit(Reference& r, const std::vector<cv::Point2f>& query, const cv::Mat& descriptors,
                        cv::Size bounds, double factor) {
    prepare(r);
    if (r.points.size() < 2)
        return {};
    cv::Mat indices(descriptors.rows, 2, CV_32S), distances(descriptors.rows, 2, CV_32F);
    r.index->knnSearch(descriptors, indices, distances, 2, cv::flann::SearchParams(48));
    std::vector<cv::DMatch> matches;
    for (int i = 0; i < descriptors.rows; ++i) {
        const auto* hits = indices.ptr<int>(i);
        const auto* dist = distances.ptr<float>(i);
        if (hits[0] < 0 || hits[1] < 0)
            continue;
        // OpenCV's matcher exposes Euclidean distances; the FLANN index returns squared L2.
        const float d = std::sqrt(dist[0]);
        if (d < .74 * std::sqrt(dist[1]))
            matches.emplace_back(i, hits[0], d);
    }
    // Keep only the strongest vote for each atlas coordinate (SIFT may assign multiple orientations).
    std::stable_sort(matches.begin(), matches.end(),
                     [](const auto& a, const auto& b) { return a.distance > b.distance; });
    std::map<std::pair<float, float>, std::size_t> index;
    std::vector<cv::Point2f> src, dst;
    for (const auto& m : matches) {
        const auto p = r.points[m.trainIdx];
        auto [i, inserted] = index.emplace(std::make_pair(p.x, p.y), src.size());
        if (inserted) {
            src.push_back(query[m.queryIdx]);
            dst.push_back(p);
        } else
            src[i->second] = query[m.queryIdx];
    }
    if (src.size() < 12)
        return {};
    cv::Mat inliers;
    auto affine = cv::estimateAffinePartial2D(dst, src, inliers, cv::RANSAC, 1.8, 1500);
    if (affine.empty() || inliers.empty())
        return {};
    const auto diag = affine.at<double>(0, 0);
    if (diag <= 0 || std::abs(affine.at<double>(1, 0)) > .012 * diag)
        return {};
    std::vector<cv::Point2f> retained, target, hull;
    for (std::size_t i = 0; i < src.size(); ++i)
        if (inliers.ptr<unsigned char>()[i]) {
            retained.push_back(src[i]);
            target.push_back(dst[i]);
        }
    if (retained.size() < 12)
        return {};
    cv::convexHull(retained, hull);
    if (cv::contourArea(hull) < .015 * bounds.area())
        return {};
    cv::Point2d mean{}, meanAtlas{};
    for (std::size_t i = 0; i < retained.size(); ++i) {
        mean += cv::Point2d(retained[i]);
        meanAtlas += cv::Point2d(target[i]);
    }
    mean *= 1. / retained.size();
    meanAtlas *= 1. / retained.size();
    double numerator = 0, denominator = 0;
    for (std::size_t i = 0; i < retained.size(); ++i) {
        const cv::Point2d delta = cv::Point2d(retained[i]) - mean;
        numerator += delta.dot(cv::Point2d(target[i]) - meanAtlas);
        denominator += delta.dot(delta);
    }
    if (denominator <= 0 || numerator <= 0)
        return {};
    const double scale = numerator / denominator;
    std::vector<double> x, y, errors;
    for (std::size_t i = 0; i < retained.size(); ++i) {
        x.push_back(target[i].x - (retained[i].x + .5) * scale);
        y.push_back(target[i].y - (retained[i].y + .5) * scale);
    }
    const double left = median(x), top = median(y);
    for (std::size_t i = 0; i < retained.size(); ++i)
        errors.push_back(std::hypot((target[i].x - left) / scale - retained[i].x - .5,
                                    (target[i].y - top) / scale - retained[i].y - .5));
    const double err = median(errors);
    if (err > .85)
        return {};
    return View{r.id, static_cast<int>(retained.size()), scale * factor, left, top, err / factor};
}
void configure() {
    static std::once_flag once;
    std::call_once(once, [] { cv::setNumThreads(1); });
}
} // namespace

int okap_map_abi() {
    return 2;
}
void* okap_map_create(bool (*cancelled)(void*), void* user) {
    try {
        configure();
        return new Atlas{{}, cancelled, user};
    } catch (...) {
        return nullptr;
    }
}
void okap_map_destroy(void* state) {
    delete static_cast<Atlas*>(state);
}

int okap_map_compile_reference(const unsigned char* gray, int w, int h, int atlasW, int atlasH, OkapMapEmit emit,
                               void* user) {
    if (!gray || !emit || w <= 0 || h <= 0 || w > 16384 || h > 16384 || std::uint64_t(w) * h > 64000000 ||
        atlasW <= 0 || atlasH <= 0)
        return 0;
    try {
        configure();
        std::vector<cv::Point2f> points;
        cv::Mat image(h, w, CV_8U, const_cast<unsigned char*>(gray));
        const auto descriptors = features(image, 8000, {}, points);
        if (points.size() < 12 || points.size() > 65536 || descriptors.rows != int(points.size()) ||
            descriptors.cols != 128)
            return 0;
        std::vector<float> xy;
        xy.reserve(points.size() * 2);
        for (const auto& p : points) {
            xy.push_back(static_cast<float>((p.x + .5) * atlasW / w));
            xy.push_back(static_cast<float>((p.y + .5) * atlasH / h));
        }
        cv::Mat bytes;
        descriptors.convertTo(bytes, CV_8U);
        // SIFT already quantizes the 128 values, even in its float output.
        // Refuse to publish a bank if a different detector ever makes this codec lossy.
        for (int row = 0; row < descriptors.rows; ++row)
            for (int col = 0; col < 128; ++col)
                if (descriptors.at<float>(row, col) != bytes.at<unsigned char>(row, col))
                    return 0;
        return emit(user, xy.data(), bytes.ptr<unsigned char>(), static_cast<unsigned>(points.size()));
    } catch (...) {
        return 0;
    }
}
int okap_map_reference(void* state, int id, int width, int height, const unsigned char* bank, unsigned bytes) {
    if (!state || !bank || id <= 0 || width <= 0 || height <= 0 || bytes <= 24)
        return 0;
    const bool compressed = std::memcmp(bank, "OKAPSFT2", 8) == 0;
    if (!compressed && std::memcmp(bank, "OKAPSFT1", 8))
        return 0;
    static_assert(sizeof(float) == 4 && sizeof(cv::Point2f) == 8);
    std::uint32_t fields[4];
    std::memcpy(fields, bank + 8, sizeof(fields));
    const auto n = fields[3];
    if (fields[0] != static_cast<unsigned>(id) || fields[1] != static_cast<unsigned>(width) ||
        fields[2] != static_cast<unsigned>(height) || n < 12 || n > 65536)
        return 0;
    const unsigned rawSize = 24 + n * (8 + 128);
    if ((compressed && bytes >= rawSize) || (!compressed && bytes != rawSize))
        return 0;
    if (static_cast<Atlas*>(state)->references.count(id))
        return 0;
    try {
        Reference ref;
        ref.id = id;
        ref.points.resize(n);
        ref.packed.create(int(n), 128, CV_8U);
        if (compressed) {
            if (!unpackReference(ref, bank + 24, bytes - 24, n))
                return 0;
        } else {
            std::memcpy(ref.points.data(), bank + 24, n * 8);
            std::memcpy(ref.packed.data, bank + 24 + n * 8, n * 128);
        }
        for (const auto& point : ref.points)
            if (!std::isfinite(point.x) || !std::isfinite(point.y) || point.x < 0 || point.y < 0 ||
                point.x > width || point.y > height)
                return 0;
        return static_cast<Atlas*>(state)->references.emplace(id, std::move(ref)).second;
    } catch (...) {
        return 0;
    }
}
int okap_map_view(void* state, const Image* image, int area, View* out) {
    if (!state || !image || !out)
        return -1;
    try {
        auto gray = grayscale(*image);
        if (gray.empty())
            return -1;
        const double factor = std::min(1., 960. / gray.cols);
        if (factor < 1)
            cv::resize(gray, gray, {}, factor, factor, cv::INTER_AREA);
        cv::Mat mask = cv::Mat::zeros(gray.size(), CV_8U);
        const int top = cvRound(gray.rows * .07), bottom = cvRound(gray.rows * .91);
        const int left = cvRound(gray.cols * .02), right = cvRound(gray.cols * .94);
        if (right <= left || bottom <= top)
            return 0;
        mask(cv::Range(top, bottom), cv::Range(left, right)).setTo(255);
        std::vector<cv::Point2f> query;
        auto desc = features(gray, 4000, mask, query);
        if (desc.empty())
            return 0;
        std::optional<View> best;
        int second = 0;
        auto& atlas = *static_cast<Atlas*>(state);
        for (auto& item : atlas.references) {
            if (atlas.cancelled && atlas.cancelled(atlas.user))
                return -1;
            if (area && area != item.first)
                continue;
            if (auto v = fit(item.second, query, desc, gray.size(), factor)) {
                if (!best || best->inliers < v->inliers) {
                    if (best)
                        second = best->inliers;
                    best = v;
                } else
                    second = std::max(second, v->inliers);
            }
        }
        if (!best || best->inliers < 2 * second)
            return 0;
        *out = *best;
        out->screenWidth = image->rect.w;
        out->screenHeight = image->rect.h;
        return 1;
    } catch (...) {
        return -1;
    }
}
