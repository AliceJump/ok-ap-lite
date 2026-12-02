#include "rhythm_player.h"

#include <algorithm>
#include <cmath>

namespace lite::rhythm {
namespace {
constexpr double infinity = std::numeric_limits<double>::infinity();
constexpr double minHitInterval = 0.060;
constexpr double maxHitLateness = 0.100;

template<class T, class Predicate>
void discard(std::vector<T>& values, Predicate predicate) {
    values.erase(std::remove_if(values.begin(), values.end(), predicate), values.end());
}

double median(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    const auto i = values.size() / 2;
    return values.size() % 2 ? values[i] : (values[i - 1] + values[i]) * 0.5;
}
} // namespace

void Player::Track::observe(Note n, double at) {
    if (!history.empty() && at <= seen) return;
    if (n.head >= 1000) {
        votes.push_back(n.longNote);
        if (votes.size() > 3) votes.erase(votes.begin());
        if (votes.size() == 3) {
            const auto yes = std::count(votes.begin(), votes.end(), true);
            if (!isLong) isLong = yes >= 2;
            else if (!*isLong && yes == 3) isLong = true;
        }
    }
    if (n.longNote && (!n.clipped || n.tail < 1600)) {
        lengths.push_back({at, n.tail - n.head});
        discard(lengths, [at](Sample s) { return at - s.t > .6; });
        const double tolerance = std::max(8., speed * .020);
        std::size_t most = 0;
        double bestSpan = 0, bestCenter = 0;
        for (auto center : lengths) {
            std::size_t count = 0;
            double first = 0, last = 0;
            for (auto sample : lengths) if (std::abs(sample.x - center.x) < tolerance) {
                if (count == 0) first = sample.t;
                ++count;
                last = sample.t;
            }
            if (count > most || (count == most && last - first > bestSpan)) {
                most = count;
                bestSpan = last - first;
                bestCenter = center.x;
            }
        }
        if (most >= 3 && bestSpan >= .12) {
            std::vector<double> stable;
            for (auto s : lengths) if (std::abs(s.x - bestCenter) < tolerance) stable.push_back(s.x);
            const double size = median(std::move(stable));
            if (!length || size > *length || !n.clipped) length = size;
        }
    }
    if (isLong) {
        if (*isLong && !n.longNote) {
            n.tail = n.head + note.tail - note.head;
            n.clipped = note.clipped;
        }
        n.longNote = *isLong;
    }
    if (n.longNote && length) { n.tail = n.head + *length; n.clipped = false; }
    note = n;
    seen = modelTime = at;
    history.push_back({at,n.head});
    discard(history, [at](Sample s) { return at - s.t > .7; });
    fittedHead = n.head;
    if (history.size() < 3 || at - history.front().t < .08) return;
    double tMean = 0, xMean = 0;
    for (auto s : history) { tMean += s.t - at; xMean += s.x; }
    tMean /= history.size(); xMean /= history.size();
    double cov = 0, variance = 0;
    for (auto s : history) {
        const double dt = (s.t - at) - tMean;
        cov += dt * (s.x - xMean);
        variance += dt * dt;
    }
    const double v = -cov / variance;
    if (v > 75 && v < 4000) {
        speed = measuredSpeed = v;
        fittedHead = xMean + v * tMean;
        fitted = true;
    }
}

unsigned Player::heldAt(double now) const {
    unsigned mask{};
    for(const auto& hold:holds_) if(now<hold.releaseAt) mask|=hold.keys;
    return mask;
}
double Player::nextRelease(double now) const {
    double next=infinity;
    for(const auto& hold:holds_)if(now<hold.releaseAt)next=std::min(next,hold.releaseAt);
    return next;
}

double Player::nextDeadline(double lead) const {
    double next = infinity;
    for (const auto& track : tracks_) {
        if (track.hit || !track.fitted) continue;
        double due = std::max(track.judgeAt() - lead, lastHit_ + minHitInterval);
        for (const auto& hold : holds_)
            if (hold.color || (hold.keys & track.note.keys())) due = std::max(due, hold.releaseAt);
        next = std::min(next, due);
    }
    for (const auto& hold : holds_) next = std::min(next, hold.releaseAt);
    return next;
}

void Player::clampRelease(double lead) {
    double first = infinity;
    for (const auto& track : tracks_)
        if (!track.hit && track.fitted) first = std::min(first, track.judgeAt() - lead);
    for (auto& hold : holds_) if (hold.color) hold.releaseAt = std::min(hold.releaseAt, first - .045);
}

Input Player::update(const std::vector<Note>& notes, double now, double lead, double capturedAt) {
    discard(tracks_, [now](const Track& t) { return now - t.seen >= .8; });
    std::vector<double> predictions, residuals;
    const auto previousCount = tracks_.size();
    std::vector<bool> observed(previousCount, false);
    for (const auto& t : tracks_) predictions.push_back(t.predict(capturedAt));
    for (auto n : notes) {
        if (n.head < judgeX + 220) continue;
        std::size_t match = previousCount;
        double closest = infinity;
        for (std::size_t i = 0; i < previousCount; ++i) {
            const auto& t = tracks_[i];
            if (observed[i] || t.note.color != n.color) continue;
            const double distance = std::abs(n.head - predictions[i]);
            const double radius = std::max({38., t.speed * .1,
                t.speed * std::max(0., capturedAt - t.seen) * (t.fitted ? .35 : 2.)});
            if (distance < radius && distance < closest) { closest = distance; match = i; }
        }
        if (match == previousCount) {
            if (n.head < 1000 || n.head > 1400) continue;
            tracks_.emplace_back(n, capturedAt, speed_);
            tracks_.back().observe(n, capturedAt);
            observed.push_back(true);
            predictions.push_back(n.head);
        } else {
            auto& t = tracks_[match];
            if (t.fitted) residuals.push_back(n.head - predictions[match]);
            t.observe(n, capturedAt);
            observed[match] = true;
        }
    }
    bool newSpeed = false;
    std::vector<double> speeds;
    for (std::size_t i = 0; i < tracks_.size(); ++i) if (tracks_[i].fitted) {
        speeds.push_back(tracks_[i].measuredSpeed);
        newSpeed |= observed[i];
    }
    if (newSpeed) speed_ = median(std::move(speeds));
    const double correction = residuals.empty() ? 0. : median(std::move(residuals));
    for (std::size_t i = 0; i < tracks_.size(); ++i) {
        auto& t = tracks_[i];
        t.speed = speed_;
        t.fittedHead = observed[i] ? t.note.head : predictions[i] + correction;
        t.modelTime = capturedAt;
    }
    for (auto& hold : holds_) {
        if (!hold.color) continue;
        double tail = judgeX;
        for (auto n : notes)
            if (n.color == *hold.color && n.longNote && !n.clipped && n.head <= judgeX + 220)
                tail = std::max(tail, n.tail);
        if (tail <= judgeX) continue;
        const double end = capturedAt + (tail - judgeX) / speed_ - lead;
        if (!(hold.uncertain && end >= hold.estimated - .1) && std::abs(end - hold.estimated) > .2) continue;
        if (hold.tails.empty() || capturedAt > hold.tails.back().t) {
            hold.tails.push_back({capturedAt,end});
            discard(hold.tails, [capturedAt](Sample s) { return capturedAt - s.t > 1.2; });
        }
        if (hold.tails.size() >= 3 && capturedAt - hold.tails.front().t >= .12) {
            std::vector<double> times;
            for (auto s : hold.tails) times.push_back(s.x);
            auto range = std::minmax_element(times.begin(), times.end());
            if (*range.second - *range.first < .08) {
                hold.releaseAt = hold.estimated = median(std::move(times));
                hold.uncertain = false;
            }
        }
    }
    clampRelease(lead);
    discard(holds_, [now](const Hold& h) { return now >= h.releaseAt; });
    Track* selected = nullptr;
    for (auto& t : tracks_) {
        const double head = t.predict(now);
        if (head < judgeX - t.speed * maxHitLateness) t.hit = true;
        if (t.hit || !t.fitted || now < lastHit_ + minHitInterval || now - t.seen >= .65 ||
            head > judgeX + lead * t.speed) continue;
        const bool conflict = std::any_of(holds_.begin(), holds_.end(),
            [&t](const Hold& h) { return h.color || (h.keys & t.note.keys()); });
        if (!conflict && (!selected || t.judgeAt() < selected->judgeAt())) selected = &t;
    }
    Input input;
    if (selected) {
        selected->hit = true;
        lastHit_ = now;
        auto n = selected->note;
        n.head = selected->predict(now);
        n.tail -= selected->note.head - n.head;
        const double end = now + (n.longNote ? std::max(0., n.tail - judgeX) / selected->speed - lead : .045);
        const bool uncertain = n.longNote && n.clipped;
        holds_.push_back({n.keys(), n.longNote ? std::optional<Color>(n.color) : std::nullopt,
                          uncertain ? infinity : end, end, uncertain});
        input.hit = n;
        clampRelease(lead);
    }
    for (const auto& hold : holds_) input.held |= hold.keys;
    return input;
}

} // namespace lite::rhythm
