#include "scheduler.h"
#include "../route/kibo_hunt.h"
#include "../route/navigation.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace lite::patrol {
namespace {

struct PatrolError {
    route::RouteOutcome outcome;
    std::wstring message;
};

constexpr double kPi = 3.14159265358979323846;

double bearingDeg(double dx, double dz) { return std::atan2(dx, dz) * 180.0 / kPi; }

} // namespace

class PatrolScheduler::TrackingLocator final : public route::Locator {
  public:
    TrackingLocator(std::unique_ptr<route::Locator> inner, PatrolScheduler& owner)
        : inner_(std::move(inner)), owner_(owner) {}

    map::XY position() const override { return inner_->position(); }
    double areaRotationDeg() const override { return inner_->areaRotationDeg(); }
    std::optional<map::XY> locate(const route::FrameBuffer& frame, int radius = 24) override {
        const auto pos = inner_->locate(frame, radius);
        if (pos)
            owner_.observe(frame, *pos);
        return pos;
    }

  private:
    std::unique_ptr<route::Locator> inner_;
    PatrolScheduler& owner_;
};

PatrolScheduler::PatrolScheduler(route::RouteHost& host, const Patrol& plan, ProgressCallback onProgress,
                                 std::filesystem::path reportsRoot)
    : host_(host), engine_(host), plan_(plan), onProgress_(std::move(onProgress)),
      reportsRoot_(std::move(reportsRoot)) {
    progress_.patrolKey = plan_.key;
    progress_.patrolName = plan_.name;
}

void PatrolScheduler::checkCancel() const {
    if (host_.isCancelled())
        throw PatrolError{route::RouteOutcome::cancelled, L"巡游已停止。"};
}

double PatrolScheduler::liftSeconds(double height) const {
    const double spd = height > 0.0 ? kAscentSpeed : kDescentSpeed;
    return std::abs(height) / spd;
}

double PatrolScheduler::elapsedSeconds() const { return std::max(0.0, host_.activeTimeSec() - startedAt_); }

const PatrolSubroute& PatrolScheduler::currentSubroute() const {
    return plan_.subroutes[subroute_.value_or(0)];
}

double PatrolScheduler::remainingSeconds() const {
    double seconds = 0.0;
    if (liftingUntil_)
        seconds = std::max(0.0, *liftingUntil_ - host_.activeTimeSec());
    const auto& catalog = host_.mapCatalog();
    std::size_t offset = 0;
    for (std::size_t si = 0; si < plan_.subroutes.size(); ++si) {
        const auto& sub = plan_.subroutes[si];
        std::vector<const PatrolPoint*> pending;
        for (std::size_t li = 0; li < sub.points.size(); ++li) {
            const int gi = static_cast<int>(offset + li);
            const bool done = std::find(completed_.begin(), completed_.end(), gi) != completed_.end();
            const bool arrivedCurrent = segment_ && static_cast<int>(*segment_) == gi && arrived_;
            if (!done && !arrivedCurrent)
                pending.push_back(&sub.points[li]);
        }
        offset += sub.points.size();
        if (pending.empty())
            continue;
        map::XY here{};
        if (subroute_ && *subroute_ == si && position_) {
            here = *position_;
        } else {
            const auto* area = catalog.area(sub.areaId);
            const auto* wp = area ? area->waypoint(sub.waypointId) : nullptr;
            if (wp && wp->spawn)
                here = *wp->spawn;
            if (!subroute_ || si > *subroute_) {
                const double sh = sub.startHeight.value_or(kLaunchHeight);
                seconds += liftSeconds(sh);
            }
        }
        for (const auto* pt : pending) {
            seconds += map::distance(here, pt->xz()) / std::max(1.0, speed_);
            seconds += liftSeconds(pt->height);
            here = pt->xz();
        }
    }
    return seconds;
}

void PatrolScheduler::publish(std::wstring_view state, std::wstring_view error) {
    progress_.patrolKey = plan_.key;
    progress_.patrolName = plan_.name;
    progress_.state = std::wstring(state);
    progress_.error = std::wstring(error);
    progress_.segment = segment_ ? std::optional<int>{static_cast<int>(*segment_)} : std::nullopt;
    progress_.subroute = subroute_ ? std::optional<int>{static_cast<int>(*subroute_)} : std::nullopt;
    progress_.completed = completed_;
    progress_.position = position_;
    progress_.discoveries = discoveries_.items();
    progress_.remainingSec = (state == L"running") ? std::optional<double>{remainingSeconds()} : std::nullopt;
    lastPublish_ = host_.activeTimeSec();
    if (onProgress_)
        onProgress_(progress_);
}

