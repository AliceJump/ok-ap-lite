#include "capture.h"
#include "dialog.h"
#include "debug_boxes.h"
#include "game_keys.h"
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
constexpr UINT_PTR kScanTimer = 1;
constexpr UINT_PTR kRetryHook = 2;
constexpr UINT_PTR kRetryTray = 3;
constexpr UINT kTrayId = 1;

struct Overlay {
    HWND window{}, game{};
    HICON icon{};
    UINT taskbarCreated{}, trayRetries{};
    bool trayV4{}, pinned{}, trayReady{};
    DWORD dismissedOnPress{};
    HWINEVENTHOOK hook{};
    ScreenReader screen;
    GameKeys keys;
    DebugBoxes boxes;
    StarOptions options;
    StarLinkState star{};
    DialogState dialog{};
    TaskSwitches tasks;
    bool inputDenied{}, sprintReady{true}, pickupWaitingForGap{};
    UINT interval{};
    std::uint64_t nextDialog{}, nextStar{}, nextPickup{}, releaseAt{}, restoreAt{}, resumeAt{};
    std::optional<Point> pendingStar;
    int waitAfterRelease{};
    const wchar_t* title = L"ok-ap";

    void caption(const wchar_t* value) {
        if (title && wcscmp(title, value) == 0) return;
        title = value;
        SetWindowTextW(window, value);
        updateTrayPanel(tasks, value, pinned, options);
    }

    void schedule(UINT ms) {
        if (interval == ms) return;
        if (ms) SetTimer(window, kScanTimer, ms, nullptr);
        else KillTimer(window, kScanTimer);
        interval = ms;
    }

    void detach() {
        schedule(0);
        keys.detach();
        game = nullptr;
        boxes.clear();
        screen.release();
        star = {};
        dialog = {};
        nextDialog = nextStar = nextPickup = releaseAt = restoreAt = resumeAt = 0;
        pendingStar.reset();
        waitAfterRelease = 0;
        inputDenied = false;
        sprintReady = true;
        pickupWaitingForGap = false;
    }

    void connectedCaption() {
        caption(sprintReady ? L"ok-ap · 已连接" : L"ok-ap · 冲刺监听不可用");
    }

    void refresh() {
        HWND foreground = GetForegroundWindow();
        if (game && game == foreground && !IsIconic(game)) return;
        detach();
        if (!tasks.any()) {
            caption(L"ok-ap");
        } else if (isGameWindow(foreground)) {
            game = foreground;
            if (tasks.pickup || tasks.sprint) {
                const bool ready = keys.bind(window,game,tasks.sprint);
                sprintReady = !tasks.sprint || ready;
            }
            connectedCaption();
            if (tasks.visual()) schedule(50);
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
            if (pendingStar && options.clickLog && !logStarClick(*pendingStar, star.detectedColor, star.detectedArc))
                caption(L"ok-ap · 点击日志写入失败");
            restoreAt = GetTickCount64() + 100;
            resumeAt = restoreAt + waitAfterRelease;
            schedule(100);
        } else {
            screen.finishCursorMove();
            inputDenied = result == ClickResult::accessDenied;
            if (inputDenied) caption(L"ok-ap · 请以管理员运行");
            schedule(50);
        }
        pendingStar.reset();
        waitAfterRelease = 0;
    }

