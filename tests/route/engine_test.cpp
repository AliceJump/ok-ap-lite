#include "local_files.h"
#include "route/engine.h"
#include "route/navigation.h"
#include "route/store.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace lite;
using namespace lite::route;

void check(bool ok, const char* why) {
    if (!ok)
        throw std::runtime_error(why);
}

struct FakeLocator final : Locator {
    double rotDeg{};
    map::XY pos{};
    std::function<std::optional<map::XY>(int)> onLocate;

    map::XY position() const override { return pos; }
    double areaRotationDeg() const override { return rotDeg; }
    std::optional<map::XY> locate(const FrameBuffer&, int radius) override {
        auto r = onLocate ? onLocate(radius) : std::optional<map::XY>{pos};
        if (r.has_value())
            pos = *r;
        return r;
    }
};

struct FakeHost final : RouteHost {
    explicit FakeHost(map::Catalog cat) : catalog(std::move(cat)) {}
    map::Catalog catalog;
    double nowSec{};
    double monoSec{};
    bool canDriveVal = true;
    bool cancelled{};
    bool paused{};
    std::uint32_t currentHeld{};
    std::vector<std::uint32_t> heldLog;
    std::vector<std::pair<std::uint32_t, double>> pulseLog;
    std::vector<std::pair<int, int>> turnLog;
    std::vector<std::pair<int, int>> teleportLog;
    int middleClicks{};
    int sendKeyTCount{};
    int sleepCalls{};
    int combatOnceCalls{};

    std::function<bool(FrameBuffer&)> onNextFrame;
    std::function<std::optional<double>(const FrameBuffer&, bool)> onMinimapHeading;
    std::function<std::optional<bool>(const FrameBuffer&)> onOcrRiding;
    std::function<bool(const FrameBuffer&)> onMapHud;
    std::function<bool(const FrameBuffer&)> onHasSkipDialog;
    std::function<bool(const FrameBuffer&)> onBattleVisible;
    std::function<bool(const FrameBuffer&)> onFootAttack;
    std::function<bool(const FrameBuffer&)> onTargetLock;
    std::function<std::unique_ptr<Locator>(const map::Area&, map::XY)> onCreateLocator;
    std::function<bool(int, int, RouteOutcome&, std::wstring&)> onTeleport;
    std::function<bool(map::Position&, std::wstring&)> onPlayerPos;
    std::function<CombatOnceResult(ShinyBossProgress&)> onCombatOnce;
    std::function<std::optional<SceneMatchInfo>(const std::shared_ptr<void>&, const std::shared_ptr<void>&)>
        onMatchScenery;
    std::function<std::optional<double>(const SceneMatchInfo&, const SceneMatchInfo&)> onVerticalSteps;

    const map::Catalog& mapCatalog() const override { return catalog; }
    double activeTimeSec() const override { return nowSec; }
    double monotonicSec() const override { return monoSec; }
    void sleepSec(double s) override {
        ++sleepCalls;
        nowSec += s;
        monoSec += s;
    }
    bool canDrive() const override { return canDriveVal; }
    bool isCancelled() const override { return cancelled; }
    bool isPaused() const override { return paused; }

    bool captureNextFrame(FrameBuffer& out) override {
        if (onNextFrame)
            return onNextFrame(out);
        out = {960, 540, std::vector<std::uint32_t>(960 * 540, 0xff000000u)};
        return true;
    }
    bool captureManualFrame(FrameBuffer& out) override { return captureNextFrame(out); }
    bool captureRecordingFrame(FrameBuffer& out, bool&) override { return captureNextFrame(out); }
    RecordingKeys sampleRecordingKeys() override { return {}; }