route::RouteResult PatrolScheduler::execute() {
    if (!plan_.runnable())
        return {route::RouteOutcome::navigationError, L"巡游路线至少需要一个途径点。"};
    startedAt_ = host_.activeTimeSec();
    nextScan_ = startedAt_;
    nextSwitch_ = startedAt_;
    publish(L"starting");

    route::RouteResult res{route::RouteOutcome::completed, L""};
    try {
        run();
        segment_.reset();
        publish(L"completed");
    } catch (const PatrolError& err) {
        res = {err.outcome, err.message};
        publish(err.outcome == route::RouteOutcome::cancelled ? L"stopped" : L"failed", err.message);
    } catch (const std::exception& exc) {
        const std::wstring msg = L"巡游执行异常。";
        (void)exc;
        res = {route::RouteOutcome::navigationError, msg};
        publish(L"failed", msg);
    }

    host_.setHeldKeys(route::kKeyNone);
    std::filesystem::path reportDir;
    std::wstring reportErr;
    if (savePatrolReport(plan_, progress_, elapsedSeconds(), tracks_, host_.mapCatalog(), reportsRoot_, reportDir,
                         reportErr)) {
        progress_.reportDir = reportDir;
        if (onProgress_)
            onProgress_(progress_);
    }
    return res;
}

void PatrolScheduler::run() {
    std::size_t offset = 0;
    for (std::size_t si = 0; si < plan_.subroutes.size(); ++si) {
        checkCancel();
        goToStart(si);
        const auto& sub = plan_.subroutes[si];
        for (std::size_t li = 0; li < sub.points.size(); ++li) {
            checkCancel();
            goToPoint(offset + li);
        }
        offset += sub.points.size();
    }
}

void PatrolScheduler::ensureAirborne() {
    // Wait briefly after mounting and press Space to ensure mount is airborne before lifting.
    host_.pulseKeys(route::kKeySpace, 0.35, [&] { host_.sleepSec(0.04); });
}

void PatrolScheduler::goToStart(std::size_t subrouteIdx) {
    const auto& sub = plan_.subroutes[subrouteIdx];
    subroute_ = subrouteIdx;
    segment_.reset();
    const auto* area = host_.mapCatalog().area(sub.areaId);
    const auto* wp = area ? area->waypoint(sub.waypointId) : nullptr;
    if (!area || !wp || !wp->spawn)
        throw PatrolError{route::RouteOutcome::navigationError, L"找不到巡游起始传送点。"};
    const map::XY origin = *wp->spawn;

    if (plan_.subroutes.size() > 1) {
        const std::wstring label = sub.name.empty() ? wp->name : sub.name;
        host_.onProgressInfo(route::RouteHost::ProgressKind::route,
                             std::to_wstring(subrouteIdx + 1) + L"/" + std::to_wstring(plan_.subroutes.size()) +
                                 L" · " + label);
    }

    route::RouteOutcome tpErrKind = route::RouteOutcome::navigationError;
    std::wstring tpErr;
    if (!host_.teleportTo(sub.areaId, sub.waypointId, tpErrKind, tpErr)) {
        if (tpErrKind == route::RouteOutcome::navigationError) {
            std::wstring hudErr;
            if (!host_.returnMapHud(hudErr))
                throw PatrolError{tpErrKind, tpErr};
            auto probe = host_.createLocator(*area, origin);
            if (!probe)
                throw PatrolError{route::RouteOutcome::navigationError, L"未能加载地图小图定位器。"};
            const map::XY rest = engine_.restingPosition(*probe);
            if (map::distance(rest, origin) > 3.0)
                throw PatrolError{tpErrKind, tpErr};
            position_ = rest;
        } else {
            throw PatrolError{tpErrKind, tpErr};
        }
    } else {
        position_ = origin;
    }

    auto rawLoc = host_.createLocator(*area, *position_);
    if (!rawLoc)
        throw PatrolError{route::RouteOutcome::navigationError, L"未能加载地图小图定位器。"};
    locator_ = std::make_unique<TrackingLocator>(std::move(rawLoc), *this);
    tracks_.push_back({sub.areaId, {*position_}});
    publish();

    if (!engine_.setMounted(true))
        throw PatrolError{route::RouteOutcome::navigationError, L"未能确认骑乘状态。"};
    ensureAirborne();
    engine_.restingPosition(*locator_);
    changeHeight(sub.startHeight.value_or(kLaunchHeight));
}

