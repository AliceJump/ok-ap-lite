// Verify foreground mount recovery across iconic restore races, null-foreground handoffs,
// desktop/display transitions, and unmounted self-heal watchdog ticks on an isolated desktop.
#include "capture.h"
#include "base/runtime.h"
#include "i18n/text.h"
#include "dialog.h"
#include "game_keys.h"
#include "gameplay.h"
#include "combat/characters.h"
#include "command_line.h"
#include "option_editor.h"
#include "option_access.h"
#include "import/upstream.h"
#include "diagnostics/template_editor.h"
#include "notifications/delivery.h"
#include "components/features.h"
#include "components/cli.h"
#include "components/manager.h"
#include "management/bridge.h"
#include "maintenance.h"
#include "daily/accounts.h"
#include "daily/controller.h"
#include "device/launcher.h"
#include "device/runtime_settings.h"
#include "device/wgc.h"
#include "device/login_image.h"
#include "device/manual_shot.h"
#include "device/tool_window.h"
#include "diagnostics/logs.h"
#include "diagnostics/manual_analysis.h"
#include "diagnostics/threads.h"
#include "uid_overlay.h"
#include "schedule/schedule.h"
#include "local_files.h"
#include "realtime/wake.h"
#include "game_overlay.h"
#include "pickup.h"
#include "settings_store.h"
#include "theme_config.h"
#include "star_link.h"
#include "tray_panel.h"
#include "tray_details.h"
#include "native_picker.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <future>
#include <string>
#include <shellapi.h>
#include <windowsx.h>

namespace mount_fixture {
std::atomic<HWND> foreground{};
std::atomic<bool> forceIconic{};

HWND WINAPI currentForeground() {
    return foreground.load(std::memory_order_acquire);
}

BOOL WINAPI currentIconic(HWND window) {
    if (forceIconic.load(std::memory_order_acquire) && window && window == foreground.load(std::memory_order_acquire))
        return TRUE;
    return ::IsIconic(window);
}
} // namespace mount_fixture

namespace lite {
bool mountIsGameWindow(HWND window) {
    if (!window || !::IsWindowVisible(window) || ::mount_fixture::currentIconic(window)) return false;
    wchar_t cls[64]{};
    if (!::GetClassNameW(window, cls, 64) || std::wcscmp(cls, L"UnityWndClass") != 0) return false;
    DWORD pid{};
    return ::GetWindowThreadProcessId(window, &pid) != 0 && pid == ::GetCurrentProcessId();
}
} // namespace lite

#define GetForegroundWindow ::mount_fixture::currentForeground
#define IsIconic ::mount_fixture::currentIconic
#define isGameWindow mountIsGameWindow
#include "../src/main.cpp"
#undef isGameWindow
#undef IsIconic
#undef GetForegroundWindow

namespace {

void requireMount(bool ok, const char* why) {
    if (!ok) throw why;
}

struct MountProfile {
    std::wstring root, previous;
    bool hadPrevious{};

    MountProfile() {
        const DWORD size = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
        if (size) {
            previous.resize(size);
            const DWORD used = GetEnvironmentVariableW(L"LOCALAPPDATA", previous.data(), size);
            requireMount(used && used < size, "could not preserve profile environment");
            previous.resize(used);
            hadPrevious = true;
        }
        wchar_t temp[MAX_PATH + 1]{}, unique[80]{};
        const DWORD length = GetTempPathW(MAX_PATH, temp);
        requireMount(length && length < MAX_PATH, "temp path unavailable");
        std::swprintf(unique, 80, L"OkApMountTest-%lu-%llu", GetCurrentProcessId(), GetTickCount64());
        root = std::wstring(temp) + unique;
        requireMount(CreateDirectoryW(root.c_str(), nullptr) != FALSE, "private profile unavailable");
        if (!SetEnvironmentVariableW(L"LOCALAPPDATA", root.c_str())) {
            RemoveDirectoryW(root.c_str());
            throw "could not isolate profile";
        }
    }

