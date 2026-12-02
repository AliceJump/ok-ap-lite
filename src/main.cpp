#include "capture.h"
#include "dialog.h"
#include "game_keys.h"
#include "gameplay.h"
#include "combat/characters_window.h"
#include "game_overlay.h"
#include "pickup.h"
#include "settings_store.h"
#include "star_link.h"
#include "tray_panel.h"

#include <algorithm>
#include <string>
#include <imm.h>
#include <shellapi.h>
#include <windowsx.h>

namespace {
using namespace lite;

constexpr wchar_t kClass[] = L"OkApLiteOverlay";
constexpr UINT kForegroundChanged = WM_APP + 1;
constexpr UINT kTrayCallback = WM_APP + 2;
constexpr UINT kShowPanel = WM_APP + 3;
constexpr UINT kLayerLayout = WM_APP + 27;
constexpr UINT_PTR kScanTimer = 1;
constexpr UINT_PTR kRetryHook = 2;
constexpr UINT_PTR kRetryTray = 3;
constexpr UINT_PTR kSettleForeground = 4, kRetryLayerHook = 5;
constexpr UINT kTrayId = 1;
constexpr int kLockHotkey = 1, kPauseHotkey = 2;
enum class LayerMode { off, locked, editing };

struct Overlay {
    HWND window{}, game{};
    HWND layerGame{};
    DWORD layerPid{}, layerThread{};
    HWINEVENTHOOK layoutHook{};
    bool layoutQueued{}, layerFailed{}, paused{}, lockKeyReady{}, pauseKeyReady{}, overlayEnabledDirty{};
    LayerMode layerMode = LayerMode::off;
    OverlayPreferences overlayPrefs{};
    GameOverlay layer;
    HICON icon{};
    UINT taskbarCreated{}, trayRetries{};
    bool trayV4{}, pinned{}, trayReady{};
    DWORD dismissedOnPress{};
    UINT touchPressButton{};
    DWORD touchPressTime{};
    HWINEVENTHOOK hook{};
    ScreenReader screen;
    GameKeys keys;
    Gameplay gameplay;
    std::unique_ptr<combat::CharacterLibrary> characters;
    TaskOptions options;
    StarLinkState star{};
    DialogState dialog{};
    TaskSwitches tasks;
    bool inputDenied{}, sprintReady{true}, pickupWaitingForGap{}, settingsDirty{};
    UINT interval{};
    std::uint64_t nextDialog{}, nextStar{}, nextPickup{}, releaseAt{}, restoreAt{}, resumeAt{};
    int waitAfterRelease{};
    const wchar_t* title = L"ok-ap";

    PanelCommands commands() const {
        return {layerMode != LayerMode::off, paused, layerMode == LayerMode::editing,
                lockKeyReady, pauseKeyReady, settingsDirty};
    }

    bool suspended() const { return paused || layerMode == LayerMode::editing || combat::charactersCapturing(); }

    bool scansNeeded() const {
        return tasks.dialogs || tasks.star || tasks.pickup || tasks.combat ||
               (tasks.minigame && (options.minigames.rhythm || options.minigames.treasure));
    }

    combat::CharacterLibrary& characterLibrary() {
        if (!characters) characters = std::make_unique<combat::CharacterLibrary>();
        return *characters;
    }

    const wchar_t* displayTitle() const {
        if (settingsDirty) return L"ok-ap · 设置保存失败";
        if (overlayEnabledDirty) return L"ok-ap · 浮层偏好保存失败";
        if (layer.positionSaveFailed()) return L"ok-ap · 浮层位置保存失败";
        return title;
    }

    void updateControls() {
        const auto* shown = displayTitle();
        SetWindowTextW(window, shown);
        updateTrayPanel(tasks, shown, pinned, options, commands());
        layer.setSettingsSaveFailed(settingsDirty);
        layer.setStatus(shown);
        layer.update(tasks, options, paused, lockKeyReady, pauseKeyReady);
    }

    void caption(const wchar_t* value) {
        if (title && wcscmp(title, value) == 0) return;
        title = value;
        updateControls();
    }

    void schedule(UINT ms) {
        if (interval == ms) return;
        if (ms) SetTimer(window, kScanTimer, ms, nullptr);
        else KillTimer(window, kScanTimer);
        interval = ms;
    }