    void scan() {
        if (!game || game != GetForegroundWindow() || IsIconic(game)) {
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
            star = {};
            dialog = {};
            boxes.clear();
            screen.release();
            inputDenied = false;
            caption(binding == BindResult::wrongAspectRatio ? L"ok-ap · 请设为 16:9 窗口" : L"ok-ap · 等待画面");
            schedule(1000);
            return;
        }
        if (!inputDenied) connectedCaption();
        std::optional<Point> action;
        bool fromStar = false;
        if (tasks.star && now >= nextStar) {
            action = starLinkStep(screen, star, now, options);
            fromStar = action.has_value();
            if (options.debugBoxes && star.inScene) boxes.update(screen, kStarRoi, star.targetBox);
            else boxes.clear();
            nextStar = now + (star.inScene ? 65 : 250);
        }
        if (!action && tasks.dialogs && now >= nextDialog) {
            action = dialogStep(screen, dialog, now);
            nextDialog = now + 250;
        }
        // Mouse tasks get first choice on this scan. Pickup always rechecks
        // the selected game row before issuing another F.
        if (!action && tasks.pickup && now >= nextPickup) {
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
                pendingStar = fromStar ? action : std::nullopt;
                waitAfterRelease = fromStar ? options.afterMs : 0;
                const auto hold = fromStar ? options.holdMs : 10;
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
        std::uint64_t due = now + 250;
        if (tasks.dialogs) due = std::min(due,nextDialog);
        if (tasks.star) due = std::min(due,nextStar);
        if (tasks.pickup) due = std::min(due,nextPickup);
        const auto end = GetTickCount64();
        schedule(static_cast<UINT>(std::clamp<ULONGLONG>(due > end ? due - end : 1, 16, 250)));
    }

    void keyTimer() {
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
    lstrcpynW(data.szTip, tip.c_str(), ARRAYSIZE(data.szTip));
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

void openPanel(bool contextMenu = false, std::optional<POINT> position = {}) {
    RECT r{};
    bool haveIcon = trayBounds(r) && !IsRectEmpty(&r);
    POINT pt{};
    if (position) pt = *position;
    else if (haveIcon) pt = {(r.left + r.right)/2, (r.top + r.bottom)/2};
    else GetCursorPos(&pt);
    if (!haveIcon && (position || contextMenu)) {
        // Explorer's overflow window can supply a click anchor before
        // Shell_NotifyIconGetRect has usable bounds for its icon.
        const int dx = GetSystemMetrics(SM_CXSMICON);
        const int dy = GetSystemMetrics(SM_CYSMICON);
        r = {pt.x-dx,pt.y-dy,pt.x+dx+1,pt.y+dy+1};
        haveIcon = true;
    }
    showTrayPanel(app.window, pt, app.tasks, app.title, app.pinned, app.options,
                  contextMenu, haveIcon ? &r : nullptr);
}

void CALLBACK foregroundEvent(HWINEVENTHOOK, DWORD, HWND foreground, LONG, LONG, DWORD, DWORD eventTime) {
    PostMessageW(app.window, kForegroundChanged, reinterpret_cast<WPARAM>(foreground), eventTime);
}

void syncForegroundHook() {
    if (!app.tasks.any() && (app.pinned || !trayPanelVisible())) {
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

void toggleTask(UINT id) {
    const auto task = std::find_if(std::begin(trayTasks),std::end(trayTasks),
                                   [id](const auto& item) { return static_cast<UINT>(item.id)==id; });
    if (task==std::end(trayTasks)) return;
    bool& enabled = app.tasks.*task->enabled;
    enabled = !enabled;
    app.detach();
    syncForegroundHook();
    app.refresh();
    updateTrayPanel(app.tasks, app.title, app.pinned, app.options);
    if (app.trayReady) {
        Shell shell;
        auto data = iconData();
        data.uFlags = NIF_TIP | NIF_SHOWTIP;
        setTip(data);
        if (!shell.notify || !shell.notify(NIM_MODIFY, &data)) publishIcon();
    }
}

bool changeOption(OptionId id, int value) {
    const auto* spec = optionSpec(id);
    if (!spec || !spec->visibleInMenu()) return false;
    StarOptions next = app.options;
    if (!next.set(id, value)) return false;
    if (app.options.get(id) == value) return true;
    if (!saveStarOptions(next)) {
        app.caption(L"ok-ap · 设置保存失败");
        return false;
    }
    app.options = next;
    if (id == OptionId::Green || id == OptionId::Yellow || id == OptionId::Red ||
        id == OptionId::RequireArc || id == OptionId::MinArea || id == OptionId::HitFrames) {
        app.star.streak = 0;
        app.star.targetBox.reset();
    }
    if (!next.debugBoxes) app.boxes.clear();
    updateTrayPanel(app.tasks, app.title, app.pinned, app.options);
    return true;
}

LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
    if (app.taskbarCreated && message == app.taskbarCreated) {
        app.trayRetries = 0;
        publishIcon();
        return 0;
    }
    switch (message) {
        case WM_CREATE: {
            app.window = hwnd;
            app.options = loadStarOptions();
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
            return 0;
        }
        case kShowPanel:
            openPanel();
            return 0;
        case kPanelTrackingChanged:
            syncForegroundHook();
            return 0;
        case kPanelToggle:
            toggleTask(static_cast<UINT>(w));
            return 0;
        case kPanelOption:
            return changeOption(static_cast<OptionId>(w), static_cast<int>(l));
        case kPanelPin:
            app.pinned = !app.pinned;
            updateTrayPanel(app.tasks, app.title, app.pinned, app.options);
            return 0;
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
            if (event == WM_LBUTTONDOWN && trayPanelVisible()) app.dismissedOnPress = GetTickCount();
            if (event == (app.trayV4 ? NIN_SELECT : WM_LBUTTONUP) || event == NIN_KEYSELECT) {
                const bool dismissed = event != NIN_KEYSELECT && app.dismissedOnPress &&
                    GetTickCount() - app.dismissedOnPress <= GetDoubleClickTime() + 500;
                app.dismissedOnPress = 0;
                if (dismissed || trayPanelVisible()) hideTrayPanel();
                else if (app.trayV4) openPanel(false, POINT{GET_X_LPARAM(w), GET_Y_LPARAM(w)});
                else openPanel();
            } else if (event == (app.trayV4 ? WM_CONTEXTMENU : WM_RBUTTONUP)) {
                app.dismissedOnPress = 0;
                openPanel(true);
            }
            return 0;
        }
        case kForegroundChanged:
            trayForegroundChanged(reinterpret_cast<HWND>(w), static_cast<DWORD>(l));
            if (!app.tasks.any()) return 0;
            // A rapid switch away and back still ends the previous attachment.
            if (app.game && app.game != reinterpret_cast<HWND>(w)) {
                app.screen.cancelCursorMove();
                app.detach();
            }
            app.refresh();
            return 0;
        case WM_TIMER:
            if (w == kScanTimer && app.interval) app.scan();
            else if (w == kSprintTimer) app.keyTimer();
            else if (w == kRetryTray && !app.trayReady) publishIcon();
            else if (w == kRetryHook) {
                if (!app.hook) trayForegroundChanged(GetForegroundWindow(),GetTickCount());
                syncForegroundHook();
                if (app.tasks.any()) app.refresh();
            }
            return 0;
        case WM_DESTROY: {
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
        if (HWND panel = trayPanelWindow(); panel && IsDialogMessageW(panel, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CloseHandle(singleton);
    return result == -1 ? 1 : static_cast<int>(msg.wParam);
}
