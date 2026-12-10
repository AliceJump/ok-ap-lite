#pragma once
#include "progress.h"
#include "store.h"
#include "../route/engine.h"
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lite::patrol {

using ProgressCallback = std::function<void(const PatrolProgress&)>;

class PatrolScheduler {
  public:
    static constexpr double kAscentSpeed = 8.0;
    static constexpr double kDescentSpeed = 8.0;
    static constexpr double kCruiseSpeed = 12.0;
    static constexpr double kCoastSeconds = 0.7;
    static constexpr double kLaunchHeight = 12.0;
    static constexpr double kSwitchInterval = 1.5;
    static constexpr double kScanInterval = 0.18;

    PatrolScheduler(route::RouteHost& host, const Patrol& plan, ProgressCallback onProgress = {},
                    std::filesystem::path reportsRoot = {});

    route::RouteResult execute();
    const PatrolProgress& progress() const { return progress_; }
    double remainingSeconds() const;

    // Queue runner & interactive capture helpers matching RunPatrolTask.
    static route::RouteResult runQueue(route::RouteHost& host, const PatrolStore& store,
                                       const std::vector<std::wstring>& queue, std::wstring_view singleKey = {},
                                       ProgressCallback onProgress = {}, std::filesystem::path reportsRoot = {});
    static route::RouteResult capturePoint(route::RouteHost& host, int areaId, PatrolPoint& outPoint);

  private:
    class TrackingLocator;

    double liftSeconds(double height) const;
    double elapsedSeconds() const;
    const PatrolSubroute& currentSubroute() const;
    void publish(std::wstring_view state = L"running", std::wstring_view error = L"");
    void run();
    void goToStart(std::size_t subrouteIdx);
    void goToPoint(std::size_t globalIndex);
    void approach(const PatrolPoint& point);
    void changeHeight(double height);
    void observe(const route::FrameBuffer& frame, map::XY position);
    void waitHover(double seconds);
    void markDiscovery(map::XY xz, std::wstring_view source);
    void onFrame(const route::FrameBuffer& frame);
    void ensureAirborne();
    void checkCancel() const;

    route::RouteHost& host_;
    route::RouteEngine engine_;
    Patrol plan_;
    ProgressCallback onProgress_;
    std::filesystem::path reportsRoot_;

    std::unique_ptr<TrackingLocator> locator_;
    std::optional<std::size_t> subroute_;
    std::optional<std::size_t> segment_;
    std::vector<int> completed_;
    std::optional<map::XY> position_;
    std::vector<AreaTrack> tracks_;
    Discoveries discoveries_;
    PatrolProgress progress_;

    double startedAt_{};
    double nextScan_{};
    double nextSwitch_{};
    double speed_{kCruiseSpeed};
    std::optional<double> liftingUntil_;
    bool arrived_{};
    std::optional<std::pair<double, double>> speedSample_;
    double lastPublish_{-1e9};
    int slot_{1};
};

} // namespace lite::patrol
