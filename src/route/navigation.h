#pragma once
#include "combat/hud.h"
#include "store.h"
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace lite::route {

inline constexpr double kUntimedLiftSeconds = 0.25;

enum KeyBit : std::uint32_t {
    kKeyNone = 0,
    kKeyW = 1u << 0,
    kKeyA = 1u << 1,
    kKeyS = 1u << 2,
    kKeyD = 1u << 3,
    kKeySpace = 1u << 4,
    kKeyCtrl = 1u << 5,
};

inline constexpr std::uint32_t kDirectionMasks[8] = {
    kKeyW, kKeyW | kKeyD, kKeyD, kKeyS | kKeyD, kKeyS, kKeyS | kKeyA, kKeyA, kKeyW | kKeyA,
};

double turnBearing(double dx, double dz);
double normalizeAngle(double deg);

class RecordedLine {
  public:
    RecordedLine() = default;
    explicit RecordedLine(std::vector<Pose> poses);

    std::pair<std::size_t, double> sample(double distance) const;
    void joinAfterMountChange(map::XY position);
    map::XY steer(map::XY position, double lookahead);

    const std::vector<Pose>& poses() const { return poses_; }
    const std::vector<double>& lengths() const { return lengths_; }
    std::size_t edge() const { return edge_; }
    double progress() const { return progress_; }
    double totalLength() const { return lengths_.empty() ? 0.0 : lengths_.back(); }

  private:
    void joinAhead(map::XY position, double end, double tolerance);

    std::vector<Pose> poses_;
    std::vector<double> lengths_;
    std::size_t edge_{};
    double progress_{};
};

class RouteSteering {
  public:
    explicit RouteSteering(bool flying);

    int turn(double now, double dt, double heading, double bearing);
    void sent(double now, int dx);

    double delay() const { return delay_; }
    double gain() const { return gain_; }

  private:
    double delay_{};
    double gain_{0.08};
    std::deque<std::pair<double, int>> recent_;
    long long total_{};
    struct Reference {
        double now{};
        double heading{};
        double input{};
    };
    std::optional<Reference> reference_;
};

using ParallaxBetweenFn = std::function<std::optional<double>(const std::vector<unsigned char>& aJpeg,
                                                              const std::vector<unsigned char>& bJpeg)>;

class RouteRecorder {
  public:
    void observe(map::XY position, bool flying, bool jump, const std::vector<unsigned char>& sceneJpeg = {},
                 const ParallaxBetweenFn& parallaxFromLast = {}, bool final = false, int lift = 0,
                 bool steering = false, std::optional<double> now = std::nullopt);
    std::vector<Pose> finish() const;

    const std::vector<Pose>& path() const { return path_; }

  private:
    std::vector<Pose> path_;
    std::vector<unsigned char> lastSceneJpeg_;
    std::optional<double> lastTime_;
};

struct HoverSpan {
    std::size_t first{};
    std::size_t last{};
    bool operator==(const HoverSpan& o) const { return first == o.first && last == o.last; }
};

std::vector<HoverSpan> findFlightHovers(const std::vector<Pose>& poses, const ParallaxBetweenFn& parallaxBetween);

class LandingCheck {
  public:
    bool update(bool hasMatch, double parallax, double now);
    void reset();
    bool hasPrevious() const { return hasPrevious_; }

  private:
    bool hasPrevious_{};
    std::optional<double> stableSince_;
};

struct FlightControl {
    using PitchFn = std::function<std::optional<double>(const std::vector<unsigned char>& sceneJpeg)>;

    double nextRead{};
    int lift{};
    const Pose* referencePose{};

    std::pair<int, int> inMotion(const Pose& pose, map::XY here, double now, const PitchFn& readPitch);
};

class ShinyBossProgress {
  public:
    static constexpr double kRepositionTimeoutSec = 45.0;

    void reset();
    bool checkShouldReposition(double startedAt, double now, bool targetLocked,
                               const std::function<std::optional<int>()>& readBossWidth);

  private:
    std::optional<double> trackedFight_;
    double lastProgress_{};
    double nextBarCheck_{};
    std::optional<int> lowestHealth_;
    std::optional<int> previousHealth_;
};

} // namespace lite::route
