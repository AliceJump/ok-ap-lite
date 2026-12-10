#include "local_files.h"
#include "route/routes_window.h"
#include "route/store.h"
#include "settings_store.h"
#include "task_options.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdio>
#include <filesystem>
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

void testRouteOptionsPersistence() {
    const fs::path settingsFile = files::dataRoot() / L"settings.ini";
    std::error_code ec;
    const bool hadOriginal = fs::exists(settingsFile, ec);
    std::string originalBytes;
    if (hadOriginal) {
        FILE* fp = _wfopen(settingsFile.c_str(), L"rb");
        if (fp) {
            fseek(fp, 0, SEEK_END);
            const long sz = ftell(fp);
            fseek(fp, 0, SEEK_SET);
            if (sz > 0) {
                originalBytes.resize(static_cast<std::size_t>(sz));
                fread(originalBytes.data(), 1, originalBytes.size(), fp);
            }
            fclose(fp);
        }
    }

    struct RestoreSettings {
        fs::path path;
        bool restore;
        std::string bytes;
        ~RestoreSettings() {
            if (restore) {
                files::write(path, bytes, true);
            } else {
                std::error_code ec;
                fs::remove(path, ec);
            }
        }
    } restoreGuard{settingsFile, hadOriginal, std::move(originalBytes)};

    const std::vector<std::wstring> expected{L"route_a", L"route_b"};
    const std::wstring joined = joinRouteQueue(expected);
    check(joined == L"route_a\nroute_b" && splitRouteQueue(L" route_a \r\n\nroute_b\n") == expected,
          "splitRouteQueue and joinRouteQueue round-trip");

    AppSettings saved = loadAppSettings();
    saved.options.route.repeat = true;
    saved.options.route.queue = joined;
    check(saveAppSettings(saved), "saveAppSettings persists route options");

    const TaskOptions reloaded = loadTaskOptions();
    check(reloaded.route.repeat == true && splitRouteQueue(reloaded.route.queue) == expected,
          "loadTaskOptions reads Routes Repeat and Queue back from INI");
}

