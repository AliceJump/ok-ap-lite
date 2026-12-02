#include "treasure.h"
#include "treasure_image.h"
#include "treasure_pattern.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace lite;
using namespace lite::treasure_patterns;

constexpr std::uint32_t background = 0x001e2328, pale = 0x00c8e1e1;
constexpr Rect firstBand{1317, 286, 16, 105}, middleBand{1316, 552, 19, 53}, lastBand{1316, 672, 19, 53};

void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }

bool same(Rect a, Rect b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }

struct Scene : Reader {
    Rect bounds{890, 200, 470, 710};
    int stride = bounds.w + 7;
    std::vector<std::uint32_t> pixels = std::vector<std::uint32_t>(stride * bounds.h, background);
    bool hideChestOnCapture{}, unavailable{};
    int reads{};

    void fill(Rect box, std::uint32_t color) {
        for (int y = std::max(box.y, bounds.y); y < std::min(box.y + box.h, bounds.y + bounds.h); ++y)
            for (int x = std::max(box.x, bounds.x); x < std::min(box.x + box.w, bounds.x + bounds.w); ++x)
                pixels[(y - bounds.y) * stride + x - bounds.x] = color;
    }

    void stamp(const ColorPattern& pattern, int left, int top) {
        for (int y = 0; y < pattern.box.h; ++y) for (int x = 0; x < pattern.box.w; ++x) {
            const auto* p = pattern.rgb + 3 * (y * pattern.box.w + x);
            pixels[(top + y - bounds.y) * stride + left + x - bounds.x] =
                0xff000000u | (std::uint32_t(p[0]) << 16) | (std::uint32_t(p[1]) << 8) | p[2];
        }
    }

    void key(int centerY) {
        const Rect box = treasure_key_icon.box;
        fill({box.x, treasureKeySearch.y, box.w, treasureKeySearch.h}, background);
        if (centerY) stamp(treasure_key_icon, box.x, centerY - box.h / 2);
    }

    Scene() {
        stamp(treasure_icon, treasure_icon.box.x, treasure_icon.box.y);
        key(500);
        for (Rect band : {firstBand, middleBand, lastBand}) fill(band, pale);
    }

    Image read(Rect box) override {
        ++reads;
        if (unavailable) return {};
        if (hideChestOnCapture && box.x < 1100) {
            fill(treasure_icon.box, background);
            hideChestOnCapture = false;
        }
        return treasureCrop({pixels.data(), stride, bounds}, box);
    }
};

