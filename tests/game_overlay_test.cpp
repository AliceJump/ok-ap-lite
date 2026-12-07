#include "game_overlay.h"
#include "overlay_items.h"
#include "tray_details.h"
#include "i18n/text.h"
#include "settings_store.h"
#include "theme_config.h"

#include <algorithm>
#include <cstdlib>
#include <clocale>
#include <cfenv>
#include <cmath>
#include <limits>
#include <cstdio>
#include <cstdint>
#include <cwchar>
#include <string>
#include <vector>

namespace {
using namespace lite;

void require(bool ok, const char* why) { if (!ok) throw why; }

// This test executable has its own environment; never read/write a player's
// configuration while testing default state or independent INI round trips.
struct PrivateProfile {
    std::wstring root;
    PrivateProfile() {
        wchar_t temp[MAX_PATH + 1]{}, unique[80]{};
        DWORD length = GetTempPathW(MAX_PATH, temp);
        require(length && length < MAX_PATH, "temp path unavailable");
        std::swprintf(unique, 80, L"OkApOverlayTest-%lu-%llu", GetCurrentProcessId(), GetTickCount64());
        const auto path = std::wstring(temp) + unique;
        require(CreateDirectoryW(path.c_str(), nullptr) != FALSE, "private profile directory unavailable");
        root = path;
        if (!SetEnvironmentVariableW(L"LOCALAPPDATA", root.c_str())) {
            RemoveDirectoryW(root.c_str());
            throw "could not isolate profile";
        }
    }
    ~PrivateProfile() {
        auto folder = root + L"\\ok-ap-lite";
        RemoveDirectoryW((folder + L"\\settings.ini.tmp").c_str());
        DeleteFileW((folder + L"\\settings.ini.tmp").c_str());
        RemoveDirectoryW((folder + L"\\overlay.ini.tmp").c_str());
        DeleteFileW((folder + L"\\overlay.ini.tmp").c_str());
        DeleteFileW((folder + L"\\overlay.ini").c_str());
        DeleteFileW((folder + L"\\settings.ini").c_str());
        DeleteFileW((folder + L"\\theme.ini").c_str());
        RemoveDirectoryW(folder.c_str());
        RemoveDirectoryW(root.c_str());
    }
};

void testThresholdPersistence() {
    PrivateProfile profile;
    const auto ini = profile.root + L"\\ok-ap-lite\\settings.ini";
    constexpr auto section = L"Minigame", key = L"TreasurePresenceThreshold";
    auto stored = [&] {
        wchar_t text[128]{};
        GetPrivateProfileStringW(section, key, L"", text, 128, ini.c_str());
        return std::wstring(text);
    };
    require(std::setlocale(LC_NUMERIC, "de-DE") && std::string(std::localeconv()->decimal_point) == ",",
            "test needs a comma-decimal numeric locale");
    AppSettings settings;
    require(saveAppSettings(settings) && stored().empty(), "an untouched threshold must keep its key absent");
    constexpr auto legacy = L"1.23456789012345670e-1";
    require(WritePrivateProfileStringW(section, key, legacy, ini.c_str()), "stage legacy decimal threshold");
    settings = loadAppSettings();
    require(settings.options.minigames.treasureOptions.presenceThreshold == 0.12345678901234567 &&
            saveTrayPinned(true) && stored() == legacy, "unrelated save changed the precise legacy decimal");
    for (double threshold : {0.1, std::nextafter(0.15, 1.), std::nextafter(1., 0.), 1.,
                             std::numeric_limits<double>::min(), std::numeric_limits<double>::denorm_min(), -0., 0.}) {
        settings.options.minigames.treasureOptions.presenceThreshold = threshold;
        require(saveAppSettings(settings), "save precise threshold");
        const auto recovered = loadTaskOptions().minigames.treasureOptions.presenceThreshold;
        require(recovered == threshold && std::signbit(recovered) == std::signbit(threshold) &&
                stored().find(L',') == std::wstring::npos, "threshold failed invariant bit-exact round trip");
        if (threshold == 0.1) require(stored() == L"0.1", "common decimal became unreadable");
    }
    const int previousRounding = std::fegetround();
    require(std::fesetround(FE_DOWNWARD) == 0,"test needs directed rounding");
    settings.options.minigames.treasureOptions.presenceThreshold = 0.34567890123456789;
    require(saveAppSettings(settings) &&
            loadTaskOptions().minigames.treasureOptions.presenceThreshold == 0.34567890123456789 &&
            std::fegetround() == FE_DOWNWARD, "configured threshold depended on or changed the caller's rounding mode");
    std::fesetround(previousRounding);
    require(WritePrivateProfileStringW(section, key, L"0.15000000000000000", ini.c_str()) &&
            saveTrayPinned(false) && stored() == L"0.15000000000000000", "explicit default spelling changed");
    require(WritePrivateProfileStringW(section, key, nullptr, ini.c_str()) &&
            WritePrivateProfileStringW(section, L"TreasurePresencePpm", L"180125", ini.c_str()) &&
            loadTaskOptions().get(OptionId::TreasurePresence) == 180125, "legacy PPM fallback lost");
    std::setlocale(LC_NUMERIC,"C");
}
void testPreferences() {
    PrivateProfile profile;
    auto prefs = loadOverlayPreferences();
    require(prefs.enabled && !prefs.position.placed(), "first launch should enable the left bar");
    require(!loadTaskSwitches().any() && !loadTrayPinned(), "first launch should disable all tasks and unpin the tray");
    const auto first = loadStarOptions();
    require(first.requireArc && first.clickLog && first.drawDebug, "first launch Star Link defaults");
    StarOptions options;
    options.cooldownMs = 417;
    require(saveStarOptions(options), "could not save the existing task settings");
    const auto settingsPath = profile.root + L"\\ok-ap-lite\\settings.ini";
    require(WritePrivateProfileStringW(L"StarLink", L"ClickLog", L"0", settingsPath.c_str()) &&
                WritePrivateProfileStringW(L"StarLink", L"DebugBoxes", L"0", settingsPath.c_str()) &&
                WritePrivateProfileStringW(L"Custom", L"Untouched", L"kept", settingsPath.c_str()),
            "could not stage legacy diagnostic settings");
    const auto migrated = loadAppSettings();
    require(migrated.options.star.requireArc && !migrated.options.star.clickLog &&
                !migrated.options.star.drawDebug && migrated.options.star.cooldownMs == 417 &&
                migrated.options.autoRecordGamePath &&
                saveAppSettings(migrated),
            "legacy Star Link or auto-record settings were lost");
    require(WritePrivateProfileStringW(L"General", L"AutoRecordGamePath", L"", settingsPath.c_str()) &&
                loadTaskOptions().autoRecordGamePath,
            "blank AutoRecordGamePath did not fall back to default true");
    require(WritePrivateProfileStringW(L"General", L"AutoRecordGamePath", L"0", settingsPath.c_str()) &&
                !loadTaskOptions().autoRecordGamePath,
            "explicit AutoRecordGamePath=0 was not respected");
    require(WritePrivateProfileStringW(L"General", L"AutoRecordGamePath", nullptr, settingsPath.c_str()),
            "could not restore missing AutoRecordGamePath");
    wchar_t custom[8]{};
    require(GetPrivateProfileStringW(L"Custom", L"Untouched", L"", custom, 8, settingsPath.c_str()) == 4 &&
                std::wcscmp(custom, L"kept") == 0,
            "unrelated INI entries were lost");
    auto edited = migrated;
    const std::wstring multiline = L"  ^红.{1,2}果$  \r\n\\d+，[^木,枝]\n\t🌿\r  ";
    const std::wstring large = multiline + std::wstring(80000, L'矿') + L"\r\n末尾  ";
    require(edited.options.setText(OptionId::PickupRules, large) &&
                edited.options.setText(OptionId::GameExecutable, L"D:\\蓝色星原\\AzurPromilia.exe") &&
                edited.options.setText(OptionId::MiningRules, L"\\s+  ") &&
                edited.options.setText(OptionId::LoggingRules, L"\n伐木\r") &&
                !edited.options.setText(OptionId::Language, large),
            "text option routing");
    for (auto update : std::initializer_list<std::pair<OptionId, int>>{{OptionId::CollectMining, 1},
                                                                       {OptionId::Language, 4},
                                                                       {OptionId::UidBlur, 1},
                                                                       {OptionId::UidAlgorithm, 0},
                                                                       {OptionId::UidInterval, 420},
                                                                       {OptionId::CaptureMode, 4},
                                                                       {OptionId::LaunchDX11, 1},
                                                                       {OptionId::Jenga, 1},
                                                                       {OptionId::JengaLead, 73},
                                                                       {OptionId::TreasureStable, 9},
                                                                       {OptionId::TreasurePresence, 180125},
                                                                       {OptionId::DailyCommission, 1},
                                                                       {OptionId::CommissionStage, 8},
                                                                       {OptionId::ClaimDeleteMail, 0},
                                                                       {OptionId::DebugMethod, 3},
                                                                       {OptionId::DebugAspect, 2250}})
        require(edited.options.set(update.first, update.second), "set numeric/choice option");
    require(saveAppSettings(edited), "save rich UTF-16 options");
    edited.options.set(OptionId::UiLanguage,3);
    edited.options.set(OptionId::CollectNameFilter,1);
    require(saveAppSettings(edited),"independent UI language and pickup mode save");
    const auto full = loadTaskOptions();
    require(full.uiLanguage==3 && full.language==4 && full.collection.filterNames,"UI/game language and name mode round trip");
    require(
        full.collection.pickupBlacklist == large && full.collection.miningBlacklist == L"\\s+  " &&
            full.collection.loggingBlacklist == L"\n伐木\r" && full.collection.mining && full.language == 4 &&
            full.uidBlur && !full.uidAlgorithm && full.uidIntervalMs == 420 &&
            full.captureMode == device::CaptureMode::renderFull && full.launchDX11 &&
            full.gameExecutable == L"D:\\蓝色星原\\AzurPromilia.exe" && full.minigames.jenga &&
            full.minigames.jengaOptions.inputLeadMs == 73 && full.minigames.treasureOptions.stableFrames == 9 &&
            full.get(OptionId::TreasurePresence) == 180125 && full.daily.commission &&
            full.commission.stage == daily::commissionStages[8].name && !full.claim.deleteReadMail &&
            full.debug.method == diagnostics::Method::pydirect && full.debug.bandThresholds.minAspect == 2.25,
        "typed options failed lossless round trip");
    auto mini = optionsFor(TaskGroup::minigame, full);
    for (const auto& spec : minigameOptionSpecs)
        if (!spec.visibleInMenu())
            require(!mini.contains(spec.id), "underscore minigame setting leaked into the menu");
    require(!optionsFor(TaskGroup::general, full).contains(OptionId::UidAlgorithm) &&
                !optionsFor(TaskGroup::general, full).contains(OptionId::UidInterval) &&
                !optionsFor(TaskGroup::general, TaskOptions{}).contains(OptionId::UidAlgorithm),
            "INI-only UID tuning option leaked into menu");
    const TaskOptions defaults;
    auto scoped=full;
    scoped.minigames.treasureOptions.presenceThreshold=defaults.minigames.treasureOptions.presenceThreshold+0.00000001;
    scoped.commission.stage=L"future-custom-stage";
    scoped.debug.bandThresholds.minArea=defaults.debug.bandThresholds.minArea+1;
    require(groupModified(scoped,TaskGroup::minigame) && resetGroup(scoped,TaskGroup::minigame) &&
                !groupModified(scoped,TaskGroup::minigame) && !resetGroup(scoped,TaskGroup::minigame) &&
                scoped.collection.pickupBlacklist==large && scoped.commission.stage==L"future-custom-stage",
            "reset must restore hidden precision, exclude unrelated groups and retain exact text");
    require(resetGroup(scoped,TaskGroup::commission) && scoped.commission.stage==defaults.commission.stage &&
                scoped.debug.bandThresholds.minArea!=defaults.debug.bandThresholds.minArea &&
                resetGroup(scoped,TaskGroup::debugBands) && !groupModified(scoped,TaskGroup::debugBands) &&
                scoped.debug.method==full.debug.method && scoped.daily.commission,
            "reset scope crossed daily or diagnostic group boundaries");
    scoped.autoStartGame=scoped.exitWhenGameExits=scoped.muteWhenBackground=true;
    scoped.startStopKey=4;
    scoped.systemNotifications=false;
    scoped.triggerIntervalMs=250;
    edited.options=scoped;
    require(saveAppSettings(edited),"save basic runtime fields");
    const auto reloaded=loadTaskOptions();
    require(reloaded.autoStartGame && reloaded.exitWhenGameExits && reloaded.muteWhenBackground && !reloaded.systemNotifications &&
                reloaded.startStopKey==4 && reloaded.triggerIntervalMs==250 &&
                resetGroup(scoped,TaskGroup::general) && !groupModified(scoped,TaskGroup::general) &&
                scoped.startStopKey==1 && scoped.triggerIntervalMs==1 && scoped.systemNotifications && scoped.collection.pickupBlacklist==large,
            "basic options round trip and group defaults");
    require(optionGroup(OptionId::MiningRules)==TaskGroup::collection &&
                optionGroup(OptionId::JengaLead)==TaskGroup::minigame &&
                optionGroup(OptionId::AccountOverrides)==TaskGroup::daily,"option ownership");
    TaskSwitches switches;
    PanelCommands commands;
    switches.pickup=true;
    commands.runningOneTime=3;
    require(optionsLocked(TaskGroup::collection,switches,commands) &&
                optionsLocked(TaskGroup::commission,switches,commands) &&
                !optionsLocked(TaskGroup::starLink,switches,commands),"task lock scope");
    commands.paused=true;
    require(!optionsLocked(TaskGroup::collection,switches,commands) &&
                optionsLocked(TaskGroup::commission,switches,commands),"paused collector and running one-time task");
    commands.paused=false;
    commands.overlayEditing=true;
    require(!optionsLocked(TaskGroup::collection,switches,commands) &&
                optionsLocked(TaskGroup::commission,switches,commands),"editing suspension and running daily scope");
    commands.overlayEditing=false;
    switches.pickup=false;
    commands.runningGroups=groupMask(TaskGroup::collection)|groupMask(TaskGroup::sprint);
    require(optionsLocked(TaskGroup::collection,switches,commands) &&
                optionsLocked(TaskGroup::sprint,switches,commands) &&
                !optionsLocked(TaskGroup::general,switches,commands),"execution between trigger ticks");
    prefs.enabled = false;
    prefs.position = {1362, 4873};
    require(saveOverlayPreferences(prefs), "could not save bar position");
    auto read = loadOverlayPreferences();
    require(!read.enabled && read.position.x == 1362 && read.position.y == 4873, "bar preference round trip failed");
    require(loadStarOptions().cooldownMs == 417, "bar preferences overwrote task settings");

    const TaskSwitches wanted{true, false, true, true};
    require(saveTaskSwitches(wanted) && saveTrayPinned(true), "could not save task switches or pinned state");
    const auto loadedTasks = loadTaskSwitches();
    require(loadedTasks.dialogs && !loadedTasks.star && loadedTasks.pickup && loadedTasks.sprint,
            "task switch round trip failed");
    require(loadTrayPinned(), "tray pinned round trip failed");
    require(loadStarOptions().cooldownMs == 417, "task/tray saves overwrote StarLink settings");

    options.requireArc = false;
    require(saveStarOptions(options), "could not update StarLink settings");
    require(!loadStarOptions().requireArc, "hidden arc setting should remain configurable through the INI");
    const auto afterStar = loadTaskSwitches();
    require(afterStar.dialogs && !afterStar.star && afterStar.pickup && afterStar.sprint && loadTrayPinned(),
            "saving StarLink settings overwrote task switches or pinned state");

    const std::wstring blockTmp = profile.root + L"\\ok-ap-lite\\settings.ini.tmp";
    AppSettings cur{};
    cur.options.star = options;
    require(saveAppSettings(cur), "could not write initial AppSettings");

    require(CreateDirectoryW(blockTmp.c_str(), nullptr) != FALSE, "could not stage settings save failure");
    cur.tasks.dialogs = true;
    require(!saveAppSettings(cur), "saveAppSettings succeeded despite blocked temp file");
    require(!loadAppSettings().tasks.dialogs, "failed task save modified disk");

    require(RemoveDirectoryW(blockTmp.c_str()) != FALSE, "could not unblock settings temp path");
    cur.pinned = true;
    require(saveAppSettings(cur), "saveAppSettings failed after unblocking");
    const auto check1 = loadAppSettings();
    require(check1.tasks.dialogs && check1.pinned && check1.options.star.cooldownMs == 417 && !check1.options.star.requireArc,
            "saving pinned after failed task save lost unpersisted task change");

    require(CreateDirectoryW(blockTmp.c_str(), nullptr) != FALSE, "could not stage second settings save failure");
    cur.pinned = false;
    require(!saveAppSettings(cur), "saveAppSettings succeeded despite blocked temp file");
    require(loadAppSettings().pinned, "failed pin save modified disk");

    require(RemoveDirectoryW(blockTmp.c_str()) != FALSE, "could not unblock settings temp path");
    cur.tasks.sprint = true;
    require(saveAppSettings(cur), "saveAppSettings failed after second unblock");
    const auto check2 = loadAppSettings();
    require(!check2.pinned && check2.tasks.dialogs && check2.tasks.sprint && check2.options.star.cooldownMs == 417,
            "saving task after failed pin save lost unpersisted pin change");
}

struct Host {
    GameOverlay overlay;
    TaskSwitches tasks;
    TaskOptions options;
    PanelCommands commands;
    OverlayPosition position;
    bool paused{}, failOptionSave{}, failPositionSave{};
    unsigned locks{}, closes{}, moves{};
    int lastManage{}, dailyActions{}, characterActions{}, textSaves{}, resets{};
    Host() { commands.installedComponents = ~0u; }
};

LRESULT CALLBACK hostProc(HWND window, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NCCREATE) {
        auto create = reinterpret_cast<CREATESTRUCTW*>(l);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* state = reinterpret_cast<Host*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (state) {
        if (msg == kPanelToggle) {
            for (const auto& task : trayTasks) if (int(w) == task.id) {
                bool& value = state->tasks.*task.enabled;
                value = !value;
            }
            state->overlay.setSettingsSaveFailed(false);
        } else if (msg == kPanelOption) {
            if(optionsLocked(optionGroup(static_cast<OptionId>(w)),state->tasks,state->commands))return FALSE;
            if (state->failOptionSave) {
                state->overlay.setSettingsSaveFailed(true);
                return FALSE;
            }
            if (!state->options.set(static_cast<OptionId>(w), static_cast<int>(l))) return FALSE;
            state->overlay.setSettingsSaveFailed(false);
        } else if (msg == kResetTaskOptions) {
            const auto group=static_cast<TaskGroup>(w);
            if(optionsLocked(group,state->tasks,state->commands) || !resetGroup(state->options,group))return FALSE;
            ++state->resets;
        } else if (msg == kPanelPageChanged) {
            state->commands.page = static_cast<PanelPage>(w);
        } else if (msg == kRunOneTime) {
            ++state->dailyActions;
            state->commands.runningOneTime = state->commands.runningOneTime == int(w) ? 0 : static_cast<int>(w);
        } else if (msg == kManageSettings)
            state->lastManage = static_cast<int>(w);
        else if (msg == kOpenCharacters)
            ++state->characterActions;
        else if (msg == WM_COPYDATA) {
            const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(l);
            if (!data || !state->overlay.owns(reinterpret_cast<HWND>(w)) || !data->lpData)
                return FALSE;
            auto id = static_cast<OptionId>(data->dwData & 0xffffu);
            if(optionsLocked(optionGroup(id),state->tasks,state->commands))return FALSE;
            if (!state->options.setText(id, static_cast<const wchar_t*>(data->lpData)))
                return FALSE;
            ++state->textSaves;
        } else if (msg == kOverlayPause)
            state->paused = !state->paused;
        else if (msg == kOverlayLock) { ++state->locks; return 0; }
        else if (msg == kOverlayClose) { ++state->closes; return 0; }
        else if (msg == kOverlayMoved) {
            ++state->moves;
            state->position = {static_cast<int>(w), static_cast<int>(l)};
            const bool saved = !state->failPositionSave && saveOverlayPreferences({true, state->position});
            state->overlay.setPositionSaveFailed(!saved);
            return saved;
        } else return DefWindowProcW(window, msg, w, l);
        state->commands.paused=state->paused;
        state->overlay.update(state->tasks, state->options, state->paused, true, true, state->commands);
        return TRUE;
    }
    return DefWindowProcW(window, msg, w, l);
}

void pump() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

void settle(DWORD milliseconds) {
    const auto end = GetTickCount64() + milliseconds;
    for (;;) {
        pump();
        const auto now = GetTickCount64();
        if (now >= end) return;
        MsgWaitForMultipleObjectsEx(0, nullptr, static_cast<DWORD>(end - now), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
}

HWND hudField(HWND panel, int id) {
    if (auto direct = GetDlgItem(panel, id))
        return direct;
    for (const auto* name : {L"OkApTaskOptions", L"OkApTaskChoices", L"OkApTaskChoiceGroup"}) {
        auto popup = FindWindowW(name, nullptr);
        for (auto owner = popup; owner; owner = GetWindow(owner, GW_OWNER))
            if (owner == panel) {
                if (auto child = GetDlgItem(popup, id))
                    return child;
                break;
            }
    }
    return nullptr;
}
void click(HWND panel, int id) {
    HWND control = hudField(panel, id);
    if (!control)
        std::fprintf(stderr, "missing HUD row %d\n", id);
    require(control != nullptr, "overlay control is missing");
    SendMessageW(control, BM_CLICK, 0, 0);
    pump();
}

RECT bounds(HWND window) {
    RECT r{};
    require(window && GetWindowRect(window, &r), "unavailable window bounds");
    return r;
}

void expectSideAnchor(HWND root,HWND side,const RECT& original,bool opensRight) {
    // Motion enters from 8 DIP inside the owner, then snaps to its exact published edge.
    // A 200% desktop therefore legitimately overlaps by 16 physical pixels on frame one.
    const int offset=MulDiv(8,GetDpiForWindow(side),96);
    auto overlap=[&]{
        auto rc=bounds(side);return opensRight ? original.right-rc.left : rc.right-original.left;
    };
    const int first=overlap();
    require(first>=0 && first<=offset,"HUD sidepane started outside its entrance animation");
    const auto until=GetTickCount64()+1500;
    while(overlap()!=0 && GetTickCount64()<until)settle(16);
    const auto now=bounds(root);
    require(overlap()==0 && EqualRect(&now,&original),"HUD sidepane did not settle flush with its unchanged anchor");
}

RECT gameArea(HWND window) {
    RECT r{};
    require(GetClientRect(window, &r) != FALSE, "unavailable game client");
    MapWindowPoints(window, nullptr, reinterpret_cast<POINT*>(&r), 2);
    return r;
}

void resizeGameClient(HWND game, int x, int y, int widthDip, int heightDip) {
    // PMv2 window sizes are physical pixels; reserve the same logical client
    // area at every DPI, including the non-client frame around it.
    const UINT dpi = GetDpiForWindow(game);
    require(dpi != 0, "unavailable game DPI");
    RECT outer{0, 0, MulDiv(widthDip, dpi, 96), MulDiv(heightDip, dpi, 96)};
    require(AdjustWindowRectExForDpi(&outer, static_cast<DWORD>(GetWindowLongPtrW(game, GWL_STYLE)),
                                   GetMenu(game) != nullptr,
                                   static_cast<DWORD>(GetWindowLongPtrW(game, GWL_EXSTYLE)), dpi) != FALSE,
            "could not size the game client for its DPI");
    require(SetWindowPos(game, nullptr, x, y, outer.right - outer.left, outer.bottom - outer.top,
                         SWP_NOZORDER | SWP_NOACTIVATE) != FALSE,
            "could not resize the game client");
}

void expectCompact(HWND game, HWND window) {
    const RECT area = gameArea(game), panel = bounds(window);
    require(panel.left >= area.left && panel.top >= area.top && panel.right <= area.right && panel.bottom <= area.bottom,
            "status bar escaped the game client");
    require(panel.right - panel.left < (area.right - area.left) / 2 && panel.bottom - panel.top < (area.bottom - area.top) / 2,
            "collapsed panel occupies too much of the game");
    require(!FindWindowW(L"OkApGameScrim", nullptr), "background scrim covers the game");
}

// Inspect the Unified Scheme B single-tier header (top Breathing Status Crown + coaxial 3-category rotary dial).
// Excludes only the top-right lock/close micro-icon buttons whose hover/focus ring is independent of save state.
std::vector<std::uint32_t> headerPixels(HWND panel) {
    RECT client{};
    require(GetClientRect(panel, &client), "header bounds unavailable");
    const auto dpi = GetDpiForWindow(panel);
    const int hdrH = MulDiv(30, dpi, 96);
    const int topH = MulDiv(30, dpi, 96);
    const int actW = MulDiv(40, dpi, 96);
    require(client.right > actW && hdrH > 0, "empty header bounds");
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = client.right;
    info.bmiHeader.biHeight = -hdrH;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits{};
    HBITMAP bitmap = dc ? CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (!bitmap || !bits) {
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        throw "header bitmap unavailable";
    }
    auto old = SelectObject(dc, bitmap);
    ZeroMemory(bits, static_cast<SIZE_T>(client.right) * hdrH * sizeof(std::uint32_t));
    SendMessageW(panel, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
    GdiFlush();
    const auto* pixels = static_cast<const std::uint32_t*>(bits);
    std::vector<std::uint32_t> result(pixels, pixels + client.right * hdrH);
    for (int y = 0; y < std::min<int>(topH, hdrH); ++y) {
        for (int x = std::max<int>(0, client.right - actW); x < client.right; ++x)
            result[static_cast<std::size_t>(y) * client.right + x] = 0;
    }
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    bool nonempty = false;
    for (auto pixel : result) nonempty |= pixel != 0;
    require(nonempty, "header render was empty");
    return result;
}

std::vector<std::uint32_t> windowPixels(HWND panel, int& outW, int& outH) {
    RECT client{};
    require(GetClientRect(panel, &client) && client.right > 0 && client.bottom > 0, "panel bounds unavailable");
    outW = client.right;
    outH = client.bottom;
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = client.right;
    info.bmiHeader.biHeight = -client.bottom;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits{};
    HBITMAP bitmap = dc ? CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (!bitmap || !bits) {
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        throw "panel bitmap unavailable";
    }
    auto old = SelectObject(dc, bitmap);
    ZeroMemory(bits, static_cast<SIZE_T>(client.right) * client.bottom * sizeof(std::uint32_t));
    SendMessageW(panel, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
    GdiFlush();
    const auto* pixels = static_cast<const std::uint32_t*>(bits);
    std::vector<std::uint32_t> out(pixels, pixels + client.right * client.bottom);
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return out;
}

int nonEmptyPixels(HWND panel) {
    int w{}, h{};
    const auto px = windowPixels(panel, w, h);
    int count = 0;
    for (auto p : px) if (p != 0) ++count;
    return count;
}

void testSaveFeedback(Host& state, HWND panel) {
    auto savePosition = [&] {
        SendMessageW(panel, WM_ENTERSIZEMOVE, 0, 0);
        SendMessageW(panel, WM_EXITSIZEMOVE, 0, 0);
        settle(250);
    };
    auto saveOption = [&] {
        click(panel, 404);
        click(panel, static_cast<int>(visibleStarOptions.front()));
        click(panel, 404);
        settle(250);
    };
    settle(250);
    const auto clean = headerPixels(panel);
    state.failPositionSave = true;
    savePosition();
    const auto positionError = headerPixels(panel);
    require(positionError != clean, "position save failure had no visible feedback");
    saveOption();
    require(headerPixels(panel) == positionError, "successful option save cleared the position failure");

    state.failOptionSave = true;
    saveOption();
    state.failPositionSave = false;
    savePosition();
    const auto optionError = headerPixels(panel);
    require(optionError != clean && optionError != positionError,
            "successful position save hid the outstanding option failure");
    savePosition();
    require(headerPixels(panel) == optionError, "repeated position save cleared the option failure");
    state.failOptionSave = false;
    saveOption();
    require(headerPixels(panel) == clean, "successful option save did not clear its own failure");

    click(panel, kDialogId);
    settle(250);
    const auto taskEnabled = headerPixels(panel);
    click(panel, kDialogId);
    state.failOptionSave = true;
    click(panel, 404);
    HWND option = hudField(panel, static_cast<int>(visibleStarOptions.front()));
    require(option != nullptr, "option missing for immediate task-save recovery");
    // Do not pump between the failed option save and the successful task save:
    // a delayed failure notification must not overwrite the newer result.
    SendMessageW(option, BM_CLICK, 0, 0);
    SendMessageW(GetDlgItem(panel, kDialogId), BM_CLICK, 0, 0);
    click(panel, 404);
    settle(250);
    require(headerPixels(panel) == taskEnabled, "successful task save retained or resurrected the option warning");
    click(panel, kDialogId);
    settle(250);
    require(headerPixels(panel) == clean, "task-save recovery did not restore the clean editor header");
    state.failOptionSave = false;
}

HWND testPositionSavePersistence(Host& state, HWND owner, HWND game, const PrivateProfile& profile) {
    auto show = [&](bool edit) {
        require(state.overlay.show(owner, game, edit, state.tasks, state.options, state.paused, true, true,
                                   state.commands),
                "could not reopen the status bar during save recovery");
        settle(400);
    };
    HWND panel = state.overlay.editorWindow();
    const auto clean = headerPixels(panel);
    const auto previous = state.position;
    require(saveOverlayPreferences({true, previous}), "could not save the initial overlay position");
    const auto blocked = profile.root + L"\\ok-ap-lite\\overlay.ini.tmp";
    require(CreateDirectoryW(blocked.c_str(), nullptr) != FALSE, "could not block overlay position saving");
    const RECT initial = bounds(panel);
    SendMessageW(panel, WM_ENTERSIZEMOVE, 0, 0);
    SetWindowPos(panel, nullptr, initial.left + 36, initial.top + 18, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    SendMessageW(panel, WM_EXITSIZEMOVE, 0, 0);
    settle(250);
    const auto disk = loadOverlayPreferences();
    require(state.overlay.positionSaveFailed() &&
            (state.position.x != previous.x || state.position.y != previous.y) &&
            disk.position.x == previous.x && disk.position.y == previous.y,
            "failed position save did not retain a distinct pending position");
    const auto failed = headerPixels(panel);
    require(failed != clean, "failed overlay write had no editor feedback");

    show(false);
    HWND hud = FindWindowW(L"OkApGameHud", nullptr);
    wchar_t title[256]{};
    require(state.overlay.positionSaveFailed() && GetWindowTextW(hud, title, 256) > 0 &&
            std::wcsstr(title, L"位置未保存") && nonEmptyPixels(hud) > 0,
            "locking discarded the unsaved-position warning");
    int fW{}, fH{};
    const auto failedHudPixels = windowPixels(hud, fW, fH);
    const RECT failedHud = bounds(hud);
    state.overlay.hide();
    state.overlay.setPosition(state.position);
    show(true);
    panel = state.overlay.editorWindow();
    require(state.overlay.positionSaveFailed() && headerPixels(panel) == failed,
            "recreating the editor discarded the unsaved-position warning");
    require(saveAppSettings({state.options, state.tasks, false}), "could not save independent task settings");
    state.overlay.setStatus(L"ok-ap · 已连接");
    settle(250);
    require(state.overlay.positionSaveFailed() && headerPixels(panel) == failed,
            "another settings save or runtime status cleared the position warning");

    require(RemoveDirectoryW(blocked.c_str()) != FALSE, "could not unblock overlay position saving");
    require(saveOverlayPreferences({false, state.position}), "could not save pending position with overlay preferences");
    state.overlay.setPositionSaveFailed(false);
    settle(250);
    const auto recovered = loadOverlayPreferences();
    require(!state.overlay.positionSaveFailed() && !recovered.enabled &&
            recovered.position.x == state.position.x && recovered.position.y == state.position.y &&
            headerPixels(panel) == clean,
            "successful overlay preference save did not clear the persisted position warning");
    show(false);
    hud = FindWindowW(L"OkApGameHud", nullptr);
    const RECT cleanHud = bounds(hud);
    int cW{}, cH{};
    const auto cleanHudPixels = windowPixels(hud, cW, cH);
    require(GetWindowTextW(hud, title, 256) > 0 && !std::wcsstr(title, L"位置未保存") &&
            (cleanHud.right - cleanHud.left) <= (failedHud.right - failedHud.left) &&
            failedHudPixels != cleanHudPixels,
            "saved position warning did not update locked capsule border cleanly");
    show(true);
    return state.overlay.editorWindow();
}

void hover(HWND row, HWND timerTarget, UINT timer) {
    require(row && timerTarget, "hover row missing");
    SendMessageW(row, WM_MOUSEMOVE, 0, MAKELPARAM(7, 9));
    // In a private non-input desktop use the same due timer as the real pointer.
    SendMessageW(timerTarget, WM_TIMER, timer, 0);
}
void editOnPanel(HWND panel, OptionId id, const wchar_t* value, bool readOnly = false) {
    click(panel, static_cast<int>(id));
    auto edit = hudField(panel, 2198);
    require(edit && GetFocus() == edit && !FindWindowW(L"#32770", nullptr), "HUD did not use the inline EDIT");
    require(bool(GetWindowLongPtrW(edit, GWL_STYLE) & ES_READONLY) == readOnly, "inline read-only state");
    if (!readOnly)
        SetWindowTextW(edit, value);
    SendMessageW(edit, WM_KEYDOWN, readOnly ? VK_ESCAPE : VK_RETURN, 0);
    pump();
}
void testPages(Host& state, HWND panel) {
    auto field = [&](OptionId id) { return hudField(panel, static_cast<int>(id)); };
    auto select = [&](OptionId id) { click(panel, static_cast<int>(id)); };
    constexpr int tab = overlay::categoryId;
    require(GetDlgItem(panel, tab) && !GetDlgItem(panel, tab + 1) && !GetDlgItem(panel, tab + 2),
            "editor should have exactly one category button");
    const auto area = bounds(panel), category = bounds(GetDlgItem(panel, tab)),
               first = bounds(GetDlgItem(panel, kDialogId));
    const auto lock = bounds(GetDlgItem(panel, 405)), close = bounds(GetDlgItem(panel, 403));
    const auto dpi = GetDpiForWindow(panel);
    require(category.right - category.left >= MulDiv(90, dpi, 96) &&
                category.right <= lock.left && category.bottom <= first.top &&
                lock.right <= close.left && close.right <= area.right &&
                first.top - area.top == MulDiv(30, dpi, 96) + MulDiv(3, dpi, 96),
            "Unified Scheme B 1-tier rotary header geometry or task row height is incorrect");
    click(panel, tab);
    require(state.commands.page == PanelPage::daily && !GetDlgItem(panel, kDialogId) &&
                GetDlgItem(panel, firstDailyId + 5) && !GetDlgItem(panel, firstDailyId + 6),
            "daily category or debug gate");
    click(panel, firstDailyId + 1);
    require(state.commands.runningOneTime == 2 && state.dailyActions == 1 &&
                SendDlgItemMessageW(panel, firstDailyId + 1, BM_GETCHECK, 0, 0) == BST_CHECKED,
            "daily run");
    click(panel, firstDailyId);
    require(state.dailyActions == 1, "running job switched without stopping");
    click(panel, firstDailyId + 1);
    require(!state.commands.runningOneTime && state.dailyActions == 2, "daily stop");
    const auto rootBefore = bounds(panel);
    hover(GetDlgItem(panel, firstDailyId + 2), panel, 11);
    auto side = FindWindowW(L"OkApTaskOptions", nullptr);
    require(side && GetWindow(side, GW_OWNER) == panel && state.overlay.owns(side),
            "task did not anchor its sidepane to the HUD");
    expectSideAnchor(panel,side,rootBefore,true);
    hover(field(OptionId::CommissionStage), side, 2);
    auto groups = FindWindowW(L"OkApTaskChoices", nullptr);
    require(groups && GetWindow(groups, GW_OWNER) == side, "commission groups");
    hover(GetDlgItem(groups, 1603), side, 2);
    auto values = FindWindowW(L"OkApTaskChoiceGroup", nullptr);
    require(values && GetWindow(values, GW_OWNER) == groups, "commission choices");
    SendDlgItemMessageW(values, 1503, WM_KEYDOWN, VK_LEFT, 0);
    require(!IsWindow(values) && IsWindow(groups), "return to parent group");
    click(panel, 1603);
    click(panel, 1503);
    require(state.options.commission.stage == daily::commissionStages[3].name && IsWindow(side),
            "choice did not keep anchored options");
    SendDlgItemMessageW(panel, firstDailyId, WM_KEYDOWN, VK_RIGHT, 0);
    select(OptionId::DailyMulti);
    require(!field(OptionId::AccountList) && field(OptionId::AccountOverrides), "missing unified account configuration");
    select(OptionId::DailyIndependent);
    require(field(OptionId::AccountOverrides), "missing account overrides");
    select(OptionId::AccountOverrides);
    require(hudOptionsOpen(panel, kAccountsRow) && !FindWindowW(L"OkApAccountManager", nullptr),
            "account command left HUD");
    require(state.commands.page == PanelPage::manage && !GetDlgItem(panel, firstDailyId),
            "management category");
    click(panel, kAccountsRow);
    require(hudOptionsOpen(panel, kAccountsRow) && !FindWindowW(L"OkApAccountManager", nullptr),
            "account management left the compact HUD");
    click(panel, kGeneralRow);
    select(OptionId::Language);
    const auto footer = bounds(GetDlgItem(panel, 402));
    SendMessageW(panel, WM_VSCROLL, SB_BOTTOM, 0);
    const auto fixedFooter = bounds(GetDlgItem(panel, 402));
    require(EqualRect(&footer, &fixedFooter) && IsWindowVisible(hudField(panel, 1506)),
            "choices moved the HUD footer");
    click(panel, 1504);
    require(state.options.language == 4 && field(OptionId::Language), "game language selection");
    select(OptionId::CaptureMode);
    click(panel, 1504);
    require(state.options.captureMode == device::CaptureMode::renderFull, "capture mode selection");
    select(OptionId::GameExecutable);
    require(state.lastManage == static_cast<int>(OptionId::GameExecutable), "game picker routing");
    select(OptionId::LaunchGame);
    require(state.lastManage == static_cast<int>(OptionId::LaunchGame), "launch/cancel routing");
    state.commands.launchingGame=true;
    state.overlay.update(state.tasks,state.options,state.paused,true,true,state.commands);
    wchar_t launchTitle[32]{};
    GetWindowTextW(field(OptionId::LaunchGame),launchTitle,32);
    require(std::wcscmp(launchTitle,L"取消启动")==0,"running launcher not reflected by the overlay action");
    state.commands.launchingGame=false;
    state.overlay.update(state.tasks,state.options,state.paused,true,true,state.commands);
    require(!field(OptionId::UidAlgorithm) && !field(OptionId::UidInterval), "INI-only UID tuning visible in menu");
    select(OptionId::UidBlur);
    require(state.options.uidBlur && !field(OptionId::UidAlgorithm) && !field(OptionId::UidInterval),
            "UID blur toggle or INI-only hiding broken");
    select(OptionId::MuteWhenBackground);
    require(state.options.muteWhenBackground, "mute when background toggle failed");
    click(panel, tab);
    require(state.commands.page == PanelPage::triggers && GetDlgItem(panel, kStarId), "category cycle");
    SendDlgItemMessageW(panel, kPickupId, WM_KEYDOWN, VK_RIGHT, 0);
    require(!hudField(panel, kResetOptionsRow) && field(OptionId::MiningRules), "collection default rows");
    editOnPanel(panel,OptionId::MiningRules,L"",true);
    require(!state.textSaves && state.options.collection.miningBlacklist.empty(), "read-only input saved text");
    click(panel, 402);
    require(state.paused, "pause collector");
    select(OptionId::MiningRules);
    auto edit = hudField(panel, 2198);
    require(edit && GetFocus() == edit && state.overlay.owns(edit), "inline field lost HUD ownership");
    SetWindowTextW(edit, L"  ^尘石$  \r\n\\d+");
    SendMessageW(edit, WM_IME_STARTCOMPOSITION, 0, 0);
    SendMessageW(edit, WM_KEYDOWN, VK_RETURN, 0);
    require(IsWindow(edit) && !state.textSaves, "IME confirmation triggered save");
    state.overlay.update(state.tasks,state.options,state.paused,true,true,state.commands);
    require(GetFocus() == edit, "HUD data refresh stole text focus");
    SendMessageW(edit, WM_IME_ENDCOMPOSITION, 0, 0);
    SendMessageW(edit, WM_KEYDOWN, VK_RETURN, 0);
    pump();
    require(state.textSaves == 1 && state.options.collection.miningBlacklist == L"  ^尘石$  \n\\d+",
            "UTF-16 row input");
    require(hudField(panel, kResetOptionsRow), "modified collection lacks reset");
    click(panel, 402);
    click(panel, kResetOptionsRow);
    require(!state.resets, "running collector accepted reset");
    state.commands.overlayEditing = true;
    state.overlay.update(state.tasks, state.options, state.paused, true, true, state.commands);
    click(panel,kResetOptionsRow);
    click(panel,kResetOptionsRow);
    require(state.resets == 1 && state.options.collection.miningBlacklist.empty() &&
                !hudField(panel, kResetOptionsRow) &&
                state.options.commission.stage == daily::commissionStages[3].name && state.tasks.pickup,
            "scoped reset");
    state.commands.overlayEditing = false;
    state.overlay.update(state.tasks, state.options, state.paused, true, true, state.commands);
    SendDlgItemMessageW(panel, kPickupId, WM_KEYDOWN, VK_LEFT, 0);
    state.commands.debug = true;
    state.overlay.update(state.tasks, state.options, state.paused, true, true, state.commands);
    click(panel, tab);
    require(GetDlgItem(panel, firstDailyId + 10), "debug tools not reachable in debug mode");
    SendDlgItemMessageW(panel,firstDailyId+10,WM_KEYDOWN,VK_RIGHT,0);
    require(field(OptionId::TeleportPoint),"teleport option not visible in overlay");
    click(panel,static_cast<int>(OptionId::TeleportPoint));
    require(hudField(panel, 1600) && !hudField(panel, 1500), "map groups must precede destinations");
    click(panel, 1600);
    click(panel, 1501);
    require(state.options.debug.teleportPoint==waypoints::destinations[1].key,"overlay chose the wrong waypoint ID");
    SendDlgItemMessageW(panel, firstDailyId + 8, WM_KEYDOWN, VK_RIGHT, 0);
    require(field(OptionId::DebugV) && !field(OptionId::DebugBandDuration), "hidden diagnostic fields exposed");
    state.commands.debug = false;
    state.overlay.update(state.tasks, state.options, state.paused, true, true, state.commands);
    require(!GetDlgItem(panel, firstDailyId + 10) && !field(OptionId::DebugV),
            "debug controls survived leaving debug mode");
    click(panel, tab);
    require(!GetDlgItem(panel,kTemplateShotRow) && !GetDlgItem(panel,kTemplateEditorRow) && !GetDlgItem(panel,kFullOcrRow),"debug management shown in regular mode");
    state.commands.debug=true;
    state.overlay.update(state.tasks,state.options,state.paused,true,true,state.commands);
    click(panel,kTemplateEditorRow);require(state.lastManage==kTemplateEditorRow,"template editor was not routed");
    click(panel,kTemplateShotRow);require(state.lastManage==kTemplateShotRow,"template capture was not routed");
    click(panel,kFullOcrRow);require(state.lastManage==kFullOcrRow,"full OCR was not routed");
    state.commands.debug=false;
    state.overlay.update(state.tasks,state.options,state.paused,true,true,state.commands);
    require(!GetDlgItem(panel,kTemplateShotRow) && !GetDlgItem(panel,kTemplateEditorRow) && !GetDlgItem(panel,kFullOcrRow),"stale debug management items");
    click(panel, tab);
    require(GetDlgItem(panel, kDialogId) && !field(OptionId::MiningRules), "return to original tasks");
}

thread_local bool japaneseHud{};
const wchar_t* testTranslation(const wchar_t* text) {
    if(!std::wcscmp(text,L"快速奔跑角色数量"))return japaneseHud?L"ダッシュを切り替えるキャラクター人数（長いラベル）":L"Number of sprint switch characters (long localized label)";
    if(!std::wcscmp(text,L"自动冲刺"))return japaneseHud?L"自動ダッシュ":L"Auto Sprint";
    if(!std::wcscmp(text,L"冲刺"))return japaneseHud?L"ダッシュ":L"Sprint";
    if(!std::wcscmp(text,L"暂停任务"))return japaneseHud?L"タスクを一時停止":L"Pause tasks";
    if(!std::wcscmp(text,L"锁定浮层"))return japaneseHud?L"オーバーレイをロック":L"Lock overlay";
    if(!std::wcscmp(text,L"常驻"))return japaneseHud?L"常駐":L"Triggers";
    return text;
}
void testLocalizedHud(Host& state,HWND owner,HWND game) {
    struct Restore {
        i18n::Lookup old=i18n::lookup;
        i18n::Compose composition=i18n::compose;
        ~Restore(){i18n::lookup=old;i18n::compose=composition;}
    } restore;
    auto show=[&](bool edit){
        require(state.overlay.show(owner,game,edit,state.tasks,state.options,state.paused,true,true,state.commands),"localized HUD");
        settle(240);
    };
    state.overlay.hide();
    state.tasks = {};
    state.tasks.sprint = true;
    state.paused = false;
    state.commands = {};
    state.commands.installedComponents = ~0u;
    i18n::lookup=nullptr;i18n::compose=nullptr;
    show(true);
    const UINT dpi=GetDpiForWindow(state.overlay.editorWindow());
    const auto base=bounds(state.overlay.editorWindow());
    require(base.right-base.left>=MulDiv(114,dpi,96) && base.right-base.left<=MulDiv(220,dpi,96),
            "default Chinese layout exceeded [114, 220] dip bounds");
    for(bool jp:{false,true}) {
        state.overlay.hide();japaneseHud=jp;i18n::lookup=testTranslation;
        state.options.uiLanguage=jp?4:3;show(true);auto panel=state.overlay.editorWindow();
        wchar_t label[160]{};
        GetWindowTextW(GetDlgItem(panel,kSprintId),label,160);
        require(!std::wcscmp(label,testTranslation(L"自动冲刺")),"localized native task name");
        SendDlgItemMessageW(panel,kSprintId,WM_KEYDOWN,VK_RIGHT,0);settle(200);
        const auto id=static_cast<int>(OptionId::SprintCharacters);
        auto button = hudField(panel, id);
        GetWindowTextW(button, label, 160);
        require(!std::wcscmp(label,testTranslation(L"快速奔跑角色数量")),"localized setting accessibility");
        HDC dc=GetDC(button);auto old=SelectObject(dc,reinterpret_cast<HFONT>(SendMessageW(button,WM_GETFONT,0,0)));SIZE size{};
        GetTextExtentPoint32W(dc,label,static_cast<int>(std::wcslen(label)),&size);SelectObject(dc,old);ReleaseDC(button,dc);
        const auto area=bounds(panel);
        const auto column = bounds(GetParent(button));
        require(column.right - column.left >= size.cx + MulDiv(36, dpi, 96) &&
                column.right - column.left <= MulDiv(360, dpi, 96),
                "long translated option does not fit its own pane");
        const auto cycle=bounds(GetDlgItem(panel,overlay::categoryId)),lock=bounds(GetDlgItem(panel,405)),close=bounds(GetDlgItem(panel,403));
        require(cycle.right<=lock.left && lock.right<=close.left && close.right<=area.right,"localized header actions overlap");
        const auto pause=bounds(GetDlgItem(panel,402)),footer=bounds(GetDlgItem(panel,401));
        require(pause.right<=footer.left && footer.bottom<=area.bottom && IsWindowVisible(GetDlgItem(panel,402)),"localized footer clipped");
        click(panel,402);require(state.paused,"localized pause");click(panel,402);require(!state.paused,"localized resume");
        show(false);auto hud=FindWindowW(L"OkApGameHud",nullptr);GetWindowTextW(hud,label,160);
        require(std::wcsstr(label,testTranslation(L"冲刺")),"localized selected task missing from locked capsule");
    }
    state.overlay.hide();
}

void testHudAndPinnedTray(Host& state, HWND owner, HWND game) {
    state.tasks = {};
    state.paused = false;
    state.commands = {};
    state.commands.installedComponents = ~0u;
    state.commands.overlayEditing = true;
    state.overlay.setPosition({9500, 1000});
    require(
        showTrayPanel(owner, {350, 275}, state.tasks, L"ok-ap", true, state.options, nullptr, state.commands),
        "pinned tray fixture");
    auto tray = FindWindowW(L"OkApTaskFlyout", nullptr);
    auto show = [&](bool edit) {
        require(state.overlay.show(owner, game, edit, state.tasks, state.options, state.paused, true, true,
                                   state.commands),
                "coexisting HUD");
        settle(210);
    };
    show(true);
    auto panel = state.overlay.editorWindow();
    auto before = bounds(panel);
    hover(GetDlgItem(panel, kSprintId), panel, 11);
    auto side = FindWindowW(L"OkApTaskOptions", nullptr);
    require(tray && IsWindowVisible(tray) && side && GetWindow(side, GW_OWNER) == panel &&
                !state.overlay.owns(tray),
            "HUD consumed pinned tray");
    expectSideAnchor(panel,side,before,false);
    const auto area = gameArea(game), sub = bounds(side);
    require(sub.left >= area.left && sub.right <= area.right && sub.right == before.left,
            "right-edge HUD sidepane did not fit on the left");
    click(panel, int(OptionId::SprintCharacters));
    auto edit = hudField(panel, 2198);
    require(edit && GetFocus() == edit, "real EDIT could not be focused beside HUD");
    auto old = state.options.sprint.characterCount;
    SetWindowTextW(edit, L"invalid");
    SendMessageW(edit, WM_KEYDOWN, VK_RETURN, 0);
    require(IsWindow(edit) && state.options.sprint.characterCount == old,
            "HUD accepted invalid numeric input");
    SendMessageW(edit, WM_KEYDOWN, VK_ESCAPE, 0);
    require(!IsWindow(edit) && state.options.sprint.characterCount == old,
            "Escape did not cancel numeric input");
    require(state.overlay.resumeTextEdit(OptionId::MiningRules), "HUD-originated text resume failed");
    edit = hudField(panel, 2198);
    require(edit && GetFocus() == edit && !FindWindowW(L"#32770", nullptr), "resume opened a different editor");
    SetWindowTextW(edit, L"鉱石");
    const int saves = state.textSaves;
    updateTrayPanel(state.tasks, L"ok-ap", true, state.options, state.commands);
    state.overlay.update(state.tasks, state.options, state.paused, true, true, state.commands);
    require(GetFocus() == edit && hudField(panel, 2198) == edit,
            "host status refresh recreated edit or stole focus");
    show(false);
    auto locked = FindWindowW(L"OkApGameHud", nullptr);
    require(!IsWindow(edit) && !IsWindow(side) && !IsWindow(panel) && IsWindowVisible(tray) && locked &&
                SendMessageW(locked, WM_NCHITTEST, 0, 0) == HTTRANSPARENT,
            "locking retained an editor or hid a pinned tray");
    require(state.textSaves == saves + 1 && state.options.collection.miningBlacklist == L"鉱石",
            "lock lost the valid pending edit");
    require(!state.overlay.resumeTextEdit(OptionId::MiningRules), "late resume reopened a locked HUD");
    hideTrayPanel();
    state.commands.installedComponents = 0;
    show(true);
    panel = state.overlay.editorWindow();
    click(panel, kCombatId);
    SendDlgItemMessageW(panel, kCombatId, WM_KEYDOWN, VK_RETURN, 0);
    require(!state.tasks.combat && !FindWindowW(L"#32770", nullptr),
            "missing component task started or prompted on HUD");
    state.overlay.hide();
}

void testLightHudAndThemeIni(Host& state, HWND owner, HWND game, const PrivateProfile& profile) {
    const auto themeIni = profile.root + L"\\ok-ap-lite\\theme.ini";
    CreateDirectoryW((profile.root + L"\\ok-ap-lite").c_str(), nullptr);
    const wchar_t* iniText =
        L"[General]\r\n"
        L"HudTheme=light\r\n"
        L"CapsuleTheme=light\r\n"
        L"[Layout]\r\n"
        L"MaxMenuWidth=160\r\n";
    HANDLE hf = CreateFileW(themeIni.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    require(hf != INVALID_HANDLE_VALUE, "failed to create theme.ini fixture");
    DWORD written{};
    const WORD bom = 0xFEFF;
    WriteFile(hf, &bom, sizeof(bom), &written, nullptr);
    WriteFile(hf, iniText, static_cast<DWORD>(std::wcslen(iniText) * sizeof(wchar_t)), &written, nullptr);
    CloseHandle(hf);

    state.overlay.hide();
    state.tasks = {};
    state.tasks.dialogs = true;
    require(state.overlay.show(owner, game, true, state.tasks, state.options, false, true, true, state.commands),
            "light HUD did not open");
    settle(240);
    HWND panel = state.overlay.editorWindow();
    const UINT dpi = GetDpiForWindow(panel);
    const RECT edRect = bounds(panel);
    require(edRect.right - edRect.left <= MulDiv(160, dpi, 96), "theme.ini MaxMenuWidth was not enforced on HUD");
    int pw{}, ph{};
    const auto edPx = windowPixels(panel, pw, ph);
    // Top bar background around (pw - 56, 6) should be bright pearl light (R>200, G>205, B>210).
    const int sx = std::max(0, pw - MulDiv(56, dpi, 96)), sy = std::min(ph - 1, MulDiv(6, dpi, 96));
    const std::uint32_t bgPx = edPx[static_cast<std::size_t>(sy) * pw + sx];
    const int bgR = (bgPx >> 16) & 0xFF, bgG = (bgPx >> 8) & 0xFF, bgB = bgPx & 0xFF;
    require(bgR > 200 && bgG > 205 && bgB > 210, "light HUD did not render pearl-light panel surface");

    // Verify locked light capsule draws ZERO inner red dots even on error (e.g. position save failure).
    state.overlay.setPositionSaveFailed(true);
    require(state.overlay.show(owner, game, false, state.tasks, state.options, false, true, true, state.commands),
            "light capsule did not open");
    settle(240);
    HWND hud = FindWindowW(L"OkApGameHud", nullptr);
    int cw{}, ch{};
    const auto capPx = windowPixels(hud, cw, ch);
    int leftDotRed = 0;
    const int xStart = std::min(cw, MulDiv(5, dpi, 96));
    const int xEnd = std::min(cw, MulDiv(11, dpi, 96));
    const int yMid0 = std::max(0, ch / 2 - 2), yMid1 = std::min(ch, ch / 2 + 2);
    for (int y = yMid0; y < yMid1; ++y) {
        for (int x = xStart; x < xEnd; ++x) {
            const std::uint32_t p = capPx[static_cast<std::size_t>(y) * cw + x];
            const int r = (p >> 16) & 0xFF, g = (p >> 8) & 0xFF, b = p & 0xFF;
            if (r > g + 40 && r > b + 40) ++leftDotRed;
        }
    }
    require(leftDotRed == 0, "locked capsule drew an inner red dot despite zero-dot rule");
    state.overlay.setPositionSaveFailed(false);

    // Even when HudTheme=light (or desktop light mode), CapsuleTheme=auto must use a dark smoked base, not white.
    WritePrivateProfileStringW(L"General", L"CapsuleTheme", L"auto", themeIni.c_str());
    WritePrivateProfileStringW(L"Capsule", L"BlurBehind", L"0", themeIni.c_str());
    WritePrivateProfileStringW(L"Capsule", L"TintAlpha", L"90", themeIni.c_str());
    const auto& blurCfg = theme::current();
    require(!blurCfg.capsuleBlur && blurCfg.capsuleTintAlpha == 90, "theme.ini BlurBehind/TintAlpha parsing failed");
    state.overlay.hide();
    require(state.overlay.show(owner, game, false, state.tasks, state.options, false, true, true, state.commands),
            "auto-theme capsule did not open");
    settle(240);
    {
        HWND autoHud = FindWindowW(L"OkApGameHud", nullptr);
        int aw{}, ah{};
        const auto autoPx = windowPixels(autoHud, aw, ah);
        const int pxX = std::clamp<int>(MulDiv(8, dpi, 96), 0, aw - 1);
        const int pxY = std::clamp<int>(MulDiv(4, dpi, 96), 0, ah - 1);
        const std::uint32_t c = autoPx[static_cast<std::size_t>(pxY) * aw + pxX];
        const int r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
        require(r < 90 && g < 90 && b < 100, "CapsuleTheme=auto still rendered a bright white capsule base");
    }

    state.overlay.hide();
    DeleteFileW(themeIni.c_str());
}

void testDailyStatusAndConfigBootstrap(Host& state, HWND owner, HWND game, const PrivateProfile& profile) {
    state.overlay.hide();
    state.tasks = {};
    state.tasks.dialogs = true;
    state.commands.runningOneTime = 0;
    state.overlay.setPositionSaveFailed(false);
    state.overlay.setSettingsSaveFailed(false);
    state.overlay.setStatus(L"ok-ap · 已连接");
    require(state.overlay.show(owner, game, true, state.tasks, state.options, false, true, true, state.commands),
            "editor failed to open for daily status test");
    settle(160);
    HWND panel = state.overlay.editorWindow();
    const auto greenHdr = headerPixels(panel);

    state.overlay.setStatus(L"ok-ap · 请设为 16:9 窗口");
    settle(120);
    const auto errHdr = headerPixels(panel);
    require(errHdr != greenHdr, "16:9 warning did not change HUD header lamp");

    for (const auto* okStatus : {L"ok-ap · 等待日常任务", L"ok-ap · 家园每日已完成",
                                 L"ok-ap · 等待画面", L"ok-ap · 诊断日志已导出"}) {
        state.overlay.setStatus(okStatus);
        settle(80);
        require(headerPixels(panel) == greenHdr, "non-error daily status or notice lit HUD error state");
    }
    state.overlay.setStatus(L"ok-ap · 已连接");
    state.overlay.hide();

    theme::ensureDefaults();
    ensureSettingsGuide();
    const auto folder = profile.root + L"\\ok-ap-lite";
    const auto themeIni = folder + L"\\theme.ini";
    const auto sakuraIni = folder + L"\\themes\\sakura\\theme.ini";
    const auto neonIni = folder + L"\\themes\\neon\\theme.ini";
    const auto pearlIni = folder + L"\\themes\\pearl\\theme.ini";
    const auto settingsIni = folder + L"\\settings.ini";
    for (const auto& f : {themeIni, sakuraIni, neonIni, pearlIni, settingsIni}) {
        require(GetFileAttributesW(f.c_str()) != INVALID_FILE_ATTRIBUTES, "config bootstrap file missing");
    }

    wchar_t buf[64]{};
    GetPrivateProfileStringW(L"Minigame", L"InputDelayMs", L"", buf, 64, settingsIni.c_str());
    require(buf[0] == L'\0', "commented settings guide leaked as an active default");

    {
        HANDLE sf = CreateFileW(settingsIni.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        require(sf != INVALID_HANDLE_VALUE, "cannot read settings.ini guide");
        DWORD sz = GetFileSize(sf, nullptr), got{};
        std::vector<unsigned char> bytes(sz);
        require(ReadFile(sf, bytes.data(), sz, &got, nullptr) && got == sz && sz >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE,
                "invalid settings.ini encoding");
        CloseHandle(sf);
        std::wstring text(reinterpret_cast<const wchar_t*>(bytes.data() + 2), (bytes.size() - 2) / sizeof(wchar_t));
        for (const auto* key : {L"; SprintIntervalMs=", L"; SwitchIntervalMs=", L"; AfterSwitchDelayMs=",
                                L"; InputDelayMs=", L"; TreasureDebug=",
                                L"; SystemNotifications=", L"; ExitWhenGameExits=", L"; StartStopKey=", L"; TriggerIntervalMs=",
                                L"; LaunchDX11=", L"; UidAlgorithm=", L"; UidIntervalMs=", L"; OpenReport=",
                                L"; ScreenshotDelayMs=", L"; NavigateTimeoutMs=", L"; NavigateSettleMs="}) {
            require(text.find(key) != std::wstring::npos, "missing commented config-only parameter in settings.ini");
        }
    }

    require(WritePrivateProfileStringW(L"General", L"ThemePack", L"sakura", themeIni.c_str()) != FALSE,
            "could not activate sakura theme pack");
    theme::ensureDefaults();
    GetPrivateProfileStringW(L"General", L"ThemePack", L"", buf, 64, themeIni.c_str());
    require(std::wcscmp(buf, L"sakura") == 0, "ensureDefaults overwrote custom theme.ini");
    const auto& cfg = theme::current();
    require(cfg.themePack == L"sakura" && cfg.marqueeHead == RGB(255, 175, 205) &&
            cfg.dark.accent == RGB(244, 143, 177), "sakura theme pack did not load");

    DeleteFileW(sakuraIni.c_str());
    DeleteFileW(neonIni.c_str());
    DeleteFileW(pearlIni.c_str());
    RemoveDirectoryW((folder + L"\\themes\\sakura").c_str());
    RemoveDirectoryW((folder + L"\\themes\\neon").c_str());
    RemoveDirectoryW((folder + L"\\themes\\pearl").c_str());
    RemoveDirectoryW((folder + L"\\themes").c_str());
    DeleteFileW(themeIni.c_str());
    DeleteFileW(settingsIni.c_str());
    (void)theme::current();
}

void exercise(Host& state, HWND owner, HWND game, const PrivateProfile& profile) {
    auto show = [&](bool edit) {
        require(state.overlay.show(owner, game, edit, state.tasks, state.options, state.paused, true, true,
                                   state.commands),
                "could not display status bar");
        settle(400);
        const HWND panel = edit ? state.overlay.editorWindow() : FindWindowW(L"OkApGameHud", nullptr);
        DWORD affinity{};
        require(GetWindowDisplayAffinity(panel, &affinity) && affinity == WDA_NONE,
                "status bar excluded from desktop capture");
    };
    state.tasks.pickup = true;
    show(false);
    HWND hud = FindWindowW(L"OkApGameHud", nullptr);
    require(hud && IsWindowVisible(hud) && !state.overlay.editorWindow(), "locked status bar missing");
    expectCompact(game, hud);
    const RECT one = bounds(hud), area = gameArea(game);
    require(one.left - area.left < 60, "default position not at the left");
    constexpr LONG_PTR transparent = WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED;
    require((GetWindowLongPtrW(hud, GWL_EXSTYLE) & transparent) == transparent, "locked status bar intercepts input");
    require(SendMessageW(hud, WM_NCHITTEST, 0, 0) == HTTRANSPARENT, "locked hit test is not transparent");
    state.tasks.dialogs = state.tasks.star = true;
    state.overlay.update(state.tasks, state.options, false, true, true, state.commands);
    settle(400);
    const auto three = bounds(hud);
    require(three.right - three.left > one.right - one.left, "status capsule did not reflect enabled tasks");

    // Verify Dynamic-Island action heartbeat pulse and transient spring micro-toast cleanly expand and recover.
    state.overlay.pulseTask(kStarId, RGB(78, 245, 202));
    settle(120);
    require(nonEmptyPixels(hud) > 0, "capsule heartbeat pulse broke rendering");
    state.overlay.showTransientBadge(L"委托 2/5", RGB(91, 214, 154), 550);
    settle(240);
    const auto badged = bounds(hud);
    require(badged.right - badged.left > three.right - three.left, "transient micro-toast did not expand capsule");
    settle(860);
    const auto recovered = bounds(hud);
    require(std::abs((recovered.right - recovered.left) - (three.right - three.left)) <= 4,
            "transient micro-toast did not collapse capsule back to resting width");

    // Verify Mixed OR state on non-16:9: runnable Sprint + blocked StarLink keeps green OR state,
    // tints StarLink red, pops targeted transient reason badge once, and throttles repeats inside 2000ms.
    state.tasks = {};
    state.tasks.star = true;
    state.tasks.sprint = true;
    state.commands.non169Window = true;
    state.overlay.setStatus(L"ok-ap · 已连接");
    state.overlay.update(state.tasks, state.options, false, true, true, state.commands);
    settle(260);
    const auto mixedExpanded = bounds(hud);
    {
        wchar_t mixTitle[256]{};
        require(GetWindowTextW(hud, mixTitle, 256) > 0 && !std::wcsstr(mixTitle, L"需 16:9"),
                "mixed OR state should not show persistent 16:9 error suffix");
        int mw{}, mh{};
        const auto mpx = windowPixels(hud, mw, mh);
        int redWordPx = 0;
        for (int y = 2; y < mh - 2; ++y) {
            for (int x = 6; x < mw / 2; ++x) {
                const std::uint32_t p = mpx[static_cast<std::size_t>(y) * mw + x];
                const int r = (p >> 16) & 0xFF, g = (p >> 8) & 0xFF, b = p & 0xFF;
                if (r > g + 35 && r > b + 35) ++redWordPx;
            }
        }
        require(redWordPx >= 4, "blocked task word was not tinted red in mixed OR capsule");
    }
    // Toggle another blocked task inside 2000ms cooldown: must update smoothly without crashing or sticking
    state.tasks.dialogs = true;
    state.overlay.update(state.tasks, state.options, false, true, true, state.commands);
    state.overlay.onUserTaskInteraction(kDialogId);
    settle(220);
    require(nonEmptyPixels(hud) > 0, "in-place mixed reason update broke rendering");
    // Turn off runnable Sprint -> OR becomes false -> falls back cleanly to persistent 16:9 error
    state.tasks.sprint = false;
    state.overlay.setStatus(L"ok-ap · 请设为 16:9 窗口");
    state.overlay.update(state.tasks, state.options, false, true, true, state.commands);
    settle(240);
    {
        wchar_t errTitle[256]{};
        require(GetWindowTextW(hud, errTitle, 256) > 0 && std::wcsstr(errTitle, L"需 16:9") != nullptr,
                "all-blocked fallback did not restore persistent 16:9 warning");
    }
    // Restore clean state before editor tests
    state.commands.non169Window = false;
    state.overlay.setStatus(L"ok-ap · 已连接");
    state.tasks = {};
    state.tasks.pickup = state.tasks.dialogs = state.tasks.star = true;
    state.overlay.update(state.tasks, state.options, false, true, true, state.commands);
    settle(220);
    (void)mixedExpanded;

    show(true);
    HWND panel = state.overlay.editorWindow();
    require(panel && IsWindowVisible(panel) && !IsWindow(hud), "lock-to-edit transition left an obsolete window");
    expectCompact(game, panel);
    require(GetDlgItem(panel, 405) != nullptr, "header lock button missing");
    require(state.overlay.owns(panel) && state.overlay.owns(GetDlgItem(panel, kStarId)) &&
            !state.overlay.owns(game), "invalid overlay ownership");
    testPages(state, panel);
    for (auto id : visibleStarOptions)
        require(!hudField(panel, static_cast<int>(id)), "settings open before requested");
    for (const auto& task : trayTasks) {
        bool old = state.tasks.*task.enabled;
        click(panel, task.id);
        require((state.tasks.*task.enabled) != old, "a task row did not toggle");
    }
    click(panel, 404);
    settle(250);
    for (auto id : visibleStarOptions) {
        auto before = state.options.get(id);
        click(panel, static_cast<int>(id));
        require(state.options.get(id) != before, "a public Star Link option did not change");
    }
    for (const auto& spec : starOptionSpecs)
        if (!spec.visibleInMenu())
            require(!hudField(panel, static_cast<int>(spec.id)), "internal setting exposed");
    click(panel, 404);
    settle(250);
    for (auto id : visibleStarOptions)
        require(!hudField(panel, static_cast<int>(id)), "closed settings retained controls");

    SendDlgItemMessageW(panel, kMinigameId, WM_KEYDOWN, VK_RIGHT, 0);
    require(hudField(panel, static_cast<int>(OptionId::Rhythm)) &&
                !hudField(panel, static_cast<int>(OptionId::InputDelay)),
            "minigame options opened with the wrong children");
    click(panel, static_cast<int>(OptionId::Rhythm));
    require(state.options.minigames.rhythm && !hudField(panel, static_cast<int>(OptionId::InputDelay)),
            "INI-only rhythm input delay leaked into overlay");
    click(panel, static_cast<int>(OptionId::Rhythm));
    SendDlgItemMessageW(panel, kSprintId, WM_KEYDOWN, VK_RIGHT, 0);
    require(hudField(panel, static_cast<int>(OptionId::SprintCharacters)) &&
                !hudField(panel, static_cast<int>(OptionId::SprintInterval)) &&
                !hudField(panel, static_cast<int>(OptionId::Rhythm)),
            "moving between settings retained previous or hidden controls");
    SendDlgItemMessageW(panel, kSprintId, WM_KEYDOWN, VK_LEFT, 0);
    settle(250);

    const auto selected = state.tasks;
    click(panel, 402);
    require(state.paused && state.tasks.sprint == selected.sprint, "pause lost selection");
    click(panel, 402);
    require(!state.paused && state.tasks.sprint == selected.sprint, "resume lost selection");
    state.tasks.sprint = false;
    state.overlay.update(state.tasks, state.options, false, true, true, state.commands);
    settle(250);
    require(SendDlgItemMessageW(panel, kSprintId, BM_GETCHECK, 0, 0) == BST_UNCHECKED, "external task change was not reflected");
    {
        const auto normalHdr = headerPixels(panel);
        state.overlay.update(state.tasks, state.options, false, false, true, state.commands);
        settle(250);
        require(headerPixels(panel) != normalHdr, "unavailable shortcut had no header feedback");
        state.overlay.update(state.tasks, state.options, false, true, true, state.commands);
        settle(250);
    }
    testSaveFeedback(state, panel);
    panel = testPositionSavePersistence(state, owner, game, profile);

    const RECT initial = bounds(panel);
    const RECT gameBeforeDrag = bounds(game);
    const unsigned movesBefore = state.moves;
    SendMessageW(panel, WM_ENTERSIZEMOVE, 0, 0);
    SetWindowPos(panel, nullptr, initial.left + 120, initial.top + 42, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    const RECT moving = bounds(panel);
    SetWindowPos(game, nullptr, gameBeforeDrag.left - 30, gameBeforeDrag.top + 20,
                 gameBeforeDrag.right - gameBeforeDrag.left + 80, gameBeforeDrag.bottom - gameBeforeDrag.top + 40,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    show(true);
    const RECT duringRefresh = bounds(panel);
    require(EqualRect(&moving, &duringRefresh), "game geometry refresh reset an active drag");
    // The game's leftward growth stays on-screen and must be reachable without
    // first ending the drag; querying WM_MOVING does not move the real cursor.
    RECT proposed = moving;
    OffsetRect(&proposed, gameArea(game).left - proposed.left, 0);
    const RECT requested = proposed;
    SendMessageW(panel, WM_MOVING, 0, reinterpret_cast<LPARAM>(&proposed));
    require(EqualRect(&requested, &proposed), "active drag could not reach the newly available game area");
    SendMessageW(panel, WM_EXITSIZEMOVE, 0, 0);
    settle(250);
    require(state.moves == movesBefore + 1 && state.position.x >= 0 && state.position.x <= 10000 &&
            state.position.y >= 0 && state.position.y <= 10000, "drag did not publish a normalized position");
    const RECT firstDrag = bounds(panel);
    require(std::abs(firstDrag.left - (initial.left + 120)) <= 2 && std::abs(firstDrag.top - (initial.top + 42)) <= 2,
            "completed drag did not retain the requested movement");

    // Finding 1 regression: mid-drag repaint after moving farther than panel width must still render inside window.
    const int beforeDragPx = nonEmptyPixels(panel);
    require(beforeDragPx > 0, "panel missing pixels before mid-drag repaint check");
    const int dragDistance = firstDrag.right - firstDrag.left + 48;
    SendMessageW(panel, WM_ENTERSIZEMOVE, 0, 0);
    SetWindowPos(panel, nullptr, firstDrag.left + dragDistance, firstDrag.top + 48, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    state.paused = !state.paused;
    state.overlay.update(state.tasks, state.options, state.paused, true, true, state.commands);
    settle(80);
    require(nonEmptyPixels(panel) >= beforeDragPx / 2, "mid-drag repaint clipped or hid the dragged panel");
    state.paused = !state.paused;
    state.overlay.update(state.tasks, state.options, state.paused, true, true, state.commands);
    settle(80);
    SendMessageW(panel, WM_EXITSIZEMOVE, 0, 0);
    settle(250);
    const RECT midDragDone = bounds(panel);
    require(std::abs(midDragDone.left - (firstDrag.left + dragDistance)) <= 2 &&
            std::abs(midDragDone.top - (firstDrag.top + 48)) <= 2,
            "mid-drag repaint corrupted final position");

    // Opening an owned sidepane and then dragging the HUD must retain its anchor.
    click(panel, 404);
    SendMessageW(panel, WM_ENTERSIZEMOVE, 0, 0);
    const RECT accStart = bounds(panel);
    SetWindowPos(panel, nullptr, accStart.left - 120, accStart.top - 24, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    const RECT accMoving = bounds(panel);
    settle(250);
    const RECT accAfterTimers = bounds(panel);
    require(EqualRect(&accMoving, &accAfterTimers) && !hudOptionsOpen(panel),
            "drag retained the sidepane or moved the HUD");
    require(nonEmptyPixels(panel) > 0, "HUD vanished during drag");
    SendMessageW(panel, WM_EXITSIZEMOVE, 0, 0);
    settle(250);
    const RECT dragged = bounds(panel);
    require(std::abs(dragged.left - (accStart.left - 120)) <= 2 &&
            std::abs(dragged.top - (accStart.top - 24)) <= 2,
            "accordion drag did not retain the requested displacement");
    click(panel, 404);
    settle(250);
    show(false);
    require(!FindWindowW(L"OkApTaskOptions", nullptr) && !FindWindowW(L"OkApTaskChoices", nullptr),
            "locking retained an option window");
    const HWND lockedHud = FindWindowW(L"OkApGameHud", nullptr);
    const RECT locked = bounds(lockedHud);
    require(std::abs(locked.left - dragged.left) <= 2 && std::abs(locked.top - dragged.top) <= 2,
            "locking lost the dragged position");
    // A borderless-fullscreen Unity window can re-assert HWND_TOPMOST on reactivation without
    // changing client geometry. Refreshing show(false) must lift the capsule back above it.
    require(SetWindowPos(game, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) != FALSE,
            "could not promote borderless game to topmost");
    show(false);
    bool gameBehindHud = false;
    for (HWND next = GetWindow(lockedHud, GW_HWNDNEXT); next; next = GetWindow(next, GW_HWNDNEXT)) {
        if (next == game) { gameBehindHud = true; break; }
    }
    require(gameBehindHud, "locked capsule stayed buried behind topmost game when client bounds were unchanged");
    SetWindowPos(game, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    state.overlay.hide();
    state.overlay.setPosition(state.position);
    show(true);
    panel = state.overlay.editorWindow();
    const RECT restored = bounds(panel);
    require(std::abs(restored.left - dragged.left) <= 2 && std::abs(restored.top - dragged.top) <= 2, "dragged position lost on reopen");
    resizeGameClient(game, 70, 63, 800, 560);
    show(true);
    require(panel == state.overlay.editorWindow(), "reposition recreated the editor");
    expectCompact(game, panel);

    click(panel, 401);
    click(panel, 403);
    HWND row = GetDlgItem(panel, kDialogId);
    SendMessageW(row, WM_KEYDOWN, VK_ESCAPE, 0);
    pump();
    require(state.locks == 2 && state.closes == 1, "lock/close/Escape routing failed");
    testLocalizedHud(state,owner,game);
    testHudAndPinnedTray(state, owner, game);
    testLightHudAndThemeIni(state, owner, game, profile);
    testDailyStatusAndConfigBootstrap(state, owner, game, profile);
    ShowWindow(game, SW_HIDE);
    require(!state.overlay.show(owner, game, false, state.tasks, state.options, false, true, true,
                                state.commands) &&
                !state.overlay.editorWindow() && !FindWindowW(L"OkApGameHud", nullptr),
            "hidden game retained a status bar");
}

DWORD WINAPI run(void* desktop) {
    if (!SetThreadDesktop(static_cast<HDESK>(desktop))) return 1;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Host state;
    WNDCLASSW wc{};
    wc.lpfnWndProc = hostProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"OkApOverlayTestHost";
    if (!RegisterClassW(&wc)) return 1;
    HWND host = CreateWindowW(wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, wc.hInstance, &state);
    HWND game = CreateWindowW(L"STATIC", L"Test game", WS_OVERLAPPEDWINDOW, 30, 30, 1, 1, nullptr, nullptr, wc.hInstance, nullptr);
    DWORD result = 0;
    try {
        PrivateProfile profile;
        require(host && game, "private test windows could not be created");
        resizeGameClient(game, 30, 30, 800, 540);
        ShowWindow(game, SW_SHOWNOACTIVATE);
        exercise(state, host, game, profile);
    } catch (const char* why) {
        std::fprintf(stderr, "Overlay regression: %s (Win32 %lu)\n", why, GetLastError());
        result = 1;
    }
    state.overlay.hide();
    if (host) DestroyWindow(host);
    if (game) DestroyWindow(game);
    return result;
}
} // namespace

int main() {
    try { testThresholdPersistence(); testPreferences(); }
    catch (const char* why) { std::fprintf(stderr, "Overlay preferences: %s\n", why); return 1; }
    wchar_t name[64]{};
    std::swprintf(name, 64, L"OkApOverlayTest-%lu", GetCurrentProcessId());
    HDESK desk = CreateDesktopW(name, nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desk) return 1;
    HANDLE worker = CreateThread(nullptr, 0, run, desk, 0, nullptr);
    DWORD result = 1;
    if (worker) { WaitForSingleObject(worker, INFINITE); GetExitCodeThread(worker, &result); CloseHandle(worker); }
    CloseDesktop(desk);
    return static_cast<int>(result);
}