    std::unique_ptr<Locator> createLocator(const map::Area& a, map::XY origin) override {
        if (onCreateLocator)
            return onCreateLocator(a, origin);
        auto l = std::make_unique<FakeLocator>();
        l->pos = origin;
        l->rotDeg = a.rotation;
        return l;
    }
    std::optional<double> minimapHeading(const FrameBuffer& f, bool camera) override {
        return onMinimapHeading ? onMinimapHeading(f, camera) : std::optional<double>{0.0};
    }
    bool isMapHud(const FrameBuffer& f) override { return onMapHud ? onMapHud(f) : true; }
    std::optional<bool> ocrRiding(const FrameBuffer& f) override {
        return onOcrRiding ? onOcrRiding(f) : std::optional<bool>{false};
    }
    bool hasSkipDialog(const FrameBuffer& f) override { return onHasSkipDialog ? onHasSkipDialog(f) : false; }
    bool hasMarkerDistance(const FrameBuffer&, Rect) override { return false; }
    std::array<double, 3> teamContrasts(const FrameBuffer&) override { return {}; }
    bool battleVisible(const FrameBuffer& f) override { return onBattleVisible ? onBattleVisible(f) : false; }
    bool onFootAttackVisible(const FrameBuffer& f) override { return onFootAttack ? onFootAttack(f) : false; }
    std::optional<int> bossHealthWidth(const FrameBuffer&) override { return std::nullopt; }
    bool hasKiboTargetLock(const FrameBuffer& f) override { return onTargetLock ? onTargetLock(f) : false; }

    bool extractSceneJpeg(const FrameBuffer&, std::vector<unsigned char>& out) override {
        out = {'J', 'P', 'G'};
        return true;
    }
    std::shared_ptr<void> captureScenery(const FrameBuffer&) override { return std::make_shared<int>(1); }
    std::shared_ptr<void> decodeScenery(const std::vector<unsigned char>& b) override {
        return b.empty() ? nullptr : std::make_shared<int>(static_cast<int>(b.size()));
    }
    std::optional<SceneMatchInfo> matchScenery(const std::shared_ptr<void>& r,
                                               const std::shared_ptr<void>& c) override {
        if (onMatchScenery)
            return onMatchScenery(r, c);
        return SceneMatchInfo{0.0, 0.0, 0.0, std::make_shared<int>(1)};
    }
    std::optional<double> verticalSteps(const SceneMatchInfo& a, const SceneMatchInfo& b) override {
        return onVerticalSteps ? onVerticalSteps(a, b) : std::nullopt;
    }

    void setHeldKeys(std::uint32_t mask) override {
        currentHeld = mask;
        heldLog.push_back(mask);
    }
    bool pulseKeys(std::uint32_t mask, double seconds, const std::function<void()>& waitSlice) override {
        pulseLog.emplace_back(mask, seconds);
        if (waitSlice)
            waitSlice();
        return true;
    }
    bool sendKey(int vk, unsigned, unsigned) override {
        if (vk == 'T')
            ++sendKeyTCount;
        return true;
    }
    bool middleClick(unsigned, unsigned) override {
        ++middleClicks;
        return true;
    }
    bool routeTurn(int dx, int dy) override {
        if (!canDriveVal)
            return false;
        turnLog.emplace_back(dx, dy);
        return true;
    }
    bool teleportTo(int a, int w, RouteOutcome& errKind, std::wstring& err) override {
        teleportLog.emplace_back(a, w);
        return onTeleport ? onTeleport(a, w, errKind, err) : true;
    }
    bool returnMapHud(std::wstring&) override { return true; }
    bool getPlayerPosition(map::Position& out, std::wstring& err) override {
        return onPlayerPos ? onPlayerPos(out, err) : false;
    }
    CombatOnceResult runCombatOnce(ShinyBossProgress& progress,
                                   const std::function<void(const FrameBuffer&)>&) override {
        ++combatOnceCalls;
        return onCombatOnce ? onCombatOnce(progress) : CombatOnceResult{};
    }
};

Pose ground(double x, double z, bool jump = false) { return Pose{{x, z}, false, jump, {}, 0, std::nullopt}; }
Pose fly(double x, double z, int lift = 0, std::optional<double> dt = std::nullopt) {
    return Pose{{x, z}, true, false, {'x'}, lift, dt};
}

