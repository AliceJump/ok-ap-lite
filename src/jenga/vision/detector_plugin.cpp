#include "detector.h"

#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <string_view>

namespace lite::jenga {
namespace {

struct Asset {
    const char* name;
    int w, h;
    const unsigned char* gray;
    const unsigned char* mask;
};
#include "jenga_pieces.inc"

int rounded(double value) { return static_cast<int>(std::nearbyint(value)); }

cv::Mat roi(const cv::Mat& image, int x1, int y1, int x2, int y2) {
    x1 = std::clamp(x1, 0, image.cols);
    y1 = std::clamp(y1, 0, image.rows);
    x2 = std::clamp(x2, x1, image.cols);
    y2 = std::clamp(y2, y1, image.rows);
    return image(cv::Rect{x1, y1, x2 - x1, y2 - y1});
}

cv::Mat resized(const cv::Mat& src, double scale, int interpolation = cv::INTER_LINEAR) {
    cv::Mat dst;
    cv::resize(src, dst, {}, scale, scale, interpolation);
    return dst;
}

cv::Mat rotated(const cv::Mat& src, double angle) {
    cv::Mat dst;
    const cv::Point2f center(src.cols * 0.5f, src.rows * 0.5f);
    cv::warpAffine(src, dst, cv::getRotationMatrix2D(center, angle, 1), src.size(), cv::INTER_LINEAR,
                   cv::BORDER_REFLECT);
    return dst;
}

Bank view(const std::vector<Skin>& skins) {
    Bank bank;
    bank.reserve(skins.size());
    for (const auto& s : skins)
        bank.push_back(&s);
    return bank;
}

bool equal(const cv::Mat& a, const cv::Mat& b) {
    return a.size() == b.size() && a.type() == b.type() && cv::norm(a, b, cv::NORM_INF) == 0;
}

double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return (v[v.size() / 2] + v[(v.size() - 1) / 2]) * 0.5;
}

std::optional<Piece> strongest(const std::vector<Piece>& candidates) {
    if (candidates.empty()) return {};
    return *std::max_element(candidates.begin(), candidates.end(),
                             [](Piece a, Piece b) { return a.confidence < b.confidence; });
}

} // namespace

cv::Mat Detector::detail(const cv::Mat& gray) {
    cv::Mat values, low;
    gray.convertTo(values, CV_32F);
    cv::GaussianBlur(values, low, {}, 3);
    values -= low;
    cv::max(values, -15, values);
    cv::min(values, 15, values);
    return values;
}

std::vector<Skin> Detector::variants(const cv::Mat& gray, Kind kind) {
    std::vector<Skin> output;
    for (double scale : {0.9, 1.0, 1.1}) {
        cv::Mat small = resized(gray, 0.5 * scale);
        for (int angle : {-8, 0, 8}) {
            auto image = detail(rotated(small, angle));
            output.push_back({image, resized(image, 0.5, cv::INTER_AREA), kind});
        }
    }
    return output;
}

std::vector<Skin> Detector::trackingVariants(const cv::Mat& image, Kind kind) {
    std::vector<Skin> output;
    for (int angle : {-8, 0, 8})
        output.push_back({rotated(image, angle), {}, kind});
    return output;
}

Detector::Detector() {
    for (const auto& asset : packedAssets) {
        const std::string_view name(asset.name);
        auto starts = [&](std::string_view prefix) { return name.substr(0, prefix.size()) == prefix; };
        cv::Mat gray(asset.h, asset.w, CV_8UC1, const_cast<unsigned char*>(asset.gray));
        if (starts("result_")) {
            const Result type = starts("result_perfect") ? Result::perfect
                                : starts("result_good")  ? Result::good
                                                         : Result::miss;
            for (double scale : {0.8, 0.9, 1.0, 1.1, 1.2})
                judgments_[static_cast<std::size_t>(type)].push_back(detail(resized(gray, scale / 2)));
        } else if (starts("bird")) {
            birds_.push_back({detail(resized(gray, 0.5)), {}, Kind::unknown});
        } else {
            const Kind kind = starts("rabbit")  ? Kind::rabbit
                              : starts("owl")   ? Kind::owl
                              : starts("stone") ? Kind::monkey
                                                : Kind::unknown;
            auto group = variants(gray, kind);
            bodies_.insert(bodies_.end(), group.begin(), group.end());
        }
    }
}

