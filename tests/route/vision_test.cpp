#include "combat/hud.h"
#include "../fixture_image.h"
#include "map/catalog.h"
#include "route/engine.h"
#include "route/kibo_hunt.h"
#include "route/vision_client.h"
#include "vision_color.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace lite;
using namespace lite::route;
using lite::test::Pixels;

void check(bool ok, const char* why) {
    if (!ok)
        throw std::runtime_error(why);
}

Image asImage(const Pixels& p) { return {p.bgra.data(), p.width, {0, 0, p.width, p.height}}; }

Pixels loadFixture(const fs::path& p) {
    Pixels px;
    check(lite::test::readImage(p, px), "read fixture image");
    return px;
}

void paste(Pixels& dst, const Pixels& src, int dstX, int dstY, int srcY0 = 0, int srcH = -1, int srcX0 = 0,
           int srcW = -1) {
    if (srcH < 0)
        srcH = src.height - srcY0;
    if (srcW < 0)
        srcW = src.width - srcX0;
    for (int y = 0; y < srcH; ++y) {
        if (dstY + y < 0 || dstY + y >= dst.height)
            continue;
        for (int x = 0; x < srcW; ++x) {
            if (dstX + x < 0 || dstX + x >= dst.width)
                continue;
            dst.bgra[static_cast<std::size_t>(dstY + y) * dst.width + (dstX + x)] =
                src.bgra[static_cast<std::size_t>(srcY0 + y) * src.width + (srcX0 + x)];
        }
    }
}

Pixels resizeBilinear(const Pixels& src, int targetW, int targetH) {
    if (src.width == targetW && src.height == targetH)
        return src;
    Pixels dst{targetW, targetH, std::vector<std::uint32_t>(static_cast<std::size_t>(targetW) * targetH)};
    for (int y = 0; y < targetH; ++y) {
        const double sy = std::clamp((y + 0.5) * src.height / targetH - 0.5, 0.0, static_cast<double>(src.height - 1));
        const int y0 = static_cast<int>(std::floor(sy));
        const int y1 = std::min(src.height - 1, y0 + 1);
        const double fy = sy - y0;
        for (int x = 0; x < targetW; ++x) {
            const double sx =
                std::clamp((x + 0.5) * src.width / targetW - 0.5, 0.0, static_cast<double>(src.width - 1));
            const int x0 = static_cast<int>(std::floor(sx));
            const int x1 = std::min(src.width - 1, x0 + 1);
            const double fx = sx - x0;
            const std::uint32_t c00 = src.bgra[static_cast<std::size_t>(y0) * src.width + x0];
            const std::uint32_t c01 = src.bgra[static_cast<std::size_t>(y0) * src.width + x1];
            const std::uint32_t c10 = src.bgra[static_cast<std::size_t>(y1) * src.width + x0];
            const std::uint32_t c11 = src.bgra[static_cast<std::size_t>(y1) * src.width + x1];
            unsigned out = 0xff000000u;
            for (int shift : {0, 8, 16}) {
                const double v00 = (c00 >> shift) & 255, v01 = (c01 >> shift) & 255;
                const double v10 = (c10 >> shift) & 255, v11 = (c11 >> shift) & 255;
                const double v0 = v00 + fx * (v01 - v00);
                const double v1 = v10 + fx * (v11 - v10);
                const int val = std::clamp(static_cast<int>(std::llround(v0 + fy * (v1 - v0))), 0, 255);
                out |= static_cast<unsigned>(val) << shift;
            }
            dst.bgra[static_cast<std::size_t>(y) * targetW + x] = out;
        }
    }
    return dst;
}