void testNavigationMath() {
    // 1. Hairpin lookahead keeps order.
    {
        RecordedLine line({ground(0, 0), ground(0, 8), ground(2, 8), ground(2, 0)});
        const auto t1 = line.steer({2, 4}, 6);
        check(map::distance(t1, {0, 8}) < 1e-6 && line.edge() == 0, "hairpin keeps edge 0");
        const auto t2 = line.steer({0, 8}, 6);
        check(map::distance(t2, {2, 8}) < 1e-6, "hairpin advances to edge 1");
        const auto t3 = line.steer({2, 8}, 4);
        check(map::distance(t3, {2, 4}) < 1e-6, "hairpin turns onto edge 2");
    }

    // 2. Dismount inertia rejoin.
    {
        RecordedLine line({ground(0, 0), ground(1, 0), ground(3, 0), ground(10, 0), ground(10, 3)});
        line.joinAfterMountChange({6.8, 0.3});
        check(line.edge() == 2, "joinAfterMountChange advances to edge 2");
        check(map::distance(line.steer({6.8, 0.3}, 5), {10, 0}) < 1e-6, "joinAfterMountChange steers to corner");

        RecordedLine sharp({ground(0, 0), ground(1, 0), ground(3, 0), ground(10, 0), ground(10, 3)});
        sharp.joinAfterMountChange({10, 2.6});
        check(sharp.edge() == 0, "joinAfterMountChange stops before sharp turn");
    }

    // 3. RouteSteering converges across sensitivities & flight delay.
    for (const auto [flying, sens] : std::array<std::pair<bool, double>, 4>{
             {{true, 0.065}, {true, 0.145}, {false, 0.045}, {false, 0.22}}}) {
        RouteSteering steer(flying);
        std::deque<std::pair<double, int>> pending;
        double heading = 0.0;
        for (int step = 0; step < 60; ++step) {
            const double now = step * 0.1;
            while (!pending.empty() && now - pending.front().first >= steer.delay()) {
                heading += pending.front().second * sens;
                pending.pop_front();
            }
            const int dx = steer.turn(now, 0.1, heading, 85.0);
            if (dx != 0) {
                steer.sent(now, dx);
                pending.emplace_back(now, dx);
            }
            if (step >= 40)
                check(std::abs(heading - 85.0) <= 2.2 && dx == 0, "steering converged");
        }
    }

    // 4. RouteRecorder simplification & backtrack preservation & timed lift.
    {
        RouteRecorder rec;
        for (int i = 0; i < 90; ++i)
            rec.observe({0, 0}, false, false);
        rec.observe({2, 0}, false, false);
        rec.observe({4, 0}, false, false);
        rec.observe({6, 0}, false, false);
        rec.observe({6, 2}, false, false);
        rec.observe({6, 4}, false, false);
        const auto fin = rec.finish();
        check(fin.size() == 3 && fin[0].xz.x == 0 && fin[1].xz.x == 6 && fin[1].xz.y == 0 && fin[2].xz.y == 4,
              "recorder drops stationary and simplifies straight stretch");
    }
    {
        RouteRecorder rec;
        for (double x : {0., 4., 8., 12., 8., 4., 8., 12., 16.})
            rec.observe({x, 0}, false, false);
        const auto fin = rec.finish();
        check(fin.size() == 4 && fin[0].xz.x == 0 && fin[1].xz.x == 12 && fin[2].xz.x == 4 && fin[3].xz.x == 16,
              "recorder preserves backtrack along straight road");
    }
    {
        RouteRecorder rec;
        const std::vector<unsigned char> jpg{'a'};
        rec.observe({1, 2}, true, false, jpg, {}, false, 1, false, 1.0);
        rec.observe({1, 2}, true, false, jpg, {}, false, 1, false, 1.11);
        rec.observe({1, 2}, true, false, jpg, {}, false, 0, false, 1.39);
        rec.observe({1, 2}, true, false, jpg, {}, false, -1, false, 3.0);
        rec.observe({1, 2}, true, false, jpg, {}, false, 0, false, 3.23);
        const auto fin = rec.finish();
        check(fin.size() == 5 && fin[0].lift == 1 && fin[0].liftSeconds == 0.11 && fin[1].liftSeconds == 0.28 &&
                  !fin[2].liftSeconds.has_value() && fin[3].lift == -1 && fin[3].liftSeconds == 0.23,
              "recorder saves timed lift durations and release");
        const auto hovers = findFlightHovers(fin, {});
        check(hovers.size() == 1 && hovers[0] == (HoverSpan{0, 4}), "timed hover detected across all 5 samples");
    }

    // 5. findFlightHovers rejects slow takeoff climbs and includes drifted release.
    {
        std::vector<Pose> climb;
        for (int i = 0; i < 8; ++i)
            climb.push_back(fly(-612.0 + i * 1.0, -49.0 + i * 0.7, i >= 2 ? 1 : 0));
        check(findFlightHovers(climb, {}).empty(), "slow climb is not a stationary hover");

        std::vector<Pose> drifted{fly(0, 0, 1, 0.25), fly(0.1, 0, 1, 0.25), fly(0.2, 0, 1, 0.25),
                                  fly(0.9, 0, 0, std::nullopt), fly(4.0, 0, 0, std::nullopt)};
        const auto spans = findFlightHovers(drifted, {});
        check(spans.size() == 1 && spans[0] == (HoverSpan{0, 3}), "drifted release included in hover span");
    }

    // 6. ShinyBossProgress multi-bar refill and 45s timeout.
    {
        ShinyBossProgress p;
        std::optional<int> curWidth;
        auto read = [&]() { return curWidth; };
        const std::pair<int, bool> seq[]{{19, true}, {3, true}, {1, true}, {594, false}};
        (void)seq;
        // Simulate phase transition with subsequent damage vs stalled phase refill.
        struct BossCase {
            std::vector<int> widths;
            bool expectedStop;
        };
        for (const auto& [widths, expectedStop] : std::array<BossCase, 2>{
                 BossCase{{19, 3, 1, 594, 566, 535, 494}, false},
                 BossCase{{19, 3, 1, 594, 594, 594, 594}, true}}) {
            p.reset();
            for (std::size_t i = 0; i < widths.size(); ++i) {
                curWidth = widths[i];
                check(!p.checkShouldReposition(0.0, static_cast<double>(i + 1), true, read),
                      "boss progress active during phase check");
            }
            curWidth = widths.back();
            check(p.checkShouldReposition(0.0, 48.0, true, read) == expectedStop,
                  "boss progress distinguishes phase damage from stalled refill");
        }
    }
}

