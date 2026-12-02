#include "treasure.h"
#include "treasure_image.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

namespace lite {
namespace {

constexpr Rect chestSearch{899, 324, 123, 148}; // upstream ±1% of the reference frame
constexpr Rect track{treasureKeySearch.x, treasureKeySearch.y,
                     treasureRail.x + treasureRail.w - treasureKeySearch.x, treasureKeySearch.h};

std::optional<bool> chestVisible(Reader& reader, TreasureState& state) {
    const Image image = treasureCrop(reader.read(chestSearch), chestSearch);
    if (!image) return {};
    return state.matcher.find(image, TreasureTemplate::chest).has_value();
}

std::vector<Rect> bandsIn(Image rail, TreasureBandDetector& detector) {
    std::vector<Rect> result;
    for (const TreasureBand& band : detector.analyze(rail))
        if (band.reason == TreasureBandReason::matched) result.push_back(band.box);
    return result;
}

std::vector<std::uint32_t> sampleTrack(Image image) {
    std::vector<std::uint32_t> sample;
    if (!image) return sample;
    sample.reserve(std::size_t((image.rect.w + 3) / 4) * ((image.rect.h + 3) / 4));
    for (int y = 0; y < image.rect.h; y += 4)
        for (int x = 0; x < image.rect.w; x += 4)
            sample.push_back(image.pixels[y * image.stride + x] & 0x00ffffffu);
    return sample;
}

bool sameSample(Image image, const std::vector<std::uint32_t>& sample) {
    if (sample.empty() || !image ||
        sample.size() != std::size_t((image.rect.w + 3) / 4) * ((image.rect.h + 3) / 4)) return false;
    std::size_t i = 0;
    for (int y = 0; y < image.rect.h; y += 4)
        for (int x = 0; x < image.rect.w; x += 4)
            if (sample[i++] != (image.pixels[y * image.stride + x] & 0x00ffffffu)) return false;
    return true;
}

void finish(Reader& reader, TreasureState& state, TreasureEvent event) {
    auto sample = sampleTrack(treasureCrop(reader.read(treasureKeySearch), treasureKeySearch));
    state = {};
    state.event = event;
    state.stalledSample = std::move(sample);
}

void waitForChest(Reader& reader, TreasureState& state, std::uint64_t now) {
    const auto icon = chestVisible(reader, state);
    if (!icon) return;
    if (!*icon) { state.stalledSample = {}; return; }
    // The moving key and the bands must coexist in this one capture.
    const Image frame = treasureCrop(reader.read(track), track);
    if (!frame) return;
    const auto keyArea = treasureCrop(frame, treasureKeySearch);
    if (!state.matcher.find(keyArea, TreasureTemplate::key) ||
        bandsIn(treasureCrop(frame, treasureRail), state.detector).empty()) {
        state.stalledSample = {};
        return;
    }
    if (sameSample(keyArea, state.stalledSample)) return;
    state.stalledSample = {};
    state.started = now;
    state.phase = TreasurePhase::calibrating;
    state.event = TreasureEvent::detected;
}

bool sameLayout(const std::vector<Rect>& a, const std::vector<Rect>& b, int tolerance) {
    if (a.empty() || a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::abs(a[i].y - b[i].y) > tolerance || std::abs(a[i].h - b[i].h) > tolerance ||
            std::abs(a[i].x - b[i].x) > tolerance) return false;
    }
    return true;
}

void calibrate(Reader& reader, TreasureState& state, std::uint64_t now, const TreasureOptions& options) {
    if (now - state.started > options.calibrationTimeoutMs) {
        finish(reader, state, TreasureEvent::calibrationTimedOut);
        return;
    }
    const auto rail = treasureCrop(reader.read(treasureRail), treasureRail);
    auto bands = bandsIn(rail, state.detector);
    if (options.drawDebug) state.debug.bands = bands;
    if (bands.empty()) {
        state.previous.clear();
        state.streak = 0;
        return;
    }
    if (sameLayout(state.previous, bands, std::max(1, options.positionTolerance))) {
        ++state.streak;
    } else {
        state.previous = bands;
        state.streak = 1;
    }
    if (state.streak < options.stableFrames) return;
    state.calibrated = std::move(bands);
    state.remaining.resize(state.calibrated.size());
    std::iota(state.remaining.begin(), state.remaining.end(), std::size_t{0});
    state.failures.assign(state.calibrated.size(), 0);
    state.phase = TreasurePhase::unlocking;
    state.event = TreasureEvent::calibrated;
}

void beginCompletion(TreasureState& state, TreasureEvent event) {
    state.phase = TreasurePhase::checkingCompletion;
    state.absenceSince.reset();
    state.missingKeySince.reset();
    state.pending.reset();
    state.event = event;
}

std::optional<Point> unlock(Reader& reader, TreasureState& state, std::uint64_t now,
                            const TreasureOptions& options) {
    state.pending.reset();
    state.debug.bands.clear();
    state.debug.key.reset();
    state.debug.target.reset();
    if (state.remaining.empty()) {
        beginCompletion(state, TreasureEvent::checkingCompletion);
        return {};
    }
    const auto keyArea = treasureCrop(reader.read(treasureKeySearch), treasureKeySearch);
    if (!keyArea) return {};
    const auto key = state.matcher.find(keyArea, TreasureTemplate::key);
    if (!key) {
        if (!state.missingKeySince) state.missingKeySince = now;
        else if (now - *state.missingKeySince > options.keyTimeoutMs) {
            const auto visible = chestVisible(reader, state);
            if (visible && *visible) beginCompletion(state, TreasureEvent::keyLost);
            else if (visible) finish(reader, state, TreasureEvent::closed);
        }
        return {};
    }
    state.missingKeySince.reset();
    if (options.drawDebug) {
        state.debug.key = *key;
        for (auto i : state.remaining) state.debug.bands.push_back(state.calibrated[i]);
    }
    const int centerY = key->y + key->h / 2;
    for (auto i : state.remaining) {
        const Rect band = state.calibrated[i];
        if (centerY < band.y || centerY > band.y + band.h) continue;
        if (options.drawDebug) state.debug.target = band;
        // Re-read the chest icon immediately before issuing a target. The
        // player may close the puzzle between the key scan and the click.
        if (!chestVisible(reader, state).value_or(false)) return {};
        state.pending = i;
        return Point{band.x + band.w / 2, band.y + band.h / 2};
    }
    return {};
}

void confirmClick(Reader& reader, TreasureState& state, std::uint64_t now,
                  const TreasureOptions& options) {
    const auto i = *state.pending;
    const Rect band = state.calibrated[i];
    const Image image = treasureCrop(reader.read(band), band);
    if (image && state.detector.presence(image) < options.presenceThreshold) {
        if (!state.absenceSince) state.absenceSince = now;
        if (now - *state.absenceSince >= options.disappearanceMs) {
            state.remaining.erase(std::find(state.remaining.begin(), state.remaining.end(), i));
            state.event = TreasureEvent::bandDisappeared;
            state.phase = TreasurePhase::unlocking;
        }
    } else {
        state.absenceSince.reset();
    }
    if (state.phase == TreasurePhase::confirmingClick && now - state.clicked >= options.disappearanceTimeoutMs) {
        state.event = TreasureEvent::clickFailed;
        if (++state.failures[i] >= options.retryLimit) {
            state.failures[i] = 0;
            auto it = std::find(state.remaining.begin(), state.remaining.end(), i);
            std::rotate(it, it + 1, state.remaining.end());
            state.event = TreasureEvent::retryDeferred;
        }
        state.phase = TreasurePhase::unlocking;
    }
    if (state.phase == TreasurePhase::unlocking) {
        state.pending.reset();
        state.absenceSince.reset();
    }
}

void checkCompletion(Reader& reader, TreasureState& state, std::uint64_t now,
                     const TreasureOptions& options) {
    const Image rail = treasureCrop(reader.read(treasureRail), treasureRail);
    if (!rail) { state.absenceSince.reset(); return; }
    state.remaining.clear();
    state.debug.bands.clear();
    for (std::size_t i = 0; i < state.calibrated.size(); ++i) {
        const Rect band = state.calibrated[i];
        if (state.detector.presence(treasureCrop(rail, band)) < options.presenceThreshold) continue;
        state.remaining.push_back(i);
        if (options.drawDebug) state.debug.bands.push_back(band);
    }
    if (!state.remaining.empty()) {
        state.absenceSince.reset();
        std::fill(state.failures.begin(), state.failures.end(), 0);
        state.phase = TreasurePhase::unlocking;
        state.event = TreasureEvent::bandReturned;
        return;
    }
    if (!state.absenceSince) { state.absenceSince = now; return; }
    const auto clean = now - *state.absenceSince;
    if (clean < options.completionMs) return;
    if (clean >= 2ULL * options.completionMs || chestVisible(reader, state) == false)
        finish(reader, state, TreasureEvent::completed);
}

} // namespace

std::optional<Point> treasureStep(Reader& reader, TreasureState& state, std::uint64_t now,
                                  const TreasureOptions& options) {
    state.event = TreasureEvent::none;
    if (!options.drawDebug) state.debug = {};
    if (state.active() && now - state.started >= options.runTimeoutMs) {
        finish(reader, state, TreasureEvent::timedOut);
        return {};
    }
    switch (state.phase) {
        case TreasurePhase::waiting: waitForChest(reader, state, now); break;
        case TreasurePhase::calibrating: calibrate(reader, state, now, options); break;
        case TreasurePhase::unlocking: return unlock(reader, state, now, options);
        case TreasurePhase::confirmingClick: confirmClick(reader, state, now, options); break;
        case TreasurePhase::checkingCompletion: checkCompletion(reader, state, now, options); break;
    }
    return {};
}

void treasureClickPosted(TreasureState& state, std::uint64_t now) {
    if (state.phase != TreasurePhase::unlocking || !state.pending) return;
    state.phase = TreasurePhase::confirmingClick;
    state.clicked = now;
    state.absenceSince.reset();
}

} // namespace lite
