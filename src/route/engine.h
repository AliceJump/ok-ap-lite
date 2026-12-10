#pragma once
#include "kibo_hunt.h"
#include "navigation.h"
#include "store.h"
#include "../map/catalog.h"
#include "../vision.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lite::route {

enum class RouteOutcome {
    completed,
    shinyPaused,
    cancelled,
    blocked,
    navigationError,
    mapLocked,
    waypointLocked,
    combatTeamError,
};

struct RouteResult {
    RouteOutcome outcome = RouteOutcome::completed;
    std::wstring message;
    bool ok() const { return outcome == RouteOutcome::completed; }
};

struct RecordingControl {
    std::atomic<bool> save{false};
    std::atomic<bool> cancel{false};
};

struct FrameBuffer {
    int width{};
    int height{};
    std::vector<std::uint32_t> bgra;

    explicit operator bool() const {
        return width > 0 && height > 0 && bgra.size() == static_cast<std::size_t>(width) * height;
    }
    Image image() const { return {bgra.data(), width, {0, 0, width, height}}; }
};

struct SceneMatchInfo {
    double rotX{};
    double rotY{};
    double parallax{};
    std::shared_ptr<void> handle;
};

struct RecordingKeys {
    bool spacePressedEdge{};
    bool spaceDown{};
    bool ctrlDown{};
    bool wasdDown{};
};

struct CombatOnceResult {
    bool entered{};
    bool repositionRequested{};
    RouteOutcome fatalOutcome = RouteOutcome::completed;
    std::wstring error;
};

class Locator {
  public:
    virtual ~Locator() = default;
    virtual map::XY position() const = 0;
    virtual double areaRotationDeg() const = 0;
    virtual std::optional<map::XY> locate(const FrameBuffer& frame, int radius = 24) = 0;
};

class RouteHost {
  public:
    virtual ~RouteHost() = default;

    virtual const map::Catalog& mapCatalog() const = 0;
    virtual double activeTimeSec() const = 0;
    virtual double monotonicSec() const = 0;
    virtual void sleepSec(double seconds) = 0;
    virtual bool canDrive() const = 0;
    virtual bool isCancelled() const = 0;
    virtual bool isPaused() const = 0;

    virtual bool captureNextFrame(FrameBuffer& out) = 0;
    virtual bool captureManualFrame(FrameBuffer& out) = 0;
    virtual bool captureRecordingFrame(FrameBuffer& out, bool& transientWait) = 0;
    virtual RecordingKeys sampleRecordingKeys() = 0;

    virtual std::unique_ptr<Locator> createLocator(const map::Area& area, map::XY origin) = 0;
    virtual std::optional<double> minimapHeading(const FrameBuffer& frame, bool camera) = 0;

    virtual bool isMapHud(const FrameBuffer& frame) = 0;
    virtual std::optional<bool> ocrRiding(const FrameBuffer& frame) = 0;
    virtual bool hasSkipDialog(const FrameBuffer& frame) = 0;
    virtual bool hasMarkerDistance(const FrameBuffer& frame, Rect box) = 0;

    virtual std::array<double, 3> teamContrasts(const FrameBuffer& frame) = 0;
    virtual bool battleVisible(const FrameBuffer& frame) = 0;
    virtual bool onFootAttackVisible(const FrameBuffer& frame) = 0;
    virtual std::optional<int> bossHealthWidth(const FrameBuffer& frame) = 0;
    virtual bool hasKiboTargetLock(const FrameBuffer& frame) = 0;
    virtual std::optional<bool> detectShinyCnn(const FrameBuffer&) { return std::nullopt; }
    virtual std::vector<MarkerPoint> detectShinyMarkers(const FrameBuffer&) { return {}; }

    virtual bool extractSceneJpeg(const FrameBuffer& frame, std::vector<unsigned char>& outJpeg) = 0;
    virtual std::shared_ptr<void> captureScenery(const FrameBuffer& frame) = 0;
    virtual std::shared_ptr<void> decodeScenery(const std::vector<unsigned char>& sceneJpeg) = 0;
    virtual std::optional<SceneMatchInfo> matchScenery(const std::shared_ptr<void>& reference,
                                                       const std::shared_ptr<void>& current) = 0;
    virtual std::optional<double> verticalSteps(const SceneMatchInfo& anchor, const SceneMatchInfo& after) = 0;

