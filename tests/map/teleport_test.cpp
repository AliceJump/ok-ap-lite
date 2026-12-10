#include "map/teleport.h"
#include "../fixture_image.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace lite;
using namespace lite::daily;
using namespace lite::map;
namespace fs = std::filesystem;
void check(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}
bool closeTo(Point a, Point b, int epsilon = 3) {
    return std::abs(a.x - b.x) <= epsilon && std::abs(a.y - b.y) <= epsilon;
}
enum class Screen { hud, region, world, detail, overlap, homePrompt };

struct Game final : Frame, Reader {
    explicit Game(std::wstring key, const Catalog& data, int start) : catalog(data), area(start), actual(start) {
        target = catalog.destination(key, owner);
        check(target && target->spawn && owner, "registry destination");
        key_ = std::move(key);
        pixels_.resize(1920 * 1080);
        paintButton();
    }
    const Catalog& catalog;
    const Area* owner{};
    const Waypoint* target{};
    std::wstring key_;
    Screen screen = Screen::hud;
    int area{}, actual{}, travelClicks{}, listClicks{}, iconClicks{}, drags{}, zoomOut{}, zoomIn{}, poses{}, alt{},
        walks{}, escapes{};
    bool disabled{}, track{}, showOverlap{}, wrongTitle{}, differentScene{}, farSpawn{}, needPan{}, wrongView{},
        newLock{}, previousLock{}, nearLock{}, focusFailed{}, occluded{}, homeWalk{}, showSign{}, stalled{},
        sentBadClick{}, shiftOnDrag{}, zoomOutNoop{}, zoomOutWorks{}, clickRecenter{}, staleDetail{};
    bool travelled{}, pauseAfterClick{}, pauseBeforeClick{}, moveAfterMeasurement{}, interrupted{};
    int recenterClicks{}, staleDetailEscapes{};
    std::vector<Point> dragOrigins;
    std::vector<std::uint32_t> pixels_;
    lite::test::Pixels physical_;
    int physicalReads{};
    XY world{-1234, -1234};
    void paintButton() {
        std::fill(pixels_.begin(), pixels_.end(), 0);
        for (int y = 954; y < 1000; ++y)
            for (int x = 1564; x < 1737; ++x) {
                const int xx = x - 1619, yy = y - 954;
                bool ink =
                    xx >= 0 && xx < 62 && yy >= 15 && yy < 31 && (xx % 14 < 3 || (xx % 14 < 10 && yy % 8 < 2));
                pixels_[std::size_t(y) * 1920 + x] = disabled ? 0 : (ink ? 0xf5f5f5 : 0x363639);
            }
    }
    std::vector<TextHit> ocr(Rect roi) override {
        std::vector<TextHit> out;
        auto push = [&](std::wstring text, Point c) {
            if (c.x >= roi.x && c.y >= roi.y && c.x < roi.x + roi.w && c.y < roi.y + roi.h)
                out.push_back({std::move(text), .99, {c.x - 27, c.y - 11, 54, 22}});
        };
        if (screen == Screen::region || screen == Screen::detail || screen == Screen::overlap) {
            push(L"冒险地图", {126, 50});
            push(L"世界地图", {1784, 1021});
            if (wrongView && (newLock || previousLock))
                push(L"Map locked", {650, 310});
        }
        if (screen == Screen::world) {
            push(L"世界地图", {126, 50});
            push(owner->name, {900, 500});
            if (nearLock)
                push(L"Mapa bloqueado", {905, 475});
            if (previousLock)
                push(L"Map locked", {650, 310});
        }
        if (screen == Screen::detail) {
            push(wrongTitle ? L"无关标记" : target->name, {1720, 66});
            push(track ? L"Track" : L"Teleport", {1650, 977});
        }
        if (screen == Screen::overlap) {
            push(target->name, {1355, 697});
            push(L"追踪目标", {1355, 755});
        }
        if (screen == Screen::homePrompt) {
            push(L"进入家园", {940, 532});
            push(L"确认", {1205, 656});
        }
        if (screen == Screen::hud && showSign)
            push(L"前往牧场", {1370, 690});
        return out;
    }
    std::optional<Rect> find(const char* name, Rect, Filter, double) override {
        if (screen == Screen::hud && std::string_view(name) == "char_button")
            return Rect{10, 10, 30, 30};
        return {};
    }
    Reader& pixels() override {
        return *this;
    }
    bool loading() override {
        return false;
    }
    Image read(Rect r) override {
        if (r.w <= 0 || r.h <= 0 || r.x < 0 || r.y < 0 || r.x + r.w > 1920 || r.y + r.h > 1080)
            return {};
        return {pixels_.data() + std::size_t(r.y) * 1920 + r.x, 1920, r};
    }
    bool snapshotPhysical(const Snapshot& save) override {
        ++physicalReads;
        if (physical_.bgra.empty())
            return Reader::snapshotPhysical(save);
        return save({physical_.bgra.data(), physical_.width, {0, 0, physical_.width, physical_.height}});
    }
    bool input(Action a) {
        if (focusFailed)
            return false;
        if (a.kind == Action::Kind::key) {
            if (a.value == 'M' && screen == Screen::hud) {
                area = actual;
                if (staleDetail) {
                    staleDetail = false;
                    screen = Screen::detail;
                } else
                    screen = Screen::region;
            } else if (a.value == 'H' && screen == Screen::hud)
                screen = Screen::homePrompt;
            else if (a.value == VK_ESCAPE) {
                ++escapes;
                if (screen == Screen::detail && travelClicks == 0 && escapes == 1)
                    ++staleDetailEscapes;
                if (screen == Screen::overlap || screen == Screen::detail || screen == Screen::world)
                    screen = Screen::region;
                else
                    screen = Screen::hud;
            } else if (screen == Screen::hud &&
                       (a.value == 'W' || a.value == 'A' || a.value == 'S' || a.value == 'D')) {
                ++walks;
                check(a.holdMs >= 120 && a.holdMs <= 2800, "controlled roadsign key duration");
                if (!stalled) {
                    world.x += 1.1;
                    world.y += 1.2;
                    showSign = walks >= 2;
                }
            } else
                check(false, "unrecognized key");
        } else if (a.kind == Action::Kind::drag) {
            const bool validOrigin = closeTo(a.position, {778, 454}) || closeTo(a.position, {1066, 605}) ||
                                     closeTo(a.position, {1085, 443});
            check(validOrigin && a.holdMs == 450, "pan starts in map interior with smooth duration");
            dragOrigins.push_back(a.position);
            ++drags;
            if (shiftOnDrag) {
                for (int y = 200; y < 500; ++y)
                    for (int x = 300; x < 700; ++x)
                        pixels_[std::size_t(y) * 1920 + x] ^= 0xffffff;
            }
        } else if (a.kind == Action::Kind::altClick) {
            check(screen == Screen::hud && showSign, "Alt click only on confirmed home interaction");
            ++alt;
            world = *target->spawn;
            actual = owner->id;
            travelled = true;
        } else if (a.kind == Action::Kind::click) {
            if (screen == Screen::homePrompt) {
                screen = Screen::hud;
                actual = 701001;
                world = {-160, -180};
            } else if (screen == Screen::world) {
                area = owner->id;
                screen = Screen::region;
            } else if (screen == Screen::region && a.position.x > 1720 && a.position.y > 960)
                screen = Screen::world;
            else if (screen == Screen::region && closeTo(a.position, {755, 1008})) {
                ++zoomOut;
                if (!zoomOutNoop)
                    needPan = false;
            } else if (screen == Screen::region && closeTo(a.position, {1165, 1008})) {
                ++zoomIn;
                occluded = false;
            } else if (screen == Screen::region && clickRecenter && closeTo(a.position, {120, 540})) {
                ++recenterClicks;
                clickRecenter = false;
                occluded = false;
            } else if (screen == Screen::region) {
                ++iconClicks;
                screen = showOverlap ? Screen::overlap : Screen::detail;
            } else if (screen == Screen::overlap && closeTo(a.position, {1355, 697})) {
                ++listClicks;
                screen = Screen::detail;
            } else if (screen == Screen::detail && closeTo(a.position, {1650, 977})) {
                if (disabled || track || wrongTitle)
                    sentBadClick = true;
                ++travelClicks;
                travelled = true;
                screen = Screen::hud;
                if (!differentScene)
                    for (const auto& item : catalog.areas())
                        if (item.scene == target->targetScene)
                            actual = item.id;
                world = *target->spawn;
                if (farSpawn)
                    world.x += 4;
            } else
                check(false, "unrecognized click");
        } else
            check(false, "unexpected navigation input");
        return true;
    }
};

