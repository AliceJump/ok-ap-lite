#include "game_overlay.h"
#include "settings_store.h"

#include <cstdlib>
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
        RemoveDirectoryW(folder.c_str());
        RemoveDirectoryW(root.c_str());
    }
};

void testPreferences() {
    PrivateProfile profile;
    auto prefs = loadOverlayPreferences();
    require(prefs.enabled && !prefs.position.placed(), "first launch should enable the left bar");
    require(!loadTaskSwitches().any() && !loadTrayPinned(), "first launch should disable all tasks and unpin the tray");
    require(loadStarOptions().requireArc, "first launch should require an arc");
    StarOptions options;
    options.cooldownMs = 417;
    require(saveStarOptions(options), "could not save the existing task settings");
    const auto settingsPath = profile.root + L"\\ok-ap-lite\\settings.ini";
    require(WritePrivateProfileStringW(L"StarLink", L"ClickLog", L"1", settingsPath.c_str()) &&
            WritePrivateProfileStringW(L"StarLink", L"DebugBoxes", L"1", settingsPath.c_str()),
            "could not stage legacy diagnostic settings");
    const auto migrated = loadAppSettings();
    require(migrated.options.star.requireArc && migrated.options.star.cooldownMs == 417 && saveAppSettings(migrated),
            "legacy diagnostic keys changed retained settings");
    for (const auto* key : {L"ClickLog", L"DebugBoxes"}) {
        wchar_t value[8]{};
        require(GetPrivateProfileStringW(L"StarLink", key, L"", value, 8, settingsPath.c_str()) == 0,
                "saving retained a removed diagnostic key");
    }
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
    AppSettings cur{{options}, TaskSwitches{}, false};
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
    OverlayPosition position;
    bool paused{}, failOptionSave{}, failPositionSave{};
    unsigned locks{}, closes{}, moves{};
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
            if (state->failOptionSave) {
                state->overlay.setSettingsSaveFailed(true);
                return FALSE;
            }
            if (!state->options.set(static_cast<OptionId>(w), static_cast<int>(l))) return FALSE;
            state->overlay.setSettingsSaveFailed(false);
        } else if (msg == kOverlayPause) state->paused = !state->paused;
        else if (msg == kOverlayLock) { ++state->locks; return 0; }
        else if (msg == kOverlayClose) { ++state->closes; return 0; }
        else if (msg == kOverlayMoved) {
            ++state->moves;
            state->position = {static_cast<int>(w), static_cast<int>(l)};
            const bool saved = !state->failPositionSave && saveOverlayPreferences({true, state->position});
            state->overlay.setPositionSaveFailed(!saved);
            return saved;
        } else return DefWindowProcW(window, msg, w, l);
        state->overlay.update(state->tasks, state->options, state->paused, true, true);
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

void click(HWND panel, int id) {
    HWND control = GetDlgItem(panel, id);
    require(control != nullptr, "overlay control is missing");
    SendMessageW(control, BM_CLICK, 0, 0);
    pump();
}

