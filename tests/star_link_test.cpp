#include "star_link.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace {
using namespace lite;

constexpr Rect roi{907, 478, 123, 128};
constexpr Point center{962, 542};
constexpr int rowStride = roi.w + 5; // exercise cropped, non-contiguous rows

void require(bool result, const char* message) {
    if (!result) throw std::runtime_error(message);
}

struct Fixture : Reader {
    bool scene = true, missing = false;
    int reads = 0, gateChecks = 0;
    std::vector<std::uint32_t> pixels = std::vector<std::uint32_t>(rowStride * roi.h);

    Image read(Rect r) override {
        ++reads;
        require(r.x == roi.x && r.y == roi.y && r.w == roi.w && r.h == roi.h, "unexpected capture area");
        return missing ? Image{} : Image{pixels.data(), rowStride, r};
    }

    void draw(std::uint32_t color, bool disk = false, bool fullRing = false, double radius = 52.0) {
        for (int y = 0; y < roi.h; ++y) {
            for (int x = 0; x < roi.w; ++x) {
                int dx = x + roi.x - center.x, dy = y + roi.y - center.y;
                double distance = std::sqrt(dx * dx + dy * dy);
                bool target = disk ? distance <= radius :
                    std::abs(distance - radius) <= 2.5 && (fullRing || dx >= distance / 2);
                pixels[y * rowStride + x] = target ? color : 0x1e1e1e;
            }
        }
    }
};

void testGateAndCooldown() {
    Fixture f;
    StarLinkState state;
    f.scene = false;
    f.draw(0x00ff00);
    require(!starLinkStep(f, state, 0) && !state.inScene && f.reads == 0, "absent icon must skip ROI capture");
    f.scene = true;
    auto hit = starLinkStep(f, state, 0);
    require(hit.has_value() && state.inScene, "green arc should match at time zero");
    require(std::abs(hit->x - center.x) <= 4 && std::abs(hit->y - center.y) <= 4, "click should be at fitted circle center");
    require(!starLinkStep(f, state, 349) && f.reads == 2 && state.targetBox,
            "debug visualization must refresh the live target while the click is cooling down");
    require(starLinkStep(f, state, 350).has_value(), "cooldown should expire at exactly 350 ms");
    f.scene = false;
    require(!starLinkStep(f, state, 351) && !state.inScene, "leaving scene during cooldown must update state");
    require(f.gateChecks == 5, "each tick must check the scene icon");
    f.scene = true;
    StarOptions quiet;
    quiet.drawDebug = false;
    const int previousReads = f.reads;
    require(!starLinkStep(f,state,352,quiet) && f.reads == previousReads,
            "with drawing disabled a one-frame detector should sleep through click cooldown");
}

void testTargets() {
    for (auto color : {0x00ff00, 0xffd400, 0xff2400, 0xff0060}) {
        Fixture f;
        StarLinkState state;
        f.draw(color);
        require(starLinkStep(f, state, 0).has_value(), "green, yellow and both red hue ranges should match");
    }
    Fixture f;
    StarLinkState state;
    f.draw(0x00ff00, false, true);
    require(starLinkStep(f, state, 0).has_value(), "closed circle should match");
    f.draw(0x00ff00, true);
    require(!starLinkStep(f, state, 350), "filled disk must not match");
    // The circle fit still passes with this bright patch attached to the ring.
    // Its thick interior should independently disqualify the component.
    f.draw(0x00ff00, false, true);
    for (int y = 0; y < roi.h; ++y) {
        for (int x = 0; x < roi.w; ++x) {
            int dx = x + roi.x - center.x - 46, dy = y + roi.y - center.y;
            if (dx * dx + dy * dy <= 20 * 20) f.pixels[y * rowStride + x] = 0x00ff00;
        }
    }
    require(!starLinkStep(f, state, 350), "thick patch on a ring must not match");
    f.draw(0x0000ff);
    require(!starLinkStep(f, state, 351), "blue hue must not match");
    f.draw(0x607560);
    require(!starLinkStep(f, state, 352), "dull colors must not match");
    f.draw(0x00ff00, false, true, 12);
    require(!starLinkStep(f, state, 353), "small ring is outside supported radius");
    f.missing = true;
    require(!starLinkStep(f, state, 354), "empty capture must not match");
}

void testColorsAndArea() {
    Fixture f;
    StarLinkState state;
    StarOptions options;
    options.cooldownMs = 0;
    options.green = false;
    f.draw(0x00ff00);
    require(!starLinkStep(f, state, 0, options), "disabled green must not trigger");
    f.draw(0xffd400);
    require(starLinkStep(f, state, 1, options) && state.detectedColor == 2, "yellow should survive the green filter");
    options.yellow = false;
    require(!starLinkStep(f, state, 2, options) && !state.targetBox && !state.detectedColor, "disabled yellow left a target");
    f.draw(0xff0060);
    require(starLinkStep(f, state, 3, options) && state.detectedColor == 1, "red hue wrap should stay enabled");
    options.red = false;
    f.draw(0x00ff00);
    require(starLinkStep(f, state, 4, options) && state.detectedColor == 4, "empty color selection must fall back to all colors");
    options.minArea = 4000;
    require(!starLinkStep(f, state, 5, options), "small colored arc must fail the configured area threshold");
    options.minArea = 60;
    require(starLinkStep(f, state, 6, options).has_value(), "lower area threshold must take effect immediately");
}