struct MockObservation final : Observation {
    const Catalog& data;
    Game& game;
    MockObservation(const Catalog& data, Game& game) : data(data), game(game) {}
    bool open() override {
        return true;
    }
    const Catalog& catalog() const override {
        return data;
    }
    Scan read(Frame&, int desired, bool wantPose, bool) override {
        Scan result;
        if (game.screen != Screen::region && game.screen != Screen::detail && game.screen != Screen::overlap)
            return result;
        if ((desired && desired != game.area) ||
            (game.wrongView && game.area == game.owner->id && !game.travelled))
            return result;
        auto px = game.target->pixel;
        result.view = View{game.area, 60, 1, px.x - (game.needPan ? -100. : 960.), px.y - 540., .3};
        if (wantPose && !game.occluded) {
            ++game.poses;
            Position p;
            p.area = game.actual;
            p.world = game.world;
            p.pixel = px;
            p.heading = game.poses % 2 ? 359. : 1.;
            if ((game.travelled || game.zoomIn > 0) && game.poses == 2)
                p.world.x += 1.5;
            if (game.homeWalk && !game.travelled)
                p.pixel = game.owner->points[1].pixel;
            result.player = p;
        } else if (wantPose && game.clickRecenter) {
            result.recenterButton = Point{120, 540};
        }
        return result;
    }
};
Tick drive(Game& game, Teleport& job, int op = 0) {
    Tick t;
    std::uint64_t now = 0;
    for (int i = 0; i < 1800; ++i) {
        t = op == 1   ? job.measurePosition(game, now)
            : op == 2 ? job.openRegion(game, game.owner->id, now)
                      : job.step(game, game.key_, now);
        if (t.status != Status::running)
            return t;
        if (!game.interrupted && game.moveAfterMeasurement && game.travelled && job.playerPosition()) {
            game.interrupted = true;
            game.world.x += 40.;
            job.suspend();
        } else if (!game.interrupted && (game.pauseAfterClick || game.pauseBeforeClick) &&
                   game.screen == Screen::detail && t.action.kind == Action::Kind::click &&
                   closeTo(t.action.position, {1650, 977})) {
            game.interrupted = true;
            if (game.pauseAfterClick)
                game.input(t.action);
            job.suspend();
        } else if (t.action.kind != Action::Kind::none)
            job.acknowledge(game.input(t.action));
        now += std::max(100u, t.nextMs);
    }
    throw std::runtime_error("unbounded map task");
}
Status simulate(Game& game, int op = 0) {
    Teleport job(std::make_unique<MockObservation>(game.catalog, game));
    return drive(game, job, op).status;
}
bool contains(const std::wstring& msg, std::wstring_view token) {
    return msg.find(token) != msg.npos;
}
void cases(const Catalog& data) {
    const std::wstring valley = L"100000/1000001", portal = L"100000/1000100", home = L"701001/70103";
    {
        Game g(valley, data, 100000);
        g.showOverlap = true;
        g.needPan = true;
        Teleport job(std::make_unique<MockObservation>(data, g));
        auto r = drive(g, job);
        check(r.status == Status::done && job.playerPosition() && g.travelClicks == 1 && g.listClicks == 1 &&
                  g.drags == 3 && g.zoomOut == 1 && g.screen == Screen::hud && contains(r.detail, L"朝向"),
              "overlap, three-origin pan, clamped zoom and measured arrival");
    }
    for (int scenario = 0; scenario < 5; ++scenario) {
        Game g(portal, data, 200000);
        g.disabled = scenario == 0;
        g.track = scenario == 1;
        g.wrongTitle = scenario == 2;
        g.farSpawn = scenario == 3;
        g.differentScene = scenario == 4;
        if (g.differentScene)
            g.actual = g.area = 100000;
        g.paintButton();
        Teleport job(std::make_unique<MockObservation>(data, g));
        auto result = drive(g, job);
        check(result.status == Status::failed && !g.sentBadClick && g.screen == Screen::hud,
              "reject false success and return HUD");
        if (scenario < 3)
            check(!g.travelClicks, "do not click a disabled, track-only or unrelated card");
        if (g.track)
            check(contains(result.detail, L"仅支持追踪") && g.iconClicks == 1, "two track-only observations");
        if (g.wrongTitle || g.disabled)
            check(g.iconClicks == 2 && g.zoomIn == 1, "one retry after wrong or disabled detail");
    }
    for (bool applied : {false, true}) {
        Game g(valley, data, 100000);
        g.pauseAfterClick = applied;
        g.pauseBeforeClick = !applied;
        check(simulate(g) == Status::done && g.interrupted && g.travelClicks == 1 && g.screen == Screen::hud,
              "interrupted travel observes actual arrival or revalidates its visible card before a retry");
    }
    {
        Game g(valley, data, 100000);
        g.moveAfterMeasurement = true;
        check(simulate(g) == Status::failed && g.interrupted && g.travelClicks == 1,
              "a pose measured before losing focus cannot confirm a different resumed position");
    }
    {
        Game g(portal, data, 101000);
        Teleport job(std::make_unique<MockObservation>(data, g));
        auto r = drive(g, job);
        check(r.status == Status::done && job.playerPosition()->area == 200000,
              "cross-region arrival scene comes from waypoint");
    }
    for (int scenario = 0; scenario < 3; ++scenario) {
        Game g(valley, data, 200000);
        g.nearLock = scenario == 0;
        g.newLock = scenario == 1;
        g.previousLock = scenario == 2;
        g.wrongView = !g.nearLock;
        Teleport job(std::make_unique<MockObservation>(data, g));
        auto r = drive(g, job);
        check(r.status == Status::failed && !g.travelClicks, "region lock rejection");
        check(job.lastFailure() == (scenario == 2 ? Teleport::Failure::localization : Teleport::Failure::lockedMap),
              "structured teleport failure reason should classify locked area without string matching");
        check(contains(r.detail, scenario == 2 ? L"地图或玩家位置" : L"尚未解锁"),
              "only a new explicit notice classifies an area as locked");
    }
    {
        Game g(home, data, 100000);
        g.homeWalk = true;
        Teleport job(std::make_unique<MockObservation>(data, g));
        auto r = drive(g, job);
        check(r.status == Status::done && g.walks == 2 && g.alt == 1 && !g.travelClicks &&
                  job.playerPosition()->area == 701001,
              "enter-home confirmation, measured cardinal movement, Alt-click and verified roadsign");
    }
    {
        Game g(home, data, 701001);
        g.world = *g.target->spawn;
        check(simulate(g) == Status::done && !g.alt && !g.walks, "already at home destination");
    }
    {
        Game g(home, data, 701001);
        g.stalled = true;
        check(simulate(g) == Status::failed && g.walks == 3 && g.screen == Screen::hud,
              "three measured movement stalls");
    }
    {
        Game g(valley, data, 100000);
        g.occluded = true;
        g.shiftOnDrag = true;
        g.world = {2, 3};
        Teleport job(std::make_unique<MockObservation>(data, g));
        auto r = drive(g, job, 1);
        check(r.status == Status::done && g.drags == 1 && g.zoomIn == 1 && g.poses >= 4 && g.screen == Screen::hud,
              "independent measurement requires two agreeing samples after occlusion");
    }
    {
        Game g(valley, data, 100000);
        g.clickRecenter = true;
        g.occluded = true;
        g.world = {2, 3};
        Teleport job(std::make_unique<MockObservation>(data, g));
        auto r = drive(g, job, 1);
        check(r.status == Status::done && g.recenterClicks == 1 && !g.drags && !g.zoomIn,
              "offscreen recenter button clicked before panning");
    }
    {
        Game g(valley, data, 100000);
        g.wrongView = true;
        g.occluded = true;
        g.world = {2, 3};
        // No terrain view on first ticks, pixel hash unchanged -> tries multiple pan origins without zoom.
        struct ScriptedObs final : Observation {
            const Catalog& data;
            Game& game;
            int stepCount{};
            ScriptedObs(const Catalog& d, Game& g) : data(d), game(g) {}
            bool open() override { return true; }
            const Catalog& catalog() const override { return data; }
            Scan read(Frame&, int, bool wantPose, bool) override {
                Scan s;
                if (game.screen != Screen::region)
                    return s;
                if (game.drags < 2)
                    return s; // unregistered terrain until second drag
                s.view = View{100000, 60, 1, 0, 0, .3};
                if (wantPose)
                    s.player = Position{100000, game.world, {0, 0}, 359., 359., .3, 60, game.owner->name};
                return s;
            }
        };
        Teleport job(std::make_unique<ScriptedObs>(data, g));
        auto r = drive(g, job, 1);
        check(r.status == Status::done && g.drags == 2 && !g.zoomIn && g.dragOrigins.size() == 2 &&
                  !closeTo(g.dragOrigins[0], g.dragOrigins[1]),
              "blocked pan retries distinct origin even without terrain registration");
    }
    {
        Game g(valley, data, 100000);
        struct PanResetObs final : Observation {
            const Catalog& data;
            Game& game;
            PanResetObs(const Catalog& d, Game& g) : data(d), game(g) {}
            bool open() override { return true; }
            const Catalog& catalog() const override { return data; }
            Scan read(Frame&, int, bool wantPose, bool) override {
                Scan s;
                if (game.screen != Screen::region)
                    return s;
                const auto px = game.target->pixel;
                // drag 0 blocked (subpixel jitter), drag 1 succeeds and shifts halfway, drag 2 reveals point.
                double ox = 3286;
                if (game.drags == 1)
                    ox = 3285.8;
                else if (game.drags == 2)
                    ox = 2300;
                else if (game.drags >= 3)
                    ox = 960;
                s.view = View{100000, 60, 1, px.x - ox, px.y - 540., .3};
                if (wantPose)
                    s.player = Position{100000, *game.target->spawn, px, 1., 1., .3, 60, game.owner->name};
                return s;
            }
        };
        Teleport job(std::make_unique<PanResetObs>(data, g));
        auto r = drive(g, job);
        check(r.status == Status::done && g.drags == 3 && !g.zoomOut && !closeTo(g.dragOrigins[0], g.dragOrigins[1]) &&
                  closeTo(g.dragOrigins[0], g.dragOrigins[2]),
              "blocked pan changes origin then resets after motion");
    }
    {
        Game g(valley, data, 100000);
        g.needPan = true;
        g.zoomOutNoop = true;
        check(simulate(g) == Status::failed && g.drags == 3 && g.zoomOut == 1,
              "clamped reveal fails cleanly when zoom out does not change view");
    }
    {
        Game g(valley, data, 100000);
        g.staleDetail = true;
        g.wrongTitle = true;
        Teleport job(std::make_unique<MockObservation>(data, g));
        auto r = drive(g, job, 2);
        check(r.status == Status::done && g.staleDetailEscapes == 1 && g.screen == Screen::region,
              "opening map onto stale waypoint detail dismisses it with Esc");
    }
    {
        Game g(valley, data, 200000);
        Teleport job(std::make_unique<MockObservation>(data, g));
        check(drive(g, job, 2).status == Status::done && g.screen == Screen::region &&
                  job.regionView()->area == 100000 && !g.travelClicks,
              "open region leaves the selected map visible");
    }
    {
        Game g(valley, data, 100000);
        g.focusFailed = true;
        Teleport job(std::make_unique<MockObservation>(data, g));
        check(drive(g, job).status == Status::failed && !g.travelClicks,
              "unacknowledged input cannot lead to travel");
        job.cancel();
        check(job.step(g, g.key_, 20000).status == Status::failed, "cancel does not resume pending input");
    }
    auto hit = [](const wchar_t* s) { return TextHit{s, .95, {20, 30, 60, 25}}; };
    check(named({hit(L"夏露露村"), hit(L"委托·夏露露村")}, {L"夏露露村"}, {L"委托·夏露露村"}).has_value() &&
              !named({hit(L"夏露露村"), hit(L"夏露露村")}, {L"夏露露村"}) &&
              !named({hit(L"委托·夏露露村")}, {L"夏露露村"}, {L"委托·夏露露村"}),
          "keep unique named identities and refuse ties");
    {
        const auto* valleyArea = data.area(100000);
        check(valleyArea != nullptr, "valley area");
        for (const auto& [id, text] :
             std::vector<std::pair<int, const wchar_t*>>{{1000004, L"緣岩山地·星脈節點"},
                                                       {1000013, L"沐風小徑·簡易節點"},
                                                       {1000013, L"沐风小徑・简易節點"}}) {
            const auto* pt = valleyArea->waypoint(std::to_wstring(id));
            check(pt != nullptr, "valley waypoint");
            std::vector<std::wstring> others;
            for (const auto& other : valleyArea->points)
                if (other.id != id)
                    others.push_back(other.name);
            check(named({hit(text)}, {pt->name}, others).has_value(),
                  "traditional and mixed map labels resolve to simplified target");
        }
        check(!named({hit(L"繽紛巡遊團·簡易節點"), hit(L"缤纷巡游团·简易节点")}, {L"缤纷巡游团·简易节点"}),
              "duplicate traditional/simplified overlap rows refuse tie");
    }
    for (auto s :
         {L"地图未解锁", L"Map locked", L"Not yet unlocked", L"未解放", L"解放されていません", L"Zona bloqueada"})
        check(data.matches(Label::locked, s), "recognized positive lock notice");
    for (auto s : {L"地图已解锁", L"Map unlocked", L"解放されています", L"Desbloqueado"})
        check(!data.matches(Label::locked, s), "positive unlock is not a locked notice");
}
void installedMeasurement(const fs::path& fixtures, const Catalog& data) {
    Game game(L"200000/2000001", data, 200000);
    lite::test::Pixels crop;
    check(lite::test::readImage(fixtures / "village.png", crop), "real positional fixture");
    for (int y = 0; y < crop.height; ++y)
        std::copy_n(crop.bgra.data() + y * crop.width, crop.width,
                    game.pixels_.data() + std::size_t(y + 395) * 1920 + 304);
    auto& physical = game.physical_;
    physical.width = 2560;
    physical.height = 1440;
    physical.bgra.resize(std::size_t(physical.width) * physical.height);
    for (int y = 0; y < physical.height; ++y)
        for (int x = 0; x < physical.width; ++x)
            physical.bgra[std::size_t(y) * physical.width + x] =
                game.pixels_[std::size_t(y * 1080 / physical.height) * 1920 + x * 1920 / physical.width];
    Teleport job;
    const auto start = GetTickCount64();
    bool suspended = false;
    while (GetTickCount64() - start < 35000) {
        const auto t = job.measurePosition(game, GetTickCount64() - start);
        if (t.status != Status::running) {
            check(t.status == Status::done && job.playerPosition() && job.playerPosition()->area == 200000 &&
                      distance(job.playerPosition()->world, *game.target->spawn) < .30 &&
                      game.screen == Screen::hud && job.regionView() && job.regionView()->screenWidth == 2560 &&
                      suspended && game.physicalReads >= 3,
                  "actual installed DLL+atlas, background matching and two-frame measurement on owned pixels");
            return;
        }
        if (!suspended && std::wstring_view(t.detail) == L"正在比对地图地形") {
            suspended = true;
            job.suspend();
        } else if (t.action.kind != Action::Kind::none)
            job.acknowledge(game.input(t.action));
        Sleep(std::clamp(t.nextMs, 1u, 150u));
    }
    check(false, "installed map worker timed out");
}
} // namespace
int main(int argc, char** argv) {
    try {
        check(argc == 2 || argc == 3, "map_teleport_test <assets/map> [map-fixtures for installed component]");
        Catalog data;
        check(data.load(fs::path(argv[1])), "load upstream map registry and OCR labels");
        cases(data);
        if (argc == 3)
            installedMeasurement(fs::path(argv[2]), data);
        std::puts("Map decisions, drag/zoom, overlap/lock/ambiguity gates, roadsigns, position and scene/arrival "
                  "ownership passed.");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Map navigation: %s\n", e.what());
        return 1;
    }
    return 0;
}
