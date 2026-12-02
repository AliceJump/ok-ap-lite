#pragma once

#include "vision.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace lite {

// The game reader normalizes client coordinates to the 1920 x 1080 reference.
inline constexpr Rect treasureRail{1305, 251, 43, 589};
inline constexpr Rect treasureKeySearch{1210, 216, 134, 670};

struct TreasureBandThresholds {
    int minValue = 190, maxSaturation = 80;
    int minArea = 300, maxWidth = 30, minHeight = 30;
    double minAspect = 2;
    int edgeMargin = 1;
};

enum class TreasureBandReason { matched, area, tooWide, tooShort, notVertical, onEdge };

struct TreasureBand {
    Rect box{};
    TreasureBandReason reason{};
    double confidence{};
};

// Reused by the task and the upstream color-band diagnostic. Storage is only
// allocated when an actual rail is examined.
class TreasureBandDetector {
public:
    std::vector<TreasureBand> analyze(Image roi, const TreasureBandThresholds& thresholds = {});
    double presence(Image box, const TreasureBandThresholds& thresholds = {});
private:
    void openMask(Image roi, const TreasureBandThresholds& thresholds);
    std::vector<std::uint8_t> mask_, scratch_;
    std::vector<int> frontier_;
};

enum class TreasureTemplate { chest, key };

class TreasureMatcher {
public:
    // Full RGB TM_CCOEFF_NORMED at the upstream 0.8 threshold. The returned
    // box is in frame coordinates, including when a search crop is supplied.
    std::optional<Rect> find(Image region, TreasureTemplate target);
private:
    // A rolling sum of each source column only spans one template height.
    using Moments = std::array<std::int64_t, 4>;
    std::vector<Moments> columns_;
};

struct TreasureOptions {
    int stableFrames = 5, positionTolerance = 3;
    std::uint32_t calibrationTimeoutMs = 8000;
    std::uint32_t disappearanceMs = 350, disappearanceTimeoutMs = 3000;
    double presenceThreshold = 0.15;
    std::uint32_t completionMs = 2500;
    int retryLimit = 3;
    std::uint32_t keyTimeoutMs = 3000, runTimeoutMs = 25000, intervalMs = 80;
    bool drawDebug = true;
};

enum class TreasurePhase { waiting, calibrating, unlocking, confirmingClick, checkingCompletion };
enum class TreasureEvent {
    none, detected, calibrated, calibrationTimedOut, clickFailed, retryDeferred,
    bandDisappeared, checkingCompletion, bandReturned, keyLost, closed, completed, timedOut
};

struct TreasureDebug {
    std::vector<Rect> bands;
    std::optional<Rect> key, target;
};

struct TreasureState {
    TreasurePhase phase = TreasurePhase::waiting;
    TreasureEvent event{};
    TreasureDebug debug;
    bool active() const { return phase != TreasurePhase::waiting; }

    TreasureMatcher matcher;
    TreasureBandDetector detector;
    std::vector<Rect> calibrated, previous;
    std::vector<std::size_t> remaining;
    std::vector<int> failures;
    int streak{};
    std::optional<std::size_t> pending;
    std::uint64_t started{}, clicked{};
    std::optional<std::uint64_t> absenceSince, missingKeySince;
    std::vector<std::uint32_t> stalledSample;
};

// Call only for the attached foreground game; discard the state on detach.
// A returned point is an offer for this frame. Confirm only a posted mouse
// press so input arbitration, access errors and focus changes are retryable.
std::optional<Point> treasureStep(Reader& reader, TreasureState& state, std::uint64_t now,
                                  const TreasureOptions& options = {});
void treasureClickPosted(TreasureState& state, std::uint64_t now);

} // namespace lite
