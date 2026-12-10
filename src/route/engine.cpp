#include "engine.h"
#include "kibo_hunt.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <utility>

namespace lite::route {
namespace {
constexpr double kInf = 1e12;
constexpr int kVkT = 'T';

struct KeysGuard {
    RouteHost& host;
    ~KeysGuard() { host.setHeldKeys(kKeyNone); }
};

std::wstring formatCoord2(double x, double z) {
    wchar_t buf[64]{};
    std::swprintf(buf, std::size(buf), L"%.1f, %.1f", x, z);
    return buf;
}

bool partyAndMinimapVisible(RouteHost& host, const FrameBuffer& frame) {
    const auto c = host.teamContrasts(frame);
    const bool anyParty = c[0] > 0.0 || c[1] > 0.0 || c[2] > 0.0;
    return anyParty && host.minimapHeading(frame, false).has_value();
}

} // namespace

struct RouteEngine::ScopeReset {
    RouteEngine& engine;
    RecordingControl* oldControl;
    bool oldInspect;
    ScopeReset(RouteEngine& e, RecordingControl* ctl, bool shiny)
        : engine(e), oldControl(e.control_), oldInspect(e.inspectShiny_) {
        engine.control_ = ctl;
        engine.inspectShiny_ = shiny;
        engine.nextInspection_ = 0.0;
    }
    ~ScopeReset() {
        engine.control_ = oldControl;
        engine.inspectShiny_ = oldInspect;
    }
};

RouteEngine::RouteEngine(RouteHost& host) : host_(host) {}

void RouteEngine::setShinyInspection(bool enabled) {
    inspectShiny_ = enabled;
    nextInspection_ = 0.0;
}

void RouteEngine::checkCancel() const {
    if (host_.isCancelled() || (control_ && control_->cancel.load()))
        throw ErrorSignal{RouteOutcome::cancelled, L"已取消。"};
}

bool RouteEngine::hasShinyOnFrame(const FrameBuffer& frame) {
    if (const auto cnn = host_.detectShinyCnn(frame))
        return *cnn;
    const HuntView view = makeHuntView(frame.image());
    if (!view)
        return false;
    const auto candidates = specialKiboMarkers(view);
    if (candidates.empty())
        return false;
    std::optional<std::array<double, 3>> contrasts;
    for (const auto& m : candidates) {
        if (m.x >= 917 && m.x <= 944) {
            if (!contrasts.has_value())
                contrasts = host_.teamContrasts(frame);
            if (isPartySlotFalsePositive(m.x, m.y, *contrasts))
                continue;
        }
        if (shinyBadgeRim(view, m.x, m.y) || (m.x < 119 && m.y < 111 && host_.isMapHud(frame)) ||
            host_.hasMarkerDistance(frame, markerDistanceBox(m.x, m.y)))
            return true;
    }
    return false;
}

void RouteEngine::inspectFrame(const FrameBuffer& frame) {
    checkCancel();
    if (!frame)
        throw ErrorSignal{RouteOutcome::navigationError, L"未能获取游戏画面，请重试。"};
    if (inspectShiny_) {
        if (hasShinyOnFrame(frame)) {
            constexpr const wchar_t* kMsg = L"发现闪光奇波！已停止操作，请前往捕捉。";
            host_.onShinyPaused(kMsg, frame);
            throw ErrorSignal{RouteOutcome::shinyPaused, kMsg};
        }
        nextInspection_ = host_.monotonicSec() + 0.18;
    }
}

FrameBuffer RouteEngine::nextFrame() {
    checkCancel();
    FrameBuffer frame;
    if (!host_.captureNextFrame(frame))
        throw ErrorSignal{RouteOutcome::navigationError, L"未能获取游戏画面，请重试。"};
    inspectFrame(frame);
    return frame;
}

FrameBuffer RouteEngine::manualFrame() {
    checkCancel();
    FrameBuffer frame;
    if (!host_.captureManualFrame(frame))
        throw ErrorSignal{RouteOutcome::navigationError, L"未能获取游戏画面，请重试。"};
    inspectFrame(frame);
    return frame;
}

void RouteEngine::engineSleep(double seconds) {
    if (seconds <= 0.0) {
        checkCancel();
        return;
    }
    if (!inspectShiny_) {
        checkCancel();
        host_.sleepSec(seconds);
        checkCancel();
        return;
    }
    const double deadline = host_.activeTimeSec() + seconds;
    for (;;) {
        checkCancel();
        if (host_.monotonicSec() >= nextInspection_)
            nextFrame();
        const double remaining = deadline - host_.activeTimeSec();
        if (remaining <= 0.0)
            break;
        host_.sleepSec(std::min(remaining, 0.06));
    }
}

void RouteEngine::beforeInput() {
    if (inspectShiny_ && bossProgress_.checkShouldReposition(-1.0, host_.activeTimeSec(), false, {})) {
        // Not active fight tracking here; upstream checks self.combat.state.active -> nextFrame().
    }
}

void RouteEngine::pulse(std::uint32_t mask, double seconds) {
    KeysGuard releaseAll{host_};
    nextFrame();
    const double deadline = host_.activeTimeSec() + seconds;
    host_.pulseKeys(mask, seconds, [&]() {
        while (host_.activeTimeSec() < deadline) {
            checkCancel();
            engineSleep(std::min(0.035, std::max(0.001, deadline - host_.activeTimeSec())));
        }
    });
}

bool RouteEngine::setMounted(bool mounted) {
    double nextPress = 0.0;
    const double deadline = host_.activeTimeSec() + 8.0;
    while (host_.activeTimeSec() < deadline) {
        const FrameBuffer frame = nextFrame();
        const auto riding = host_.ocrRiding(frame);
        if (!riding.has_value()) {
            if (!mounted && host_.onFootAttackVisible(frame) && host_.battleVisible(frame))
                return true;
            engineSleep(0.18);
            continue;
        }
        if (*riding == mounted)
            return true;
        if (host_.activeTimeSec() >= nextPress) {
            host_.sendKey(kVkT, 90, 550);
            engineSleep(0.55);
            nextPress = host_.activeTimeSec() + 2.0;
        }
    }
    return false;
}

std::unique_ptr<Locator> RouteEngine::positionAt(int areaId, map::XY origin) {
    const auto* area = host_.mapCatalog().area(areaId);
    if (!area)
        throw ErrorSignal{RouteOutcome::navigationError, L"找不到路线对应的地图区域。"};
    auto locator = host_.createLocator(*area, origin);
    if (!locator)
        throw ErrorSignal{RouteOutcome::navigationError, L"未能加载地图小图定位器。"};
    const double deadline = host_.activeTimeSec() + 4.0;
    while (host_.activeTimeSec() < deadline) {
        const FrameBuffer frame = nextFrame();
        const auto pos = locator->locate(frame, 42);
        if (pos.has_value() && map::distance(*pos, origin) <= kPointRadius)
            return locator;
        engineSleep(0.10);
    }
    throw ErrorSignal{RouteOutcome::navigationError, L"请前往所选路段的起点，并确认小地图地形可见。"};
}

void RouteEngine::faceDeparture(Locator& locator, RecordedLine* line, std::optional<double> direction) {
    const double rotation = locator.areaRotationDeg();
    std::optional<double> estimate;
    const double deadline = host_.activeTimeSec() + 2.4;
    while (host_.activeTimeSec() < deadline) {
        const FrameBuffer frame = nextFrame();
        const auto here = locator.locate(frame, 24);
        if (!here.has_value())
            return;
        double bearing = 0.0;
        if (direction.has_value()) {
            bearing = *direction;
        } else if (line) {
            const map::XY target = line->steer(*here, 6.0);
            if (map::distance(*here, target) < 1.0)
                return;
            bearing = turnBearing(target.x - here->x, target.y - here->y);
        } else {
            return;
        }
        auto camera = host_.minimapHeading(frame, true);
        if (camera.has_value())
            *camera -= rotation;
        if (camera.has_value() && (!estimate.has_value() || std::abs(normalizeAngle(*camera - *estimate)) < 25.0))
            estimate = camera;
        if (!estimate.has_value()) {
            const auto arrow = host_.minimapHeading(frame, false);
            if (!arrow.has_value())
                return;
            estimate = *arrow - rotation;
        }
        const double error = normalizeAngle(bearing - *estimate);
        if (std::abs(error) < 5.0)
            return;
        const int dx = static_cast<int>(std::llround(std::clamp(error * 8.5, -460.0, 460.0)));
        if (!host_.canDrive() || !host_.routeTurn(dx, 0))
            return;
        *estimate += 0.08 * dx;
        engineSleep(0.09);
    }
}

bool RouteEngine::coastToHover(Locator& locator, const Pose& pose) {
    KeysGuard keysGuard{host_};
    double best = kInf;
    host_.setHeldKeys(kKeyNone);
    const double started = host_.activeTimeSec();
    double lastProgress = started;
    const double deadline = started + 5.0;
    while (host_.activeTimeSec() < deadline) {
        const FrameBuffer frame = nextFrame();
        const auto here = locator.locate(frame, 24);
        if (!here.has_value()) {
            host_.setHeldKeys(kKeyNone);
            continue;
        }
        const double dist = map::distance(*here, pose.xz);
        if (dist < 1.6)
            return true;
        if (dist < best - 0.35) {
            best = dist;
            lastProgress = host_.activeTimeSec();
        }
        if (host_.activeTimeSec() - started > 2.2 && host_.activeTimeSec() - lastProgress > 0.75)
            break;
    }
    return false;
}

void RouteEngine::faceTakeoff(Locator& locator, const std::vector<Pose>& poses) {
    if (poses.size() < 2)
        return;
    const map::XY origin = poses[0].xz;
    const std::size_t count = std::min<std::size_t>(8, poses.size());
    RecordedLine preview(std::vector<Pose>(poses.begin(), poses.begin() + static_cast<std::ptrdiff_t>(count)));
    const map::XY forward = preview.steer(origin, 6.0);
    if (map::distance(forward, origin) < 2.5)
        return;
    const double desired = turnBearing(forward.x - origin.x, forward.y - origin.y);
    faceDeparture(locator, nullptr, desired);

    KeysGuard keysGuard{host_};
    const double deadline = host_.activeTimeSec() + 0.85;
    while (host_.activeTimeSec() < deadline) {
        const FrameBuffer frame = nextFrame();
        const auto arrow = host_.minimapHeading(frame, false);
        if (arrow.has_value() && std::abs(normalizeAngle(desired - *arrow + locator.areaRotationDeg())) <= 14.0)
            break;
        host_.setHeldKeys(host_.canDrive() ? kKeyW : kKeyNone);
    }
}

bool RouteEngine::followLine(Locator& locator, std::vector<Pose> poses, FlightControl* flight, bool afterTransition,
                             bool alignDeparture, bool stopAtEnd, std::optional<map::XY> dismountAt,
                             double coastSeconds) {
    KeysGuard keysGuard{host_};
    bool landAtRelease = false;
    if (flight && dismountAt.has_value() && !poses.back().lift && poses.size() >= 2) {
        const double inX = poses.back().xz.x - poses[poses.size() - 2].xz.x;
        const double inZ = poses.back().xz.y - poses[poses.size() - 2].xz.y;
        const double carX = dismountAt->x - poses.back().xz.x;
        const double carZ = dismountAt->y - poses.back().xz.y;
        const double len = std::hypot(inX, inZ);
        const double dist = std::hypot(carX, carZ);
        if (len > 0.45 && dist > 0.0 && dist <= 8.0 && (inX * carX + inZ * carZ) >= 0.72 * len * dist) {
            Pose extra;
            extra.xz = *dismountAt;
            extra.flying = true;
            poses.push_back(std::move(extra));
            landAtRelease = true;
            stopAtEnd = true;
        }
    }

    RecordedLine line(std::move(poses));
    if (alignDeparture && (flight || line.totalLength() > 12.0))
        faceDeparture(locator, &line, std::nullopt);

    double now = host_.activeTimeSec();
    double lastMotion = now, lastFix = now, sampledAt = now;
    map::XY samplePosition = locator.position();
    double speed = 5.0;
    std::optional<double> course;
    double best = -kInf;
    bool releasedLock = false;
    double lastTurn = now - 0.12;
    RouteSteering steering(flight != nullptr);
    bool braking = false;
    double clearanceUntil = 0.0;
    bool triedClearance = false;
    std::optional<std::size_t> backoffEdge;
    double backoffUntil = 0.0;
    std::optional<double> brakeCourse;
    double brakeProbe = 0.0, brakeUntil = 0.0;
    bool precise = line.totalLength() <= 12.0;
    std::optional<std::size_t> missedEdge;
    std::optional<double> cameraYaw;
    int sector = 0;
    double changedAt = now;
    std::set<std::size_t> jumped;
    double jumpUntil = 0.0;

    const double travelTime = 14.0 + line.totalLength() / 1.5;
    double finishBy = now + travelTime;
    constexpr double kCutsceneAllowance = 60.0;
    const double hardDeadline = finishBy + kCutsceneAllowance;

    while (host_.activeTimeSec() < hardDeadline) {
        FrameBuffer frame = nextFrame();
        auto here = locator.locate(frame, 33);
        now = host_.activeTimeSec();
        if (now >= finishBy)
            break;

        if (!here.has_value()) {
            if (now - lastFix > 0.13)
                host_.setHeldKeys(kKeyNone);
            if (now - lastFix <= 3.0)
                continue;
            if (!host_.hasSkipDialog(frame))
                throw ErrorSignal{RouteOutcome::navigationError, L"小地图定位中断超过 3 秒，已停止移动。"};
            const double cutDeadline = host_.activeTimeSec() + kCutsceneAllowance;
            while (host_.activeTimeSec() < cutDeadline) {
                frame = nextFrame();
                here = locator.locate(frame, 33);
                if (here.has_value())
                    break;
            }
            if (!here.has_value())
                throw ErrorSignal{RouteOutcome::navigationError, L"小地图定位中断超过 3 秒，已停止移动。"};
            now = host_.activeTimeSec();
            finishBy += now - lastFix;
            sampledAt = now;
            lastMotion = now;
            samplePosition = *here;
            speed = 0.0;
            course.reset();
            cameraYaw.reset();
            sector = 0;
            braking = false;
            steering = RouteSteering(flight != nullptr);
        }

        lastFix = now;
        if (afterTransition) {
            line.joinAfterMountChange(*here);
            afterTransition = false;
        }
        const double displacement = map::distance(*here, samplePosition);
        bool movingFix = false;
        if (now - sampledAt >= 0.23) {
            const double elapsed = now - sampledAt;
            if (displacement > 0.55) {
                course = turnBearing(here->x - samplePosition.x, here->y - samplePosition.y);
                movingFix = true;
            }
            speed = 0.5 * speed + 0.5 * std::min(35.0, displacement / elapsed);
            samplePosition = *here;
            sampledAt = now;
        }

        const double lookahead = std::min(8.5, std::max(3.2, speed * (flight ? 1.0 : 0.78)));
        map::XY target = line.steer(*here, lookahead);
        const auto& lposes = line.poses();
        const double remaining = map::distance(lposes.back().xz, *here);
        const bool wasBraking = braking;

        if (dismountAt.has_value() && course.has_value() && speed > 2.0) {
            const double dx = dismountAt->x - here->x, dz = dismountAt->y - here->y;
            const double ahead = std::min(8.0, speed * 0.82);
            const double rad = *course * (3.14159265358979323846 / 180.0);
            const double fx = std::sin(rad), fz = std::cos(rad);
            const double alongTrack = dx * fx + dz * fz;
            const double sideways = std::abs(dx * fz - dz * fx);
            if (line.totalLength() - line.progress() < ahead && std::hypot(dx, dz) <= ahead && alongTrack >= -0.5 &&
                sideways <= 1.9) {
                host_.setHeldKeys(kKeyNone);
                return true;
            }
        }

        if (!flight) {
            for (std::size_t idx : {line.edge(), line.edge() + 1}) {
                if (idx < lposes.size() && lposes[idx].jump && !jumped.count(idx) &&
                    map::distance(lposes[idx].xz, *here) <= 1.9) {
                    jumpUntil = now + 0.15;
                    jumped.insert(idx);
                }
            }
        }

        const map::XY a = lposes[line.edge()].xz, b = lposes[line.edge() + 1].xz;
        const bool passed =
            flight && ((here->x - b.x) * (b.x - a.x) + (here->y - b.y) * (b.y - a.y) >= 0.0) && remaining <= 2.2;
        bool atEnd = (line.edge() + 2 == lposes.size()) && (remaining <= 1.15 || passed);
        if (flight && stopAtEnd && (line.totalLength() - line.progress()) <= 2.0 && remaining <= 1.9)
            atEnd = true;
        if (atEnd && now >= jumpUntil) {
            if (!stopAtEnd || speed <= 1.8)
                return landAtRelease;
            braking = true;
        }

        const double edgeLength = line.lengths()[line.edge() + 1] - line.lengths()[line.edge()];
        const double along = edgeLength != 0.0 ? (line.progress() - line.lengths()[line.edge()]) / edgeLength : 1.0;
        const map::XY projection{a.x + along * (b.x - a.x), a.y + along * (b.y - a.y)};
        const double crossTrack = map::distance(*here, projection);
        if (crossTrack > std::max(4.0, 0.65 * lookahead)) {
            target = {projection.x + (target.x - projection.x) * 0.25,
                      projection.y + (target.y - projection.y) * 0.25};
        }
        const double progress = line.progress() - crossTrack;
        if (progress > best + 0.55) {
            best = progress;
            lastMotion = now;
            releasedLock = false;
        }
        if (now - lastMotion > 6.0) {
            host_.setHeldKeys(kKeyNone);
            throw ErrorSignal{RouteOutcome::blocked,
                              L"连续 6 秒未能沿路线前进。当前位置（" + formatCoord2(here->x, here->y) +
                                  L"），下一路点（" + formatCoord2(b.x, b.y) + L"）。"};
        }

        double bearing = turnBearing(target.x - here->x, target.y - here->y);
        if (missedEdge.has_value() && line.edge() > *missedEdge) {
            host_.setHeldKeys(kKeyNone);
            faceDeparture(locator, &line, std::nullopt);
            missedEdge.reset();
            cameraYaw.reset();
            sector = 0;
            sampledAt = lastMotion = host_.activeTimeSec();
            samplePosition = locator.position();
            course.reset();
            continue;
        }

        auto heading = host_.minimapHeading(frame, alignDeparture && !course.has_value());
        if (heading.has_value()) {
            *heading -= locator.areaRotationDeg();
            if (movingFix && course.has_value() && std::abs(normalizeAngle(*heading - *course)) > 40.0)
                heading = course;
        } else {
            heading = course;
        }

        if (!flight && !releasedLock && now - lastMotion > 0.7 && heading.has_value() &&
            std::abs(normalizeAngle(bearing - *heading)) > 25.0 && host_.hasKiboTargetLock(frame)) {
            host_.setHeldKeys(kKeyNone);
            if (host_.canDrive() && host_.hasKiboTargetLock(nextFrame()) && host_.canDrive()) {
                host_.middleClick(50, 200);
                engineSleep(0.20);
                releasedLock = true;
                faceDeparture(locator, nullptr, bearing);
                cameraYaw.reset();
                sector = 0;
                lastMotion = host_.activeTimeSec();
            }
            continue;
        }

        const double dt = std::min(0.19, std::max(0.0, now - lastTurn));
        int pitch = 0, lift = 0;
        if (flight) {
            const auto [j, t] = line.sample(line.progress());
            const Pose& refPose = lposes[t < 0.5 ? j : j + 1];
            const auto res = flight->inMotion(refPose, *here, now, [&](const std::vector<unsigned char>& sceneBytes) -> std::optional<double> {
                auto refScenery = host_.decodeScenery(sceneBytes);
                auto curScenery = host_.captureScenery(frame);
                if (!refScenery || !curScenery)
                    return std::nullopt;
                auto match = host_.matchScenery(refScenery, curScenery);
                if (!match)
                    return std::nullopt;
                return match->rotY;
            });
            lift = res.first;
            pitch = res.second;
            if (!precise && !missedEdge.has_value() && course.has_value() && crossTrack > 3.2 && along >= 0.99 &&
                std::abs(normalizeAngle(bearing - *course)) > 70.0) {
                missedEdge = line.edge();
                cameraYaw = heading;
            }
            if (missedEdge.has_value())
                bearing = turnBearing(b.x - here->x, b.y - here->y);
        }

        if (braking) {
            const bool reversedCourse = course.has_value() && brakeCourse.has_value() &&
                                        std::abs(normalizeAngle(*course - *brakeCourse)) > 100.0;
            if ((speed <= 1.8 || reversedCourse) && !atEnd) {
                braking = false;
                precise = precise || (!flight && stopAtEnd);
            }
        } else if (flight && course.has_value()) {
            const double coast = std::max(2.0, speed * coastSeconds);
            if ((line.totalLength() - line.progress()) < coast && remaining < coast) {
                if (!precise) {
                    cameraYaw = heading;
                    precise = true;
                }
                braking = speed > 3.0;
            }
        }
        if (braking && !wasBraking) {
            brakeCourse = course;
            brakeProbe = now + 0.65;
            brakeUntil = now;
        }

        const bool translating = precise || missedEdge.has_value();
        if (translating && !braking) {
            auto viewYaw = host_.minimapHeading(frame, true);
            if (viewYaw.has_value())
                *viewYaw -= locator.areaRotationDeg();
            if (viewYaw.has_value() && (!cameraYaw.has_value() || std::abs(normalizeAngle(*viewYaw - *cameraYaw)) < 30.0))
                cameraYaw = viewYaw;
            else if (!cameraYaw.has_value())
                cameraYaw = heading.has_value() ? *heading : bearing;
            else if (movingFix && now - changedAt > 0.5)
                *cameraYaw += 0.55 * normalizeAngle(*course - sector * 45.0 - *cameraYaw);
            const double relative = normalizeAngle(bearing - *cameraYaw);
            if (std::abs(normalizeAngle(relative - sector * 45.0)) > 30.0) {
                const int sMod = static_cast<int>(std::llround(relative / 45.0)) % 8;
                sector = sMod < 0 ? sMod + 8 : sMod;
                changedAt = now;
            }
        }

        const bool jumpingInPlace = !flight && remaining <= 1.15 && now < jumpUntil;
        std::uint32_t wanted = (braking || jumpingInPlace) ? kKeyNone : kDirectionMasks[sector];
        if (braking && flight && speed > 2.2 && course.has_value() && brakeCourse.has_value() &&
            std::abs(normalizeAngle(*course - *brakeCourse)) < 65.0) {
            if (now >= brakeProbe) {
                brakeUntil = now + 0.18;
                brakeProbe = brakeUntil + 0.4;
            }
            if (now < brakeUntil) {
                const int revRaw = !cameraYaw.has_value()
                                       ? sector + 4
                                       : static_cast<int>(std::llround((*course + 180.0 - *cameraYaw) / 45.0));
                const int revMod = ((revRaw % 8) + 8) % 8;
                wanted = kDirectionMasks[revMod];
            }
        }

        const double stalled = now - lastMotion;
        const bool onCourse = heading.has_value() && std::abs(normalizeAngle(bearing - *heading)) <= 50.0;
        if (flight && (braking || missedEdge.has_value() || !onCourse || crossTrack > 3.2 || stalled > 0.55)) {
            lift = 0;
            pitch = 0;
        }
        if (flight && !braking && onCourse && crossTrack <= 3.2 && wanted == kKeyW) {
            if (stalled < 0.55) {
                triedClearance = false;
                clearanceUntil = 0.0;
            } else if (stalled > 1.2 && speed < 1.8 && !triedClearance) {
                triedClearance = true;
                clearanceUntil = now + 0.7;
            }
            if (now < clearanceUntil)
                lift = 1;
            if (stalled > 3.5 && triedClearance && backoffEdge != line.edge()) {
                backoffEdge = line.edge();
                backoffUntil = now + 1.55;
                lastMotion = now;
            }
        }
        if (backoffEdge == line.edge() && now < backoffUntil) {
            if (now < backoffUntil - 1.0)
                host_.setHeldKeys(host_.canDrive() ? (kKeyS | kKeySpace) : kKeyNone);
            else
                host_.setHeldKeys(host_.canDrive() ? kKeySpace : kKeyNone);
            continue;
        }

        if (lift != 0 || now < jumpUntil)
            wanted |= (lift < 0 ? kKeyCtrl : kKeySpace);
        host_.setHeldKeys(host_.canDrive() ? wanted : kKeyNone);
        if (!host_.canDrive())
            continue;

        if (dt >= 0.045 || pitch != 0) {
            int dx = 0;
            if (heading.has_value() && !translating && !braking && (wanted & kKeyW))
                dx = steering.turn(now, dt, *heading, bearing);
            if (flight && !translating && alignDeparture && (wanted & kKeyW) && !braking) {
                const int lim = static_cast<int>(std::llround(1200.0 * dt));
                dx = std::clamp(dx, -lim, lim);
            }
            if (dx != 0 || pitch != 0) {
                if (host_.routeTurn(dx, pitch) && dx != 0)
                    steering.sent(host_.activeTimeSec(), dx);
            }
            lastTurn = now;
        }
    }

    host_.setHeldKeys(kKeyNone);
    throw ErrorSignal{RouteOutcome::navigationError,
                      L"回放超时，未能到达路点（" +
                          formatCoord2(line.poses().back().xz.x, line.poses().back().xz.y) + L"）。"};
}

void RouteEngine::replayHover(Locator& locator, const std::vector<Pose>& poses) {
    KeysGuard keysGuard{host_};
    bool anyLift = false;
    for (std::size_t i = 0; i + 1 < poses.size(); ++i)
        if (poses[i].lift != 0)
            anyLift = true;
    FlightControl flight;
    if (!anyLift) {
        for (std::size_t i = 1; i < poses.size(); ++i)
            settleFlight(locator, poses[i], flight);
        return;
    }

    std::size_t idx = 0;
    while (idx + 1 < poses.size()) {
        const int dir = poses[idx].lift;
        std::size_t end = idx + 1;
        while (end + 1 < poses.size() && poses[end].lift == dir)
            ++end;
        if (dir == 0) {
            idx = end;
            continue;
        }
        double seconds = 0.0;
        for (std::size_t k = idx; k < end; ++k)
            seconds += poses[k].liftSeconds.value_or(kUntimedLiftSeconds);

        std::shared_ptr<void> previousScenery;
        bool moved = false;
        double nextCheck = 0.0;
        const double deadline = host_.activeTimeSec() + seconds;
        const std::uint32_t key = dir > 0 ? kKeySpace : kKeyCtrl;
        while (host_.activeTimeSec() < deadline) {
            const FrameBuffer frame = nextFrame();
            const auto here = locator.locate(frame, 24);
            if (!here.has_value() || map::distance(*here, poses[0].xz) > 3.2 || !host_.canDrive()) {
                host_.setHeldKeys(kKeyNone);
                throw ErrorSignal{RouteOutcome::navigationError, L"飞行高度或视角无法复核，已停止回放。"};
            }
            host_.setHeldKeys(key);
            const double now = host_.activeTimeSec();
            if (seconds >= 1.0 && !moved && now >= nextCheck) {
                nextCheck = now + 0.20;
                auto currentScenery = host_.captureScenery(frame);
                if (previousScenery && currentScenery) {
                    const auto m = host_.matchScenery(previousScenery, currentScenery);
                    moved = m.has_value() && m->parallax > 1.5;
                }
                previousScenery = std::move(currentScenery);
            }
        }
        host_.setHeldKeys(kKeyNone);
        if (seconds >= 1.0 && !moved)
            throw ErrorSignal{RouteOutcome::navigationError, L"飞行高度或视角无法复核，已停止回放。"};
        idx = end;
    }
}

void RouteEngine::settleFlight(Locator& locator, const Pose& pose, FlightControl& flight) {
    KeysGuard keysGuard{host_};
    host_.setHeldKeys(kKeyNone);
    struct Probe {
        SceneMatchInfo anchor;
        double since{};
        int direction{};
    };
    std::optional<Probe> probe;
    int lift = pose.lift;
    const double deadline = host_.activeTimeSec() + 14.0;
    while (host_.activeTimeSec() < deadline) {
        const FrameBuffer frame = nextFrame();
        const auto hereOpt = locator.locate(frame, 24);
        if (!hereOpt.has_value()) {
            host_.setHeldKeys(kKeyNone);
            continue;
        }
        map::XY here = *hereOpt;
        if (map::distance(here, pose.xz) > 3.2) {
            host_.setHeldKeys(kKeyNone);
            here = restingPosition(locator);
            const double sep = map::distance(here, pose.xz);
            if (sep > 3.2 && sep <= 8.0) {
                const double bearing = turnBearing(pose.xz.x - here.x, pose.xz.y - here.y);
                faceDeparture(locator, nullptr, bearing);
                pulse(kKeyW, std::min(0.30, sep / 20.0));
                restingPosition(locator);
            } else if (sep > 8.0) {
                Pose p0 = pose;
                p0.xz = here;
                followLine(locator, {std::move(p0), pose}, &flight, false, true, true);
                host_.setHeldKeys(kKeyNone);
            }
            probe.reset();
            continue;
        }
        if (pose.scene.empty()) {
            host_.setHeldKeys(kKeyNone);
            continue;
        }
        auto refScenery = host_.decodeScenery(pose.scene);
        auto curScenery = host_.captureScenery(frame);
        const auto match = (refScenery && curScenery) ? host_.matchScenery(refScenery, curScenery) : std::nullopt;
        if (!match.has_value()) {
            host_.setHeldKeys(kKeyNone);
            continue;
        }
        if (std::max(std::abs(match->rotX), std::abs(match->rotY)) > 9.0) {
            host_.setHeldKeys(kKeyNone);
            const int dx = static_cast<int>(std::llround(std::clamp(-1.7 * match->rotX, -180.0, 180.0)));
            const int dy = static_cast<int>(std::llround(std::clamp(-1.7 * match->rotY, -180.0, 180.0)));
            host_.routeTurn(dx, dy);
            continue;
        }
        if (match->parallax <= 3.2) {
            host_.setHeldKeys(kKeyNone);
            return;
        }
        const double now = host_.activeTimeSec();
        if (probe.has_value()) {
            const auto steps = host_.verticalSteps(probe->anchor, *match);
            if (steps.has_value()) {
                if (std::abs(*steps) < 0.3) {
                    host_.setHeldKeys(kKeyNone);
                    return;
                }
                lift = (*steps > 0.0) ? probe->direction : -probe->direction;
                probe.reset();
            } else if (now - probe->since >= 0.4) {
                host_.setHeldKeys(kKeyNone);
                continue;
            }
        }
        if (!probe.has_value()) {
            if (lift == 0)
                lift = 1;
            probe = Probe{*match, now, lift};
        }
        host_.setHeldKeys(host_.canDrive() ? (lift > 0 ? kKeySpace : kKeyCtrl) : kKeyNone);
    }
    host_.setHeldKeys(kKeyNone);
    throw ErrorSignal{RouteOutcome::navigationError, L"飞行高度或视角无法复核，已停止回放。"};
}

void RouteEngine::landed(Locator& locator) {
    LandingCheck landing;
    std::shared_ptr<void> prev;
    const double deadline = host_.activeTimeSec() + 9.0;
    while (host_.activeTimeSec() < deadline) {
        const FrameBuffer frame = nextFrame();
        const auto pos = locator.locate(frame, 24);
        auto cur = host_.captureScenery(frame);
        bool hasMatch = false;
        double parallax = 999.0;
        if (prev && cur) {
            if (const auto m = host_.matchScenery(prev, cur)) {
                hasMatch = true;
                parallax = m->parallax;
            }
        }
        prev = std::move(cur);
        if (pos.has_value() && landing.update(hasMatch, parallax, host_.activeTimeSec()))
            return;
    }
    throw ErrorSignal{RouteOutcome::navigationError, L"飞行高度或视角无法复核，已停止回放。"};
}

map::XY RouteEngine::restingPosition(Locator& locator) {
    std::optional<map::XY> anchor;
    double since = host_.activeTimeSec();
    const double deadline = since + 4.0;
    while (host_.activeTimeSec() < deadline) {
        const FrameBuffer frame = nextFrame();
        const auto here = locator.locate(frame, 24);
        if (!here.has_value()) {
            anchor.reset();
        } else if (!anchor.has_value() || map::distance(*anchor, *here) > 0.35) {
            anchor = *here;
            since = host_.activeTimeSec();
        } else if (host_.activeTimeSec() - since >= 0.24) {
            return *here;
        }
    }
    throw ErrorSignal{RouteOutcome::navigationError, L"未能从小地图确认角色已停稳，已停止回放。"};
}

void RouteEngine::replaySegment(const Route& route, std::size_t index, const std::vector<Pose>& path, Locator* locator,
                                const std::function<bool()>& takeOff, std::size_t subroute) {
    if (path.empty())
        throw ErrorSignal{RouteOutcome::navigationError, L"路段轨迹为空。"};
    std::vector<SubRoute> fb;
    const auto& subs = route.effectiveSubroutes(fb);
    const auto& sub = subs[std::min(subroute, subs.size() - 1)];
    std::unique_ptr<Locator> ownedLocator;
    if (!locator) {
        ownedLocator = positionAt(sub.areaId, sub.start(index));
        locator = ownedLocator.get();
    }
    const Pose& first = path.front();
    if (!setMounted(first.flying))
        throw ErrorSignal{RouteOutcome::navigationError, L"未能确认骑乘状态。"};

    KeysGuard keysGuard{host_};
    std::function<bool()> pendingTakeoff = takeOff;
    std::optional<FlightControl> lastFlight;
    std::size_t start = 0;
    while (start < path.size()) {
        const bool mode = path[start].flying;
        std::size_t end = start + 1;
        while (end < path.size() && path[end].flying == mode)
            ++end;
        if (start > 0) {
            host_.setHeldKeys(kKeyNone);
            std::vector<Pose> slice(path.begin() + static_cast<std::ptrdiff_t>(start),
                                    path.begin() + static_cast<std::ptrdiff_t>(end));
            if (mode)
                faceTakeoff(*locator, slice);
            bool confirmed = false;
            if (mode && pendingTakeoff) {
                confirmed = pendingTakeoff();
                pendingTakeoff = {};
            } else {
                confirmed = setMounted(mode);
            }
            if (!confirmed)
                throw ErrorSignal{RouteOutcome::navigationError, L"未能确认骑乘状态。"};
            if (!mode)
                landed(*locator);
        }

        std::vector<Pose> poses(path.begin() + static_cast<std::ptrdiff_t>(start),
                                path.begin() + static_cast<std::ptrdiff_t>(end));
        std::optional<FlightControl> flight;
        if (mode)
            flight.emplace();

        bool insertedJoin = false;
        if (poses.size() == 1 || (start == 0 && map::distance(locator->position(), poses[0].xz) > 1.15)) {
            Pose joinPose = poses[0];
            joinPose.xz = locator->position();
            joinPose.jump = false;
            poses.insert(poses.begin(), std::move(joinPose));
            insertedJoin = true;
        }
        if (start == 0 && flight.has_value()) {
            if (insertedJoin) {
                followLine(*locator, {poses[0], poses[1]}, &*flight);
                poses.erase(poses.begin());
            }
            settleFlight(*locator, first, *flight);
            host_.setHeldKeys(kKeyNone);
        }

        const auto hovers = findFlightHovers(poses, [&](const std::vector<unsigned char>& a,
                                                        const std::vector<unsigned char>& b) -> std::optional<double> {
            auto sa = host_.decodeScenery(a);
            auto sb = host_.decodeScenery(b);
            if (!sa || !sb)
                return std::nullopt;
            const auto m = host_.matchScenery(sa, sb);
            return m ? std::optional<double>{m->parallax} : std::nullopt;
        });

        std::size_t begin = 0;
        for (const auto& span : hovers) {
            const bool coasting = (start > 0 && begin == 0 && map::distance(poses[0].xz, poses[span.first].xz) < 12.0 &&
                                   coastToHover(*locator, poses[span.first]));
            if (begin < span.first && !coasting) {
                std::vector<Pose> leg(poses.begin() + static_cast<std::ptrdiff_t>(begin),
                                      poses.begin() + static_cast<std::ptrdiff_t>(span.first + 1));
                followLine(*locator, std::move(leg), flight ? &*flight : nullptr, (start > 0 && begin == 0), true, true);
            }
            std::vector<Pose> hoverSlice(poses.begin() + static_cast<std::ptrdiff_t>(span.first),
                                         poses.begin() + static_cast<std::ptrdiff_t>(span.last + 1));
            replayHover(*locator, hoverSlice);
            host_.setHeldKeys(kKeyNone);
            begin = span.last;
        }

        if (begin + 1 < poses.size()) {
            std::optional<map::XY> release;
            if (flight && end < path.size())
                release = path[end].xz;
            std::vector<Pose> tail(poses.begin() + static_cast<std::ptrdiff_t>(begin), poses.end());
            const bool stopAt = flight.has_value() && (!release.has_value() || map::distance(*release, poses.back().xz) <= 1.15);
            followLine(*locator, std::move(tail), flight ? &*flight : nullptr, (start > 0 && begin == 0),
                       (!flight.has_value() || begin > 0), stopAt, release);
        }
        host_.setHeldKeys(kKeyNone);
        if (flight && end == path.size() && begin + 1 < poses.size()) {
            settleFlight(*locator, poses.back(), *flight);
            host_.setHeldKeys(kKeyNone);
        }
        lastFlight = std::move(flight);
        start = end;
    }

    const Pose& destination = path.back();
    map::XY here{};
    for (int attempt = 0; attempt < 2; ++attempt) {
        here = restingPosition(*locator);
        if (map::distance(here, destination.xz) <= 2.0)
            return;
        if (attempt == 0) {
            Pose c0 = destination;
            c0.xz = here;
            c0.jump = false;
            Pose c1 = destination;
            c1.jump = false;
            followLine(*locator, {c0, c1}, lastFlight ? &*lastFlight : nullptr, false, false, lastFlight.has_value());
            host_.setHeldKeys(kKeyNone);
            if (lastFlight && !destination.scene.empty()) {
                settleFlight(*locator, destination, *lastFlight);
                host_.setHeldKeys(kKeyNone);
            }
        }
    }
    throw ErrorSignal{RouteOutcome::navigationError,
                      L"停稳后的坐标（" + formatCoord2(here.x, here.y) + L"）超出目标（" +
                          formatCoord2(destination.xz.x, destination.xz.y) + L"）的到达范围。"};
}

void RouteEngine::joinGroundPath(Locator& locator, map::XY target) {
    for (double sideways : {0.0, 6.0, -6.0}) {
        const map::XY here = locator.position();
        const double dx = target.x - here.x, dz = target.y - here.y;
        const double dist = std::hypot(dx, dz);
        if (dist <= 2.0)
            return;
        std::vector<map::XY> pts{here, target};
        if (sideways != 0.0) {
            const double ox = sideways * dz / dist, oz = -sideways * dx / dist;
            pts.insert(pts.begin() + 1, {{here.x + ox, here.y + oz}, {target.x + ox, target.y + oz}});
        }
        const double bearing = turnBearing(pts[1].x - here.x, pts[1].y - here.y);
        faceDeparture(locator, nullptr, bearing);
        try {
            std::vector<Pose> line;
            line.reserve(pts.size());
            for (const auto& p : pts)
                line.push_back(Pose{p, false, false, {}, 0, std::nullopt});
            followLine(locator, std::move(line));
            return;
        } catch (const ErrorSignal& err) {
            if (err.outcome == RouteOutcome::shinyPaused || err.outcome == RouteOutcome::cancelled)
                throw;
            if (sideways == -6.0 || !host_.canDrive() || !locator.locate(nextFrame(), 24).has_value())
                throw;
        }
    }
}

bool RouteEngine::takeOffNearPoint() {
    for (std::uint32_t step : {kKeyNone, kKeyD, kKeyW, kKeyA}) {
        const FrameBuffer frame = nextFrame();
        const auto riding = host_.ocrRiding(frame);
        if (riding == true)
            return true;
        if (!host_.isMapHud(frame) && !(riding == false && partyAndMinimapVisible(host_, frame)))
            return false;
        if (step != kKeyNone)
            pulse(step, 0.70);
        host_.sendKey(kVkT, 90, 550);
        engineSleep(0.55);
        const double deadline = host_.activeTimeSec() + 0.8;
        while (host_.activeTimeSec() < deadline) {
            if (host_.ocrRiding(nextFrame()) == true)
                return true;
        }
    }
    return false;
}

bool RouteEngine::takeOffBeyondPoint() {
    if (!takeOffNearPoint())
        return false;
    pulse(kKeyS | kKeySpace, 0.8);
    pulse(kKeySpace, 4.5);
    return true;
}

void RouteEngine::rejoinSegment(const Route& route, std::size_t index, const std::vector<Pose>& path,
                                std::size_t subroute) {
    if (path.empty())
        throw ErrorSignal{RouteOutcome::navigationError, L"路段轨迹为空。"};
    std::vector<SubRoute> fb;
    const auto& subs = route.effectiveSubroutes(fb);
    const auto& sub = subs[std::min(subroute, subs.size() - 1)];
    const auto* area = host_.mapCatalog().area(sub.areaId);
    if (!area)
        throw ErrorSignal{RouteOutcome::navigationError, L"找不到路线对应的地图区域。"};
    auto locator = host_.createLocator(*area, sub.start(index));
    if (!locator)
        throw ErrorSignal{RouteOutcome::navigationError, L"未能加载地图小图定位器。"};
    std::optional<map::XY> here;
    const double deadline = host_.activeTimeSec() + 3.0;
    while (host_.activeTimeSec() < deadline) {
        here = locator->locate(nextFrame(), 100);
        if (here.has_value())
            break;
    }
    if (!here.has_value())
        throw ErrorSignal{RouteOutcome::navigationError, L"请前往所选路段的起点，并确认小地图地形可见。"};

    std::vector<Pose> effective = path;
    std::function<bool()> takeOff;
    if (!path[0].flying && map::distance(*here, path[0].xz) > 2.0) {
        std::optional<std::size_t> airborne;
        for (std::size_t i = 0; i < path.size(); ++i) {
            if (path[i].flying) {
                airborne = i;
                break;
            }
        }
        bool shortTakeoff = false;
        if (airborne.has_value() && *airborne > 0) {
            shortTakeoff = true;
            for (std::size_t i = 0; i < *airborne; ++i) {
                if (path[i].jump || map::distance(path[i].xz, path[*airborne].xz) > 4.0) {
                    shortTakeoff = false;
                    break;
                }
            }
        }
        if (shortTakeoff) {
            std::vector<Pose> joined;
            joined.push_back(Pose{*here, false, false, {}, 0, std::nullopt});
            joined.push_back(Pose{*here, true, false, path[*airborne].scene, 0, std::nullopt});
            joined.insert(joined.end(), path.begin() + static_cast<std::ptrdiff_t>(*airborne), path.end());
            const bool beyond = map::distance(*here, path[*airborne].xz) > kPointRadius;
            takeOff = beyond ? std::function<bool()>([this] { return takeOffBeyondPoint(); })
                             : std::function<bool()>([this] { return takeOffNearPoint(); });
            effective = std::move(joined);
        } else {
            joinGroundPath(*locator, path[0].xz);
        }
    }
    replaySegment(route, index, effective, locator.get(), takeOff, subroute);
}

FrameBuffer RouteEngine::waitForFieldAfterCombat() {
    const double deadline = host_.activeTimeSec() + 6.0;
    while (host_.activeTimeSec() < deadline) {
        const FrameBuffer frame = nextFrame();
        if (host_.isMapHud(frame) || partyAndMinimapVisible(host_, frame))
            return frame;
    }
    throw ErrorSignal{RouteOutcome::navigationError, L"无法确认本途径点已清空。"};
}

bool RouteEngine::searchView(const FrameBuffer& initialFrame, double& gain) {
    (void)gain;
    auto targetVisible = [&](const FrameBuffer& f) { return host_.hasKiboTargetLock(f) || host_.battleVisible(f); };
    FrameBuffer frame = initialFrame;
    if (!targetVisible(frame)) {
        // Middle click toggles the lock. Recheck a fresh frame before sending it.
        frame = nextFrame();
        if (!targetVisible(frame)) {
            if (!host_.isMapHud(frame) && !(partyAndMinimapVisible(host_, frame) && host_.ocrRiding(frame) == false))
                throw ErrorSignal{RouteOutcome::navigationError, L"无法确认本途径点已清空。"};
            host_.middleClick(50, 200);
            engineSleep(0.20);
            frame = nextFrame();
            if (!targetVisible(frame) && !targetVisible(nextFrame()))
                return false;
        }
    }

    bool engaged = false;
    constexpr std::uint32_t sidesteps[3] = {kKeyA, kKeyD, kKeyNone};
    for (std::uint32_t sidestep : sidesteps) {
        const CombatOnceResult res =
            host_.runCombatOnce(bossProgress_, [this](const FrameBuffer& f) { inspectFrame(f); });
        engaged = engaged || res.entered;
        if (res.fatalOutcome != RouteOutcome::completed)
            throw ErrorSignal{res.fatalOutcome, res.error};
        if (!res.entered || !res.repositionRequested)
            return engaged;
        if (!host_.hasKiboTargetLock(nextFrame()))
            return engaged;
        if (sidestep == kKeyNone)
            throw ErrorSignal{RouteOutcome::navigationError, L"无法确认本途径点已清空。"};
        pulse(kKeyS | sidestep, 1.1);
        pulse(kKeyW | kKeySpace, 0.7);
    }
    return engaged;
}

bool RouteEngine::clearSite() {
    if (!setMounted(false))
        throw ErrorSignal{RouteOutcome::navigationError, L"未能确认骑乘状态。"};
    FrameBuffer frame = nextFrame();
    const auto firstHeading = host_.minimapHeading(frame, true);
    auto heading = firstHeading;
    double gain = 90.0 / 1170.0;
    bool engaged = false;
    for (int side = 0; side < 4; ++side) {
        const bool fought = searchView(frame, gain);
        engaged = engaged || fought;
        if (fought) {
            frame = waitForFieldAfterCombat();
            // Handle a visible follow-up target before turning away, even on the last view.
            if (host_.hasKiboTargetLock(frame) || host_.battleVisible(frame)) {
                const CombatOnceResult follow =
                    host_.runCombatOnce(bossProgress_, [this](const FrameBuffer& f) { inspectFrame(f); });
                if (follow.fatalOutcome != RouteOutcome::completed)
                    throw ErrorSignal{follow.fatalOutcome, follow.error};
                if (follow.entered)
                    frame = waitForFieldAfterCombat();
            }
        }
        if (side == 3)
            break;
        if (fought)
            heading = host_.minimapHeading(frame, true);
        double turn = 90.0;
        if (firstHeading.has_value() && heading.has_value()) {
            const double error = normalizeAngle(*firstHeading + (side + 1) * 90.0 - *heading);
            if (fought || (error >= 35.0 && error <= 145.0))
                turn = error;
        }
        const int dx = static_cast<int>(std::llround(turn / gain));
        if (dx != 0 && (!host_.canDrive() || !host_.routeTurn(dx, 0)))
            throw ErrorSignal{RouteOutcome::navigationError, L"游戏窗口已失去焦点。"};
        engineSleep(0.08);
        frame = engaged ? waitForFieldAfterCombat() : nextFrame();
        const auto observed = host_.minimapHeading(frame, true);
        if (heading.has_value() && observed.has_value() && std::abs(dx) >= 200) {
            const double measured = normalizeAngle(*observed - *heading) / static_cast<double>(dx);
            if (measured >= 0.03 && measured <= 0.2)
                gain = measured;
        }
        heading = observed;
    }
    return engaged;
}

RouteResult RouteEngine::createRoute(std::wstring_view name, std::wstring_view typeId, const RouteStore& store,
                                     RecordingControl& control, Route& outRoute) {
    try {
        ScopeReset scope(*this, &control, false);
        const auto& catalog = host_.mapCatalog();
        const FrameBuffer frame = manualFrame();
        struct NodeRef {
            const map::Area* area;
            const map::Waypoint* wp;
        };
        std::vector<NodeRef> nodes;
        for (const auto& area : catalog.areas()) {
            for (const auto& wp : area.points) {
                if (wp.spawn.has_value() && wp.targetScene == area.scene)
                    nodes.push_back({&area, &wp});
            }
        }
        struct Candidate {
            NodeRef node;
            std::unique_ptr<Locator> locator;
        };
        std::vector<Candidate> candidates;
        for (const auto& n : nodes) {
            checkCancel();
            auto loc = host_.createLocator(*n.area, *n.wp->spawn);
            if (!loc)
                continue;
            const auto pos = loc->locate(frame, 32);
            if (pos.has_value() && map::distance(*pos, *n.wp->spawn) <= kPointRadius)
                candidates.push_back({n, std::move(loc)});
        }
        if (!candidates.empty()) {
            const FrameBuffer confirm = manualFrame();
            struct Match {
                NodeRef node;
                map::XY origin;
            };
            std::vector<Match> matches;
            for (auto& cand : candidates) {
                const auto here = cand.locator->locate(confirm, 24);
                if (here.has_value() && map::distance(*here, *cand.node.wp->spawn) <= kPointRadius)
                    matches.push_back({cand.node, *here});
            }
            if (matches.size() == 1) {
                std::wstring err;
                if (!store.create(name, *matches[0].node.area, *matches[0].node.wp, matches[0].origin, typeId,
                                  outRoute, err))
                    return {RouteOutcome::navigationError, err};
                return {RouteOutcome::completed, L""};
            }
        }

        map::Position pos;
        std::wstring posErr;
        if (!host_.getPlayerPosition(pos, posErr))
            return {RouteOutcome::navigationError, L"无法读取当前位置。请返回游戏主界面，站到起始传送点旁后重试。"};

        std::vector<NodeRef> nearby;
        for (const auto& n : nodes) {
            if (n.area->id == pos.area && map::distance(pos.world, *n.wp->spawn) <= kPointRadius)
                nearby.push_back(n);
        }
        if (nearby.size() != 1)
            return {RouteOutcome::navigationError, L"请站到一个已解锁的传送点旁，再新建路线。"};

        std::wstring err;
        if (!store.create(name, *nearby[0].area, *nearby[0].wp, pos.world, typeId, outRoute, err))
            return {RouteOutcome::navigationError, err};
        return {RouteOutcome::completed, L""};
    } catch (const ErrorSignal& e) {
        return {e.outcome, e.message};
    }
}

RouteResult RouteEngine::editSegment(const Route& route, std::size_t index, const RouteStore& store,
                                     RecordingControl& control, Route& outRoute, std::size_t subroute) {
    try {
        ScopeReset scope(*this, &control, false);
        const auto& catalog = host_.mapCatalog();
        std::vector<SubRoute> fb;
        const auto& subs = route.effectiveSubroutes(fb);
        if (subroute >= subs.size())
            return {RouteOutcome::navigationError, L"子路线索引超出范围。"};
        const auto& sub = subs[subroute];
        const auto* area = catalog.area(sub.areaId);
        if (!area)
            return {RouteOutcome::navigationError, L"找不到路线对应的地图区域。"};
        const map::XY origin = sub.start(index);
        auto locator = host_.createLocator(*area, origin);
        if (!locator)
            return {RouteOutcome::navigationError, L"未能加载地图小图定位器。"};

        RouteRecorder recorder;
        double lastFix = host_.activeTimeSec();
        std::optional<map::XY> lastPosition;
        bool jumpDown = host_.sampleRecordingKeys().spaceDown;
        std::optional<LandingCheck> landing;
        std::shared_ptr<void> landingPrevScenery;
        std::optional<double> savingSince;

        for (;;) {
            checkCancel();
            const bool final = control.save.load();
            if (savingSince.has_value() && host_.activeTimeSec() - *savingSince > 8.0)
                return {RouteOutcome::navigationError, L"无法确认位置或骑乘状态，请重新录制这一段。"};
            const bool first = recorder.path().empty();
            FrameBuffer frame;
            if (first || (final && !savingSince.has_value())) {
                frame = manualFrame();
                if (final)
                    savingSince = host_.activeTimeSec();
            } else {
                bool transientWait = false;
                if (!host_.captureRecordingFrame(frame, transientWait)) {
                    if (transientWait) {
                        host_.sleepSec(0.08);
                        continue;
                    }
                    return {RouteOutcome::navigationError, L"未能获取游戏画面，请重试。"};
                }
                inspectFrame(frame);
            }
            const double captured = host_.activeTimeSec();
            const RecordingKeys keys = host_.sampleRecordingKeys();
            const auto position = locator->locate(frame, first ? 42 : 24);
            if (first && (!position.has_value() || !sub.canStart(index, *position, catalog)))
                return {RouteOutcome::navigationError, L"请前往所选路段的起点，并确认小地图地形可见。"};
            const auto riding = position.has_value() ? host_.ocrRiding(frame) : std::nullopt;
            const double now = host_.activeTimeSec();
            if (!position.has_value() || !riding.has_value()) {
                if (first || final || now - lastFix > 4.0)
                    return {RouteOutcome::navigationError, L"无法确认位置或骑乘状态，请重新录制这一段。"};
                continue;
            }
            if (!first && now - lastFix > 1.6 && lastPosition.has_value() && map::distance(*lastPosition, *position) > 5.0)
                return {RouteOutcome::navigationError, L"定位中断期间发生了位移，请重新录制这一段。"};
            lastFix = now;
            lastPosition = *position;
            const bool jump = !(*riding) && !jumpDown && (keys.spacePressedEdge || keys.spaceDown);
            jumpDown = keys.spaceDown;
            if (*riding) {
                landing.reset();
                landingPrevScenery.reset();
                const int lift = static_cast<int>(keys.spaceDown) - static_cast<int>(keys.ctrlDown);
                std::vector<unsigned char> sceneJpeg;
                if (!host_.extractSceneJpeg(frame, sceneJpeg))
                    return {RouteOutcome::navigationError, L"未能编码飞行场景图像。"};
                recorder.observe(
                    *position, true, false, sceneJpeg,
                    [&](const std::vector<unsigned char>& a, const std::vector<unsigned char>& b) -> std::optional<double> {
                        auto sa = host_.decodeScenery(a);
                        auto sb = host_.decodeScenery(b);
                        if (!sa || !sb)
                            return std::nullopt;
                        const auto m = host_.matchScenery(sa, sb);
                        return m ? std::optional<double>{m->parallax} : std::nullopt;
                    },
                    final, lift, keys.wasdDown, captured);
            } else {
                if (!first && recorder.path().back().flying) {
                    landing.emplace();
                    landingPrevScenery = host_.captureScenery(frame);
                }
                if (landing.has_value()) {
                    auto cur = host_.captureScenery(frame);
                    bool hasMatch = false;
                    double parallax = 999.0;
                    if (landingPrevScenery && cur) {
                        if (const auto m = host_.matchScenery(landingPrevScenery, cur)) {
                            hasMatch = true;
                            parallax = m->parallax;
                        }
                    }
                    landingPrevScenery = std::move(cur);
                    if (landing->update(hasMatch, parallax, now)) {
                        landing.reset();
                        landingPrevScenery.reset();
                    }
                }
                recorder.observe(*position, false, jump, {}, {}, final, 0, false, captured);
            }
            if (first)
                host_.onRecordingState(L"recording", L"录制中，到达下一点后停稳，点击「结束并保存」。");
            if (final && !landing.has_value()) {
                bool movedFromStart = false;
                const map::XY p0 = recorder.path().front().xz;
                for (const auto& p : recorder.path()) {
                    if (map::distance(p.xz, p0) > 1.15) {
                        movedFromStart = true;
                        break;
                    }
                }
                if (!movedFromStart) {
                    control.save.store(false);
                    savingSince.reset();
                    host_.onRecordingState(L"recording", L"尚未离开起点，请移动到下一点后再保存。");
                } else {
                    const auto finished = recorder.finish();
                    checkCancel();
                    std::wstring err;
                    const auto res = store.saveSegment(route, index, finished, catalog, outRoute, err, nullptr, subroute);
                    if (res == RouteStore::SaveSegmentResult::disconnected)
                        return {RouteOutcome::navigationError, L"新终点离下一段起点太远，已保留原路段。请在下一段起点附近结束录制。"};
                    if (res != RouteStore::SaveSegmentResult::ok)
                        return {RouteOutcome::navigationError, err};
                    return {RouteOutcome::completed, L""};
                }
            }
            host_.sleepSec(0.045);
        }
    } catch (const ErrorSignal& e) {
        return {e.outcome, e.message};
    }
}

RouteResult RouteEngine::previewSegment(const Route& route, std::size_t index, RecordingControl& control,
                                        std::size_t subroute) {
    try {
        ScopeReset scope(*this, &control, false);
        std::vector<Pose> segment;
        std::wstring err;
        if (!route.loadSegment(index, host_.mapCatalog(), segment, err, subroute))
            return {RouteOutcome::navigationError, err};
        manualFrame();
        replaySegment(route, index, segment, nullptr, {}, subroute);
        return {RouteOutcome::completed, L""};
    } catch (const ErrorSignal& e) {
        return {e.outcome, e.message};
    }
}

RouteResult RouteEngine::runRoute(const Route& route, bool retryBlocked) {
    const bool isShiny = (route.typeId == kRouteTypeShiny);
    if (!isShiny && route.typeId != kRouteTypeWalk)
        return {RouteOutcome::navigationError, L"暂不支持此路线类型（" + route.typeId + L"）"};

    std::vector<SubRoute> fb;
    const auto& subs = route.effectiveSubroutes(fb);
    if (subs.empty())
        return {RouteOutcome::navigationError, L"请先录制至少一个途径点。"};

    std::vector<std::vector<std::vector<Pose>>> subSegments;
    subSegments.reserve(subs.size());
    std::size_t totalSegments = 0;
    for (std::size_t si = 0; si < subs.size(); ++si) {
        if (subs[si].points.empty())
            return {RouteOutcome::navigationError, L"请先录制至少一个途径点。"};
        std::vector<std::vector<Pose>> segs;
        segs.reserve(subs[si].points.size());
        for (std::size_t li = 0; li < subs[si].points.size(); ++li) {
            std::vector<Pose> seg;
            std::wstring err;
            if (!subs[si].loadSegment(li, host_.mapCatalog(), seg, err))
                return {RouteOutcome::navigationError, err};
            segs.push_back(std::move(seg));
            ++totalSegments;
        }
        subSegments.push_back(std::move(segs));
    }

    ScopeReset scope(*this, nullptr, isShiny);
    bossProgress_.reset();
    std::set<std::size_t> retriedBlocked;

    for (;;) {
        checkCancel();
        std::optional<std::size_t> movingSegment;
        try {
            std::size_t globalIdx = 0;
            for (std::size_t si = 0; si < subs.size(); ++si) {
                const auto& sub = subs[si];
                RouteOutcome tpErrKind = RouteOutcome::navigationError;
                std::wstring tpErr;
                if (!host_.teleportTo(sub.areaId, sub.waypointId, tpErrKind, tpErr)) {
                    if (tpErrKind == RouteOutcome::navigationError) {
                        std::wstring hudErr;
                        if (!host_.returnMapHud(hudErr))
                            throw ErrorSignal{tpErrKind, tpErr};
                    } else {
                        throw ErrorSignal{tpErrKind, tpErr};
                    }
                }

                bool rejoinNext = false;
                for (std::size_t li = 0; li < subSegments[si].size(); ++li, ++globalIdx) {
                    movingSegment = globalIdx;
                    host_.onProgressInfo(RouteHost::ProgressKind::waypoint,
                                         std::to_wstring(globalIdx + 1) + L"/" + std::to_wstring(totalSegments));
                    if (rejoinNext)
                        rejoinSegment(route, li, subSegments[si][li], si);
                    else
                        replaySegment(route, li, subSegments[si][li], nullptr, {}, si);
                    movingSegment.reset();
                    rejoinNext = isShiny ? clearSite() : false;
                }
            }
            return {RouteOutcome::completed, L""};
        } catch (const ErrorSignal& exc) {
            if (exc.outcome == RouteOutcome::cancelled || exc.outcome == RouteOutcome::shinyPaused)
                return {exc.outcome, exc.message};
            bool shouldRetry = false;
            if (isShiny) {
                if (exc.outcome != RouteOutcome::mapLocked && exc.outcome != RouteOutcome::waypointLocked &&
                    exc.outcome != RouteOutcome::combatTeamError && host_.canDrive()) {
                    host_.setHeldKeys(kKeyNone);
                    bossProgress_.reset();
                    host_.sleepSec(0.2);
                    shouldRetry = host_.canDrive() && !host_.isCancelled();
                }
            } else if (retryBlocked && exc.outcome == RouteOutcome::blocked && movingSegment.has_value() &&
                       !retriedBlocked.count(*movingSegment) && host_.canDrive()) {
                retriedBlocked.insert(*movingSegment);
                shouldRetry = true;
            }
            if (!shouldRetry)
                return {exc.outcome, exc.message};
        }
    }
}

std::vector<std::wstring> RouteEngine::routeChoices(const RouteStore& store, const map::Catalog& catalog) {
    std::vector<std::wstring> out;
    for (const auto& key : store.folders()) {
        Route r;
        std::wstring err;
        if (store.load(key, catalog, r, err) && !r.points.empty() && isSupportedRouteType(r.typeId))
            out.push_back(key);
    }
    return out;
}

RouteResult RouteEngine::runQueue(const RouteStore& store, const std::vector<std::wstring>& queue, bool repeat,
                                  std::wstring_view singleRouteKey) {
    const std::vector<std::wstring> effective =
        singleRouteKey.empty() ? queue : std::vector<std::wstring>{std::wstring(singleRouteKey)};
    const bool effectiveRepeat = singleRouteKey.empty() && repeat;
    if (effective.empty())
        return {RouteOutcome::navigationError, L"请先在路线管理中录制路线，再选择路线。"};
    for (std::size_t i = 0; i < effective.size(); ++i) {
        if (effective[i].empty() || !RouteStore::validRouteKey(effective[i]))
            return {RouteOutcome::navigationError,
                    L"请为队列第 " + std::to_wstring(i + 1) + L" 项选择路线。"};
    }

    for (std::size_t cycle = 1;; ++cycle) {
        for (std::size_t pos = 0; pos < effective.size(); ++pos) {
            if (host_.isCancelled())
                return {RouteOutcome::cancelled, L"已取消。"};
            while (host_.isPaused()) {
                if (host_.isCancelled())
                    return {RouteOutcome::cancelled, L"已取消。"};
                host_.sleepSec(0.1);
            }
            Route route;
            std::wstring err;
            if (!store.load(effective[pos], host_.mapCatalog(), route, err)) {
                return {RouteOutcome::navigationError,
                        L"无法加载队列第 " + std::to_wstring(pos + 1) + L" 项「" + effective[pos] + L"」。" + err};
            }
            host_.onProgressInfo(RouteHost::ProgressKind::cycle, std::to_wstring(cycle));
            host_.onProgressInfo(RouteHost::ProgressKind::route,
                                 std::to_wstring(pos + 1) + L"/" + std::to_wstring(effective.size()) +
                                     L" · " + route.name);
            const RouteResult res = runRoute(route);
            if (!res.ok())
                return res;
        }
        if (!effectiveRepeat)
            return {RouteOutcome::completed, L""};
    }
}

} // namespace lite::route