void testConsecutiveFrames() {
    Fixture f;
    StarLinkState state;
    StarOptions options;
    options.hitFrames = 2;
    options.cooldownMs = 90;
    f.draw(0xffd400);
    require(!starLinkStep(f, state, 100, options) && state.targetBox && state.streak == 1, "first hit must wait for confirmation");
    f.missing = true;
    require(!starLinkStep(f, state, 110, options) && !state.targetBox && !state.streak, "bad capture did not reset streak");
    f.missing = false;
    require(!starLinkStep(f, state, 120, options), "first fresh hit after a gap must not click");
    auto hit = starLinkStep(f, state, 130, options);
    require(hit && state.targetBox->w >= 95 && state.targetBox->w == state.targetBox->h, "confirmed hit lacks fitted target bounds");
    require(hit->x == std::nearbyint(state.targetBox->x + state.targetBox->w / 2.0) &&
                hit->y == std::nearbyint(state.targetBox->y + state.targetBox->h / 2.0),
            "click and target-box center should agree");
    f.draw(0x0000ff);
    require(!starLinkStep(f, state, 190, options) && !state.streak, "miss during cooldown must break consecutive hits");
    f.draw(0x00ff00);
    require(!starLinkStep(f, state, 220, options), "cooldown expiry cannot bypass hit confirmation");
    f.scene = false;
    require(!starLinkStep(f, state, 221, options) && !state.streak && !state.targetBox, "exiting the scene must clear confirmation");
    f.scene = true;
    require(!starLinkStep(f, state, 222, options) && starLinkStep(f, state, 223, options), "new scene needs a fresh streak");
    options.hitFrames = 1;
    options.drawDebug = false;
    const auto reads = f.reads;
    require(!starLinkStep(f, state, 312, options) && f.reads == reads,
            "single-hit mode should skip target capture during cooldown");
    require(starLinkStep(f, state, 313, options).has_value(), "configured cooldown must expire exactly on time");
}

void testBlobFallback() {
    Fixture f;
    StarLinkState state;
    StarOptions options;
    options.cooldownMs = 0;
    f.draw(0xffd400, true);
    require(!starLinkStep(f, state, 0, options), "strict arc mode should reject filled disk");
    options.requireArc = false;
    auto hit = starLinkStep(f, state, 1, options);
    require(hit && state.detectedColor == 2 && std::abs(hit->x-center.x) <= 1 && std::abs(hit->y-center.y) <= 1,
            "blob mode should return the fitted center of an eligible filled disk");
    f.draw(0xffd400, true, false, 14);
    require(!starLinkStep(f, state, 2, options), "relaxed mode still enforces radius and span");

    // The broad yellow disk scores higher by area, but a valid green arc
    // still has priority in the upstream relaxed mode.
    for (int y = 0; y < roi.h; ++y) {
        for (int x = 0; x < roi.w; ++x) {
            const int sx = roi.x + x, sy = roi.y + y;
            const double distance = std::hypot(sx - 969, sy - 530);
            const bool arc = sx - 969 >= 0.8 * distance && std::abs(distance - 54) < 2;
            const bool disk = std::hypot(sx - 952, sy - 543) <= 45;
            f.pixels[y * rowStride + x] = arc ? 0x00ff00 : disk ? 0xffd400 : 0;
        }
    }
    require(starLinkStep(f, state, 3, options) && state.detectedColor == 4 && state.detectedArc,
            "a preferred arc must retain its actual shape in relaxed mode");
}
} // namespace

// Scene matching is tested by the native vision tests. This stub exercises
// both sides of the gate while leaving the arc detector fully enabled.
namespace lite {
std::optional<Point> findTemplate(Reader& reader, const char* name, Rect) {
    require(std::strcmp(name, "star_link_icon") == 0, "wrong scene icon");
    auto& fixture = static_cast<Fixture&>(reader);
    ++fixture.gateChecks;
    return fixture.scene ? std::optional<Point>{{10, 10}} : std::nullopt;
}
} // namespace lite

int main() {
    try {
        constexpr std::array expectedMenu{OptionId::Green,      OptionId::Yellow,   OptionId::Red,
                                          OptionId::RequireArc, OptionId::ClickLog, OptionId::StarDebug};
        require(visibleStarOptions == expectedMenu, "public Star Link options differ from upstream");
        testGateAndCooldown();
        testTargets();
        testColorsAndArea();
        testConsecutiveFrames();
        testBlobFallback();
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "star_link_test: %s\n", error.what());
        return 1;
    }
}