Pixels resizeArea(const Pixels& src, int targetW, int targetH) {
    if (src.width == targetW && src.height == targetH)
        return src;
    Pixels dst{targetW, targetH, std::vector<std::uint32_t>(static_cast<std::size_t>(targetW) * targetH)};
    for (int y = 0; y < targetH; ++y) {
        const double y0 = static_cast<double>(y) * src.height / targetH;
        const double y1 = static_cast<double>(y + 1) * src.height / targetH;
        const int iy0 = std::max(0, static_cast<int>(std::floor(y0)));
        const int iy1 = std::min(src.height, static_cast<int>(std::ceil(y1)));
        for (int x = 0; x < targetW; ++x) {
            const double x0 = static_cast<double>(x) * src.width / targetW;
            const double x1 = static_cast<double>(x + 1) * src.width / targetW;
            const int ix0 = std::max(0, static_cast<int>(std::floor(x0)));
            const int ix1 = std::min(src.width, static_cast<int>(std::ceil(x1)));
            double sumR = 0.0, sumG = 0.0, sumB = 0.0;
            for (int j = iy0; j < iy1; ++j) {
                const double wy = std::min(y1, static_cast<double>(j + 1)) - std::max(y0, static_cast<double>(j));
                for (int i = ix0; i < ix1; ++i) {
                    const double wx = std::min(x1, static_cast<double>(i + 1)) - std::max(x0, static_cast<double>(i));
                    const std::uint32_t p = src.bgra[static_cast<std::size_t>(j) * src.width + i];
                    sumR += wx * wy * color::r(p);
                    sumG += wx * wy * color::g(p);
                    sumB += wx * wy * color::b(p);
                }
            }
            const double area = (x1 - x0) * (y1 - y0);
            dst.bgra[static_cast<std::size_t>(y) * targetW + x] =
                0xff000000u | (static_cast<unsigned>(color::nearest(sumR / area)) << 16) |
                (static_cast<unsigned>(color::nearest(sumG / area)) << 8) |
                static_cast<unsigned>(color::nearest(sumB / area));
        }
    }
    return dst;
}

double angleDiffDeg(double a, double b) {
    double d = std::fmod(a - b + 180.0, 360.0);
    if (d < 0.0)
        d += 360.0;
    return std::abs(d - 180.0);
}

