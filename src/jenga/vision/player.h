#pragma once
#include "../types.h"

#include <array>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace lite::jenga {
using Sample = std::array<double, 8>;

// AutoMinigameTask constructs the player with max_delay=.4,
// greedy_high_sway=True and greedy_release=True on every entry/recovery.
class Player {
  public:
    std::optional<Prediction> update(const Observation* observation, double observed, double now, double inputLead);
    void released(double now, Piece piece);
    void confirm() { confirmed_ = true; }
    double scale() const { return orbit_ ? orbit_->second / 1.25 : 0; }
    static double fallTime(double gap, double scale);
    static double goodMargin(Kind carried, Kind tower, double scale);

  private:
    std::vector<Sample> history_;
    std::optional<std::pair<double, double>> orbit_;
    std::optional<double> releasedAt_, missingSince_;
    Piece releasedPiece_;
    bool sawAbsence_{}, confirmed_{};
    double lastSeen_ = -std::numeric_limits<double>::infinity();
};
} // namespace lite::jenga