    ~MountProfile() {
        const auto folder = root + L"\\ok-ap-lite";
        DeleteFileW((folder + L"\\settings.ini.tmp").c_str());
        DeleteFileW((folder + L"\\settings.ini").c_str());
        DeleteFileW((folder + L"\\overlay.ini.tmp").c_str());
        DeleteFileW((folder + L"\\overlay.ini").c_str());
        DeleteFileW((folder + L"\\theme.ini").c_str());
        RemoveDirectoryW(folder.c_str());
        RemoveDirectoryW(root.c_str());
        SetEnvironmentVariableW(L"LOCALAPPDATA", hadPrevious ? previous.c_str() : nullptr);
    }
};

void drainMessages() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

template <class Pred>
bool waitUntil(Pred pred, DWORD timeoutMs) {
    const auto end = GetTickCount64() + timeoutMs;
    for (;;) {
        drainMessages();
        if (pred()) return true;
        const auto now = GetTickCount64();
        if (now >= end) return false;
        MsgWaitForMultipleObjectsEx(0, nullptr, static_cast<DWORD>(std::min<ULONGLONG>(end - now, 10)),
                                    QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
}

LRESULT CALLBACK mountHost(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == kForegroundChanged || message == kForegroundTransition || message == kLayerLayout ||
        message == WM_DISPLAYCHANGE || message == kPanelToggle || message == kPanelPause ||
        (message == WM_TIMER &&
         (w == kSettleForeground || w == kWatchForeground || w == kRetryLayerHook || w == kRetryHook))) {
        return windowProc(window, message, w, l);
    }
    return DefWindowProcW(window, message, w, l);
}

void resizeClient(HWND window, int x, int y, int w, int h) {
    const UINT dpi = GetDpiForWindow(window);
    RECT outer{0, 0, w, h};
    requireMount(AdjustWindowRectExForDpi(&outer, static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE)), FALSE,
                                          static_cast<DWORD>(GetWindowLongPtrW(window, GWL_EXSTYLE)), dpi) != FALSE,
                 "adjust client bounds failed");
    requireMount(SetWindowPos(window, nullptr, x, y, outer.right - outer.left, outer.bottom - outer.top,
                              SWP_NOZORDER | SWP_NOACTIVATE) != FALSE,
                 "resize client failed");
}

HWND visibleHud() {
    HWND hud = FindWindowW(L"OkApGameHud", nullptr);
    return (hud && IsWindowVisible(hud)) ? hud : nullptr;
}