    void detach() {
        schedule(0);
        gameplay.reset(keys);
        keys.detach();
        game = nullptr;
        screen.release();
        star = {};
        dialog = {};
        nextDialog = nextStar = nextPickup = releaseAt = restoreAt = resumeAt = 0;
        waitAfterRelease = 0;
        inputDenied = false;
        sprintReady = true;
        pickupWaitingForGap = false;
    }

    void connectedCaption() {
        caption(sprintReady ? L"ok-ap · 已连接" : L"ok-ap · 冲刺监听不可用");
    }

    void refresh() {
        if (suspended()) {
            if (game || interval) detach();
            if (paused) caption(L"ok-ap · 全部任务已暂停");
            else if (layerFailed) caption(L"ok-ap · 浮层暂时无法显示");
            else caption(layer.editorWindow() ? L"ok-ap · 正在编辑浮层" : L"ok-ap · 等待游戏");
            return;
        }
        HWND foreground = GetForegroundWindow();
        if (game && game == foreground && !IsIconic(game)) return;
        detach();
        if (!tasks.any()) {
            caption(L"ok-ap");
        } else if (isGameWindow(foreground)) {
            game = foreground;
            if (tasks.pickup || tasks.sprint || tasks.combat || tasks.minigame) {
                const bool ready = keys.bind(window,game,tasks.sprint);
                keys.setSprintOptions(options.sprint);
                sprintReady = !tasks.sprint || ready;
            }
            connectedCaption();
            if (scansNeeded()) schedule(50);
        } else {
            caption(L"ok-ap · 等待游戏");
        }
    }

    void finishPress() {
        const auto result = screen.releaseButton();
        releaseAt = 0;
        if (result == ClickResult::posted) {
            inputDenied = false;
            connectedCaption();
            restoreAt = GetTickCount64() + 100;
            resumeAt = restoreAt + waitAfterRelease;
            schedule(100);
        } else {
            screen.finishCursorMove();
            inputDenied = result == ClickResult::accessDenied;
            if (inputDenied) caption(L"ok-ap · 请以管理员运行");
            schedule(50);
        }
        waitAfterRelease = 0;
    }

    void scan() {
        if (suspended() || !game || game != GetForegroundWindow() || IsIconic(game)) {
            refresh();
            return;
        }
        const auto now = GetTickCount64();
        if (releaseAt) {
            if (now >= releaseAt) finishPress();
            else schedule(static_cast<UINT>(releaseAt - now));
            return;
        }
        // Unity may consume the posted click on its next game frame. Leave
        // the cursor there briefly without blocking the window message loop.
        if (restoreAt) {
            if (now < restoreAt) {
                schedule(static_cast<UINT>(restoreAt - now));
                return;
            }
            screen.finishCursorMove();
            restoreAt = 0;
        }
        if (now < resumeAt) {
            schedule(static_cast<UINT>(resumeAt - now));
            return;
        }
        const auto binding = screen.bind(game);
        if (binding != BindResult::ready) {
            gameplay.reset(keys);
            star = {};
            dialog = {};
            screen.release();
            inputDenied = false;
            caption(binding == BindResult::wrongAspectRatio ? L"ok-ap · 请设为 16:9 窗口" : L"ok-ap · 等待画面");
            schedule(1000);
            return;
        }
        if (!inputDenied) connectedCaption();
        const auto activity = gameplay.step(window, screen, keys, tasks, options,
                                            tasks.combat ? &characterLibrary() : nullptr, now);
        std::optional<Point> action = activity.click;
        bool fromStar = false;
        if (!activity.exclusive && tasks.star && now >= nextStar) {
            action = starLinkStep(screen, star, now, options.star);
            fromStar = action.has_value();
            nextStar = now + (star.inScene ? 65 : 250);
        }
        if (!activity.exclusive && !action && tasks.dialogs && now >= nextDialog) {
            action = dialogStep(screen, dialog, now);
            nextDialog = now + 250;
        }
        // Mouse tasks get first choice on this scan. Pickup always rechecks
        // the selected game row before issuing another F.
        if (!activity.exclusive && !action && tasks.pickup && now >= nextPickup) {
            const bool selected = canPickUp(screen);
            const bool sent = selected && screen.stillCurrent() && keys.pickup();
            pickupWaitingForGap = selected && !sent && tasks.sprint;
            nextPickup = GetTickCount64() + (selected ? 100 : 250);
        }
        if (action) {
            const auto result = screen.press(*action);
            if (result == ClickResult::accessDenied) {
                inputDenied = true;
                caption(L"ok-ap · 请以管理员运行");
            } else if (result == ClickResult::posted) {
                if (activity.click) gameplay.clickPosted(GetTickCount64());
                waitAfterRelease = fromStar ? options.star.afterMs : 0;
                const auto hold = fromStar ? options.star.holdMs : 10;
                if (!hold) finishPress();
                else {
                    releaseAt = GetTickCount64() + hold;
                    schedule(static_cast<UINT>(hold));
                }
                return;
            }
        }
        // Re-arm for the next due detector, so star-link bursts do not
        // increase the number of story scans or idle wake-ups.
        const auto end = GetTickCount64();
        std::uint64_t due = end + activity.nextMs;
        if (!activity.exclusive) {
            if (tasks.dialogs) due = std::min(due,nextDialog);
            if (tasks.star) due = std::min(due,nextStar);
            if (tasks.pickup) due = std::min(due,nextPickup);
        }
        schedule(static_cast<UINT>(std::clamp<ULONGLONG>(due > end ? due - end : 1, activity.exclusive ? 1 : 16, 250)));
    }