Result Detector::placementResult(const cv::Mat& frame) const {
    cv::Mat gray;
    cv::cvtColor(roi(frame, 250, 250, 1250, 920), gray, cv::COLOR_BGRA2GRAY);
    auto highPass = detail(resized(gray, 0.5));
    std::array<std::pair<double, Result>, 3> ranking{};
    for (std::size_t i = 1; i < judgments_.size(); ++i) {
        auto& item = ranking[i - 1];
        item.second = static_cast<Result>(i);
        for (const auto& patch : judgments_[i]) {
            cv::Mat scores;
            cv::matchTemplate(highPass, patch, scores, cv::TM_CCOEFF_NORMED);
            double score{};
            cv::minMaxLoc(scores, nullptr, &score);
            item.first = std::max(item.first, score);
        }
    }
    std::sort(ranking.begin(), ranking.end(), [](auto a, auto b) { return a.first > b.first; });
    return ranking[0].first >= 0.60 && ranking[0].first - ranking[1].first >= 0.20 ? ranking[0].second : Result::none;
}

std::vector<Piece> Detector::birds(const cv::Mat& frame) {
    cv::Mat hsv;
    cv::cvtColor(roi(frame, 520, 0, 1440, 450), hsv, cv::COLOR_BGR2HSV);
    constexpr int gates[][3]{{80, 750, 35}, {60, 750, 35}, {60, 300, 20}};
    for (const auto& gate : gates) {
        cv::Mat yellow, labels, stats, centers;
        cv::inRange(hsv, cv::Scalar(15, gate[0], 140), cv::Scalar(42, 255, 255), yellow);
        cv::connectedComponentsWithStats(yellow, labels, stats, centers);
        std::vector<Piece> found;
        for (int i = 1; i < stats.rows; ++i) {
            const auto* v = stats.ptr<int>(i);
            const int x = v[0], y = v[1], w = v[2], h = v[3], area = v[4];
            if (area <= gate[1] || area >= 1600 || w < 27 || w > 45 || h < gate[2] || h > 67 || y + h >= 420 ||
                x < 8 || x + w + 8 > hsv.cols)
                continue;
            cv::Mat white;
            cv::inRange(roi(hsv, x - 8, y + h / 2, x + w + 8, y + h + 30), cv::Scalar(0, 0, 155),
                        cv::Scalar(179, 125, 255), white);
            if (cv::countNonZero(white) > 250)
                found.push_back({520 + x + w / 2.0, double(y), double(y + h + 12), double(w)});
        }
        if (!found.empty()) return found;
    }
    return {};
}

std::vector<Piece> Detector::matches(const cv::Mat& highPass, const Bank& bank, Bounds bounds, double threshold) {
    const int factor = bank.size() > 8 ? 4 : 2;
    const cv::Mat image = factor == 4 ? resized(highPass, 0.5, cv::INTER_AREA) : highPass;
    const int x1 = rounded(bounds[0] / factor), y1 = rounded(bounds[1] / factor);
    auto region = roi(image, x1, y1, rounded(bounds[2] / factor), rounded(bounds[3] / factor));
    std::vector<Piece> found;
    for (const Skin* skin : bank) {
        const cv::Mat& patch = factor == 4 ? skin->coarse : skin->detail;
        const int w = patch.cols, h = patch.rows;
        if (!w || !h || w >= region.cols || h >= region.rows) continue;
        cv::Mat scores;
        cv::matchTemplate(region, patch, scores, cv::TM_CCOEFF_NORMED);
        for (int i = 0; i < 3; ++i) {
            double score{};
            cv::Point location;
            cv::minMaxLoc(scores, nullptr, &score, nullptr, &location);
            if (score < threshold) break;
            const int x = location.x, y = location.y;
            found.push_back({(x1 + x + w / 2.0) * factor, double((y1 + y) * factor), double((y1 + y + h) * factor),
                             double(w * factor), score, skin->kind});
            roi(scores, x - w / 2, y - h / 2, x + w / 2, y + h / 2).setTo(0);
        }
    }
    std::stable_sort(found.begin(), found.end(), [](Piece a, Piece b) { return a.confidence > b.confidence; });
    std::vector<Piece> unique;
    for (auto item : found) {
        if (item.kind == Kind::unknown) {
            for (auto known : found) {
                if (known.kind != Kind::unknown && known.confidence >= 0.72 && std::abs(known.x - item.x) <= 16 &&
                    std::abs(known.top - item.top) <= 35 && std::abs(known.bottom - item.bottom) <= 35) {
                    item.kind = known.kind;
                    break;
                }
            }
        }
        const bool duplicate = std::any_of(unique.begin(), unique.end(), [&](Piece old) {
            return std::abs(item.x - old.x) < 45 && std::abs(item.top - old.top) < 80;
        });
        if (!duplicate) unique.push_back(item);
    }
    return unique;
}