void bandTests() {
    Scene screen;
    TreasureBandDetector detector;
    screen.fill(treasureRail, background);
    constexpr Rect bright1{1317, 286, 16, 105}, bright2{1316, 660, 19, 53}, bright3{1316, 730, 19, 53};
    for (Rect rect : {bright1, bright2, bright3, Rect{1316, 600, 28, 35}, Rect{1305, 420, 11, 155},
                      Rect{1307, 810, 35, 100}, Rect{1330, 800, 4, 4}, Rect{1321, 247, 1, 30}})
        screen.fill(rect, pale);
    const auto result = detector.analyze(screen.read(treasureRail));
    require(result.size() == 7, "opening removed a valid component or retained one-pixel noise");
    const TreasureBandReason reasons[]{TreasureBandReason::matched, TreasureBandReason::onEdge,
                                      TreasureBandReason::notVertical, TreasureBandReason::matched,
                                      TreasureBandReason::matched, TreasureBandReason::area, TreasureBandReason::tooWide};
    for (std::size_t i = 0; i < result.size(); ++i) require(result[i].reason == reasons[i], "wrong ROI rejection reason");
    require(same(result[0].box, bright1) && same(result[3].box, bright2) && same(result[4].box, bright3),
            "real sample geometry or Y ordering changed");
    require(result[0].confidence == 1 && result[3].confidence > 0.5, "upstream shape confidence");
    require(detector.presence(screen.read(bright2)) == 1.0, "full band presence");

    screen.fill({bright2.x, bright2.y + 19, bright2.w, 15}, background);
    const double occupied = detector.presence(screen.read(bright2));
    require(occupied > 0.70 && occupied < 0.73, "occlusion incorrectly erased cached band");
    screen.fill(treasureRail, background);
    require(detector.analyze({}).empty() && detector.presence({}) == 0 &&
            detector.analyze(screen.read(treasureRail)).empty(), "dark or invalid frame");
    screen.fill(bright2, 0x00ff0000);
    require(detector.analyze(screen.read(treasureRail)).empty(), "saturated red accepted");
    screen.fill(bright2, pale);
    TreasureBandThresholds stricter;
    stricter.minValue = 250;
    require(detector.analyze(screen.read(treasureRail), stricter).empty(), "diagnostic HSV settings ignored");

    // A separate foreground island inside a closed outer rail is not an
    // external contour. Four-connected background and eight-connected
    // foreground must agree with cv2.RETR_EXTERNAL.
    screen.fill(treasureRail, background);
    const Rect enclosure{1305, 485, 43, 130};
    screen.fill(enclosure, pale);
    screen.fill({1309, 489, 35, 122}, background);
    screen.fill(middleBand, pale);
    const auto nested = detector.analyze(screen.read(treasureRail));
    require(nested.size() == 1 && same(nested[0].box, enclosure) &&
            nested[0].reason == TreasureBandReason::tooWide, "nested foreground reported as an external band");
    screen.fill(treasureRail, background);
    screen.fill({1310, 400, 8, 45}, pale);
    screen.fill({1325, 400, 8, 45}, pale);
    const auto tied = detector.analyze(screen.read(treasureRail));
    require(tied.size() == 2 && tied[0].box.x == 1325 && tied[1].box.x == 1310, "equal-Y contour order");
}

double ncc(Image image, const ColorPattern& pattern) {
    double sum[3]{}, ref[3]{}, squares = 0, referenceSquares = 0, dot = 0;
    const int count = image.rect.w * image.rect.h;
    for (int y = 0; y < image.rect.h; ++y) for (int x = 0; x < image.rect.w; ++x) {
        const auto pixel = image.pixels[y * image.stride + x];
        const auto* reference = pattern.rgb + 3 * (y * image.rect.w + x);
        for (int ch = 0; ch < 3; ++ch) {
            const int v = (pixel >> (16 - 8 * ch)) & 255, t = reference[ch];
            sum[ch] += v;
            ref[ch] += t;
            squares += v * v;
            referenceSquares += t * t;
            dot += v * t;
        }
    }
    for (int ch = 0; ch < 3; ++ch) {
        squares -= sum[ch] * sum[ch] / count;
        referenceSquares -= ref[ch] * ref[ch] / count;
        dot -= sum[ch] * ref[ch] / count;
    }
    return dot / std::sqrt(squares * referenceSquares);
}

void templateTests() {
    TreasureMatcher matcher;
    Scene screen;
    const auto chest = matcher.find(screen.read({899, 324, 123, 148}), TreasureTemplate::chest);
    require(chest && same(*chest, treasure_icon.box), "chest PNG at its annotated position");
    const Rect movingKey{1256, 771, 21, 27};
    screen.key(0);
    screen.stamp(treasure_key_icon, movingKey.x, movingKey.y);
    const auto found = matcher.find(screen.read(treasureKeySearch), TreasureTemplate::key);
    require(found && same(*found, movingKey), "moving key PNG across the full track");

    bool above = false, below = false;
    for (int noise = 15; noise <= 145; ++noise) {
        std::uint32_t seed = 13;
        const Rect box = treasure_key_icon.box;
        for (int y = 0; y < box.h; ++y) for (int x = 0; x < box.w; ++x) {
            std::uint32_t value = 0;
            for (int ch = 0; ch < 3; ++ch) {
                seed = seed * 1664525u + 1013904223u;
                const int delta = int(seed >> 24) * noise / 128 - noise;
                const auto original = treasure_key_icon.rgb[3 * (y * box.w + x) + ch];
                value = (value << 8) | std::clamp(int(original) + delta, 0, 255);
            }
            screen.pixels[(box.y + y - screen.bounds.y) * screen.stride + box.x + x - screen.bounds.x] = value;
        }
        const auto patch = screen.read(box);
        const double expected = ncc(patch, treasure_key_icon);
        require(matcher.find(patch, TreasureTemplate::key).has_value() == (expected >= 0.8),
                "color matcher diverged from full RGB normalized correlation");
        above |= expected >= 0.8 && expected < 0.81;
        below |= expected < 0.8 && expected > 0.79;
    }
    require(above && below, "missing close-to-threshold positive or negative fixture");
}