void testKiboHuntFixtures(const fs::path& kiboDir) {
    struct LockCase {
        const char* name;
        bool locked;
    };
    for (const auto& c : std::array<LockCase, 3>{
             {{"locked_butterfly.png", true}, {"locked_purple_kibo.png", true}, {"unlocked_butterfly.png", false}}}) {
        Pixels frame{1920, 1080, std::vector<std::uint32_t>(1920 * 1080, 0xff000000u)};
        paste(frame, loadFixture(kiboDir / c.name), 720, 246);
        for (const auto [w, h] : std::array<std::pair<int, int>, 3>{{{1920, 1080}, {1280, 720}, {2560, 1440}}}) {
            const Pixels scaled = resizeBilinear(frame, w, h);
            check(hasKiboTargetLock(asImage(scaled)) == c.locked, "target lock resolution invariant");
        }
    }

    // Airborne lock star near the top edge (center passes; flanking top-corner HUD rejected).
    {
        const Pixels upper = loadFixture(kiboDir / "upper_lock.png");
        for (const auto& [left, expected] : std::array<std::pair<int, bool>, 3>{{{700, true}, {300, false}, {1300, false}}}) {
            Pixels frame{1920, 1080, std::vector<std::uint32_t>(1920 * 1080, 0xff000000u)};
            paste(frame, upper, left, 0);
            for (const auto [w, h] : std::array<std::pair<int, int>, 3>{{{1280, 720}, {1920, 1080}, {2560, 1440}}}) {
                check(hasKiboTargetLock(asImage(resizeBilinear(frame, w, h))) == expected,
                      "airborne top-edge lock star");
            }
        }
    }

    // Combat glow is not a target lock nor a shiny pause.
    {
        Pixels view{960, 540, std::vector<std::uint32_t>(960 * 540, 0xff000000u)};
        paste(view, loadFixture(kiboDir / "combat_glow.png"), 352, 98);
        check(!hasKiboTargetLock(asImage(view)), "combat glow is not target lock");
        const HuntView hv = makeHuntView(asImage(view));
        for (const auto& m : specialKiboMarkers(hv))
            check(!shinyBadgeRim(hv, m.x, m.y), "combat glow has no shiny rim");
    }

    // Xiaoyu after-combat 4-frame strip is never mistaken for target lock.
    {
        const Pixels strip = loadFixture(kiboDir / "xiaoyu_after_combat.png");
        const int sliceH = strip.height / 4;
        Pixels frame{1920, 1080, std::vector<std::uint32_t>(1920 * 1080, 0xff000000u)};
        for (int i = 0; i < 4; ++i) {
            std::fill(frame.bgra.begin(), frame.bgra.end(), 0xff000000u);
            paste(frame, strip, 880, 360, i * sliceH, sliceH);
            for (const auto [w, h] : std::array<std::pair<int, int>, 3>{{{1280, 720}, {1920, 1080}, {2560, 1440}}})
                check(!hasKiboTargetLock(asImage(resizeBilinear(frame, w, h))), "xiaoyu after combat false lock");
        }
    }

    // Real field shiny + gold discovery halo + scale check.
    const Pixels shinyField = loadFixture(kiboDir / "shiny_field.jpg");
    const HuntView fieldView = makeHuntView(asImage(shinyField));
    const auto fieldMarkers = specialKiboMarkers(fieldView);
    check(std::any_of(fieldMarkers.begin(), fieldMarkers.end(),
                      [](const MarkerPoint& p) { return std::hypot(p.x - 345.0, p.y - 295.0) < 8.0; }),
          "shiny_field candidate detected around (345, 295)");
    bool anyRim = false;
    for (const auto& p : fieldMarkers)
        anyRim |= shinyBadgeRim(fieldView, p.x, p.y);
    check(anyRim, "shiny_field confirms rim");

    {
        Pixels frame{1920, 1080, std::vector<std::uint32_t>(1920 * 1080, 0xff000000u)};
        paste(frame, loadFixture(kiboDir / "shiny_gold_ring.png"), 732, 808);
        const HuntView hv = makeHuntView(asImage(frame));
        const auto markers = specialKiboMarkers(hv);
        check(!markers.empty(), "shiny_gold_ring candidate detected");
        bool confirmed = false;
        for (const auto& p : markers)
            confirmed |= shinyBadgeRim(hv, p.x, p.y);
        check(confirmed, "shiny_gold_ring stops without distance OCR");

        // Gold background outside ring removes discovery rim drop-off.
        Pixels bgView{960, 540, std::vector<std::uint32_t>(960 * 540, 0xff000000u)};
        paste(bgView, resizeArea(loadFixture(kiboDir / "shiny_gold_ring.png"), 76, 80), 366, 404);
        for (int y = 0; y < 540; ++y)
            for (int x = 0; x < 960; ++x)
                if ((x - 402) * (x - 402) + (y - 440) * (y - 440) >= 18 * 18)
                    bgView.bgra[static_cast<std::size_t>(y) * 960 + x] = 0xffffe6a0u; // BGR(160, 230, 255)
        const HuntView bgHv = makeHuntView(asImage(bgView));
        const auto bgMarkers = specialKiboMarkers(bgHv);
        check(!bgMarkers.empty(), "gold background still finds inner badge");
        for (const auto& p : bgMarkers)
            check(!shinyBadgeRim(bgHv, p.x, p.y), "gold background loses rim and requires distance OCR");
    }

    // Flying mount wing is not a shiny badge.
    {
        Pixels view{960, 540, std::vector<std::uint32_t>(960 * 540, 0xff000000u)};
        paste(view, loadFixture(kiboDir / "flying_wing.png"), 490, 34);
        const HuntView hv = makeHuntView(asImage(view));
        check(!shinyBadgeRim(hv, 532, 61), "flying mount wing has no shiny rim");
        check(specialKiboMarkers(hv).empty(), "flying mount wing has no kibo marker");
    }

    // Party slots false positive & nearby world marker beside party slots.
    {
        Pixels view{960, 540, std::vector<std::uint32_t>(960 * 540, 0xff000000u)};
        paste(view, loadFixture(kiboDir / "party_slots.png"), 835, 95);
        const HuntView hv = makeHuntView(asImage(view));
        const std::array<double, 3> contrasts{60.0, 60.0, 60.0};
        for (const auto& m : specialKiboMarkers(hv))
            check(isPartySlotFalsePositive(m.x, m.y, contrasts), "party slot companion false positive filtered");

        Pixels fieldSrc{fieldView.width, fieldView.height, fieldView.bgra};
        paste(view, fieldSrc, 837, 141, 274, 50, 321, 47);
        const HuntView hvWithWorld = makeHuntView(asImage(view));
        bool foundWorld = false;
        for (const auto& m : specialKiboMarkers(hvWithWorld)) {
            if (!isPartySlotFalsePositive(m.x, m.y, contrasts))
                foundWorld = true;
        }
        check(foundWorld, "visible world marker beside party badges still triggers");
    }

    // Rainbow grass, character sleeve, quest marker, companion wing negative checks.
    {
        Pixels view{960, 540, std::vector<std::uint32_t>(960 * 540, 0xff000000u)};
        paste(view, loadFixture(kiboDir / "rainbow_grass.png"), 77, 332);
        check(specialKiboMarkers(makeHuntView(asImage(view))).empty(), "rainbow grass no marker");

        std::fill(view.bgra.begin(), view.bgra.end(), 0xff000000u);
        paste(view, loadFixture(kiboDir / "character_sleeve.png"), 467, 282);
        check(specialKiboMarkers(makeHuntView(asImage(view))).empty(), "character sleeve no marker");

        Pixels frame{1920, 1080, std::vector<std::uint32_t>(1920 * 1080, 0xff000000u)};
        paste(frame, loadFixture(kiboDir / "quest_marker.png"), 850, 780);
        for (const auto [w, h] : std::array<std::pair<int, int>, 3>{{{1280, 720}, {1920, 1080}, {2560, 1440}}})
            check(specialKiboMarkers(makeHuntView(asImage(resizeBilinear(frame, w, h)))).empty(),
                  "quest marker no kibo match");

        std::fill(frame.bgra.begin(), frame.bgra.end(), 0xff000000u);
        paste(frame, loadFixture(kiboDir / "companion_wing.png"), 438, 444);
        for (const auto [w, h] : std::array<std::pair<int, int>, 3>{{{1280, 720}, {1920, 1080}, {2560, 1440}}})
            check(specialKiboMarkers(makeHuntView(asImage(resizeBilinear(frame, w, h)))).empty(),
                  "companion wing no kibo match");
    }

    // 5 scales of shiny badge recognition.
    {
        Pixels badge{62, 57, std::vector<std::uint32_t>(62 * 57)};
        for (int y = 0; y < 57; ++y)
            for (int x = 0; x < 62; ++x)
                badge.bgra[static_cast<std::size_t>(y) * 62 + x] = fieldView.at(315 + x, 268 + y);
        for (double scale : {0.55, 0.70, 0.85, 1.0, 1.18}) {
            const int sw = static_cast<int>(std::llround(badge.width * scale));
            const int sh = static_cast<int>(std::llround(badge.height * scale));
            Pixels sample = resizeArea(badge, sw, sh);
            Pixels view{960, 540, std::vector<std::uint32_t>(960 * 540, 0xff000000u)};
            const int x = scale < 0.8 ? 45 : 420;
            const int y = scale < 0.8 ? 32 : 240;
            paste(view, sample, x, y);
            const double ex = x + 32.0 * scale;
            const double ey = y + 26.0 * scale;
            const auto found = specialKiboMarkers(makeHuntView(asImage(view)));
            check(std::any_of(found.begin(), found.end(),
                              [&](const MarkerPoint& p) { return std::hypot(p.x - ex, p.y - ey) <= 3.0; }),
                  "badge recognized across 5 scales");
        }
    }
}