    virtual void setHeldKeys(std::uint32_t mask) = 0;
    virtual bool pulseKeys(std::uint32_t mask, double seconds, const std::function<void()>& waitSlice) = 0;
    virtual bool sendKey(int vk, unsigned downMs, unsigned afterMs) = 0;
    virtual bool middleClick(unsigned downMs, unsigned afterMs) = 0;
    virtual bool routeTurn(int dx, int dy) = 0;

    virtual bool teleportTo(int areaId, int waypointId, RouteOutcome& errKind, std::wstring& err) = 0;
    virtual bool returnMapHud(std::wstring& err) = 0;
    virtual bool getPlayerPosition(map::Position& out, std::wstring& err) = 0;
    virtual CombatOnceResult runCombatOnce(ShinyBossProgress& progress,
                                           const std::function<void(const FrameBuffer&)>& inspectFrameFn) = 0;

    enum class ProgressKind { waypoint, cycle, route };

    virtual void onRecordingState(std::wstring_view phase, std::wstring_view text) {}
    virtual void onProgressInfo(ProgressKind kind, std::wstring_view value) {}
    virtual void onShinyPaused(std::wstring_view message, const FrameBuffer& frame) {}
};

class RouteEngine {
  public:
    explicit RouteEngine(RouteHost& host);

    RouteResult createRoute(std::wstring_view name, std::wstring_view typeId, const RouteStore& store,
                            RecordingControl& control, Route& outRoute);
    RouteResult editSegment(const Route& route, std::size_t index, const RouteStore& store, RecordingControl& control,
                            Route& outRoute, std::size_t subroute = 0);
    RouteResult previewSegment(const Route& route, std::size_t index, RecordingControl& control,
                               std::size_t subroute = 0);
    RouteResult runRoute(const Route& route, bool retryBlocked = false);
    RouteResult runQueue(const RouteStore& store, const std::vector<std::wstring>& queue, bool repeat,
                         std::wstring_view singleRouteKey = {});

    // Lower-level services used internally, by PatrolScheduler, and in simulation tests.
    static std::vector<std::wstring> routeChoices(const RouteStore& store, const map::Catalog& catalog);
    void inspectFrame(const FrameBuffer& frame);
    bool setMounted(bool mounted);
    bool followLine(Locator& locator, std::vector<Pose> poses, FlightControl* flight = nullptr,
                    bool afterTransition = false, bool alignDeparture = false, bool stopAtEnd = false,
                    std::optional<map::XY> dismountAt = std::nullopt, double coastSeconds = 0.48);
    void faceDeparture(Locator& locator, RecordedLine* line, std::optional<double> direction);
    map::XY restingPosition(Locator& locator);
    void replayHover(Locator& locator, const std::vector<Pose>& poses);
    void settleFlight(Locator& locator, const Pose& pose, FlightControl& flight);
    void replaySegment(const Route& route, std::size_t index, const std::vector<Pose>& path, Locator* locator = nullptr,
                       const std::function<bool()>& takeOff = {}, std::size_t subroute = 0);
    void rejoinSegment(const Route& route, std::size_t index, const std::vector<Pose>& path,
                       std::size_t subroute = 0);

    void setShinyInspection(bool enabled);

  private:
    struct ErrorSignal {
        RouteOutcome outcome;
        std::wstring message;
    };
    struct ScopeReset;

    void checkCancel() const;
    FrameBuffer nextFrame();
    FrameBuffer manualFrame();
    void engineSleep(double seconds);
    void pulse(std::uint32_t mask, double seconds);
    void beforeInput();
    void faceTakeoff(Locator& locator, const std::vector<Pose>& poses);
    bool coastToHover(Locator& locator, const Pose& pose);
    void landed(Locator& locator);
    std::unique_ptr<Locator> positionAt(int areaId, map::XY origin);
    void joinGroundPath(Locator& locator, map::XY target);
    bool takeOffNearPoint();
    bool takeOffBeyondPoint();

    // Shiny scheduler actions
    bool clearSite();
    bool searchView(const FrameBuffer& frame, double& gain);
    FrameBuffer waitForFieldAfterCombat();
    bool hasShinyOnFrame(const FrameBuffer& frame);

    RouteHost& host_;
    RecordingControl* control_{};
    bool inspectShiny_{};
    double nextInspection_{};
    ShinyBossProgress bossProgress_;
};

} // namespace lite::route