void PatrolScheduler::goToPoint(std::size_t globalIndex) {
    if (!locator_ || globalIndex >= plan_.points.size())
        throw PatrolError{route::RouteOutcome::navigationError, L"巡游途径点索引无效。"};
    const auto [si, li] = plan_.subrouteOf(globalIndex);
    (void)li;
    subroute_ = si;
    const auto& point = plan_.points[globalIndex];
    segment_ = globalIndex;
    arrived_ = false;
    completed_.erase(std::remove(completed_.begin(), completed_.end(), static_cast<int>(globalIndex)), completed_.end());
    speedSample_ = {host_.activeTimeSec(), map::distance(locator_->position(), point.xz())};
    publish();
    host_.onProgressInfo(route::RouteHost::ProgressKind::waypoint,
                         std::to_wstring(globalIndex + 1) + L"/" + std::to_wstring(plan_.points.size()));

    approach(point);
    speedSample_.reset();
    arrived_ = true;
    changeHeight(point.height);
    route::FrameBuffer restFrame;
    if (host_.captureNextFrame(restFrame))
        locator_->locate(restFrame, 24);
    publish();
    completed_.push_back(static_cast<int>(globalIndex));
    segment_.reset();
    publish();
}

void PatrolScheduler::approach(const PatrolPoint& point) {
    const auto& sub = currentSubroute();
    const auto* area = host_.mapCatalog().area(sub.areaId);
    const double rotDeg = area ? area->rotation : 0.0;

    for (int attempt = 0; attempt < 6; ++attempt) {
        checkCancel();
        const map::XY cur = locator_->position();
        const double dist = map::distance(cur, point.xz());
        if (dist > 8.0) {
            std::vector<route::Pose> poses{
                route::Pose{cur, true, false, {}, 0, std::nullopt},
                route::Pose{point.xz(), true, false, {}, 0, std::nullopt},
            };
            route::FlightControl flight;
            engine_.followLine(*locator_, std::move(poses), &flight, false, true, true, std::nullopt, kCoastSeconds);
        } else if (dist > 2.0) {
            const double bear = bearingDeg(point.x - cur.x, point.z - cur.y);
            route::FrameBuffer frame;
            std::optional<double> camera;
            if (host_.captureNextFrame(frame))
                camera = host_.minimapHeading(frame, true);
            std::uint32_t dirMask = route::kKeyW;
            if (!camera) {
                engine_.faceDeparture(*locator_, nullptr, bear);
            } else {
                const double rel = bear - *camera + rotDeg;
                const int sector = (static_cast<int>(std::llround(rel / 45.0)) % 8 + 8) % 8;
                dirMask = route::kDirectionMasks[sector];
            }
            const double duration = std::min(0.6, dist / 10.0);
            host_.setHeldKeys(dirMask);
            waitHover(duration);
        }
        host_.setHeldKeys(route::kKeyNone);
        const map::XY here = engine_.restingPosition(*locator_);
        if (map::distance(here, point.xz()) <= 2.0)
            return;
    }
    throw PatrolError{route::RouteOutcome::navigationError, L"停稳后偏离巡游途径点。"};
}

void PatrolScheduler::changeHeight(double height) {
    if (std::abs(height) < 1e-6)
        return;
    if (!locator_)
        throw PatrolError{route::RouteOutcome::navigationError, L"尚未定位，无法调整高度。"};
    const double seconds = liftSeconds(height);
    const std::uint32_t keyMask = height > 0.0 ? route::kKeySpace : route::kKeyCtrl;
    const map::XY anchor = locator_->position();
    liftingUntil_ = host_.activeTimeSec() + seconds;
    try {
        host_.setHeldKeys(keyMask);
        while (host_.activeTimeSec() < *liftingUntil_) {
            checkCancel();
            if (!host_.canDrive()) {
                host_.setHeldKeys(route::kKeyNone);
                throw PatrolError{route::RouteOutcome::navigationError, L"游戏窗口已失去焦点。"};
            }
            route::FrameBuffer frame;
            if (!host_.captureNextFrame(frame))
                throw PatrolError{route::RouteOutcome::navigationError, L"升降时无法确认原地位置。"};
            const auto here = locator_->locate(frame, 24);
            if (!here || map::distance(anchor, *here) > 3.2) {
                host_.setHeldKeys(route::kKeyNone);
                throw PatrolError{route::RouteOutcome::navigationError, L"升降时无法确认原地位置。"};
            }
            host_.sleepSec(0.04);
        }
        host_.setHeldKeys(route::kKeyNone);
        liftingUntil_.reset();
    } catch (...) {
        host_.setHeldKeys(route::kKeyNone);
        liftingUntil_.reset();
        throw;
    }
}

void PatrolScheduler::waitHover(double seconds) {
    const double deadline = host_.activeTimeSec() + seconds;
    double lastFix = host_.activeTimeSec();
    while (host_.activeTimeSec() < deadline) {
        checkCancel();
        route::FrameBuffer frame;
        if (host_.captureNextFrame(frame) && locator_->locate(frame, 24).has_value())
            lastFix = host_.activeTimeSec();
        else if (host_.activeTimeSec() - lastFix > 3.0)
            throw PatrolError{route::RouteOutcome::navigationError, L"小地图定位中断超过 3 秒，已停止移动。"};
        host_.sleepSec(0.04);
    }
}