void exerciseForegroundMount(HWND host, HWND game, HWND background) {
    app.window = host;
    app.paused = false;
    app.layerMode = LayerMode::locked;
    app.overlayPrefs.enabled = true;
    app.tasks = {};
    app.tasks.dialogs = true;
    app.syncEffective();
    requireMount(saveAppSettings({app.options, app.tasks, app.pinned}), "seed settings failed");
    syncForegroundHook();
    requireMount(app.hook && app.restoreHook && app.desktopHook, "foreground/restore/desktop hooks were not installed");

    // 1. Real Win32 minimize-restore race: EVENT_SYSTEM_FOREGROUND arrives while IsIconic(game) is still TRUE,
    //    followed by real kernel EVENT_SYSTEM_MINIMIZEEND when ShowWindow(game, SW_RESTORE) completes.
    ShowWindow(game, SW_MINIMIZE);
    requireMount(::IsIconic(game) != FALSE, "game window did not enter iconic state");
    mount_fixture::foreground.store(game, std::memory_order_release);
    SendMessageW(host, kForegroundChanged, reinterpret_cast<WPARAM>(game), GetTickCount());
    requireMount(app.game == nullptr && !visibleHud() && std::wcscmp(app.title, L"ok-ap · 等待游戏") == 0,
                 "iconic game prematurely mounted before restore finished");
    requireMount(app.settleSteps == kSettleForegroundSteps && app.watchForegroundArmed,
                 "iconic foreground race did not arm multi-step settle and unmounted watchdog");

    ShowWindow(game, SW_RESTORE);
    requireMount(waitUntil([&] {
        return app.game == game && visibleHud() != nullptr && std::wcscmp(app.title, L"ok-ap · 已连接") == 0;
    }, 2000), "real EVENT_SYSTEM_MINIMIZEEND / settle did not mount both HUD and task engine");
    requireMount(app.settleSteps == 0 && !app.watchForegroundArmed,
                 "settle or unmounted watchdog stayed armed after full mount");

    // 2. Slow activation (>225ms, 4 ticks of kSettleForeground) without EVENT_SYSTEM_MINIMIZEEND:
    //    the legacy single-shot 75ms timer would have disarmed on tick 1 and stranded the session.
    mount_fixture::foreground.store(background, std::memory_order_release);
    SendMessageW(host, kForegroundChanged, reinterpret_cast<WPARAM>(background), GetTickCount());
    requireMount(app.game == nullptr && !visibleHud() && app.watchForegroundArmed, "background switch did not detach");

    mount_fixture::forceIconic.store(true, std::memory_order_release);
    mount_fixture::foreground.store(game, std::memory_order_release);
    SendMessageW(host, kForegroundChanged, reinterpret_cast<WPARAM>(game), GetTickCount());
    for (int tick = 0; tick < 3; ++tick) {
        SendMessageW(host, WM_TIMER, kSettleForeground, 0);
        requireMount(app.game == nullptr && !visibleHud() && app.settleSteps > 0,
                     "multi-step settle stopped early while Unity window remained unsettled");
    }
    mount_fixture::forceIconic.store(false, std::memory_order_release);
    SendMessageW(host, WM_TIMER, kSettleForeground, 0);
    requireMount(app.game == game && visibleHud() != nullptr && std::wcscmp(app.title, L"ok-ap · 已连接") == 0 &&
                     app.settleSteps == 0 && !app.watchForegroundArmed,
                 "multi-step settle did not recover slow game activation on tick 4");

    // 3. Task-only mode (LayerMode::off) cross-process NULL-foreground handoff:
    //    previously kSettleForeground only ran when layerMode != LayerMode::off.
    changeLayer(LayerMode::off);
    mount_fixture::foreground.store(background, std::memory_order_release);
    SendMessageW(host, kForegroundChanged, reinterpret_cast<WPARAM>(background), GetTickCount());
    requireMount(app.game == nullptr && !visibleHud(), "task-only background detach failed");

    mount_fixture::foreground.store(nullptr, std::memory_order_release);
    SendMessageW(host, kForegroundChanged, 0, GetTickCount());
    requireMount(app.settleSteps == kSettleForegroundSteps, "LayerMode::off did not arm settle on NULL foreground");
    SendMessageW(host, WM_TIMER, kSettleForeground, 0);
    SendMessageW(host, WM_TIMER, kSettleForeground, 0);
    requireMount(app.game == nullptr && app.settleSteps > 0, "LayerMode::off settle aborted during NULL handoff");
    mount_fixture::foreground.store(game, std::memory_order_release);
    SendMessageW(host, WM_TIMER, kSettleForeground, 0);
    requireMount(app.game == game && std::wcscmp(app.title, L"ok-ap · 已连接") == 0 &&
                     app.settleSteps == 0 && !app.watchForegroundArmed,
                 "LayerMode::off did not mount task engine after NULL foreground handoff");

    // 4. Unmounted self-heal watchdog (kWatchForeground) + negative HWND cache when all WinEvents are dropped.
    changeLayer(LayerMode::locked);
    mount_fixture::foreground.store(background, std::memory_order_release);
    SendMessageW(host, kForegroundChanged, reinterpret_cast<WPARAM>(background), GetTickCount());
    clearForegroundSettle();
    requireMount(app.game == nullptr && !visibleHud() && app.watchForegroundArmed,
                 "unmounted state did not arm kWatchForeground");

    SendMessageW(host, WM_TIMER, kWatchForeground, 0);
    requireMount(app.watchRejected == background && app.game == nullptr && !visibleHud(),
                 "watchdog did not cache rejected non-game foreground window");

    // Switch foreground silently with zero WinEvents delivered.
    mount_fixture::foreground.store(game, std::memory_order_release);
    SendMessageW(host, WM_TIMER, kWatchForeground, 0);
    requireMount(app.game == game && visibleHud() != nullptr && std::wcscmp(app.title, L"ok-ap · 已连接") == 0 &&
                     !app.watchForegroundArmed,
                 "unmounted watchdog did not self-heal dropped foreground event and disarm");

    // 5. Unrelated background window restore (kForegroundTransition with w = background) must NOT detach active game.
    app.schedule(0);
    SendMessageW(host, kForegroundTransition, reinterpret_cast<WPARAM>(background), 0);
    requireMount(app.game == game && visibleHud() != nullptr && !app.watchForegroundArmed && app.settleSteps == 0,
                 "unrelated background MINIMIZEEND disrupted active foreground game attachment");

    // 6. kLayerLayout on iconic game without EVENT_SYSTEM_FOREGROUND must detach stale non-scanning app.game.
    mount_fixture::forceIconic.store(true, std::memory_order_release);
    SendMessageW(host, kLayerLayout, reinterpret_cast<WPARAM>(game), 0);
    requireMount(app.game == nullptr && !visibleHud() && std::wcscmp(app.title, L"ok-ap · 等待游戏") == 0 &&
                     app.watchForegroundArmed,
                 "kLayerLayout iconic transition left stale app.game attached");
    mount_fixture::forceIconic.store(false, std::memory_order_release);
}

