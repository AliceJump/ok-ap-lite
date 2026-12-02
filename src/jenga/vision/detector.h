#pragma once

#include "../types.h"
#include <opencv2/core.hpp>
#include <array>
#include <optional>
#include <vector>

namespace lite::jenga {

struct Skin {
    cv::Mat detail, coarse;
    Kind kind{};
};
using Bank = std::vector<const Skin*>;
using Bounds = std::array<double, 4>;

class Detector {
  public:
    Detector();
    void reset(bool clearLearned);
    std::optional<Observation> detect(const cv::Mat& frame);
    Result placementResult(const cv::Mat& frame) const;
    void remember(const cv::Mat& frame, Piece piece);
    void learn(bool confirmed);
    double pixelsPerUnit{};

  private:
    static cv::Mat detail(const cv::Mat& gray);
    static std::vector<Skin> variants(const cv::Mat& gray, Kind kind);
    static std::vector<Skin> trackingVariants(const cv::Mat& image, Kind kind);
    static cv::Mat pieceTemplate(const cv::Mat& highPass, Piece piece);
    static std::vector<Piece> birds(const cv::Mat& frame);
    static std::optional<Piece> unknownPiece(const cv::Mat& frame, Piece bird);
    static std::vector<Piece> matches(const cv::Mat& highPass, const Bank& bank, Bounds bounds, double threshold);
    std::optional<Piece> carriedBelow(const cv::Mat& frame, const cv::Mat& highPass, Piece bird, const Bank& bank,
                                      Bounds& bounds) const;
    Piece identify(const cv::Mat& highPass, Piece carried, Bounds bounds);
    void trackCarried(const cv::Mat& highPass, Piece carried);
    void resetHeld();

    std::vector<Skin> bodies_, birds_;
    std::array<std::vector<cv::Mat>, 4> judgments_;
    std::vector<std::vector<Skin>> learned_;
    cv::Mat heldTemplate_, towerTemplate_, identityPixels_, rememberedGray_;
    Kind heldKind_{}, towerKind_{}, identityCandidate_{}, rememberedKind_{};
    std::optional<double> heldHeight_, heldWidth_, faceOffset_, towerHeight_;
    std::optional<Piece> lastTower_;
    std::vector<Piece> shapeSamples_;
    int identityRetry_{}, identityVotes_{}, identityStrongVotes_{};
    std::optional<std::pair<double, double>> identityExtent_;
};

} // namespace lite::jenga