struct Game {
    Scene screen;
    TreasureState state;
    TreasureOptions options;
    std::uint64_t now{};
    std::optional<Point> step(unsigned elapsed = 80) {
        auto hit = treasureStep(screen, state, now, options);
        now += elapsed;
        return hit;
    }
    void start() {
        require(!step() && state.phase == TreasurePhase::calibrating, "puzzle did not start calibration");
    }
    void calibrate() {
        start();
        for (int i = 0; i < options.stableFrames; ++i) {
            require(!step(), "calibration issued a click");
            if (i < options.stableFrames - 1)
                require(state.phase == TreasurePhase::calibrating, "early calibration");
        }
        require(state.phase == TreasurePhase::unlocking && state.calibrated.size() == 3, "stable bands not cached");
    }
    void offer(Rect band, int keyY) {
        screen.key(keyY);
        auto click = step();
        require(click && click->x == band.x + band.w / 2 && click->y == band.y + band.h / 2,
                "target was not the cached band center");
    }
    void remove(Rect band) {
        offer(band, band.y + 20);
        treasureClickPosted(state, now);
        require(state.phase == TreasurePhase::confirmingClick, "posted click not tracked");
        screen.fill(band, background);
        step(options.disappearanceMs);
        step();
        require(state.event == TreasureEvent::bandDisappeared, "stable disappearance not acknowledged");
    }
    void drain() {
        calibrate();
        remove(firstBand);
        remove(middleBand);
        remove(lastBand);
        step();
        require(state.phase == TreasurePhase::checkingCompletion, "completion check missing");
    }
};

void calibrationTests() {
    {
        Game game;
        game.screen.fill(treasure_icon.box, background);
        require(!game.step() && !game.state.active() && game.screen.reads == 1, "idle icon gate captured the track");
        game.screen.stamp(treasure_icon, treasure_icon.box.x, treasure_icon.box.y);
        game.screen.key(0);
        require(!game.step() && !game.state.active(), "scene without key started");
        game.screen.key(500);
        game.screen.fill(treasureRail, background);
        require(!game.step() && !game.state.active(), "scene without any band started");
    }
    {
        Game game;
        game.start();
        for (int i = 0; i < 3; ++i) game.step();
        game.screen.fill(firstBand, background);
        const Rect moved{1317, 299, 16, 105};
        game.screen.fill(moved, pale);
        for (int i = 0; i < 4; ++i) game.step();
        require(game.state.phase == TreasurePhase::calibrating, "drift did not reset calibration");
        game.screen.fill(moved, background);
        game.screen.fill({1317, 301, 16, 105}, pale);
        game.step();
        require(game.state.phase == TreasurePhase::unlocking && game.state.calibrated[0].y == 301,
                "small jitter changed calibration stability");
    }
    {
        Game game;
        game.start();
        game.step();
        game.screen.fill(lastBand, background);
        game.step();
        require(game.state.streak == 1, "band count change kept the old streak");
        game.now = 8001;
        game.step();
        require(!game.state.active() && game.state.event == TreasureEvent::calibrationTimedOut, "calibration timeout");
    }
}