DWORD WINAPI runMountSuite(void* desktop) {
    if (!SetThreadDesktop(static_cast<HDESK>(desktop))) return 1;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HWND host{}, game{}, background{};
    DWORD code = 0;
    try {
        MountProfile profile;
        const HINSTANCE instance = GetModuleHandleW(nullptr);
        WNDCLASSW hostCls{};
        hostCls.lpfnWndProc = mountHost;
        hostCls.hInstance = instance;
        hostCls.lpszClassName = L"OkApMountTestHost";
        requireMount(RegisterClassW(&hostCls) != 0, "register host class failed");

        WNDCLASSW gameCls{};
        gameCls.lpfnWndProc = DefWindowProcW;
        gameCls.hInstance = instance;
        gameCls.lpszClassName = L"UnityWndClass";
        requireMount(RegisterClassW(&gameCls) != 0, "register UnityWndClass failed");

        host = CreateWindowW(hostCls.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, nullptr);
        game = CreateWindowW(gameCls.lpszClassName, L"AzurPromilia", WS_OVERLAPPEDWINDOW, 40, 40, 100, 100,
                             nullptr, nullptr, instance, nullptr);
        background = CreateWindowW(L"STATIC", L"OtherApp", WS_OVERLAPPEDWINDOW, 60, 60, 400, 300,
                                   nullptr, nullptr, instance, nullptr);
        requireMount(host && game && background, "create isolated test windows failed");
        resizeClient(game, 40, 40, 800, 450);
        RECT gameClient{};
        requireMount(GetClientRect(game, &gameClient) && is16By9ClientSize(gameClient.right, gameClient.bottom),
                     "test game window was clamped off 16:9");
        ShowWindow(background, SW_SHOWNOACTIVATE);
        ShowWindow(game, SW_SHOWNOACTIVATE);
        exerciseForegroundMount(host, game, background);
    } catch (const char* why) {
        std::fprintf(stderr, "Foreground mount regression: %s (Win32 %lu)\n", why, GetLastError());
        code = 1;
    }
    app.layerMode = LayerMode::off;
    trackLayerGame(nullptr);
    app.layer.hide();
    clearForegroundSettle();
    if (host) KillTimer(host, kWatchForeground);
    app.watchForegroundArmed = false;
    resetWatchCache();
    unhookForegroundEvents();
    app.detach();
    if (game) DestroyWindow(game);
    if (background) DestroyWindow(background);
    if (host) DestroyWindow(host);
    app.window = nullptr;
    return code;
}

} // namespace

int main() {
    wchar_t name[80]{};
    std::swprintf(name, 80, L"OkApForegroundMount-%lu-%llu", GetCurrentProcessId(), GetTickCount64());
    HDESK desktop = CreateDesktopW(name, nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop) return 1;
    HANDLE worker = CreateThread(nullptr, 0, runMountSuite, desktop, 0, nullptr);
    DWORD result = 1;
    if (worker) {
        WaitForSingleObject(worker, INFINITE);
        GetExitCodeThread(worker, &result);
        CloseHandle(worker);
    }
    CloseDesktop(desktop);
    return static_cast<int>(result);
}