void testRoutesWindowLifecycle(const fs::path& mapsRoot) {
    const fs::path root =
        fs::temp_directory_path() / (L"okap-route-ui-test-" + files::fromUtf8(files::uniqueId()));
    std::error_code ec;
    fs::create_directories(root / L"route", ec);

    map::Catalog catalog;
    check(catalog.load(mapsRoot), "load map catalog");
    const auto* area = catalog.area(100000);
    check(area && !area->points.empty() && area->points[0].spawn.has_value(), "catalog area 100000 spawn");

    RouteStore store(root / L"route", root / L"route_plans.json");
    Route created;
    std::wstring err;
    check(store.create(L"集成测试路线", *area, area->points[0], *area->points[0].spawn, kRouteTypeWalk, created, err),
          "create initial route");
    const Pose p0{*area->points[0].spawn, false, false, {}, 0, std::nullopt};
    const Pose p1{{area->points[0].spawn->x + 12.0, area->points[0].spawn->y}, false, false, {}, 0, std::nullopt};
    check(store.saveSegment(created, 0, {p0, p1}, catalog, created, err) == RouteStore::SaveSegmentResult::ok,
          "save initial segment");
    check(store.savePlan(L"日常刷闪组", RoutePlan{{created.key}, true}, false, err) ==
              RouteStore::SavePlanResult::saved,
          "save plan for UI test");

    RouteOptions currentOpts{};
    int saveCalls = 0;
    RoutesWindowCallbacks cb;
    cb.readOptions = [&] { return currentOpts; };
    cb.saveOptions = [&](const RouteOptions& opts) {
        currentOpts = opts;
        ++saveCalls;
        return true;
    };

    HWND owner = CreateWindowExW(0, L"STATIC", L"owner", 0, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr),
                                 nullptr);
    check(owner != nullptr, "create dummy owner window");

    HWND wnd = showRoutesWindow(owner, cb, root / L"route", mapsRoot);
    check(wnd && IsWindow(wnd) && routesWindow() == wnd, "showRoutesWindow opened OkApRouteManager");

    // Verify compact DIP dimensions and custom-drawn canvas rendering (no visible legacy LISTBOX/COMBOBOX chrome).
    RECT wndRc{};
    check(GetClientRect(wnd, &wndRc), "GetClientRect on OkApRouteManager");
    const UINT dpi = GetDpiForWindow(wnd) ? GetDpiForWindow(wnd) : 96u;
    const int widthDip = MulDiv(wndRc.right - wndRc.left, 96, static_cast<int>(dpi));
    check(widthDip >= 400 && widthDip <= 540, "compact custom-drawn Route Manager width in DIPs");
    check(!IsWindowVisible(GetDlgItem(wnd, 2002)) && !IsWindowVisible(GetDlgItem(wnd, 2041)),
          "legacy combobox/listbox chrome stays hidden behind custom ui::Canvas surface");
    check(SendMessageW(wnd, WM_APP + 71, 102 /*hitTabQueue*/, 0) != 0, "tab pill hit target exposed");
    check(SendMessageW(wnd, WM_APP + 70, 1, 0) == 1 && SendMessageW(wnd, WM_APP + 71, 309 /*hitRepeatToggle*/, 0) != 0,
          "switching to queue tab exposes queue dock controls");
    check(SendMessageW(wnd, WM_APP + 70, 0, 0) == 1, "switching back to routes tab succeeds");

    // Verify route combo populated, add to queue, save repeat flag, load plan.
    check(SendDlgItemMessageW(wnd, 2002, CB_GETCOUNT, 0, 0) == 1, "route combo lists 1 route");
    SendMessageW(wnd, WM_COMMAND, MAKEWPARAM(2043, BN_CLICKED), 0); // 加入队列
    check(SendDlgItemMessageW(wnd, 2041, LB_GETCOUNT, 0, 0) == 1 && saveCalls == 1 &&
              splitRouteQueue(currentOpts.queue) == std::vector<std::wstring>{created.key},
          "adding route to queue updates list and persists");

    CheckDlgButton(wnd, 2047, BST_CHECKED);
    SendMessageW(wnd, WM_COMMAND, MAKEWPARAM(2047, BN_CLICKED), 0);
    check(currentOpts.repeat && saveCalls == 2, "toggling repeat persists");

    // Switch type via routeTypeComboId (2022) to shiny (index 0) and confirm persisted on disk.
    SendDlgItemMessageW(wnd, 2022, CB_SETCURSEL, 0, 0);
    SendMessageW(wnd, WM_COMMAND, MAKEWPARAM(2022, CBN_SELCHANGE), 0);
    Route reloadedRoute;
    check(store.load(created.key, catalog, reloadedRoute, err) && reloadedRoute.typeId == kRouteTypeShiny,
          "changing type combo updates route.json");

    // Job notification updates status text and closes cleanly.
    notifyRoutesWindowJobState(false, false, L"", L"集成通知完成");
    wchar_t statusBuf[128]{};
    GetDlgItemTextW(wnd, 2060, statusBuf, static_cast<int>(std::size(statusBuf)));
    check(std::wstring(statusBuf).find(L"集成通知完成") != std::wstring::npos, "notifyRoutesWindowJobState updates status");

    DestroyWindow(wnd);
    check(routesWindow() == nullptr, "destroying window clears routesWindow handle");
    check(UnregisterClassW(L"OkApRouteManager", GetModuleHandleW(nullptr)) != 0,
          "UnregisterClassW unregisters OkApRouteManager");
    DestroyWindow(owner);
    fs::remove_all(root, ec);
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fputs("Usage: route_integration_test <assets/map>\n", stderr);
        return 2;
    }
    try {
        testRouteOptionsPersistence();
        testRoutesWindowLifecycle(fs::path(argv[1]));
    } catch (const std::exception& exc) {
        std::fprintf(stderr, "route_integration_test failed: %s\n", exc.what());
        return 1;
    }
    std::puts("Route options persistence, OkApRouteManager window lifecycle and class cleanup passed.");
    return 0;
}