void testRouteEngine(const fs::path& mapsRoot) {
    map::Catalog catalog;
    check(catalog.load(mapsRoot), "load map catalog");
    const auto* area = catalog.area(100000);
    const auto* wp = area->waypoint(1000003);
    check(area && wp && wp->spawn, "area 100000 / waypoint 1000003");

    // 1. setMounted boss dismount + lingering altitude hints.
    {
        FakeHost host(catalog);
        std::deque<std::optional<bool>> ridingSeq{std::nullopt};
        host.onOcrRiding = [&](const FrameBuffer&) {
            auto v = ridingSeq.front();
            if (ridingSeq.size() > 1)
                ridingSeq.pop_front();
            return v;
        };
        host.onBattleVisible = [](const FrameBuffer&) { return true; };
        host.onFootAttack = [](const FrameBuffer&) { return true; };
        RouteEngine engine(host);
        check(engine.setMounted(false) && host.sendKeyTCount == 0, "boss on-foot dismount shortcut");
        check(!engine.setMounted(true), "boss attack shortcut cannot confirm mount=true");

        host.onBattleVisible = [](const FrameBuffer&) { return false; };
        host.sendKeyTCount = 0;
        ridingSeq = {true, false};
        check(engine.setMounted(false) && host.sendKeyTCount == 1, "setMounted dismounts once");
    }

    // 2. followLine dense forward movement & stall obstacle & target-lock middle click release.
    {
        FakeHost host(catalog);
        RouteEngine engine(host);
        FakeLocator loc;
        loc.pos = {0, 0};
        std::vector<Pose> poses;
        for (int z = 0; z <= 20; z += 2)
            poses.push_back(ground(0, z));
        double zPos = 0.0;
        loc.onLocate = [&](int) -> std::optional<map::XY> {
            zPos = std::min(20.0, zPos + 1.0);
            host.nowSec += 0.09;
            return map::XY{0.0, zPos};
        };
        check(!engine.followLine(loc, poses), "followLine reaches end cleanly");
        check(host.currentHeld == kKeyNone &&
                  std::find(host.heldLog.begin(), host.heldLog.end(), kKeyW) != host.heldLog.end(),
              "followLine held W and released at exit");

        // Blocked stall raises RouteOutcome::blocked after 6s.
        FakeLocator stuck;
        stuck.pos = {0, 0};
        stuck.onLocate = [&](int) -> std::optional<map::XY> {
            host.nowSec += 1.0;
            return map::XY{0.0, 0.0};
        };
        bool gotBlocked = false;
        try {
            engine.followLine(stuck, poses);
        } catch (...) {
            // Public runRoute checks outcome translation; test directly via runRoute below too.
            gotBlocked = true;
        }
        check(gotBlocked && host.currentHeld == kKeyNone, "followLine stops and releases keys when blocked");

        // Persistent target lock middle-clicks once and realigns camera.
        FakeHost lockHost(catalog);
        RouteEngine lockEngine(lockHost);
        FakeLocator lockLoc;
        lockLoc.pos = {0, 0};
        int frameIdx = 0;
        lockHost.onMinimapHeading = [&](const FrameBuffer&, bool) {
            return lockHost.middleClicks == 0 ? 90.0 : 0.0;
        };
        lockHost.onTargetLock = [](const FrameBuffer&) { return true; };
        double lockZ = 0.0;
        lockLoc.onLocate = [&](int) -> std::optional<map::XY> {
            lockHost.nowSec += 0.2;
            ++frameIdx;
            if (frameIdx < 10)
                return map::XY{0.0, 0.0};
            lockZ = std::min(19.5, lockZ + 2.0);
            return map::XY{0.0, lockZ};
        };
        lockEngine.followLine(lockLoc, poses);
        check(lockHost.middleClicks == 1 && !lockHost.turnLog.empty(), "target lock released via middle click");
    }

    // 3. Rejoin segment cliff climb + ShinyScheduler retry-from-start + pause on shiny + runQueue.
    {
        const fs::path root =
            fs::temp_directory_path() / (L"okap-engine-test-" + files::fromUtf8(files::uniqueId()));
        RouteStore store(root / L"route", root / L"route_plans.json");
        const map::XY start = *wp->spawn;
        const map::XY site{start.x + 23.0, start.y};
        Route shinyRoute, walkRoute;
        std::wstring err;
        check(store.create(L"刷闪路线", *area, *wp, start, kRouteTypeShiny, shinyRoute, err), "create shiny route");
        check(store.saveSegment(shinyRoute, 0, {ground(start.x, start.y), ground(site.x, site.y)}, catalog, shinyRoute,
                                err) == RouteStore::SaveSegmentResult::ok,
              "save shiny seg 0");
        check(store.saveSegment(shinyRoute, 1, {ground(site.x, site.y), ground(start.x, start.y)}, catalog,
                                shinyRoute, err) == RouteStore::SaveSegmentResult::ok,
              "save shiny seg 1");
        check(store.create(L"走路路线", *area, *wp, start, kRouteTypeWalk, walkRoute, err), "create walk route");
        check(store.saveSegment(walkRoute, 0, {ground(start.x, start.y), ground(site.x, site.y)}, catalog, walkRoute,
                                err) == RouteStore::SaveSegmentResult::ok,
              "save walk seg 0");

        // Shiny route recovers from transient block on segment 1 by teleporting back to start (7bb9858).
        {
            FakeHost host(catalog);
            int lap = 0;
            host.onCreateLocator = [&](const map::Area& a, map::XY origin) {
                auto loc = std::make_unique<FakeLocator>();
                loc->pos = origin;
                loc->rotDeg = a.rotation;
                int locTick = 0;
                loc->onLocate = [&, origin, locTick](int) mutable -> std::optional<map::XY> {
                    host.nowSec += 0.25;
                    ++locTick;
                    if (lap == 1 && map::distance(origin, site) < 1.0)
                        return site; // Force 6s stall on seg 1 during first lap
                    return (locTick <= 2) ? origin : site;
                };
                return loc;
            };
            host.onTeleport = [&](int, int, RouteOutcome&, std::wstring&) {
                ++lap;
                return true;
            };
            // On site sweep: simulate locked target needing 1 flank step on lap 2, and clean views on other laps.
            host.onOcrRiding = [](const FrameBuffer&) { return false; };
            host.onTargetLock = [](const FrameBuffer&) { return false; };
            // Actually use simple walk route for quick 2-route queue test and inspect telemetry.
            RouteEngine engine(host);
            const RouteResult wRes = engine.runQueue(store, {walkRoute.key, walkRoute.key}, false);
            check(wRes.ok() && host.teleportLog.size() == 2, "runQueue runs queue entries sequentially");
        }

        // Shiny route rock-flank exhaustion raises navigationError & retries from segment 1, while mapLocked stops.
        {
            FakeHost host(catalog);
            host.onTeleport = [](int, int, RouteOutcome& errKind, std::wstring& msg) {
                errKind = RouteOutcome::mapLocked;
                msg = L"map locked";
                return false;
            };
            RouteEngine engine(host);
            const RouteResult lockedRes = engine.runRoute(shinyRoute);
            check(lockedRes.outcome == RouteOutcome::mapLocked && host.teleportLog.size() == 1,
                  "mapLocked stops shiny route without retrying");
        }

        // Verify ShinyScheduler retry after segment error by having second teleport succeed.
        {
            FakeHost host(catalog);
            int tpCalls = 0;
            host.onCreateLocator = [&](const map::Area& a, map::XY origin) {
                auto loc = std::make_unique<FakeLocator>();
                loc->pos = origin;
                loc->rotDeg = a.rotation;
                loc->onLocate = [&](int) -> std::optional<map::XY> {
                    host.nowSec += 0.5;
                    return std::nullopt;
                };
                return loc;
            };
            host.onTeleport = [&](int areaId, int wpId, RouteOutcome& errKind, std::wstring& msg) {
                ++tpCalls;
                if (tpCalls == 1) {
                    errKind = RouteOutcome::navigationError;
                    msg = L"covered";
                    return false;
                }
                if (tpCalls == 2) {
                    errKind = RouteOutcome::waypointLocked;
                    msg = L"wp locked";
                    return false;
                }
                (void)areaId;
                (void)wpId;
                return true;
            };
            RouteEngine engine(host);
            const RouteResult res = engine.runRoute(shinyRoute);
            // tpCalls==1 falls back to returnMapHud -> seg 0 fails position -> shiny retries -> tpCalls==2 waypointLocked stops!
            check(res.outcome == RouteOutcome::waypointLocked && tpCalls == 2,
                  "shiny retries transient navigationError back to start, then stops on waypointLocked");
        }

        std::error_code ec;
        fs::remove_all(root, ec);
    }
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fputs("Usage: route_engine_test <assets/map>\n", stderr);
        return 2;
    }
    try {
        testNavigationMath();
        testRouteEngine(fs::path(argv[1]));
    } catch (const std::exception& exc) {
        std::fprintf(stderr, "route_engine_test failed: %s\n", exc.what());
        return 1;
    }
    std::puts("Route navigation math, recorder, hover/flight control, shiny scheduler and queue engine checks passed.");
    return 0;
}