    void keyTimer() {
        if (suspended()) return;
        const bool wasGap = keys.inSprintGap();
        keys.onTimer();
        if (pickupWaitingForGap && !wasGap && keys.inSprintGap()) {
            // Let Windows deliver the Shift-up edge before checking its
            // logical state and taking a fresh picture of the selected row.
            pickupWaitingForGap = false;
            const auto now = GetTickCount64();
            nextPickup = now + 10;
            if (!releaseAt && !restoreAt && now >= resumeAt) schedule(10);
        }
    }
};

Overlay app;

// Explorer owns the displayed icon. Its DLL is only needed while exchanging
// a notification or looking up the anchor; no shell handle is held while idle.
struct Shell {
    HMODULE dll = LoadLibraryExW(L"shell32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    decltype(&Shell_NotifyIconW) notify = dll ? reinterpret_cast<decltype(notify)>(
        reinterpret_cast<void*>(GetProcAddress(dll, "Shell_NotifyIconW"))) : nullptr;
    decltype(&Shell_NotifyIconGetRect) bounds = dll ? reinterpret_cast<decltype(bounds)>(
        reinterpret_cast<void*>(GetProcAddress(dll, "Shell_NotifyIconGetRect"))) : nullptr;
    ~Shell() { if (dll) FreeLibrary(dll); }
};

NOTIFYICONDATAW iconData() {
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = app.window;
    data.uID = kTrayId;
    return data;
}

void setTip(NOTIFYICONDATAW& data) {
    std::wstring tip = L"ok-ap · ";
    bool first = true;
    for (const auto& task : trayTasks) {
        if (!(app.tasks.*task.enabled)) continue;
        if (!first) tip += L"、";
        tip += task.name;
        first = false;
    }
    if (first) tip += L"待机";
    if (app.paused) tip += L"（已暂停）";
    else if (app.layerMode == LayerMode::editing) tip += L"（编辑浮层）";
    if (!app.lockKeyReady || !app.pauseKeyReady) tip += L" · 快捷键不可用";
    lstrcpynW(data.szTip, tip.c_str(), ARRAYSIZE(data.szTip));
}

void publishIcon();

void refreshIconTip() {
    if (!app.trayReady) return;
    Shell shell;
    auto data = iconData();
    data.uFlags = NIF_TIP | NIF_SHOWTIP;
    setTip(data);
    if (!shell.notify || !shell.notify(NIM_MODIFY, &data)) publishIcon();
}

void publishIcon() {
    Shell shell;
    auto data = iconData();
    data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    data.hIcon = app.icon;
    data.uCallbackMessage = kTrayCallback;
    setTip(data);
    app.trayReady = shell.notify && (shell.notify(NIM_ADD, &data) || shell.notify(NIM_MODIFY, &data));
    if (app.trayReady) {
        data.uVersion = NOTIFYICON_VERSION_4;
        app.trayV4 = shell.notify(NIM_SETVERSION, &data) != FALSE;
        app.trayRetries = 0;
        KillTimer(app.window, kRetryTray);
    } else if (++app.trayRetries <= 5) {
        SetTimer(app.window, kRetryTray, 2000, nullptr);
    } else {
        KillTimer(app.window, kRetryTray);
        MessageBoxW(nullptr, L"无法显示托盘图标。请在任务栏恢复后重新启动。", L"ok-ap", MB_OK | MB_ICONERROR);
        PostMessageW(app.window, WM_CLOSE, 0, 0);
    }
}

bool trayBounds(RECT& r) {
    Shell shell;
    NOTIFYICONIDENTIFIER id{};
    id.cbSize = sizeof(id);
    id.hWnd = app.window;
    id.uID = kTrayId;
    return shell.bounds && SUCCEEDED(shell.bounds(&id, &r));
}

std::optional<MenuDensity> currentTrayDensity() {
    INPUT_MESSAGE_SOURCE source{};
    if (!GetCurrentInputMessageSource(&source)) source.deviceType = IMDT_UNAVAILABLE;
    if (source.deviceType == IMDT_TOUCH) return MenuDensity::touch;
    if (source.deviceType == IMDT_MOUSE || source.deviceType == IMDT_UNAVAILABLE) {
        // Promoted pen and touch mouse messages share the tablet signature.
        // Bit 7 distinguishes a finger from a pen.
        const auto extra = static_cast<ULONG_PTR>(GetMessageExtraInfo());
        if ((extra & 0xffffff00u) == 0xff515700u)
            return (extra & 0x80u) ? MenuDensity::touch : MenuDensity::compact;
    }
    if (source.deviceType == IMDT_UNAVAILABLE) return {};
    return MenuDensity::compact;
}

MenuDensity finishTrayPress(UINT button) {
    const auto source = currentTrayDensity();
    // Explorer's subsequent SELECT / CONTEXTMENU may have no input source.
    const bool sameTouch = app.touchPressButton == button &&
                           GetTickCount() - app.touchPressTime <= GetDoubleClickTime() + 500;
    app.touchPressButton = 0;
    return source.value_or(sameTouch ? MenuDensity::touch : MenuDensity::compact);
}

void openPanel(bool rightClick = false, std::optional<POINT> position = {},
               MenuDensity density = MenuDensity::compact) {
    RECT r{};
    bool haveIcon = trayBounds(r) && !IsRectEmpty(&r);
    POINT pt{};
    if (position) pt = *position;
    else if (haveIcon) pt = {(r.left + r.right)/2, (r.top + r.bottom)/2};
    else GetCursorPos(&pt);
    if (!haveIcon && (position || rightClick)) {
        // Explorer's overflow window can supply a click anchor before
        // Shell_NotifyIconGetRect has usable bounds for its icon.
        const int dx = GetSystemMetrics(SM_CXSMICON);
        const int dy = GetSystemMetrics(SM_CYSMICON);
        r = {pt.x-dx,pt.y-dy,pt.x+dx+1,pt.y+dy+1};
        haveIcon = true;
    }
    showTrayPanel(app.window, pt, app.tasks, app.displayTitle(), app.pinned, app.options,
                  haveIcon ? &r : nullptr, app.commands(), density);
}

void CALLBACK foregroundEvent(HWINEVENTHOOK, DWORD, HWND foreground, LONG, LONG, DWORD, DWORD eventTime) {
    PostMessageW(app.window, kForegroundChanged, reinterpret_cast<WPARAM>(foreground), eventTime);
}

void syncForegroundHook() {
    if ((app.paused || !app.tasks.any()) && app.layerMode == LayerMode::off && (app.pinned || !trayPanelVisible())) {
        KillTimer(app.window, kRetryHook);
        if (app.hook) UnhookWinEvent(app.hook);
        app.hook = nullptr;
        return;
    }
    if (!app.hook) app.hook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
        nullptr, foregroundEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
    if (app.hook) KillTimer(app.window, kRetryHook);
    else SetTimer(app.window, kRetryHook, 1500, nullptr);
}

bool sameLayerGame(HWND game) {
    DWORD pid{};
    return game && game == app.layerGame && GetWindowThreadProcessId(game,&pid) == app.layerThread &&
           pid == app.layerPid && IsWindowVisible(game) && !IsIconic(game);
}

void CALLBACK gameGeometryEvent(HWINEVENTHOOK, DWORD event, HWND game, LONG object, LONG child, DWORD, DWORD) {
    if (game != app.layerGame || object != OBJID_WINDOW || child != CHILDID_SELF || app.layoutQueued) return;
    if (event == EVENT_OBJECT_LOCATIONCHANGE || event == EVENT_OBJECT_HIDE ||
        event == EVENT_OBJECT_SHOW || event == EVENT_OBJECT_DESTROY) {
        app.layoutQueued = PostMessageW(app.window,kLayerLayout,reinterpret_cast<WPARAM>(game),0) != FALSE;
    }
}

void trackLayerGame(HWND game) {
    if (game == app.layerGame && (!game || (app.layoutHook && sameLayerGame(game)))) return;
    if (app.layoutHook) UnhookWinEvent(app.layoutHook);
    KillTimer(app.window,kRetryLayerHook);
    app.layoutHook = nullptr;
    app.layoutQueued = false;
    app.layerGame = game;
    app.layerPid = app.layerThread = 0;
    if (!game) return;
    app.layerThread = GetWindowThreadProcessId(game,&app.layerPid);
    if (app.layerThread && app.layerPid) {
        app.layoutHook = SetWinEventHook(EVENT_OBJECT_DESTROY,EVENT_OBJECT_LOCATIONCHANGE,nullptr,
            gameGeometryEvent,app.layerPid,app.layerThread,WINEVENT_OUTOFCONTEXT);
    }
    if (!app.layoutHook) SetTimer(app.window,kRetryLayerHook,1000,nullptr);
}

void refreshLayer(bool settled = false) {
    if (app.layerMode == LayerMode::off) return;
    if (combat::charactersCapturing()) { app.layer.hide(); return; }
    HWND fg = GetForegroundWindow();
    if (!fg && !settled && sameLayerGame(app.layerGame)) {
        SetTimer(app.window,kSettleForeground,75,nullptr);
        return;
    }
    HWND game = nullptr;
    if (sameLayerGame(fg) || isGameWindow(fg)) game = fg;
    else if (fg && app.layer.owns(fg) && sameLayerGame(app.layerGame)) game = app.layerGame;
    if (!game) {
        app.layerFailed = false;
        app.layer.hide();
        trackLayerGame(nullptr);
        return;
    }
    trackLayerGame(game);
    app.layerFailed = !app.layer.show(app.window,game,app.layerMode==LayerMode::editing,app.tasks,app.options,
                                     app.paused,app.lockKeyReady,app.pauseKeyReady);
    if (app.layerFailed) {
        // A closing or resizing game can temporarily have no usable client.
        app.layer.hide();
        SetTimer(app.window,kRetryLayerHook,1000,nullptr);
    } else if (app.layoutHook) KillTimer(app.window,kRetryLayerHook);
}

BOOL CALLBACK findGame(HWND window, LPARAM data) {
    if (!isGameWindow(window)) return TRUE;
    *reinterpret_cast<HWND*>(data) = window;
    return FALSE;
}

void changeLayer(LayerMode next, bool fromTray = false) {
    const HWND fg = GetForegroundWindow();
    HWND game = isGameWindow(fg) ? fg : sameLayerGame(app.layerGame) ? app.layerGame : nullptr;
    const bool returnToGame = app.layerMode == LayerMode::editing && fg && app.layer.owns(fg);
    const bool fromEditing = app.layerMode == LayerMode::editing;
    app.layerMode = next;
    const bool enabled = next != LayerMode::off;
    if (enabled != app.overlayPrefs.enabled || app.overlayEnabledDirty) {
        app.overlayPrefs.enabled = enabled;
        const bool saved = saveOverlayPreferences(app.overlayPrefs);
        app.overlayEnabledDirty = !saved;
        if (saved) app.layer.setPositionSaveFailed(false);
    }
    if (next == LayerMode::editing || fromEditing) app.detach();
    hideTrayPanel();
    if (returnToGame && game && next != LayerMode::editing) SetForegroundWindow(game);
    if (next == LayerMode::off) {
        app.layerFailed = false;
        trackLayerGame(nullptr);
        app.layer.hide();
    } else if (next == LayerMode::editing && fromTray && !isGameWindow(GetForegroundWindow())) {
        // Only an explicit tray request may bring an existing game forward.
        if (!game) EnumWindows(findGame,reinterpret_cast<LPARAM>(&game));
        if (game) SetForegroundWindow(game);
    }
    syncForegroundHook();
    refreshLayer();
    app.refresh();
    app.updateControls();
    refreshIconTip();
}

void togglePause() {
    app.paused = !app.paused;
    if (app.paused) app.detach();
    syncForegroundHook();
    app.refresh();
    app.updateControls();
    refreshIconTip();
}

bool persistSettings(const TaskOptions& next) {
    app.settingsDirty = !saveAppSettings({next, app.tasks, app.pinned});
    if (app.settingsDirty) return false;
    for (const auto id : {OptionId::Green, OptionId::Yellow, OptionId::Red,
                          OptionId::RequireArc, OptionId::MinArea, OptionId::HitFrames}) {
        if (app.options.get(id) != next.get(id)) {
            app.star.streak = 0;
            app.star.targetBox.reset();
            break;
        }
    }
    app.options = next;
    app.keys.setSprintOptions(next.sprint);
    return true;
}

void toggleTask(UINT id) {
    const auto task = std::find_if(std::begin(trayTasks),std::end(trayTasks),
                                   [id](const auto& item) { return static_cast<UINT>(item.id)==id; });
    if (task==std::end(trayTasks)) return;
    bool& enabled = app.tasks.*task->enabled;
    enabled = !enabled;
    // Hidden options can be edited in the INI while the process is running.
    // Refresh that section without losing any pending task or pin changes.
    persistSettings(loadTaskOptions());
    app.detach();
    syncForegroundHook();
    app.refresh();
    app.updateControls();
    refreshIconTip();
}

bool changeOption(OptionId id, int value) {
    const auto* spec = optionSpec(id);
    if (!spec || !spec->visibleInMenu()) return false;
    TaskOptions next = loadTaskOptions();
    if (!next.set(id, value)) return false;
    const bool saved = persistSettings(next);
    if (saved && (id == OptionId::Rhythm || id == OptionId::Treasure)) {
        app.detach();
        app.refresh();
    }
    app.updateControls();
    return saved;
}

LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
    if (app.taskbarCreated && message == app.taskbarCreated) {
        app.touchPressButton = 0;
        app.trayRetries = 0;
        publishIcon();
        return 0;
    }
    switch (message) {
        case WM_CREATE: {
            app.window = hwnd;
            constexpr UINT modifiers = MOD_CONTROL | MOD_ALT | MOD_NOREPEAT;
            app.lockKeyReady = RegisterHotKey(hwnd,kLockHotkey,modifiers,VK_F10) != FALSE;
            app.pauseKeyReady = RegisterHotKey(hwnd,kPauseHotkey,modifiers,VK_F11) != FALSE;
            const auto loaded = loadAppSettings();
            app.options = loaded.options;
            app.tasks = loaded.tasks;
            app.pinned = loaded.pinned;
            app.overlayPrefs = loadOverlayPreferences();
            app.layerMode = app.overlayPrefs.enabled ? LayerMode::locked : LayerMode::off;
            app.layer.setPosition(app.overlayPrefs.position);
            app.taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
            // The UI may be elevated to match the game, while Explorer is not.
            if (app.taskbarCreated) ChangeWindowMessageFilterEx(hwnd, app.taskbarCreated, MSGFLT_ALLOW, nullptr);
            ChangeWindowMessageFilterEx(hwnd, kTrayCallback, MSGFLT_ALLOW, nullptr);
            ChangeWindowMessageFilterEx(hwnd, kShowPanel, MSGFLT_ALLOW, nullptr);
            SetPropW(hwnd, L"OkAp.HasTray", reinterpret_cast<HANDLE>(1));
            SetPropW(hwnd, L"OkAp.TaskOptions", reinterpret_cast<HANDLE>(1));
            const UINT dpi = GetDpiForSystem();
            app.icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1),
                IMAGE_ICON, GetSystemMetricsForDpi(SM_CXSMICON, dpi), GetSystemMetricsForDpi(SM_CYSMICON, dpi), 0));
            if (!app.icon) return -1;
            publishIcon();
            syncForegroundHook();
            if (app.layerMode != LayerMode::off || app.tasks.any())
                PostMessageW(hwnd,kForegroundChanged,reinterpret_cast<WPARAM>(GetForegroundWindow()),GetTickCount());
            return 0;
        }
        case kShowPanel:
            app.touchPressButton = 0;
            openPanel();
            return 0;
        case kPanelTrackingChanged:
            syncForegroundHook();
            return 0;
        case kPanelToggle:
            toggleTask(static_cast<UINT>(w));
            return 0;
        case combat::kCharacterCaptureChanged:
            refreshLayer();
            app.refresh();
            return 0;
        case kOpenCharacters:
            combat::showCharactersWindow(hwnd, app.characterLibrary(), app.layerGame);
            return 0;
        case kPanelOption:
            return changeOption(static_cast<OptionId>(w), static_cast<int>(l));
        case kPanelPin: {
            app.pinned = !app.pinned;
            persistSettings(loadTaskOptions());
            app.updateControls();
            return 0;
        }
        case WM_HOTKEY:
            app.touchPressButton = 0;
            if (w == kLockHotkey && app.lockKeyReady)
                changeLayer(app.layerMode==LayerMode::editing ? LayerMode::locked : LayerMode::editing);
            else if (w == kPauseHotkey && app.pauseKeyReady) togglePause();
            return 0;
        case kPanelOverlay:
            changeLayer(app.layerMode==LayerMode::editing ? LayerMode::off : LayerMode::editing,true);
            return 0;
        case kOverlayLock:
            if (app.layerMode==LayerMode::editing) changeLayer(LayerMode::locked);
            return 0;
        case kOverlayClose:
            changeLayer(LayerMode::off);
            return 0;
        case kOverlayPause: case kPanelPause:
            togglePause();
            return 0;
        case kOverlayMoved: {
            if (app.layerMode != LayerMode::editing || w > 10000 || l < 0 || l > 10000) return 0;
            OverlayPosition position{static_cast<int>(w),static_cast<int>(l)};
            app.overlayPrefs.position = position;
            app.layer.setPosition(position);
            const bool saved = saveOverlayPreferences(app.overlayPrefs);
            if (saved) app.overlayEnabledDirty = false;
            app.layer.setPositionSaveFailed(!saved);
            app.updateControls();
            return saved;
        }
        case kPanelExit:
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return 0;
        case kPanelDeactivating: {
            // Explorer may deactivate the flyout before delivering its select.
            POINT pt{};
            RECT r{};
            if (w || ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) && GetCursorPos(&pt) && trayBounds(r) && PtInRect(&r, pt)))
                app.dismissedOnPress = GetTickCount();
            return 0;
        }
        case kTrayCallback: {
            const UINT event = LOWORD(l);
            if (app.trayV4 && HIWORD(l) != kTrayId) return 0;
            if (!app.trayV4 && w != kTrayId) return 0;
            if (event == WM_LBUTTONDOWN || event == WM_RBUTTONDOWN ||
                event == WM_LBUTTONDBLCLK || event == WM_RBUTTONDBLCLK) {
                const UINT button = (event == WM_LBUTTONDOWN || event == WM_LBUTTONDBLCLK) ? WM_LBUTTONDOWN : WM_RBUTTONDOWN;
                app.touchPressButton = currentTrayDensity() == MenuDensity::touch ? button : 0;
                app.touchPressTime = GetTickCount();
            }
            if (event == WM_LBUTTONDOWN && trayPanelVisible()) app.dismissedOnPress = GetTickCount();
            if (event == (app.trayV4 ? NIN_SELECT : WM_LBUTTONUP) || event == NIN_KEYSELECT) {
                const auto density = event == NIN_KEYSELECT ? MenuDensity::compact : finishTrayPress(WM_LBUTTONDOWN);
                app.touchPressButton = 0;
                const bool dismissed = event != NIN_KEYSELECT && app.dismissedOnPress &&
                    GetTickCount() - app.dismissedOnPress <= GetDoubleClickTime() + 500;
                app.dismissedOnPress = 0;
                if (dismissed || trayPanelVisible()) hideTrayPanel();
                else if (app.trayV4) openPanel(false, POINT{GET_X_LPARAM(w), GET_Y_LPARAM(w)}, density);
                else openPanel(false, {}, density);
            } else if (event == (app.trayV4 ? WM_CONTEXTMENU : WM_RBUTTONUP)) {
                const auto density = finishTrayPress(WM_RBUTTONDOWN);
                app.dismissedOnPress = 0;
                if (!trayPanelVisible()) openPanel(true, {}, density);
            }
            return 0;
        }
        case kForegroundChanged:
            trayForegroundChanged(reinterpret_cast<HWND>(w), static_cast<DWORD>(l));
            refreshLayer();
            if (app.layerMode != LayerMode::off && reinterpret_cast<HWND>(w) != GetForegroundWindow())
                SetTimer(hwnd,kSettleForeground,75,nullptr);
            if (app.suspended()) { app.refresh(); return 0; }
            if (!app.tasks.any()) return 0;
            // A rapid switch away and back still ends the previous attachment.
            if (app.game && app.game != reinterpret_cast<HWND>(w)) {
                app.screen.cancelCursorMove();
                app.detach();
            }
            app.refresh();
            return 0;
        case kLayerLayout:
            if (reinterpret_cast<HWND>(w) == app.layerGame && app.layerGame) {
                app.layoutQueued = false;
                refreshLayer();
                if (app.suspended()) app.refresh();
            }
            return 0;
        case WM_TIMER:
            if (w == kScanTimer && app.interval) app.scan();
            else if (w == kSprintTimer) app.keyTimer();
            else if (w == kRetryTray && !app.trayReady) publishIcon();
            else if (w == kSettleForeground || w == kRetryLayerHook) {
                if (w == kSettleForeground) KillTimer(hwnd,kSettleForeground);
                if (app.layerMode != LayerMode::off) { refreshLayer(true); app.refresh(); }
            } else if (w == kRetryHook) {
                if (!app.hook) trayForegroundChanged(GetForegroundWindow(),GetTickCount());
                syncForegroundHook();
                refreshLayer();
                if (app.tasks.any() || app.layerMode != LayerMode::off) app.refresh();
            }
            return 0;
        case WM_DESTROY: {
            if (app.lockKeyReady) UnregisterHotKey(hwnd,kLockHotkey);
            if (app.pauseKeyReady) UnregisterHotKey(hwnd,kPauseHotkey);
            app.layerMode = LayerMode::off;
            trackLayerGame(nullptr);
            app.layer.hide();
            KillTimer(hwnd,kSettleForeground);
            hideTrayPanel();
            KillTimer(hwnd, kRetryHook);
            KillTimer(hwnd, kRetryTray);
            if (app.hook) UnhookWinEvent(app.hook);
            app.hook = nullptr;
            app.detach();
            if (app.trayReady) {
                Shell shell;
                auto data = iconData();
                if (shell.notify) shell.notify(NIM_DELETE, &data);
            }
            if (app.icon) DestroyIcon(app.icon);
            RemovePropW(hwnd, L"OkAp.HasTray");
            RemovePropW(hwnd, L"OkAp.TaskOptions");
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, message, w, l);
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    // Menu navigation is handled entirely by the native buttons.
    ImmDisableIME(GetCurrentThreadId());
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HANDLE singleton = CreateMutexW(nullptr, FALSE, L"Local\\OkApNativeLiteOverlay");
    if (!singleton) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND existing = FindWindowW(kClass, nullptr)) {
            if (GetPropW(existing, L"OkAp.TaskOptions")) {
                DWORD pid{};
                GetWindowThreadProcessId(existing, &pid);
                AllowSetForegroundWindow(pid);
                PostMessageW(existing, kShowPanel, 0, 0);
            } else {
                const wchar_t* notice = GetPropW(existing, L"OkAp.HasTray")
                    ? L"旧版正在运行。请在旧托盘图标上右键选择“退出 ok-ap”，再打开此版本。"
                    : L"旧版浮窗正在运行。请先点旧浮窗的 × 退出，再打开托盘版。";
                MessageBoxW(nullptr, notice,
                            L"ok-ap", MB_OK | MB_ICONINFORMATION);
            }
        }
        CloseHandle(singleton);
        return 0;
    }
    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = windowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = kClass;
    if (!RegisterClassW(&windowClass)) return 1;
    // A hidden top-level owner receives Explorer's restart broadcast.
    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kClass, L"ok-ap", WS_POPUP,
        0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (!hwnd) return 1;
    MSG msg{};
    BOOL result;
    while ((result = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        if (HWND chars = combat::charactersWindow(); chars && (msg.hwnd == chars || IsChild(chars, msg.hwnd)) &&
            IsDialogMessageW(chars, &msg)) continue;
        if (HWND editor = app.layer.editorWindow(); editor && (msg.hwnd==editor || IsChild(editor,msg.hwnd)) &&
            IsDialogMessageW(editor,&msg)) continue;
        if (HWND panel = trayPanelWindow(); panel && IsDialogMessageW(panel, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CloseHandle(singleton);
    return result == -1 ? 1 : static_cast<int>(msg.wParam);
}
