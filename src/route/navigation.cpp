#include "navigation.h"
#include "../vision_color.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <vector>

namespace lite::route {

double turnBearing(double dx, double dz) { return std::atan2(dx, dz) * (180.0 / color::pi); }

double normalizeAngle(double deg) {
    double v = std::fmod(deg + 180.0, 360.0);
    if (v < 0.0)
        v += 360.0;
    return v - 180.0;
}

RecordedLine::RecordedLine(std::vector<Pose> poses) : poses_(std::move(poses)) {
    lengths_.reserve(poses_.size());
    lengths_.push_back(0.0);
    for (std::size_t i = 1; i < poses_.size(); ++i)
        lengths_.push_back(lengths_.back() + map::distance(poses_[i - 1].xz, poses_[i].xz));
}

std::pair<std::size_t, double> RecordedLine::sample(double distance) const {
    if (poses_.size() < 2)
        return {0, 0.0};
    const auto it = std::upper_bound(lengths_.begin(), lengths_.end(), distance);
    const std::size_t pos = static_cast<std::size_t>(it - lengths_.begin());
    const std::size_t edge = std::min(poses_.size() - 2, pos > 0 ? pos - 1 : std::size_t{0});
    const double length = lengths_[edge + 1] - lengths_[edge];
    const double t = length > 0.0 ? std::min(1.0, std::max(0.0, (distance - lengths_[edge]) / length)) : 1.0;
    return {edge, t};
}

void RecordedLine::joinAfterMountChange(map::XY position) {
    if (poses_.size() < 2)
        return;
    joinAhead(position, lengths_[edge_] + 12.0, 1.8);
}

void RecordedLine::joinAhead(map::XY position, double end, double tolerance) {
    if (poses_.size() < 2)
        return;
    const std::size_t first = edge_;
    const double firstAxisX = poses_[first + 1].xz.x - poses_[first].xz.x;
    const double firstAxisZ = poses_[first + 1].xz.y - poses_[first].xz.y;
    for (std::size_t i = first; i + 1 < poses_.size(); ++i) {
        if (lengths_[i] >= end || poses_[i].jump)
            break;
        const map::XY a = poses_[i].xz, b = poses_[i + 1].xz;
        const double axisX = b.x - a.x, axisZ = b.y - a.y;
        const double length = lengths_[i + 1] - lengths_[i];
        if (length == 0.0)
            continue;
        if (i > first) {
            const double priorX = a.x - poses_[i - 1].xz.x;
            const double priorZ = a.y - poses_[i - 1].xz.y;
            const double priorNorm = std::hypot(priorX, priorZ);
            if (priorX * axisX + priorZ * axisZ < 0.7 * priorNorm * length ||
                firstAxisX * axisX + firstAxisZ * axisZ < 0.0)
                break;
        }
        const double rawAlong = ((position.x - a.x) * axisX + (position.y - a.y) * axisZ) / length;
        const double along = std::clamp(rawAlong, 0.0, std::min(length, end - lengths_[i]));
        const map::XY closest{a.x + (along / length) * axisX, a.y + (along / length) * axisZ};
        const double separation = map::distance(position, closest);
        const double prog = lengths_[i] + along;
        if (separation < tolerance && prog >= progress_) {
            edge_ = i;
            progress_ = prog;
            tolerance = separation;
        }
    }
}

map::XY RecordedLine::steer(map::XY position, double lookahead) {
    if (poses_.empty())
        return position;
    if (poses_.size() == 1)
        return poses_[0].xz;
    for (;;) {
        const std::size_t i = edge_;
        const map::XY a = poses_[i].xz, b = poses_[i + 1].xz;
        const double axisX = b.x - a.x, axisZ = b.y - a.y;
        const double length = lengths_[i + 1] - lengths_[i];
        const double along = length != 0.0 ? ((position.x - a.x) * axisX + (position.y - a.y) * axisZ) / length : 0.0;
        const double near = map::distance(b, position);
        if (i + 2 < poses_.size()) {
            if (near <= 1.15 || (along >= length && near <= 3.2)) {
                edge_ = i + 1;
                progress_ = lengths_[i + 1];
                continue;
            }
            if (poses_[i].flying && along >= length && near <= lookahead + 3.2) {
                joinAhead(position, lengths_[i + 1] + lookahead, 3.2);
                if (edge_ > i)
                    continue;
            }
        }
        progress_ = std::max(progress_, lengths_[i] + std::clamp(along, 0.0, length));
        break;
    }
    double end = std::min(lengths_.back(), progress_ + lookahead);
    for (std::size_t j = edge_ + 1; j + 1 < poses_.size(); ++j) {
        if (lengths_[j] >= end)
            break;
        const double incX = poses_[j].xz.x - poses_[j - 1].xz.x;
        const double incZ = poses_[j].xz.y - poses_[j - 1].xz.y;
        const double outX = poses_[j + 1].xz.x - poses_[j].xz.x;
        const double outZ = poses_[j + 1].xz.y - poses_[j].xz.y;
        const double incNorm = std::hypot(incX, incZ);
        const double outNorm = std::hypot(outX, outZ);
        if (incX * outX + incZ * outZ < 0.72 * incNorm * outNorm) {
            end = lengths_[j];
            break;
        }
    }
    const auto [j, t] = sample(end);
    return {
        poses_[j].xz.x + t * (poses_[j + 1].xz.x - poses_[j].xz.x),
        poses_[j].xz.y + t * (poses_[j + 1].xz.y - poses_[j].xz.y),
    };
}

RouteSteering::RouteSteering(bool flying) : delay_(flying ? 0.50 : 0.17) {}

int RouteSteering::turn(double now, double dt, double heading, double bearing) {
    while (!recent_.empty() && now - recent_.front().first >= delay_ + 0.09)
        recent_.pop_front();
    double pending = 0.0;
    for (const auto& [sentAt, dx] : recent_)
        pending += static_cast<double>(dx) * std::min(1.0, (delay_ + 0.09 - (now - sentAt)) / 0.18);
    const double observedInput = static_cast<double>(total_) - pending;
    if (!reference_.has_value() || now - reference_->now >= 0.55) {
        if (reference_.has_value()) {
            const double counts = observedInput - reference_->input;
            if (std::abs(counts) > 45.0) {
                const double measured = normalizeAngle(heading - reference_->heading) / counts;
                if (measured >= 0.015 && measured <= 0.4)
                    gain_ = 0.8 * gain_ + 0.2 * measured;
            }
        }
        reference_ = Reference{now, heading, observedInput};
    }
    const double error = normalizeAngle(bearing - heading - pending * gain_);
    if (std::abs(error) <= 2.0)
        return 0;
    const double turnDeg = std::clamp(error * (1.0 - std::exp(-3.8 * dt)), -155.0 * dt, 155.0 * dt);
    return static_cast<int>(std::llround(turnDeg / gain_));
}

void RouteSteering::sent(double now, int dx) {
    total_ += dx;
    recent_.emplace_back(now, dx);
}

void RouteRecorder::observe(map::XY position, bool flying, bool jump, const std::vector<unsigned char>& sceneJpeg,
                            const ParallaxBetweenFn& parallaxFromLast, bool final, int lift, bool steering,
                            std::optional<double> now) {
    auto round2 = [](double v) { return std::round(v * 100.0) / 100.0; };
    Pose pose{{round2(position.x), round2(position.y)}, flying, jump, {}, lift, std::nullopt};
    if (!path_.empty()) {
        auto& prev = path_.back();
        if (prev.lift != 0 && lastTime_.has_value() && now.has_value())
            prev.liftSeconds = std::round(std::min(4.0, std::max(0.0, *now - *lastTime_)) * 1000.0) / 1000.0;
        if (prev.flying == flying && !jump && !(lift || prev.lift)) {
            const double travelled = map::distance(prev.xz, pose.xz);
            bool vertical = false;
            if (flying && !sceneJpeg.empty() && !lastSceneJpeg_.empty() && steering && parallaxFromLast) {
                const auto p = parallaxFromLast(lastSceneJpeg_, sceneJpeg);
                vertical = p.has_value() && *p > 1.5;
            }
            if (travelled < (flying ? 3.0 : 2.0) && !vertical && !(final && travelled > 0.0))
                return;
        }
    }
    if (flying) {
        pose.scene = sceneJpeg;
        lastSceneJpeg_ = sceneJpeg;
    } else {
        lastSceneJpeg_.clear();
    }
    path_.push_back(std::move(pose));
    lastTime_ = now;
}

std::vector<Pose> RouteRecorder::finish() const {
    if (path_.size() <= 2)
        return path_;
    std::vector<unsigned char> keep(path_.size(), 0);
    keep[0] = 1;
    keep[path_.size() - 1] = 1;
    for (std::size_t i = 0; i < path_.size(); ++i) {
        if (path_[i].flying || path_[i].jump) {
            if (i > 0)
                keep[i - 1] = 1;
            keep[i] = 1;
            if (i + 1 < path_.size())
                keep[i + 1] = 1;
        }
    }
    std::vector<std::pair<std::size_t, std::size_t>> spans;
    std::size_t prev = 0;
    for (std::size_t i = 1; i < keep.size(); ++i) {
        if (keep[i]) {
            spans.emplace_back(prev, i);
            prev = i;
        }
    }
    while (!spans.empty()) {
        const auto [a, b] = spans.back();
        spans.pop_back();
        if (b - a < 2)
            continue;
        const map::XY start = path_[a].xz;
        const double dx = path_[b].xz.x - start.x;
        const double dz = path_[b].xz.y - start.y;
        const double deltaSq = std::max(1e-6, dx * dx + dz * dz);
        const double deltaNorm = std::hypot(dx, dz);

        double maxAlong = 0.0;
        double worstErr = -1.0;
        std::size_t pivot = a + 1;
        for (std::size_t k = a + 1; k < b; ++k) {
            const double ox = path_[k].xz.x - start.x;
            const double oz = path_[k].xz.y - start.y;
            const double along = std::clamp((ox * dx + oz * dz) / deltaSq, 0.0, 1.0);
            const double errX = ox - along * dx;
            const double errZ = oz - along * dz;
            const double lateral = std::hypot(errX, errZ);
            maxAlong = std::max(maxAlong, along);
            const double backtrack = (maxAlong - along) * deltaNorm;
            const double err = std::max(lateral, backtrack);
            if (err > worstErr) {
                worstErr = err;
                pivot = k;
            }
        }
        if (worstErr > 0.85) {
            keep[pivot] = 1;
            spans.emplace_back(a, pivot);
            spans.emplace_back(pivot, b);
        }
    }
    std::vector<Pose> out;
    for (std::size_t i = 0; i < path_.size(); ++i)
        if (keep[i])
            out.push_back(path_[i]);
    return out;
}

std::vector<HoverSpan> findFlightHovers(const std::vector<Pose>& poses, const ParallaxBetweenFn& parallaxBetween) {
    std::vector<HoverSpan> spans;
    if (poses.empty() || !poses[0].flying)
        return spans;
    std::size_t i = 0;
    while (i + 1 < poses.size()) {
        std::size_t j = i;
        while (j + 1 < poses.size() && map::distance(poses[i].xz, poses[j + 1].xz) <= 0.45)
            ++j;
        if (j > i) {
            bool vertical = false;
            for (std::size_t k = i; k < j; ++k) {
                if (poses[k].liftSeconds.has_value() && *poses[k].liftSeconds > 0.0) {
                    vertical = true;
                    break;
                }
            }
            if (!vertical && (j - i + 1) >= 3) {
                for (std::size_t k = i; k <= j; ++k) {
                    if (poses[k].lift != 0) {
                        vertical = true;
                        break;
                    }
                }
            }
            const auto& first = poses[i].scene;
            const auto& last = poses[j].scene;
            if (!vertical && !first.empty() && !last.empty() && first != last && parallaxBetween) {
                const auto p = parallaxBetween(first, last);
                vertical = p.has_value() && *p > 1.5;
            }
            if (vertical) {
                while (j + 1 < poses.size() && poses[j].lift != 0 &&
                       map::distance(poses[i].xz, poses[j + 1].xz) <= 1.15)
                    ++j;
                spans.push_back({i, j});
            }
        }
        i = std::max(i + 1, j);
    }
    return spans;
}

bool LandingCheck::update(bool hasMatch, double parallax, double now) {
    hasPrevious_ = true;
    if (!hasMatch || parallax >= 1.0)
        stableSince_.reset();
    else if (!stableSince_.has_value())
        stableSince_ = now;
    return stableSince_.has_value() && (now - *stableSince_) >= 0.45;
}

void LandingCheck::reset() {
    hasPrevious_ = false;
    stableSince_.reset();
}

std::pair<int, int> FlightControl::inMotion(const Pose& pose, map::XY here, double now, const PitchFn& readPitch) {
    if (now < nextRead)
        return {lift, 0};
    nextRead = now + 0.20;
    int pitchDeg = 0;
    if (!pose.scene.empty() && map::distance(here, pose.xz) < 3.0 && readPitch) {
        if (const auto rawPitch = readPitch(pose.scene)) {
            const double p = -2.0 * (*rawPitch);
            if (std::abs(p) > 5.0)
                pitchDeg = static_cast<int>(std::llround(std::clamp(0.65 * p, -70.0, 70.0)));
        }
    }
    lift = pose.lift;
    return {pose.lift, pitchDeg};
}

void ShinyBossProgress::reset() {
    trackedFight_.reset();
    lastProgress_ = 0.0;
    nextBarCheck_ = 0.0;
    lowestHealth_.reset();
    previousHealth_.reset();
}

bool ShinyBossProgress::checkShouldReposition(double startedAt, double now, bool targetLocked,
                                              const std::function<std::optional<int>()>& readBossWidth) {
    if (!trackedFight_.has_value() || *trackedFight_ != startedAt) {
        trackedFight_ = startedAt;
        lastProgress_ = startedAt;
        nextBarCheck_ = now;
        lowestHealth_.reset();
        previousHealth_.reset();
    }
    if (now >= nextBarCheck_) {
        nextBarCheck_ = now + 1.0;
        const auto width = readBossWidth ? readBossWidth() : std::nullopt;
        if (width.has_value()) {
            const int previous = previousHealth_.value_or(*width);
            const int confirmed = std::max(*width, previous);
            previousHealth_ = *width;
            if (!lowestHealth_.has_value() ||
                std::min(*width, previous) - *lowestHealth_ > static_cast<double>(combat::kBossBarWidth) / 2.0) {
                lowestHealth_ = confirmed;
            } else if (confirmed <= *lowestHealth_ - 3) {
                lowestHealth_ = confirmed;
                lastProgress_ = now;
            }
        }
    }
    return (now - lastProgress_ >= kRepositionTimeoutSec) && targetLocked;
}

} // namespace lite::route