void inputAndConfirmationTests() {
    Game game;
    game.calibrate();
    require(!game.step(), "key between bands caused click");
    game.offer(middleBand, 580);
    require(game.state.phase == TreasurePhase::unlocking && game.state.debug.key && game.state.debug.target &&
            game.state.debug.bands.size() == 3, "unposted action or debug geometry");
    game.screen.key(500);
    require(!game.step(), "unposted click was retained after the key moved");
    treasureClickPosted(game.state, game.now);
    require(game.state.phase == TreasurePhase::unlocking, "stale action entered confirmation");
    game.screen.key(580);
    game.screen.hideChestOnCapture = true;
    require(!game.step(), "chest was not rechecked immediately before the click");
    game.screen.stamp(treasure_icon, treasure_icon.box.x, treasure_icon.box.y);
    game.offer(middleBand, middleBand.y + middleBand.h); // inclusive upstream Y interval
    treasureClickPosted(game.state, game.now);
    game.screen.fill(middleBand, background);
    game.step(200);
    game.screen.fill(middleBand, pale);
    game.step();
    require(game.state.phase == TreasurePhase::confirmingClick && !game.state.absenceSince,
            "one missing band frame counted as a successful click");
    game.options.drawDebug = false;
    game.screen.fill(middleBand, background);
    game.step(349);
    game.step(1);
    require(game.state.remaining.size() == 3 && !game.state.debug.key && game.state.debug.bands.empty(),
            "settling threshold or debug toggle");
    game.step();
    require(game.state.remaining.size() == 2 && game.state.calibrated.size() == 3, "cached layout was rebuilt");

    Game failed;
    failed.calibrate();
    for (int i = 0; i < 3; ++i) {
        failed.offer(middleBand, 580);
        treasureClickPosted(failed.state, failed.now);
        failed.now += failed.options.disappearanceTimeoutMs;
        failed.step();
    }
    require(failed.state.event == TreasureEvent::retryDeferred && failed.state.remaining.back() == 1 &&
            failed.state.remaining.size() == 3, "third failed click did not defer its band");
}

void completionTests() {
    {
        Game game;
        game.drain();
        game.step();
        game.screen.fill(middleBand, pale);
        game.step();
        require(game.state.phase == TreasurePhase::unlocking && game.state.remaining == std::vector<std::size_t>{1},
                "returned cached band not restored");
        game.remove(middleBand);
        game.step();
        game.screen.fill(treasure_icon.box, background);
        game.step(2499);
        game.step(1);
        require(game.state.active(), "clean screen completed before 2.5 s");
        game.step();
        require(!game.state.active() && game.state.event == TreasureEvent::completed, "chest-close completion");
    }
    {
        Game game;
        game.drain();
        game.step(2500);
        game.step(2500);
        require(game.state.active(), "persistent chest icon was ignored too early");
        game.step();
        require(!game.state.active() && game.state.event == TreasureEvent::completed, "persistent icon blocked finish");
    }
    {
        Game game;
        game.calibrate();
        game.screen.key(0);
        game.step(3001);
        game.step();
        require(game.state.phase == TreasurePhase::checkingCompletion && game.state.event == TreasureEvent::keyLost,
                "key loss did not check remaining bands");
        game.step();
        game.screen.fill(treasure_icon.box, background);
        game.step(3001);
        game.step();
        require(!game.state.active() && game.state.event == TreasureEvent::closed, "closed interface was kept active");
    }
    {
        Game game;
        game.options.runTimeoutMs = 500;
        game.start();
        game.now = 500;
        game.step();
        require(!game.state.active() && game.state.event == TreasureEvent::timedOut, "session budget did not expire");
        game.step();
        require(!game.state.active(), "unchanged track restarted stalled session");
        game.screen.key(480);
        game.start();
        game.state = {};
        game.start(); // a new foreground attachment owns a new stalled-frame history
    }
}

} // namespace

int main() {
    try {
        bandTests();
        templateTests();
        calibrationTests();
        inputAndConfirmationTests();
        completionTests();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Treasure regression: %s\n", error.what());
        return 1;
    }
    std::puts("Treasure lock gates, RGB templates, bands, click acknowledgements and completion passed.");
    return 0;
}