RECT bounds(HWND window) {
    RECT r{};
    require(window && GetWindowRect(window, &r), "unavailable window bounds");
    return r;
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

// Inspect the existing rendered header; do not expose private error flags just
// for tests. The task row marks its lower boundary, independent of DPI.
std::vector<std::uint32_t> headerPixels(HWND panel) {
    RECT client{}, row{};
    require(GetClientRect(panel, &client) && GetWindowRect(GetDlgItem(panel, kDialogId), &row),
            "header bounds unavailable");
    MapWindowPoints(nullptr, panel, reinterpret_cast<POINT*>(&row), 2);
    require(client.right > 0 && row.top > 0, "empty header bounds");
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = client.right;
    info.bmiHeader.biHeight = -row.top;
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
    ZeroMemory(bits, static_cast<SIZE_T>(client.right) * row.top * sizeof(std::uint32_t));
    SendMessageW(panel, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
    GdiFlush();
    const auto* pixels = static_cast<const std::uint32_t*>(bits);
    std::vector<std::uint32_t> result(pixels, pixels + client.right * row.top);
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    bool nonempty = false;
    for (auto pixel : result) nonempty |= pixel != 0;
    require(nonempty, "header render was empty");
    return result;
}

int nonEmptyPixels(HWND panel) {
    RECT client{};
    require(GetClientRect(panel, &client) && client.right > 0 && client.bottom > 0, "panel bounds unavailable");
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
    const int total = client.right * client.bottom;
    int count = 0;
    for (int i = 0; i < total; ++i) if (pixels[i] != 0) ++count;
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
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
    HWND option = GetDlgItem(panel, static_cast<int>(visibleStarOptions.front()));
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
        require(state.overlay.show(owner, game, edit, state.tasks, state.options, state.paused, true, true),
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
    require(GetWindowTextW(hud, title, 256) > 0 && !std::wcsstr(title, L"位置未保存") &&
            cleanHud.right - cleanHud.left < failedHud.right - failedHud.left,
            "saved position warning remained in the locked status bar");
    show(true);
    return state.overlay.editorWindow();
}

void exercise(Host& state, HWND owner, HWND game, const PrivateProfile& profile) {
    auto show = [&](bool edit) {
        require(state.overlay.show(owner, game, edit, state.tasks, state.options, state.paused, true, true),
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
    state.overlay.update(state.tasks, state.options, false, true, true);
    settle(400);
    const auto three = bounds(hud);
    require(three.right - three.left > one.right - one.left, "status capsule did not reflect enabled tasks");

    show(true);
    HWND panel = state.overlay.editorWindow();
    require(panel && IsWindowVisible(panel) && !IsWindow(hud), "lock-to-edit transition left an obsolete window");
    expectCompact(game, panel);
    require(GetDlgItem(panel, 405) != nullptr, "header lock button missing");
    require(state.overlay.owns(panel) && state.overlay.owns(GetDlgItem(panel, kStarId)) &&
            !state.overlay.owns(game), "invalid overlay ownership");
    for (auto id : visibleStarOptions) require(!GetDlgItem(panel, static_cast<int>(id)), "settings open before requested");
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
        if (!spec.visibleInMenu()) require(!GetDlgItem(panel, static_cast<int>(spec.id)), "internal setting exposed");
    click(panel, 404);
    settle(250);
    for (auto id : visibleStarOptions) require(!GetDlgItem(panel, static_cast<int>(id)), "closed settings retained controls");

    SendDlgItemMessageW(panel, kMinigameId, WM_KEYDOWN, VK_RIGHT, 0);
    require(GetDlgItem(panel, static_cast<int>(OptionId::Rhythm)) &&
            !GetDlgItem(panel, static_cast<int>(OptionId::InputDelay)), "minigame options opened with the wrong children");
    click(panel, static_cast<int>(OptionId::Rhythm));
    require(state.options.minigames.rhythm && GetDlgItem(panel, static_cast<int>(OptionId::InputDelay)),
            "overlay rhythm toggle did not reveal latency");
    click(panel, static_cast<int>(OptionId::Rhythm));
    SendDlgItemMessageW(panel, kSprintId, WM_KEYDOWN, VK_RIGHT, 0);
    require(GetDlgItem(panel, static_cast<int>(OptionId::SprintInterval)) &&
            !GetDlgItem(panel, static_cast<int>(OptionId::Rhythm)), "moving between settings retained previous controls");
    SendDlgItemMessageW(panel, kSprintId, WM_KEYDOWN, VK_LEFT, 0);
    settle(250);

    const auto selected = state.tasks;
    click(panel, 402);
    require(state.paused && state.tasks.sprint == selected.sprint, "pause lost selection");
    click(panel, 402);
    require(!state.paused && state.tasks.sprint == selected.sprint, "resume lost selection");
    state.tasks.sprint = false;
    state.overlay.update(state.tasks, state.options, false, true, true);
    settle(250);
    require(SendDlgItemMessageW(panel, kSprintId, BM_GETCHECK, 0, 0) == BST_UNCHECKED, "external task change was not reflected");
    {
        const auto normalHdr = headerPixels(panel);
        state.overlay.update(state.tasks, state.options, false, false, true);
        settle(250);
        require(headerPixels(panel) != normalHdr, "unavailable shortcut had no header feedback");
        state.overlay.update(state.tasks, state.options, false, true, true);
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
    state.overlay.update(state.tasks, state.options, state.paused, true, true);
    settle(80);
    require(nonEmptyPixels(panel) >= beforeDragPx / 2, "mid-drag repaint clipped or hid the dragged panel");
    state.paused = !state.paused;
    state.overlay.update(state.tasks, state.options, state.paused, true, true);
    settle(80);
    SendMessageW(panel, WM_EXITSIZEMOVE, 0, 0);
    settle(250);
    const RECT midDragDone = bounds(panel);
    require(std::abs(midDragDone.left - (firstDrag.left + dragDistance)) <= 2 &&
            std::abs(midDragDone.top - (firstDrag.top + 48)) <= 2,
            "mid-drag repaint corrupted final position");

    // Finding 2 regression: dragging right after toggling Star Link accordion must not snap panel back.
    click(panel, 404);
    SendMessageW(panel, WM_ENTERSIZEMOVE, 0, 0);
    const RECT accStart = bounds(panel);
    SetWindowPos(panel, nullptr, accStart.left - 120, accStart.top - 24, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    const RECT accMoving = bounds(panel);
    settle(250);
    const RECT accAfterTimers = bounds(panel);
    require(EqualRect(&accMoving, &accAfterTimers), "accordion animation pulled the actively dragged panel back");
    require(nonEmptyPixels(panel) > 0, "panel vanished while dragging during accordion transition");
    SendMessageW(panel, WM_EXITSIZEMOVE, 0, 0);
    settle(250);
    const RECT dragged = bounds(panel);
    require(std::abs(dragged.left - (accStart.left - 120)) <= 2 &&
            std::abs(dragged.top - (accStart.top - 24)) <= 2,
            "accordion drag did not retain the requested displacement");
    click(panel, 404);
    settle(250);
    show(false);
    const RECT locked = bounds(FindWindowW(L"OkApGameHud", nullptr));
    require(std::abs(locked.left - dragged.left) <= 2 && std::abs(locked.top - dragged.top) <= 2,
            "locking lost the dragged position");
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
    ShowWindow(game, SW_HIDE);
    require(!state.overlay.show(owner, game, false, state.tasks, state.options, false, true, true) &&
            !state.overlay.editorWindow() && !FindWindowW(L"OkApGameHud", nullptr), "hidden game retained a status bar");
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
    try { testPreferences(); }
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
