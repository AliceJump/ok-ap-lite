// The optional native vision module is loaded only while an enabled feature needs it.
#include "vision.h"
#include <opencv2/imgproc.hpp>
#include <opencv2/photo.hpp>
#include <algorithm>

extern "C" __declspec(dllexport) int okap_uid_patch(const lite::Image* image, const lite::Rect* mask, int inpaint,
                                                    std::uint32_t* output, int stride) {
    if (!image || !*image || !mask || !output || mask->w <= 0 || mask->h <= 0 || stride < mask->w ||
        image->rect.w <= 0 || image->rect.h <= 0 || image->stride < image->rect.w)
        return 0;
    const int x = mask->x - image->rect.x, y = mask->y - image->rect.y;
    if (x < 0 || y < 0 || mask->w > image->rect.w - x || mask->h > image->rect.h - y)
        return 0;
    try {
        const cv::Mat bgra(image->rect.h, image->rect.w, CV_8UC4, const_cast<std::uint32_t*>(image->pixels),
                           size_t(image->stride) * 4);
        cv::Mat source, result;
        cv::cvtColor(bgra, source, cv::COLOR_BGRA2BGR);
        const cv::Rect region{x, y, mask->w, mask->h};
        if (inpaint) {
            cv::Mat mark = cv::Mat::zeros(source.size(), CV_8UC1);
            mark(region).setTo(255);
            // Neither previously rendered covers nor old sensitive pixels enter the estimator.
            source(region).setTo(cv::Scalar::all(0));
            cv::Mat reconstructed;
            cv::inpaint(source, mark, reconstructed, 5, cv::INPAINT_TELEA);
            result = reconstructed(region);
        } else {
            cv::Mat reduced, large;
            cv::resize(source(region), reduced, cv::Size(std::min(8, mask->w), std::min(8, mask->h)), 0, 0,
                       cv::INTER_AREA);
            cv::resize(reduced, large, region.size(), 0, 0, cv::INTER_LINEAR);
            const double sigma = std::max(4., std::min(mask->w, mask->h) / 5.);
            cv::GaussianBlur(large, result, {}, sigma, sigma);
        }
        cv::Mat target(mask->h, mask->w, CV_8UC4, output, size_t(stride) * 4);
        cv::cvtColor(result, target, cv::COLOR_BGR2BGRA);
        return 1;
    } catch (const cv::Exception&) {
        return 0;
    } catch (const std::exception&) {
        return 0;
    }
}