void PatrolScheduler::observe(const route::FrameBuffer& frame, map::XY position) {
    position_ = position;
    if (!tracks_.empty()) {
        auto& pts = tracks_.back().points;
        if (pts.empty() || map::distance(position, pts.back()) >= 0.8)
            pts.push_back(position);
    }
    const double now = host_.activeTimeSec();
    if (speedSample_ && segment_) {
        const double elapsed = now - speedSample_->first;
        if (elapsed >= 2.0) {
            const double rem = map::distance(position, plan_.points[*segment_].xz());
            const double measured = std::max(1.0, (speedSample_->second - rem) / elapsed);
            speed_ = 0.55 * speed_ + 0.45 * measured;
            speedSample_ = {now, rem};
        }
    }
    if (now >= nextScan_) {
        nextScan_ = now + kScanInterval;
        const auto markers = host_.detectShinyMarkers(frame);
        const auto* area = host_.mapCatalog().area(currentSubroute().areaId);
        for (const auto& m : markers) {
            if (area) {
                const double areaScale = area->sceneWidth > 0.0 ? area->width / area->sceneWidth : 1.0;
                const auto [worldPos, src] = markerPosition(position, *area, areaScale, 1.0, m.x, m.y);
                markDiscovery(worldPos, src);
            } else {
                markDiscovery(position, L"sighting");
            }
        }
    }
    if (now - lastPublish_ >= 0.15)
        publish();
    if (host_.canDrive() && !host_.isPaused())
        onFrame(frame);
}

void PatrolScheduler::markDiscovery(map::XY xz, std::wstring_view source) {
    const auto& sub = currentSubroute();
    const int seg = segment_ ? static_cast<int>(*segment_) + 1 : 0;
    const int subNum = subroute_ ? static_cast<int>(*subroute_) + 1 : 1;
    if (discoveries_.add(xz, source, seg, elapsedSeconds(), sub.areaId, subNum))
        publish();
}

void PatrolScheduler::onFrame(const route::FrameBuffer&) {
    if (liftingUntil_ || !segment_ || !position_)
        return;
    if (!arrived_ && map::distance(*position_, plan_.points[*segment_].xz()) < 12.0)
        return;
    const double interval = plan_.switchInterval(subroute_.value_or(0), kSwitchInterval);
    const double now = host_.activeTimeSec();
    if (interval > 0.0 && now >= nextSwitch_) {
        nextSwitch_ = now + interval;
        host_.sendKey('0' + slot_, 45, 0);
        slot_ = (slot_ % 3) + 1;
    }
}

route::RouteResult PatrolScheduler::runQueue(route::RouteHost& host, const PatrolStore& store,
                                             const std::vector<std::wstring>& queue, std::wstring_view singleKey,
                                             ProgressCallback onProgress, std::filesystem::path reportsRoot) {
    std::vector<std::wstring> items;
    if (!singleKey.empty())
        items.emplace_back(singleKey);
    else
        items = queue;
    if (items.empty())
        return {route::RouteOutcome::navigationError, L"请先选择巡游路线。"};

    for (std::size_t i = 0; i < items.size(); ++i) {
        if (host.isCancelled())
            return {route::RouteOutcome::cancelled, L"巡游已停止。"};
        Patrol plan;
        std::wstring err;
        if (!store.load(items[i], host.mapCatalog(), plan, err)) {
            return {route::RouteOutcome::navigationError,
                    L"无法加载队列第 " + std::to_wstring(i + 1) + L" 项巡游：" + err};
        }
        host.onProgressInfo(route::RouteHost::ProgressKind::route,
                            std::to_wstring(i + 1) + L"/" + std::to_wstring(items.size()) + L" · " + plan.name);
        PatrolScheduler scheduler(host, plan, onProgress, reportsRoot);
        const auto res = scheduler.execute();
        if (!res.ok())
            return res;
    }
    return {route::RouteOutcome::completed, L"巡游队列已完成"};
}

route::RouteResult PatrolScheduler::capturePoint(route::RouteHost& host, int areaId, PatrolPoint& outPoint) {
    map::Position pos;
    std::wstring err;
    if (!host.getPlayerPosition(pos, err))
        return {route::RouteOutcome::navigationError, err.empty() ? L"无法获取当前位置。" : err};
    if (pos.area != areaId)
        return {route::RouteOutcome::navigationError, L"地图与巡游路线不符。"};
    outPoint = {pos.world.x, pos.world.y, 0.0, daily::json::Value::object()};
    return {route::RouteOutcome::completed, L""};
}

} // namespace lite::patrol