std::optional<Piece> Detector::unknownPiece(const cv::Mat& frame, Piece bird) {
    const int x1 = int(bird.x - 80), x2 = int(bird.x + 80);
    const int y1 = int(bird.bottom + 4), y2 = std::min(650, int(bird.bottom + 245));
    cv::Mat gray;
    cv::cvtColor(roi(frame, x1, y1, x2, y2), gray, cv::COLOR_BGRA2GRAY);
    std::optional<Piece> first;
    for (const auto [low, high] : {std::pair{60, 140}, std::pair{20, 60}}) {
        cv::Mat edges, mask, filled = cv::Mat::zeros(gray.size(), CV_8U);
        cv::Canny(gray, edges, low, high);
        cv::morphologyEx(edges, mask, cv::MORPH_CLOSE, cv::Mat::ones(11, 11, CV_8U));
        std::vector<std::vector<cv::Point>> contours;
        cv::findContours(mask, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
        cv::drawContours(filled, contours, -1, cv::Scalar(255), cv::FILLED);
        for (int y = 0; y < filled.rows; ++y)
            if (cv::countNonZero(filled.row(y)) > 140) filled.row(y).setTo(0);
        cv::findContours(filled, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
        std::optional<Piece> highest;
        for (const auto& contour : contours) {
            auto b = cv::boundingRect(contour);
            const int x = b.x, y = b.y, w = b.width, h = b.height;
            if (w < 45 || w > 140 || h < 95 || h > 230 || y >= 90 || std::abs(x + w / 2.0 - 80) >= 20 || x <= 2 ||
                x + w >= 158 || y + h >= gray.rows - 2)
                continue;
            if (!highest || h > highest->bottom - highest->top)
                highest = Piece{x1 + x + w / 2.0, double(y1 + y), double(y1 + y + h), double(w), 0.6};
        }
        if (!highest) continue;
        if (!first) {
            first = highest;
            if (first->bottom - first->top >= 160) return first;
        } else if (std::abs(highest->x - first->x) <= 18 && std::abs(highest->top - first->top) <= 15 &&
                   highest->bottom >= first->bottom + 12)
            return highest;
    }
    return first;
}

cv::Mat Detector::pieceTemplate(const cv::Mat& highPass, Piece piece) {
    return roi(highPass, rounded((piece.x - piece.width / 2) / 2), rounded(piece.top / 2),
               rounded((piece.x + piece.width / 2) / 2), rounded(piece.bottom / 2))
        .clone();
}

std::optional<Piece> Detector::carriedBelow(const cv::Mat& frame, const cv::Mat& highPass, Piece bird,
                                            const Bank& bank, Bounds& bounds) const {
    bounds = {std::max(520.0, bird.x - 100), std::max(90.0, bird.bottom - 15), std::min(1440.0, bird.x + 100),
              std::min(650.0, bird.bottom + 270)};
    std::vector<Piece> held;
    auto removeDetached = [&] {
        held.erase(std::remove_if(held.begin(), held.end(),
                                  [&](Piece p) {
                                      const double gap = p.top - bird.bottom;
                                      return std::abs(p.x - bird.x) >= 28 || gap < -12 ||
                                             gap > (p.kind == Kind::rabbit && !heldHeight_ ? 100 : 40);
                                  }),
                   held.end());
    };
    if (!heldTemplate_.empty()) {
        const Skin skin{heldTemplate_, {}, heldKind_};
        held = matches(highPass, {&skin}, bounds, 0.65);
        if (heldHeight_)
            for (auto& piece : held) {
                piece.top -= *faceOffset_;
                piece.bottom = piece.top + *heldHeight_;
                piece.width = *heldWidth_;
            }
    }
    removeDetached();
    if (held.empty()) {
        held = matches(highPass, bank, bounds, 0.52);
        if (heldHeight_)
            for (auto& piece : held) {
                piece.bottom = piece.top + *heldHeight_;
                piece.width = *heldWidth_;
            }
        removeDetached();
    }
    auto carried = strongest(held);
    if (!carried) carried = unknownPiece(frame, bird);
    if (!carried) return {};
    if (carried->bottom - carried->top < 160 || carried->top - bird.bottom > 40) {
        auto complete = unknownPiece(frame, bird);
        if (complete && std::abs(complete->x - carried->x) <= 20 && complete->top - bird.bottom < 90 &&
            complete->bottom - complete->top >= carried->bottom - carried->top + 12) {
            complete->kind = carried->kind;
            carried = complete;
        }
    }
    if (carried->top - bird.bottom > 40 && carried->kind != Kind::rabbit) return {};
    return carried;
}

Piece Detector::identify(const cv::Mat& highPass, Piece carried, Bounds bounds) {
    if (carried.kind != Kind::unknown) return carried;
    if (heldKind_ != Kind::unknown) {
        carried.kind = heldKind_;
        return carried;
    }
    if (++identityRetry_ % 5) return carried;
    std::vector<std::pair<double, Kind>> ranked;
    for (Kind kind : {Kind::monkey, Kind::owl, Kind::rabbit}) {
        Bank subset;
        for (const auto& skin : bodies_)
            if (skin.kind == kind) subset.push_back(&skin);
        double score = 0;
        for (Piece p : matches(highPass, subset, bounds, 0.25))
            if (std::abs(p.x - carried.x) <= 16 && std::abs(p.top - carried.top) <= 35 &&
                std::abs(p.bottom - carried.bottom) <= 35)
                score = std::max(score, p.confidence);
        if (score > 0) ranked.emplace_back(score, kind);
    }
    if (ranked.empty()) return carried;
    std::sort(ranked.rbegin(), ranked.rend());
    const auto [confidence, kind] = ranked[0];
    const double runner = ranked.size() > 1 ? ranked[1].first : 0.0;
    if (confidence >= 0.72 && runner < 0.72) {
        carried.kind = kind;
        return carried;
    }
    if (confidence < 0.40 || confidence - runner < 0.15) return carried;
    cv::Mat pixels = pieceTemplate(highPass, carried);
    if (identityCandidate_ != kind) {
        identityCandidate_ = kind;
        identityVotes_ = identityStrongVotes_ = 0;
        identityExtent_.reset();
        identityPixels_.release();
    }
    if (identityPixels_.empty() || !equal(pixels, identityPixels_)) {
        ++identityVotes_;
        if (confidence >= 0.56) ++identityStrongVotes_;
        if (!identityExtent_)
            identityExtent_ = std::pair{carried.x, carried.x};
        else {
            identityExtent_->first = std::min(identityExtent_->first, carried.x);
            identityExtent_->second = std::max(identityExtent_->second, carried.x);
        }
        identityPixels_ = std::move(pixels);
    }
    const double arc = identityExtent_ ? identityExtent_->second - identityExtent_->first : 0;
    if (identityStrongVotes_ >= 3 || (identityVotes_ >= 5 && arc >= 50)) carried.kind = kind;
    return carried;
}

std::optional<Observation> Detector::detect(const cv::Mat& frame) {
    cv::Mat gray;
    cv::cvtColor(frame, gray, cv::COLOR_BGRA2GRAY);
    cv::Mat highPass = detail(resized(gray, 0.5));
    Bank bank = view(bodies_);
    for (const auto& group : learned_)
        for (const auto& skin : group)
            bank.push_back(&skin);
    struct Candidate {
        Piece bird, carried;
        Bounds bounds;
    };
    auto candidatesFor = [&](const std::vector<Piece>& birds) {
        std::vector<Candidate> candidates;
        for (auto bird : birds) {
            Bounds bounds;
            if (auto held = carriedBelow(frame, highPass, bird, bank, bounds))
                candidates.push_back({bird, *held, bounds});
        }
        return candidates;
    };
    auto candidates = candidatesFor(birds(frame));
    if (candidates.size() != 1)
        candidates = candidatesFor(matches(highPass, view(birds_), {520, 0, 1440, 450}, 0.60));
    if (candidates.size() != 1) return {};
    const auto& candidate = candidates.front();
    const auto bird = candidate.bird;
    auto carried = identify(highPass, candidate.carried, candidate.bounds);
    constexpr std::pair<double, double> nativeShapes[]{
        {0, 0}, {0.754531, 0.5303}, {0.758492, 0.5175}, {0.894245, 0.357515}};
    if (carried.kind != Kind::unknown && pixelsPerUnit > 150 && pixelsPerUnit < 300) {
        const auto [height, width] = nativeShapes[static_cast<std::size_t>(carried.kind)];
        const double extent = carried.bottom - carried.top;
        const bool rabbit = carried.kind == Kind::rabbit;
        if (0.75 * width * pixelsPerUnit <= carried.width && carried.width <= 1.2 * width * pixelsPerUnit &&
            carried.top - bird.bottom >= -12 && carried.top - bird.bottom <= 35 && extent >= (rabbit ? 180 : 150) &&
            extent <= (rabbit ? 235 : 200)) {
            heldHeight_ = height * pixelsPerUnit;
            heldWidth_ = carried.width;
            faceOffset_ = rabbit ? *heldHeight_ - 80 : 8.0;
            carried.bottom = carried.top + *heldHeight_;
        }
    }
    const auto texture = [&](Piece p) -> cv::Mat { return cv::abs(pieceTemplate(highPass, p)); };
    const double carriedTexture = cv::mean(texture(carried))[0];
    const auto confidenceFloor = [&](Piece p, double detailedFraction) {
        const double height = nativeShapes[static_cast<std::size_t>(p.kind)].first;
        if (towerTemplate_.empty() && towerKind_ != Kind::unknown && p.kind == towerKind_ && lastTower_ &&
            pixelsPerUnit > 0 && height > 0 && std::abs(p.x - lastTower_->x) <= 60 &&
            std::abs(p.top - lastTower_->top) <= 60 && p.bottom - p.top >= 0.70 * height * pixelsPerUnit &&
            p.bottom - p.top <= 1.25 * height * pixelsPerUnit && detailedFraction >= 0.55)
            return 0.46;
        return 0.50;
    };
    auto removeNonreceivers = [&](std::vector<Piece>& pieces) {
        pieces.erase(
            std::remove_if(pieces.begin(), pieces.end(),
                           [&](Piece p) {
                               if (p.top - carried.bottom <= 100 || (lastTower_ && p.top > lastTower_->top + 60))
                                   return true;
                               const auto patch = texture(p);
                               if (patch.empty()) return true;
                               const double fraction = double(cv::countNonZero(patch > 5)) / patch.total();
                               return p.confidence < confidenceFloor(p, fraction) ||
                                      cv::mean(patch)[0] < std::max(3.0, carriedTexture * 0.5) || fraction < 0.23;
                           }),
            pieces.end());
    };
    std::vector<Piece> tower;
    if (lastTower_ && !towerTemplate_.empty()) {
        const Bounds bounds{100, std::max(570.0, lastTower_->top - 45), 1820,
                            std::min(1060.0, lastTower_->bottom + 45)};
        auto variants = trackingVariants(towerTemplate_, towerKind_);
        tower = matches(highPass, view(variants), bounds, 0.75);
        if (towerHeight_)
            for (auto& part : tower)
                part.bottom = part.top + *towerHeight_;
        removeNonreceivers(tower);
    }
    if (tower.empty()) {
        if (towerKind_ != Kind::unknown)
            bank.erase(
                std::remove_if(bank.begin(), bank.end(),
                               [&](const Skin* p) { return p->kind != Kind::unknown && p->kind != towerKind_; }),
                bank.end());
        tower = matches(highPass, bank, {100, 570, 1820, 1060}, 0.40);
        removeNonreceivers(tower);
    }
    const auto anchor = strongest(tower);
    if (!anchor) return {};
    // removeNonreceivers already applied each candidate's texture-dependent floor.
    tower.erase(std::remove_if(tower.begin(), tower.end(),
                               [&](Piece p) {
                                   return std::abs(p.x - anchor->x) > std::max(60.0, anchor->width * 0.6) ||
                                          p.confidence < anchor->confidence * 0.90;
                               }),
                tower.end());
    if (tower.empty()) return {};
    const auto top = *std::min_element(tower.begin(), tower.end(), [](Piece a, Piece b) { return a.top < b.top; });
    lastTower_ = top;
    towerHeight_ = top.bottom - top.top;
    Piece face = top;
    face.bottom = top.top + std::max(50.0, std::min(80.0, *towerHeight_ * 0.45));
    towerTemplate_ = pieceTemplate(highPass, face);
    trackCarried(highPass, carried);
    heldKind_ = carried.kind;
    towerKind_ = top.kind;
    return Observation{carried, top, bird};
}

void Detector::trackCarried(const cv::Mat& highPass, Piece carried) {
    if (!heldHeight_) {
        const double height = carried.bottom - carried.top, ratio = height / std::max(1.0, carried.width);
        if (height >= 160 && height <= 222 && (carried.kind != Kind::unknown || (ratio >= 1.2 && ratio <= 1.6))) {
            auto medianExtent = [&](bool vertical) {
                std::vector<double> values;
                for (auto p : shapeSamples_)
                    values.push_back(vertical ? p.bottom - p.top : p.width);
                return median(std::move(values));
            };
            if (!shapeSamples_.empty() &&
                (std::abs(height - medianExtent(true)) > 6 || std::abs(carried.width - medianExtent(false)) > 8))
                shapeSamples_.clear();
            if (shapeSamples_.empty() || std::abs(carried.x - shapeSamples_.back().x) > 2 ||
                std::abs(carried.top - shapeSamples_.back().top) > 2)
                shapeSamples_.push_back(carried);
            if (shapeSamples_.size() > 8) shapeSamples_.erase(shapeSamples_.begin());
            if (shapeSamples_.size() >= 5) {
                auto extrema = std::minmax_element(shapeSamples_.begin(), shapeSamples_.end(),
                                                   [](Piece a, Piece b) { return a.x < b.x; });
                if (extrema.second->x - extrema.first->x >= 80) {
                    heldHeight_ = medianExtent(true);
                    heldWidth_ = medianExtent(false);
                    faceOffset_ = carried.kind == Kind::rabbit ? *heldHeight_ - 80
                                  : *heldHeight_ > 185         ? *heldHeight_ * 0.25
                                                               : 8.0;
                }
            }
        }
    }
    if (heldHeight_) {
        carried.top += *faceOffset_;
        carried.bottom = carried.top + std::min(80.0, *heldHeight_ * 0.45);
    }
    heldTemplate_ = pieceTemplate(highPass, carried);
}

void Detector::resetHeld() {
    heldTemplate_.release();
    heldHeight_.reset();
    heldWidth_.reset();
    faceOffset_.reset();
    shapeSamples_.clear();
    heldKind_ = identityCandidate_ = Kind::unknown;
    identityRetry_ = identityVotes_ = identityStrongVotes_ = 0;
    identityExtent_.reset();
    identityPixels_.release();
}

void Detector::reset(bool clearLearned) {
    if (clearLearned) learned_.clear();
    pixelsPerUnit = 0;
    lastTower_.reset();
    towerTemplate_.release();
    towerHeight_.reset();
    towerKind_ = Kind::unknown;
    resetHeld();
}

void Detector::remember(const cv::Mat& frame, Piece piece) {
    auto patch = roi(frame, rounded(piece.x - piece.width / 2), rounded(piece.top),
                     rounded(piece.x + piece.width / 2), rounded(piece.bottom));
    if (patch.empty()) {
        rememberedGray_.release();
        return;
    }
    cv::cvtColor(patch, rememberedGray_, cv::COLOR_BGRA2GRAY);
    rememberedKind_ = piece.kind;
}

void Detector::learn(bool confirmed) {
    if (!rememberedGray_.empty()) {
        learned_.push_back(variants(rememberedGray_, rememberedKind_));
        if (learned_.size() > 3) learned_.erase(learned_.begin());
    }
    rememberedGray_.release();
    if (!confirmed) {
        reset(false);
        return;
    }
    towerTemplate_.release();
    towerKind_ = rememberedKind_;
    resetHeld();
}
} // namespace lite::jenga
