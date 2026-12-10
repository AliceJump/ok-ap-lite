#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "patrol/progress.h"
#include "patrol/scheduler.h"
#include "patrol/store.h"
#include "map/catalog.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace lite;
using namespace lite::patrol;
namespace fs = std::filesystem;

void check(bool ok, const char* msg) {
    if (!ok) {
        std::fprintf(stderr, "patrol_test FAILED: %s\n", msg);
        throw std::runtime_error(msg);
    }
}

struct TempDir {
    fs::path dir;
    TempDir() {
        dir = fs::temp_directory_path() / (L"okap-patrol-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                           std::to_wstring(GetTickCount64()));
        fs::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

class MockPatrolHost final : public route::RouteHost {
  public:
    map::Catalog catalog;
    double clockSec{10.0};
    map::XY pos{0.0, 0.0};
    bool mounted{false};
    bool emitMarkerOnce{true};
    int teleports{};
    std::vector<int> sentKeys;

    const map::Catalog& mapCatalog() const override { return catalog; }
    double activeTimeSec() const override { return clockSec; }
    double monotonicSec() const override { return clockSec; }
    void sleepSec(double seconds) override { clockSec += std::max(0.01, seconds); }
    bool canDrive() const override { return true; }
    bool isCancelled() const override { return false; }
    bool isPaused() const override { return false; }

    bool captureNextFrame(route::FrameBuffer& out) override {
        clockSec += 0.06;
        out.width = 16;
        out.height = 16;
        out.bgra.assign(16 * 16, 0xff202020u);
        return true;
    }
    bool captureManualFrame(route::FrameBuffer& out) override { return captureNextFrame(out); }
    bool captureRecordingFrame(route::FrameBuffer& out, bool& transientWait) override {
        transientWait = false;
        return captureNextFrame(out);
    }
    route::RecordingKeys sampleRecordingKeys() override { return {}; }

    class MockLocator final : public route::Locator {
      public:
        MockPatrolHost& host;
        double rot;
        MockLocator(MockPatrolHost& h, double r) : host(h), rot(r) {}
        map::XY position() const override { return host.pos; }
        double areaRotationDeg() const override { return rot; }
        std::optional<map::XY> locate(const route::FrameBuffer&, int) override { return host.pos; }
    };

    std::unique_ptr<route::Locator> createLocator(const map::Area& area, map::XY origin) override {
        pos = origin;
        return std::make_unique<MockLocator>(*this, area.rotation);
    }
    std::optional<double> minimapHeading(const route::FrameBuffer&, bool) override { return 0.0; }
    bool isMapHud(const route::FrameBuffer&) override { return true; }
    std::optional<bool> ocrRiding(const route::FrameBuffer&) override { return mounted; }
    bool hasSkipDialog(const route::FrameBuffer&) override { return false; }
    bool hasMarkerDistance(const route::FrameBuffer&, Rect) override { return false; }
    std::array<double, 3> teamContrasts(const route::FrameBuffer&) override { return {40.0, 60.0, 60.0}; }
    bool battleVisible(const route::FrameBuffer&) override { return false; }
    bool onFootAttackVisible(const route::FrameBuffer&) override { return !mounted; }
    std::optional<int> bossHealthWidth(const route::FrameBuffer&) override { return std::nullopt; }
    bool hasKiboTargetLock(const route::FrameBuffer&) override { return false; }
    std::vector<route::MarkerPoint> detectShinyMarkers(const route::FrameBuffer&) override {
        if (emitMarkerOnce) {
            emitMarkerOnce = false;
            return {{75, 60}}; // inside minimap circle
        }
        return {};
    }
    bool extractSceneJpeg(const route::FrameBuffer&, std::vector<unsigned char>&) override { return false; }
    std::shared_ptr<void> captureScenery(const route::FrameBuffer&) override { return {}; }
    std::shared_ptr<void> decodeScenery(const std::vector<unsigned char>&) override { return {}; }
    std::optional<route::SceneMatchInfo> matchScenery(const std::shared_ptr<void>&,
                                                      const std::shared_ptr<void>&) override {
        return std::nullopt;
    }
    std::optional<double> verticalSteps(const route::SceneMatchInfo&, const route::SceneMatchInfo&) override {
        return std::nullopt;
    }
    void setHeldKeys(std::uint32_t mask) override {
        // Move smoothly toward target when directional keys are held.
        if (mask & route::kKeyW) pos.y += 1.5;
        if (mask & route::kKeyS) pos.y -= 1.5;
        if (mask & route::kKeyD) pos.x += 1.5;
        if (mask & route::kKeyA) pos.x -= 1.5;
    }
    bool pulseKeys(std::uint32_t mask, double seconds, const std::function<void()>& waitSlice) override {
        setHeldKeys(mask);
        clockSec += seconds;
        if (waitSlice) waitSlice();
        return true;
    }
    bool sendKey(int vk, unsigned, unsigned) override {
        sentKeys.push_back(vk);
        if (vk == 'T') mounted = !mounted;
        return true;
    }
    bool middleClick(unsigned, unsigned) override { return true; }
    bool routeTurn(int, int) override { return true; }
    bool teleportTo(int areaId, int waypointId, route::RouteOutcome&, std::wstring&) override {
        ++teleports;
        const auto* area = catalog.area(areaId);
        const auto* wp = area ? area->waypoint(waypointId) : nullptr;
        if (wp && wp->spawn)
            pos = *wp->spawn;
        return true;
    }
    bool returnMapHud(std::wstring&) override { return true; }
    bool getPlayerPosition(map::Position& out, std::wstring&) override {
        const auto& a = catalog.areas()[0];
        out.area = a.id;
        out.world = pos;
        return true;
    }
    route::CombatOnceResult runCombatOnce(route::ShinyBossProgress&,
                                          const std::function<void(const route::FrameBuffer&)>&) override {
        return {};
    }
};

} // namespace

int main(int argc, char** argv) {
    try {
        const fs::path mapAssets = argc > 1 ? fs::path(argv[1]) : fs::path("assets/map");
        map::Catalog catalog;
        check(catalog.load(mapAssets), "load map catalog");
        check(!catalog.areas().empty(), "has map areas");

        const map::Area* area = nullptr;
        const map::Waypoint* wp = nullptr;
        for (const auto& a : catalog.areas()) {
            const auto deps = departures(a);
            if (!deps.empty()) {
                area = &a;
                wp = deps[0];
                break;
            }
        }
        check(area && wp && wp->spawn, "found departure waypoint");

        TempDir tmp;
        PatrolStore store(tmp.dir / L"patrols");

        // 1. Create, edit, save, reload single patrol
        Patrol p1, p2;
        std::wstring err;
        check(store.create(L"北境巡游", area->id, wp->id, catalog, p1, err), "create patrol 1");
        check(!p1.runnable(), "empty patrol not runnable");
        p1.subroutes[0].points.push_back({wp->spawn->x, wp->spawn->y + 1.2, -4.0, daily::json::Value::object()});
        p1.subroutes[0].startHeight = 4.0;
        check(store.save(p1, catalog, p1, err), "save patrol 1");
        check(p1.runnable() && p1.points.size() == 1, "patrol 1 runnable");

        check(store.create(L"南境巡游", area->id, wp->id, catalog, p2, err), "create patrol 2");
        p2.subroutes[0].points.push_back({wp->spawn->x + 1.0, wp->spawn->y, 0.0, daily::json::Value::object()});
        check(store.save(p2, catalog, p2, err), "save patrol 2");

        // 2. Merge two patrols into a multi-subroute patrol
        Patrol merged;
        check(store.merge(L"全图巡游", {p1.key, p2.key}, catalog, merged, err), "merge patrols");
        check(merged.isMulti() && merged.subroutes.size() == 2 && merged.points.size() == 2, "merged has 2 subroutes");
        check(merged.subrouteOf(0) == std::pair<std::size_t, std::size_t>(0, 0) &&
                  merged.subrouteOf(1) == std::pair<std::size_t, std::size_t>(1, 0),
              "subrouteOf mapping");

        Patrol reloaded;
        check(store.load(merged.key, catalog, reloaded, err) && reloaded == merged, "reload merged patrol");

        // 3. Discoveries deduplication & sighting -> minimap refinement
        Discoveries disc;
        auto d1 = disc.add({10.0, 10.0}, L"sighting", 1, 5.0, area->id, 1);
        check(d1.has_value() && disc.items().size() == 1, "add field sighting");
        auto d2 = disc.add({12.0, 11.0}, L"sighting", 1, 6.0, area->id, 1);
        check(!d2.has_value() && disc.items().size() == 1, "dedupe repeated sighting");
        auto d3 = disc.add({20.0, 20.0}, L"minimap", 1, 7.0, area->id, 1);
        check(d3.has_value() && disc.items().size() == 1 && disc.items()[0].source == L"minimap",
              "refine recent sighting into minimap marker");
        auto d4 = disc.add({22.0, 21.0}, L"minimap", 1, 8.0, area->id, 1);
        check(!d4.has_value() && disc.items().size() == 1, "dedupe nearby minimap marker");

        // 4. Execute PatrolScheduler on deterministic mock host & verify report output
        MockPatrolHost host;
        check(host.catalog.load(mapAssets), "load host catalog");
        int progressUpdates = 0;
        PatrolProgress lastProgress{};
        const auto res = PatrolScheduler::runQueue(
            host, store, {p1.key}, L"",
            [&](const PatrolProgress& pr) {
                ++progressUpdates;
                lastProgress = pr;
            },
            tmp.dir / L"reports");
        check(res.ok(), "patrol queue executed cleanly");
        check(host.teleports == 1, "teleported once");
        check(progressUpdates >= 3 && lastProgress.state == L"completed", "published completed progress");
        check(!lastProgress.discoveries.empty(), "recorded shiny discovery");
        check(!lastProgress.reportDir.empty() && fs::exists(lastProgress.reportDir / L"report.json") &&
                  fs::exists(lastProgress.reportDir / L"map.png"),
              "saved patrol report.json and map.png");

        // 5. Capture current point helper
        PatrolPoint capPt{};
        host.pos = *wp->spawn;
        check(PatrolScheduler::capturePoint(host, area->id, capPt).ok() &&
                  std::abs(capPt.x - wp->spawn->x) < 1e-6,
              "capturePoint matches player position");

        std::puts("patrol_test passed.");
        return 0;
    } catch (...) {
        return 1;
    }
}
