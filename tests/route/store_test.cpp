#include "local_files.h"
#include "map/catalog.h"
#include "route/scene_codec.h"
#include "route/store.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace lite;
using namespace lite::route;

void check(bool ok, const char* why) {
    if (!ok)
        throw std::runtime_error(why);
}

struct TempDir {
    fs::path path;
    TempDir() {
        wchar_t tmp[MAX_PATH]{};
        const DWORD n = GetTempPathW(MAX_PATH, tmp);
        check(n > 0 && n < MAX_PATH, "GetTempPathW");
        path = fs::path(tmp) / (L"okap-route-test-" + files::fromUtf8(files::uniqueId()));
        check(fs::create_directories(path), "create temp directory");
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void copyRecursive(const fs::path& src, const fs::path& dst) {
    fs::create_directories(dst);
    for (const auto& entry : fs::directory_iterator(src)) {
        const auto target = dst / entry.path().filename();
        if (entry.is_directory())
            copyRecursive(entry.path(), target);
        else
            fs::copy_file(entry.path(), target, fs::copy_options::overwrite_existing);
    }
}

void writeUtf8(const fs::path& p, const std::string& s) {
    check(files::write(p, s), "writeUtf8");
}

std::string readBytes(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    check(bool(f), "open for readBytes");
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

void testCatalogLabels(const fs::path& mapsRoot) {
    map::Catalog catalog;
    check(catalog.load(mapsRoot), "load map catalog");
    const auto* area = catalog.area(100000);
    check(area != nullptr, "area 100000 exists");
    check(area->waypoint(1000003) != nullptr, "waypoint by int id exists");
    check(area->waypoint(9999999) == nullptr, "missing waypoint returns nullptr");

    check(catalog.matches(map::Label::mount, L"骑乘"), "mount zh_CN");
    check(catalog.matches(map::Label::mount, L"Mount"), "mount en_US");
    check(catalog.matches(map::Label::mount, L"キボに乗る"), "mount ja_JP");
    check(!catalog.matches(map::Label::mount, L"退出骑乘"), "mount negative");

    check(catalog.matches(map::Label::flying, L"退出骑乘"), "flying zh_CN");
    check(catalog.matches(map::Label::flying, L"キボから降りる"), "flying ja_JP");
    check(catalog.matches(map::Label::flying, L"Increase Altitude"), "flying en_US");
    check(!catalog.matches(map::Label::flying, L"骑乘"), "flying negative");

    check(catalog.matches(map::Label::markerDistance, L"125m"), "markerDistance 125m");
    check(catalog.matches(map::Label::markerDistance, L"42米"), "markerDistance 42米");
    check(!catalog.matches(map::Label::markerDistance, L"冒险地图"), "markerDistance negative");
}

void testBase64() {
    for (int len : {0, 1, 2, 3, 4, 17, 256}) {
        std::vector<unsigned char> raw(static_cast<std::size_t>(len));
        for (int i = 0; i < len; ++i)
            raw[static_cast<std::size_t>(i)] = static_cast<unsigned char>((i * 37 + 11) & 0xFF);
        const std::string enc = encodeBase64(raw);
        std::vector<unsigned char> dec;
        check(decodeBase64(enc, dec) && dec == raw, "base64 round-trip");
    }
    std::vector<unsigned char> out;
    check(!decodeBase64("abc", out), "base64 invalid length");
    check(!decodeBase64("ab@d", out), "base64 invalid char");
    check(!decodeBase64("Zg=", out), "base64 invalid single padding");
    check(!decodeBase64("Zg==Zg==", out), "base64 non-trailing padding");
    check(!decodeBase64("Zh==", out), "base64 non-canonical padding bits");
}

void testSceneCodec(const fs::path& mapsRoot) {
    constexpr int w = 480, h = 270;
    std::vector<unsigned char> gray(static_cast<std::size_t>(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            gray[static_cast<std::size_t>(y) * w + x] = static_cast<unsigned char>((x * 255) / (w - 1));

    std::vector<unsigned char> jpg;
    check(encodeGrayscaleJpeg(gray.data(), w, h, 85, jpg) && jpg.size() > 500, "encode 480x270 JPEG");

    std::vector<unsigned char> decoded;
    int dw = 0, dh = 0;
    check(decodeGrayscaleJpeg(jpg.data(), jpg.size(), decoded, dw, dh), "decode 480x270 JPEG");
    check(dw == w && dh == h && decoded.size() == gray.size(), "decoded dimensions match");

    double totalErr = 0.0;
    for (std::size_t i = 0; i < gray.size(); ++i)
        totalErr += std::abs(static_cast<int>(gray[i]) - static_cast<int>(decoded[i]));
    check(totalErr / gray.size() < 4.0, "JPEG gradient MAE < 4");

    std::vector<unsigned char> atlasGray;
    int aw = 0, ah = 0;
    check(loadGrayscaleImageFile(mapsRoot / L"100000" / L"reference.jpg", atlasGray, aw, ah),
          "load real 100000/reference.jpg");
    check(aw == 1536 && ah == 1536 && atlasGray.size() == 1536ULL * 1536ULL,
          "100000/reference.jpg matches reference_size [1536, 1536]");

    check(!encodeGrayscaleJpeg(nullptr, w, h, 85, jpg), "reject null pixel buffer");
    check(!decodeGrayscaleJpeg(reinterpret_cast<const unsigned char*>("not-a-jpeg"), 10, decoded, dw, dh),
          "reject invalid JPEG bytes");
}

void testRouteStoreAndPlans(const fs::path& mapsRoot) {
    map::Catalog catalog;
    check(catalog.load(mapsRoot), "load catalog for route store test");
    const auto* area = catalog.area(100000);
    check(area != nullptr, "area 100000");
    const auto* wp = area->waypoint(1000003);
    check(wp != nullptr && wp->spawn.has_value(), "waypoint 1000003 spawn");

    TempDir tmp;
    RouteStore store(tmp.path / L"source" / L"route", tmp.path / L"configs" / L"route_plans.json");
    check(store.folders().empty(), "empty store has no folders");

    check(!RouteStore::validRouteKey(L""), "reject empty key");
    check(!RouteStore::validRouteKey(L"   "), "reject whitespace key");
    check(!RouteStore::validRouteKey(L"."), "reject dot key");
    check(!RouteStore::validRouteKey(L".."), "reject dotdot key");
    check(!RouteStore::validRouteKey(L"../bad"), "reject slash key");
    check(!RouteStore::validRouteKey(L"a\\b"), "reject backslash key");
    check(!RouteStore::validRouteKey(L"C:foo"), "reject colon key");

    daily::json::Value customOpts = daily::json::Value::object();
    customOpts.members[L"note"] = daily::json::Value::text(L"custom");

    Route route;
    std::wstring error;
    check(!store.create(L"   ", *area, *wp, *wp->spawn, kRouteTypeShiny, route, error), "reject empty route name");
    check(store.create(L"北线", *area, *wp, *wp->spawn, kRouteTypeShiny, route, error, &customOpts),
          "create V3 route");
    check(route.areaId == area->id && route.waypointId == wp->id && route.name == L"北线", "route created fields");
    check(route.points.empty() && route.options == customOpts && route.typeId == kRouteTypeShiny, "created route state");
    check(store.folders() == std::vector<std::wstring>{route.key}, "folders lists created key");
    check(!fs::exists(route.directory / L"meta.py"), "native store does not emit meta.py");

    const map::XY start = route.start(0);
    const map::XY p1{start.x + 23.25, start.y - 4.5};
    const map::XY p2{p1.x + 15.0, p1.y + 8.0};

    std::vector<unsigned char> sceneBytes;
    const std::vector<unsigned char> rawScene(64 * 36, 140);
    check(encodeGrayscaleJpeg(rawScene.data(), 64, 36, 85, sceneBytes), "encode small flight scene");

    const std::vector<Pose> seg1{
        {start, false, false, {}, 0, std::nullopt},
        {{start.x + 10.0, start.y}, false, true, {}, 0, std::nullopt},
        {p1, false, false, {}, 0, std::nullopt},
    };
    const std::vector<Pose> seg2{
        {p1, true, false, sceneBytes, 1, 0.375},
        {p2, true, false, sceneBytes, 0, std::nullopt},
    };

    check(store.saveSegment(route, 0, seg1, catalog, route, error) == RouteStore::SaveSegmentResult::ok,
          "append segment 1");
    check(route.points.size() == 1 && route.points[0].xz.x == p1.x && route.points[0].xz.y == p1.y,
          "segment 1 endpoint recorded");
    check(store.saveSegment(route, 1, seg2, catalog, route, error) == RouteStore::SaveSegmentResult::ok,
          "append segment 2");
    check(route.points.size() == 2, "segment 2 endpoint recorded");

    std::vector<Pose> loaded1, loaded2;
    check(route.loadSegment(0, catalog, loaded1, error) && loaded1 == seg1, "loadSegment 1 round-trip");
    check(route.loadSegment(1, catalog, loaded2, error) && loaded2 == seg2, "loadSegment 2 flying round-trip");

    // Verify DisconnectedSegment check leaves original segment 1 intact.
    const std::string origSeg1Bytes = readBytes(route.directory / L"0001.jsonl");
    const std::vector<Pose> badSeg1{
        {start, false, false, {}, 0, std::nullopt},
        {{start.x + 200.0, start.y}, false, false, {}, 0, std::nullopt},
    };
    Route unchanged;
    check(store.saveSegment(route, 0, badSeg1, catalog, unchanged, error) == RouteStore::SaveSegmentResult::disconnected,
          "disconnected replacement rejected");
    check(readBytes(route.directory / L"0001.jsonl") == origSeg1Bytes, "original segment 1 preserved");

    // Valid connected redo of segment 1 updates endpoint.
    const map::XY p1Alt{p1.x + 2.0, p1.y};
    const std::vector<Pose> altSeg1{
        {start, false, false, {}, 0, std::nullopt},
        {p1Alt, false, false, {}, 0, std::nullopt},
    };
    check(store.saveSegment(route, 0, altSeg1, catalog, route, error) == RouteStore::SaveSegmentResult::ok,
          "connected redo segment 1 succeeds");
    check(route.points[0].xz.x == p1Alt.x, "updated point 1");

    // setType preserves recordings & custom options.
    Route walkRoute;
    check(store.setType(route, kRouteTypeWalk, catalog, walkRoute, error), "setType walk");
    check(walkRoute.typeId == kRouteTypeWalk && walkRoute.options == customOpts && walkRoute.points == route.points,
          "setType keeps options and points");
    Route reloaded;
    check(store.load(route.key, catalog, reloaded, error) && reloaded == walkRoute, "reload matches setType");

    // Pose validation checks.
    Pose badFly{start, true, false, {}, 0, std::nullopt};
    check(!badFly.valid(), "flying without scene invalid");
    Pose badLift{start, false, false, {}, 1, 0.5};
    check(!badLift.valid(), "on-foot liftSeconds invalid");
    Pose badDur{start, true, false, sceneBytes, 1, 4.5};
    check(!badDur.valid(), "liftSeconds > 4 invalid");

    // Copied upstream folder with meta.py is tolerated and ignored.
    RouteStore fresh(tmp.path / L"fresh" / L"route", tmp.path / L"fresh" / L"plans.json");
    const fs::path copiedDir = fresh.directory() / L"重命名-副本";
    copyRecursive(walkRoute.directory, copiedDir);
    writeUtf8(copiedDir / L"meta.py", "raise RuntimeError('should never run')\n");
    Route copiedRoute;
    check(fresh.load(L"重命名-副本", catalog, copiedRoute, error), "load copied upstream route with meta.py");
    check(copiedRoute.name == L"北线" && copiedRoute.points.size() == 2, "copied route fields intact");
    std::vector<Pose> copiedSeg1;
    check(copiedRoute.loadSegment(0, catalog, copiedSeg1, error) && copiedSeg1 == altSeg1, "copied segment 1 intact");

    // Corrupt version / missing segment gap rejection.
    writeUtf8(copiedDir / L"route.json",
              "{\"version\":2,\"type\":\"shiny\",\"name\":\"old\",\"area\":100000,\"waypoint\":1000003,"
              "\"origin\":[0,0],\"options\":{}}");
    Route badRoute;
    check(!fresh.load(L"重命名-副本", catalog, badRoute, error), "reject version != 3");

    const fs::path gapDir = fresh.directory() / L"gap-route";
    copyRecursive(walkRoute.directory, gapDir);
    fs::remove(gapDir / L"0001.jsonl");
    check(!fresh.load(L"gap-route", catalog, badRoute, error), "reject missing 0001.jsonl gap");

    // Direct delete test.
    check(fresh.remove(L"gap-route", error, false), "remove route directly");
    check(fresh.folders() == std::vector<std::wstring>{L"重命名-副本"}, "removed route gone from folders");

    // Persistent route plans.
    std::vector<std::wstring> names;
    check(store.planNames(names, error) && names.empty(), "missing route_plans.json gives empty names");

    RoutePlan pAlpha{{walkRoute.key, L"other", walkRoute.key}, true};
    check(store.savePlan(L"Beta", pAlpha, false, error) == RouteStore::SavePlanResult::saved, "save Beta");
    check(store.savePlan(L"alpha", RoutePlan{{walkRoute.key}, false}, false, error) ==
              RouteStore::SavePlanResult::saved,
          "save alpha");
    check(store.savePlan(L"Beta", pAlpha, false, error) == RouteStore::SavePlanResult::existsNeedsOverwrite,
          "conflict without overwrite");
    RoutePlan pBetaUpdated{{walkRoute.key, walkRoute.key}, false};
    check(store.savePlan(L"Beta", pBetaUpdated, true, error) == RouteStore::SavePlanResult::saved,
          "overwrite Beta succeeds");

    check(store.planNames(names, error), "list planNames");
    check(names == std::vector<std::wstring>{L"alpha", L"Beta"}, "planNames sorted case-insensitively");

    RoutePlan loadedPlan;
    check(store.loadPlan(L"Beta", loadedPlan, error) && loadedPlan == pBetaUpdated, "loadPlan Beta matches");
    check(store.deletePlan(L"alpha", error), "deletePlan alpha");
    check(store.planNames(names, error) && names == std::vector<std::wstring>{L"Beta"}, "alpha removed");

    check(store.savePlan(L"bad", RoutePlan{{}, false}, true, error) == RouteStore::SavePlanResult::error,
          "reject empty queue");
    check(store.savePlan(L"bad", RoutePlan{{L"../bad"}, false}, true, error) == RouteStore::SavePlanResult::error,
          "reject invalid route key in queue");
    check(store.savePlan(L"   ", pAlpha, true, error) == RouteStore::SavePlanResult::error, "reject blank plan name");

    writeUtf8(store.plansFile(), "{broken json");
    check(!store.planNames(names, error), "corrupt plans JSON returns false");

    // Multi-subroute & route merge checks.
    Route rMulti;
    check(store.merge(L"合并多子路线", {walkRoute.key, walkRoute.key}, kRouteTypeWalk, catalog, rMulti, error),
          "merge routes into multi-subroute V3");
    check(rMulti.isMulti() && rMulti.subroutes.size() == 2 && rMulti.points.size() == 4, "merged 2 subroutes");
    check(rMulti.subrouteOf(0) == std::pair<std::size_t, std::size_t>(0, 0) &&
              rMulti.subrouteOf(2) == std::pair<std::size_t, std::size_t>(1, 0),
          "route subrouteOf mapping");
    Route renamed;
    check(store.rename(rMulti, L"合并重命名", catalog, renamed, error) && renamed.name == L"合并重命名",
          "rename multi route");
    Route subRenamed;
    check(store.renameSubroute(renamed, 1, L"第二段子路", catalog, subRenamed, error) &&
              subRenamed.subroutes[1].name == L"第二段子路",
          "renameSubroute");
    Route reordered;
    check(store.reorderSubroutes(subRenamed, {1, 0}, catalog, reordered, error) &&
              reordered.subroutes[0].name == L"第二段子路",
          "reorderSubroutes");
    Route trimmed;
    check(store.removeSubroute(reordered, 1, catalog, trimmed, error) && trimmed.subroutes.size() == 1,
          "removeSubroute");
    Route imported;
    check(store.importSubroutes(trimmed, {walkRoute.key}, catalog, imported, error) && imported.subroutes.size() == 2,
          "importSubroutes");
    std::vector<Pose> subSeg;
    check(imported.loadSegment(0, catalog, subSeg, error, 1) && subSeg == altSeg1,
          "loadSegment from second subroute");
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fputs("Usage: route_store_test <assets/map>\n", stderr);
        return 2;
    }
    const fs::path mapsRoot(argv[1]);
    try {
        testCatalogLabels(mapsRoot);
        testBase64();
        testSceneCodec(mapsRoot);
        testRouteStoreAndPlans(mapsRoot);
    } catch (const std::exception& exc) {
        std::fprintf(stderr, "route_store_test failed: %s\n", exc.what());
        return 1;
    }
    std::puts("Route V3 store, scene JPEG codec, persistent plans and map UI label checks passed.");
    return 0;
}
