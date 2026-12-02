#include "player.h"

#include <opencv2/core.hpp>
#include <algorithm>
#include <cmath>
#include <numeric>

namespace lite::jenga {
namespace {
constexpr double pi = 3.14159265358979323846, omega = 1.6, towerOmega = pi / 2, maxDelay = 0.4;
using Vec = cv::Vec3d;
using Data = std::vector<double>;

double quantile(Data v, double q) {
    if (v.empty()) return std::numeric_limits<double>::quiet_NaN();
    std::sort(v.begin(), v.end());
    const double index = q * (v.size() - 1);
    const auto lower = static_cast<std::size_t>(index), upper = std::min(lower + 1, v.size() - 1);
    return v[lower] + (index - lower) * (v[upper] - v[lower]);
}

template <class F> Data collect(const std::vector<Sample>& points, F function) {
    Data values;
    values.reserve(points.size());
    for (const auto& p : points)
        values.push_back(function(p));
    return values;
}

double value(Vec v, double freq, double time) {
    return v[0] + v[1] * std::sin(freq * time) + v[2] * std::cos(freq * time);
}

double velocity(Vec v, double freq, double time) {
    return freq * (v[1] * std::cos(freq * time) - v[2] * std::sin(freq * time));
}

cv::Mat designFor(const Data& times, double freq) {
    cv::Mat design(static_cast<int>(times.size()), 3, CV_64F);
    for (int i = 0; i < design.rows; ++i) {
        auto* row = design.ptr<double>(i);
        row[0] = 1;
        row[1] = std::sin(freq * times[i]);
        row[2] = std::cos(freq * times[i]);
    }
    return design;
}

Vec fit(const cv::Mat& design, const Data& values) {
    cv::Mat coefficients;
    cv::solve(design, cv::Mat(values), coefficients, cv::DECOMP_SVD);
    return {coefficients.at<double>(0), coefficients.at<double>(1), coefficients.at<double>(2)};
}

struct Harmonic {
    Vec coeff;
    double error;
};
Harmonic harmonic(const std::vector<Sample>& points, int column, double frequency) {
    auto times = collect(points, [&](const Sample& p) { return p[0] - points.back()[0]; });
    auto values = collect(points, [&](const Sample& p) { return p[column]; });
    const auto design = designFor(times, frequency);
    auto coeff = fit(design, values);
    Data residual(values.size());
    for (unsigned repeat = 0;; ++repeat) {
        for (std::size_t i = 0; i < times.size(); ++i)
            residual[i] = std::abs(value(coeff, frequency, times[i]) - values[i]);
        if (repeat == 3) break;
        cv::Mat weighted = design.clone();
        Data target = values;
        for (int i = 0; i < weighted.rows; ++i) {
            const double weight = std::min(1.0, 3 / std::max(residual[i], 0.1));
            for (int j = 0; j < 3; ++j)
                weighted.at<double>(i, j) *= weight;
            target[i] *= weight;
        }
        coeff = fit(weighted, target);
    }
    return {coeff, quantile(std::move(residual), 0.9)};
}

double wrapped(double angle) {
    double value = std::fmod(angle + pi, 2 * pi);
    if (value < 0) value += 2 * pi;
    return value - pi;
}

struct Orbit {
    Data phases;
    double center, amplitude;
};
Orbit fitOrbit(const std::vector<Sample>& rows, std::optional<std::pair<double, double>> known) {
    auto times = collect(rows, [&](const Sample& p) { return p[0] - rows.front()[0]; });
    auto xs = collect(rows, [](const Sample& p) { return p[5]; });
    const auto design = designFor(times, omega);
    const Vec coeff = fit(design, xs);
    double center = coeff[0], amplitude = std::hypot(coeff[1], coeff[2]);
    double initial = std::atan2(coeff[2], coeff[1]);
    if (known) {
        center = known->first;
        amplitude = known->second;
        // Evaluate the same 1024 phase candidates as the upstream grid. The
        // squared-error polynomial avoids rebuilding the complete N x 1024 matrix.
        double ss = 0, cc = 0, sc = 0, sr = 0, cr = 0;
        for (int i = 0; i < design.rows; ++i) {
            const double s = amplitude * design.at<double>(i, 1), c = amplitude * design.at<double>(i, 2);
            const double residual = center - xs[i];
            ss += s * s;
            cc += c * c;
            sc += s * c;
            sr += s * residual;
            cr += c * residual;
        }
        double best = std::numeric_limits<double>::infinity();
        for (int i = 0; i < 1024; ++i) {
            const double phase = -pi + 2 * pi * i / 1024, a = std::cos(phase), b = std::sin(phase);
            const double cost = ss * a * a + cc * b * b + 2 * (sc * a * b + sr * a + cr * b);
            if (cost < best) {
                best = cost;
                initial = phase;
            }
        }
    }
    Data phases;
    for (double time : times)
        phases.push_back(omega * time + initial);
    for (int pass = 0; pass < 6; ++pass) {
        for (std::size_t i = 0; i < phases.size(); ++i) {
            const double first = std::asin(std::clamp((xs[i] - center) / std::max(amplitude, 1e-6), -1.0, 1.0));
            const double a = wrapped(first - phases[i]), b = wrapped(pi - first - phases[i]);
            phases[i] += std::clamp(std::abs(a) <= std::abs(b) ? a : b, -0.45, 0.45);
            for (int n = 0; n < 2; ++n) {
                const double dx = center + amplitude * std::sin(phases[i]) - xs[i];
                const double vx = amplitude * std::cos(phases[i]);
                phases[i] -= std::clamp(dx * vx / std::max(vx * vx, 1e-6), -0.01, 0.01);
            }
        }
        if (!known) {
            cv::Mat simple(static_cast<int>(phases.size()), 2, CV_64F), coeff2;
            for (int i = 0; i < simple.rows; ++i) {
                simple.at<double>(i, 0) = 1;
                simple.at<double>(i, 1) = std::sin(phases[i]);
            }
            cv::solve(simple, cv::Mat(xs), coeff2, cv::DECOMP_SVD);
            center = coeff2.at<double>(0);
            amplitude = coeff2.at<double>(1);
        }
    }
    return {std::move(phases), center, amplitude};
}

template <class F> double crossing(F offset, double left, double right) {
    for (int n = 0; n < 15; ++n) {
        const double mid = (left + right) / 2;
        if (offset(left) * offset(mid) <= 0)
            right = mid;
        else
            left = mid;
    }
    return (left + right) / 2;
}
} // namespace

void Player::released(double now, Piece piece) {
    releasedAt_ = now;
    releasedPiece_ = piece;
    missingSince_.reset();
    sawAbsence_ = confirmed_ = false;
    history_.clear();
}

double Player::goodMargin(Kind carried, Kind tower, double scale) {
    const Vec faces[]{{.36, .40, 0}, {.40, .43, -.01}, {.40, .42, -.041}, {.36, .40, -.01}};
    const auto a = faces[static_cast<unsigned>(carried)], b = faces[static_cast<unsigned>(tower)];
    const double separation = carried != Kind::unknown && tower != Kind::unknown ? std::abs(a[2] - b[2]) : .045;
    const double depth = std::min({a[1], b[1], (a[1] + b[1]) / 2 - separation});
    const double required = .5 * std::min(a[0] * a[1], b[0] * b[1]) / depth;
    return std::max(0.0, (a[0] + b[0]) / 2 - required) * scale * .98;
}

double Player::fallTime(double gap, double scale) {
    constexpr double step = 1. / 30, gravity = 49.05, terminal = 10;
    const double distance = std::max(0.0, gap / scale);
    const double n = std::floor(terminal / (gravity * step));
    const double accelerated = gravity * step * step * n * (n + 1) / 2;
    if (distance >= accelerated) return n * step + (distance - accelerated) / terminal;
    const double steps = std::max(1.0, std::ceil((std::sqrt(1 + 8 * distance / (gravity * step * step)) - 1) / 2));
    const double before = gravity * step * step * (steps - 1) * steps / 2;
    return (steps - 1) * step + (distance - before) / (gravity * steps * step);
}

std::optional<Prediction> Player::update(const Observation* observation, double observed, double now,
                                         double inputLead) {
    const double age = now - observed;
    if (observed <= lastSeen_ || !(age >= 0 && age <= .18)) return {};
    lastSeen_ = observed;
    if (!observation) {
        if (!missingSince_) missingSince_ = observed;
        if (observed - *missingSince_ >= .12) sawAbsence_ = true;
        return {};
    }
    const auto [carried, tower, bird] = *observation;
    missingSince_.reset();
    if (releasedAt_) {
        if (now - *releasedAt_ < .8) return {};
        if (!sawAbsence_ && !confirmed_ && std::abs(carried.x - releasedPiece_.x) < std::max(120.0, carried.width))
            return {};
        releasedAt_.reset();
        history_.clear();
    }
    if (!history_.empty()) {
        const auto& last = history_.back();
        const bool jump = std::abs(tower.top - last[4]) > 35 && std::abs(tower.bottom - last[7]) > 35;
        if (observed - last[0] > 2 * pi / omega || jump) history_.clear();
    }
    history_.push_back({observed, carried.x, carried.bottom, tower.x, tower.top, bird.x, bird.bottom, tower.bottom});
    auto retained =
        std::find_if(history_.begin(), history_.end(), [&](const Sample& p) { return observed - p[0] < 6.; });
    history_.erase(history_.begin(), retained);
    const double span = history_.back()[0] - history_.front()[0];
    const bool shortArc = span < 2;
    if (history_.size() < (shortArc ? 6u : 12u) || span < .6 || (shortArc && !orbit_)) return {};
    auto extrema = std::minmax_element(history_.begin(), history_.end(),
                                       [](const Sample& a, const Sample& b) { return a[5] < b[5]; });
    if ((*extrema.second)[5] - (*extrema.first)[5] < 100) return {};
    const double xOffset = quantile(collect(history_, [](const Sample& p) { return p[1] - p[5]; }), .5);
    auto orbit = fitOrbit(history_, shortArc ? orbit_ : std::nullopt);
    const double center = orbit.center, amplitude = orbit.amplitude, vertical = amplitude * .32;
    const double phase = orbit.phases.back();
    Data offsets;
    for (std::size_t i = 0; i < history_.size(); ++i)
        offsets.push_back(history_[i][2] + vertical * std::sin(2 * orbit.phases[i]));
    const double medianOffset = quantile(offsets, .5);
    if (std::abs(offsets.back() - medianOffset) > 25) return {};
    std::vector<Sample> points;
    Data phases, consistentOffsets;
    for (std::size_t i = 0; i < history_.size(); ++i)
        if (std::abs(offsets[i] - medianOffset) <= 25) {
            points.push_back(history_[i]);
            phases.push_back(orbit.phases[i]);
            consistentOffsets.push_back(offsets[i]);
        }
    if (points.size() < 6 || double(points.size()) / history_.size() < .6) return {};
    const double cy = quantile(std::move(consistentOffsets), .5);
    Data dx, dy, jitter;
    auto phasePoints = points;
    for (std::size_t i = 0; i < points.size(); ++i) {
        phasePoints[i][0] = (phases[i] - phase) / omega;
        dx.push_back(std::abs(center + amplitude * std::sin(phases[i]) - points[i][5]));
        dy.push_back(std::abs(cy - vertical * std::sin(2 * phases[i]) - points[i][2]));
        if (i) jitter.push_back(std::abs(phases[i] - phases[i - 1] - omega * (points[i][0] - points[i - 1][0])));
    }
    const double errorX = quantile(dx, .9), errorY = quantile(dy, .9);
    const Vec geometricBird{center, amplitude * std::cos(phase), amplitude * std::sin(phase)};
    Vec birdX = geometricBird;
    birdX[0] += xOffset;
    const Vec birdY{cy, -vertical * std::cos(2 * phase), -vertical * std::sin(2 * phase)};
    double offsetError =
        quantile(collect(points, [&](const Sample& p) { return std::abs(p[1] - p[5] - xOffset); }), .7);
    if (!shortArc) {
        auto attachments = phasePoints;
        for (auto& p : attachments)
            p[1] -= p[5];
        const auto fitAttachment = harmonic(attachments, 1, omega);
        if (std::hypot(fitAttachment.coeff[1], fitAttachment.coeff[2]) <= .15 * amplitude / 1.25 &&
            fitAttachment.error < offsetError) {
            birdX = geometricBird + fitAttachment.coeff;
            offsetError = fitAttachment.error;
        }
    }
    offsetError = std::max(offsetError, 2 * std::abs(carried.x - value(birdX, omega, 0)));
    const auto geometricReceiver = harmonic(phasePoints, 3, towerOmega);
    const auto receiver = harmonic(points, 3, towerOmega);
    const auto towerX = receiver.coeff;
    const double scale = amplitude / 1.25;
    if (!(scale > 150 && scale < 300) || std::max(errorX, receiver.error) > 5 ||
        errorY > (carried.bottom - carried.top) / 4)
        return {};
    if (!shortArc) orbit_ = std::pair{center, amplitude};

    const double nativeHeight = tower.kind == Kind::monkey ? .755 : tower.kind == Kind::owl ? .679 : 0;
    const double heldHeight = (carried.bottom - carried.top) / scale,
                 towerHeight = (tower.bottom - tower.top) / scale;
    const bool complete = carried.kind == Kind::rabbit ? (heldHeight >= .84 && heldHeight <= .98)
                                                       : (heldHeight >= .73 && heldHeight <= .78);
    const bool measured = (!shortArc || span >= .8) && nativeHeight && towerHeight <= .86 &&
                          towerHeight >= (tower.kind == Kind::owl ? .62 : .70) && complete &&
                          std::min(carried.confidence, tower.confidence) >= .75 && errorY <= .04 * scale &&
                          offsetError <= .03 * scale;
    const double clockStep = measured ? 0 : 1. / 60;
    const double contactTop = measured ? tower.bottom - nativeHeight * scale : tower.top;
    const double foot =
        measured ? (carried.kind == Kind::monkey || carried.kind == Kind::rabbit ? .005 : .009) * scale : 0;
    auto landing = [&](double delay) {
        const double release = age + inputLead + delay;
        const double bottom = value(birdY, 2 * omega, release);
        const double flight = std::max(0., fallTime(contactTop - bottom + foot, scale) + clockStep);
        const double x = value(birdX, omega, release) + velocity(birdX, omega, release) * flight;
        return std::pair{x - value(towerX, towerOmega, release + flight + clockStep), flight};
    };
    auto nominal = [&](double delay) { return landing(delay).first; };
    Data grid;
    for (int i = 0; i <= 16; ++i)
        grid.push_back(maxDelay * i / 16);
    double delay;
    if (nominal(0) * nominal(maxDelay) < 0)
        delay = crossing(nominal, 0, maxDelay);
    else
        delay = *std::min_element(grid.begin(), grid.end(),
                                  [&](double a, double b) { return std::abs(nominal(a)) < std::abs(nominal(b)); });
    const double phaseJitter = quantile(jitter, .9) / omega;
    const double timing = std::max({1. / 60, inputLead - 1. / 30, phaseJitter / 2});
    const double impact = std::min(10., 49.05 * landing(delay).second);
    const double anchorReserve = (measured ? .01 : .08) / std::max(1., impact);
    const double contactReserve = measured ? std::max(1. / 60, .15 / std::max(1., impact)) : 1. / 60;
    const double flightUncertainty = std::max(contactReserve + anchorReserve, phaseJitter / 2);
    const double early =
        measured ? anchorReserve + std::max(0., phaseJitter / 2 - contactReserve) : flightUncertainty;
    auto bound = [&](double d) {
        double largest = 0;
        for (double releaseError : {-timing, 0., timing}) {
            const double release = age + inputLead + d + releaseError;
            const double bottom = value(birdY, 2 * omega, release);
            const double fall = fallTime(contactTop - bottom + foot, scale) + clockStep;
            const double x = value(birdX, omega, release), speed = velocity(birdX, omega, release);
            for (double flightError : {-early, 0., flightUncertainty}) {
                const double flight = std::max(0., fall + flightError);
                const double falling = x + speed * flight;
                for (double tick : {-clockStep, 0., clockStep})
                    largest = std::max(
                        largest, std::abs(falling - value(towerX, towerOmega, release + flight + clockStep + tick)));
            }
        }
        return largest;
    };
    Data candidates{delay};
    candidates.insert(candidates.end(), grid.begin(), grid.end());
    delay = *std::min_element(candidates.begin(), candidates.end(),
                              [&](double a, double b) { return bound(a) < bound(b); });
    double left = std::max(0., delay - maxDelay / 16), right = std::min(maxDelay, delay + maxDelay / 16);
    for (int i = 0; i < 8; ++i) {
        const double a = (2 * left + right) / 3, b = (left + 2 * right) / 3;
        if (bound(a) < bound(b))
            right = b;
        else
            left = a;
    }
    const double refined = (left + right) / 2;
    if (bound(refined) < bound(delay)) delay = refined;
    const double reserve = shortArc && !measured ? 22 * std::clamp((2 - span) / .8, 0., 1.) : 0;
    cv::Mat inverse;
    if (shortArc) {
        auto relative = collect(points, [&](const Sample& p) { return p[0] - observed; });
        cv::invert(designFor(relative, towerOmega), inverse, cv::DECOMP_SVD);
    }
    std::vector<Sample> recent;
    for (const auto& p : points)
        if (p[0] > observed - 3.5) recent.push_back(p);
    const auto timedBird = harmonic(recent, 5, omega).coeff;
    auto candidateError = [&](double d) {
        const double release = age + inputLead + d, flight = landing(d).second,
                     contact = release + flight + clockStep;
        const double receiverClock =
            geometricReceiver.error <= 5
                ? std::abs(value(towerX, towerOmega, contact) - value(geometricReceiver.coeff, towerOmega, contact))
                : 0;
        const double birdClock = std::abs(value(geometricBird, omega, release) - value(timedBird, omega, release));
        if (receiverClock > 8 || birdClock > 6) return std::numeric_limits<double>::infinity();
        double fits = 2 * (errorX + receiver.error);
        if (!inverse.empty()) {
            const double s = std::sin(towerOmega * contact), c = std::cos(towerOmega * contact);
            double projection = 0;
            for (int i = 0; i < inverse.cols; ++i)
                projection +=
                    std::abs(inverse.at<double>(0, i) + s * inverse.at<double>(1, i) + c * inverse.at<double>(2, i));
            fits = 2 * errorX + std::max(2 * receiver.error, std::max(1., receiver.error) * projection);
        }
        const double speed = std::min(10 * scale, 49.05 * scale * flight);
        const double relative = velocity(birdX, omega, release) - velocity(towerX, towerOmega, contact);
        return bound(d) + std::max(reserve, fits) + offsetError + errorY * std::abs(relative) / std::max(1., speed);
    };
    const double displacement = center - towerX[0];
    const double correction = std::copysign(std::max(0., std::abs(displacement) - .025 * scale), displacement);
    const double desired = std::clamp(.65 * correction, -.055 * scale, .055 * scale);
    auto corrected = [&](double d) { return nominal(d) - desired; };
    if (corrected(0) * corrected(maxDelay) < 0) candidates.push_back(crossing(corrected, 0, maxDelay));
    candidates.push_back(delay);
    const double margin = goodMargin(carried.kind, tower.kind, scale);
    std::optional<Prediction> best;
    for (double d : candidates) {
        const double error = candidateError(d);
        if (error > margin) continue;
        if (!best || d < best->delay || (d == best->delay && error < best->error)) {
            const auto [offset, flight] = landing(d);
            best = Prediction{d, scale, flight, error, margin, offset};
        }
    }
    return best;
}
} // namespace lite::jenga