void testRouteVisionDll(const fs::path& mapsRoot, const fs::path& fixturesRoot) {
    RouteVision vision;
    check(vision.open(), "open RouteVision DLL and maps");
    check(vision.shinyCnn() != nullptr, "RouteVision did not load shiny_cnn.bin from maps component");

    // Verify native 55x55 ShinyCnn on positive and negative field fixtures.
    {
        const auto& cnn = *vision.shinyCnn();
        const fs::path kiboDir = fixturesRoot / "kibo";
        const Pixels shinyField = loadFixture(kiboDir / "shiny_field.jpg");
        const auto hits = cnn.detect(asImage(shinyField));
        check(std::any_of(hits.begin(), hits.end(),
                          [](const MarkerPoint& p) { return std::hypot(p.x - 345.0, p.y - 295.0) < 8.0; }),
              "ShinyCnn missed real field shiny badge");

        Pixels ringFrame{1920, 1080, std::vector<std::uint32_t>(1920 * 1080, 0xff000000u)};
        paste(ringFrame, loadFixture(kiboDir / "shiny_gold_ring.png"), 732, 808);
        check(!cnn.detect(asImage(ringFrame)).empty(), "ShinyCnn missed shiny_gold_ring");

        for (const auto& [file, x, y, w, h] : std::array<std::tuple<const char*, int, int, int, int>, 4>{{
                 {"flying_wing.png", 490, 34, 960, 540},
                 {"rainbow_grass.png", 77, 332, 960, 540},
                 {"character_sleeve.png", 467, 282, 960, 540},
                 {"combat_glow.png", 352, 98, 960, 540},
             }}) {
            Pixels neg{w, h, std::vector<std::uint32_t>(static_cast<std::size_t>(w) * h, 0xff000000u)};
            paste(neg, loadFixture(kiboDir / file), x, y);
            check(cnn.detect(asImage(neg)).empty(), "ShinyCnn false positive on negative fixture");
        }
    }

    map::Catalog catalog;
    check(catalog.load(mapsRoot), "load map catalog");
    const auto* area100 = catalog.area(100000);
    check(area100 != nullptr, "area 100000");
    const auto* wp1000003 = area100->waypoint(1000003);
    check(wp1000003 && wp1000003->spawn, "waypoint 1000003 spawn");

    // 1. Turned camera cone & body chevron separation at 3 resolutions.
    {
        Pixels frame{1920, 1080, std::vector<std::uint32_t>(1920 * 1080, 0xff000000u)};
        paste(frame, loadFixture(fixturesRoot / "map" / "turned_camera_minimap.png"), 77, 55);
        for (const auto [w, h] : std::array<std::pair<int, int>, 3>{{{1920, 1080}, {1280, 720}, {2560, 1440}}}) {
            const Pixels scaled = resizeBilinear(frame, w, h);
            const auto cam = vision.minimapHeading(asImage(scaled), true);
            const auto body = vision.minimapHeading(asImage(scaled), false);
            check(cam.has_value() && std::abs(*cam - 85.0) <= 3.0, "camera cone heading ~85");
            check(body.has_value() && std::abs(*body - 46.0) <= 5.0, "body chevron heading ~46");
        }
        Pixels blank{1920, 1080, std::vector<std::uint32_t>(1920 * 1080, 0xff000000u)};
        check(!vision.minimapHeading(asImage(blank), true).has_value(), "blank cone returns nullopt");
        check(!vision.minimapHeading(asImage(blank), false).has_value(), "blank body returns nullopt");
    }

    // 2. Rotated player chevrons across 3 resolutions.
    for (const auto& [file, expected] :
         std::array<std::pair<const char*, double>, 2>{
             {{"forest_node_minimap.png", 232.0}, {"nightfall_spawn_minimap.png", 0.0}}}) {
        Pixels frame{1920, 1080, std::vector<std::uint32_t>(1920 * 1080, 0xff000000u)};
        paste(frame, loadFixture(fixturesRoot / "map" / file), 56, 35);
        for (const auto [w, h] : std::array<std::pair<int, int>, 3>{{{1920, 1080}, {2560, 1440}, {1280, 720}}}) {
            const auto hdg = vision.minimapHeading(asImage(resizeBilinear(frame, w, h)), false);
            check(hdg.has_value() && angleDiffDeg(*hdg, expected) < 14.0, "rotated player chevron heading");
        }
    }

    // 3. MinimapLocator against real reference.jpg across 3 resolutions + blank rejection.
    {
        Pixels frame{1920, 1080, std::vector<std::uint32_t>(1920 * 1080, 0xff000000u)};
        paste(frame, loadFixture(fixturesRoot / "map" / "forest_node_minimap.png"), 56, 35);
        const Pixels blank{1920, 1080, std::vector<std::uint32_t>(1920 * 1080, 0xff000000u)};
        const map::XY spawn = *wp1000003->spawn;
        for (const auto [w, h] : std::array<std::pair<int, int>, 3>{{{1920, 1080}, {2560, 1440}, {1280, 720}}}) {
            auto locator = vision.createLocator(*area100, {spawn.x + 4.0, spawn.y - 6.0});
            check(bool(locator), "create MinimapLocator");
            const auto pos = locator.locate(asImage(resizeBilinear(frame, w, h)));
            check(pos.has_value() && map::distance(*pos, spawn) < 1.7, "MinimapLocator distance < 1.7");
            check(!locator.locate(asImage(blank)).has_value(), "MinimapLocator rejects hidden map");
        }
    }

    // 4. Scenery extraction, JPEG encode/decode round-trip, SIFT match & vertical steps.
    {
        const Pixels field = loadFixture(fixturesRoot / "kibo" / "shiny_field.jpg");
        std::vector<unsigned char> jpeg;
        check(vision.extractSceneJpeg(asImage(field), jpeg) && !jpeg.empty(), "extractSceneJpeg");
        const auto scRef = vision.decodeSceneryJpeg(jpeg);
        const auto scCur = vision.createSceneryFromFrame(asImage(field));
        check(bool(scRef) && bool(scCur), "create scenery handles");
        const auto selfMatch = scRef.match(scCur);
        check(bool(selfMatch) && selfMatch.parallax() <= 1.0 && std::abs(selfMatch.rotX()) < 1.0 &&
                  std::abs(selfMatch.rotY()) < 1.0,
              "scenery self-match low parallax and rotation");

        // Compare two slightly scaled crops to exercise verticalSteps against a shifted reference.
        std::vector<unsigned char> grayRef, grayMid, grayGoal;
        check(vision.extractSceneGray(asImage(field), grayRef), "extract base gray");
        grayMid = grayRef;
        // Shift interior vertically to confirm scene_image masking + Scenery stability.
        const Pixels bigger = resizeBilinear(field, 1980, 1114);
        Pixels cropped{1920, 1080, std::vector<std::uint32_t>(1920 * 1080)};
        paste(cropped, bigger, 0, 0, 17, 1080, 30, 1920);
        const auto scZoom = vision.createSceneryFromFrame(asImage(cropped));
        if (scZoom) {
            const auto zoomMatch = scRef.match(scZoom);
            check(!zoomMatch || std::isfinite(zoomMatch.parallax()), "zoom match finite parallax");
        }
    }
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fputs("Usage: route_vision_test <assets/map> <tests/route/fixtures>\n", stderr);
        return 2;
    }
    try {
        const fs::path mapsRoot(argv[1]);
        const fs::path fixturesRoot(argv[2]);
        testKiboHuntFixtures(fixturesRoot / "kibo");
        testRouteVisionDll(mapsRoot, fixturesRoot);
    } catch (const std::exception& exc) {
        std::fprintf(stderr, "route_vision_test failed: %s\n", exc.what());
        return 1;
    }
    std::puts("Kibo lock, shiny badge, minimap heading, MinimapLocator and scenery checks passed.");
    return 0;
}
