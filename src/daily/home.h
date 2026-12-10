#pragma once
#include "navigation.h"
#include <array>

namespace lite::daily {
class Home {
public:
    Tick step(Frame& frame, Navigation& nav, std::uint64_t now, bool hatch = false);
    void acknowledge(bool sent);
    void missingFrame() { idleSince_.reset(); }
    void reset() { *this = {}; }
private:
    enum class Phase {
        enter, harvest,
        hatchOpen, hatchBuildings, hatchScanRow, hatchOpenStation,
        hatchClaimFind, hatchClaimWaitResult, hatchClaimCloseResult, hatchExitStation,
        hatchScroll, hatchScrollCheck,
        leave, done
    };
    Phase phase_ = Phase::enter;
    std::uint64_t start_{}, next_{}, phaseDeadline_{};
    std::optional<std::uint64_t> idleSince_, pendingSince_;
    unsigned claimed_{}, offered_{};
    std::uint64_t offeredAt_{};
    // Hatch state
    static constexpr int kMaxScrolls = 10, kMaxClaims = 4, kMaxStations = 3;
    int hatchScrolls_{}, hatchMatched_{}, hatchTailStage_{}, hatchCol_{}, hatchClaims_{};
    double hatchRowTop_{.14}, hatchRowBottom_{.43};
    std::array<std::optional<Point>, 4> hatchStations_{};
    std::optional<std::uint64_t> hatchBeforeScrollHash_;
};
} // namespace lite::daily
