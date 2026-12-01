#include "tray_panel.h"

#include <cstdio>
#include <cwchar>

namespace {
using namespace lite;

void require(bool ok, const char* why) { if (!ok) throw why; }

void dispatchFor(DWORD milliseconds) {
    const auto end = GetTickCount64() + milliseconds;
    for (;;) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        const auto now = GetTickCount64();
        if (now >= end) return;
        MsgWaitForMultipleObjectsEx(0, nullptr, static_cast<DWORD>(end - now), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
}

void expectDismissed(const char* why) {
    const auto end = GetTickCount64() + 2500;
    while (trayPanelVisible() && GetTickCount64() < end) dispatchFor(50);
    require(!trayPanelVisible(), why);
}

void exercise(HWND host, HWND other) {
    constexpr POINT anchor{400, 300};
    const StarOptions options{};
    const DWORD staleEvent = GetTickCount() - 2000;
    require(showTrayPanel(host, anchor, false, false, L"ok-ap", false, options, false, nullptr), "open failed");
    HWND root = trayPanelWindow();
    const HWND star = GetDlgItem(root, 202);
    require(star != nullptr, "Star Link row missing");
    SendMessageW(star, BM_CLICK, 0, 0);
    HWND sub = FindWindowW(L"OkApTaskOptions", nullptr);
    require(sub && GetWindow(sub, GW_OWNER) == root, "submenu missing");
    const HWND child = GetDlgItem(sub, static_cast<int>(OptionId::Green));
    require(child != nullptr, "submenu option missing");

    trayForegroundChanged(other, staleEvent);
    SendMessageW(root, WM_ACTIVATE, WA_INACTIVE, reinterpret_cast<LPARAM>(sub));
    trayForegroundChanged(sub, GetTickCount());
    trayForegroundChanged(child, GetTickCount());
    dispatchFor(180);
    require(trayPanelVisible() && IsWindowVisible(sub), "a stale event or in-menu focus transfer closed the group");

    // This desktop is not switched to. Neither pane needs to have received
    // WA_INACTIVE for an outside foreground notification to dismiss both.
    trayForegroundChanged(other, GetTickCount());
    expectDismissed("outside foreground did not close the unpinned group");
    require(!IsWindow(sub), "submenu survived dismissal of its owner");

    require(showTrayPanel(host, anchor, false, false, L"ok-ap", false, options, false, nullptr), "reopen failed");
    root = trayPanelWindow();
    SendMessageW(root, WM_ACTIVATE, WA_INACTIVE, reinterpret_cast<LPARAM>(other));
    // Pin before the deferred close is delivered. That request belongs to
    // the previous unpinned watch and must not close this pinned menu.
    updateTrayPanel(false, false, L"ok-ap", true, options);
    trayForegroundChanged(other, GetTickCount());
    dispatchFor(180);
    require(trayPanelVisible(), "pinned menu dismissed on external focus");
    updateTrayPanel(false, false, L"ok-ap", false, options);
    expectDismissed("unpin did not recheck the existing outside focus");
}

DWORD WINAPI testThread(void* desktop) {
    HWND host{}, other{};
    DWORD result = 1;
    try {
        require(SetThreadDesktop(static_cast<HDESK>(desktop)) != FALSE, "failed to attach private test desktop");
        host = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        other = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 50, 50, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        require(host && other, "failed to create test windows");
        ShowWindow(other, SW_SHOWNOACTIVATE);
        exercise(host, other);
        result = 0;
    } catch (const char* why) {
        std::fprintf(stderr, "Menu focus regression: %s (Win32 %lu)\n", why, GetLastError());
    }
    hideTrayPanel();
    if (other) DestroyWindow(other);
    if (host) DestroyWindow(host);
    return result;
}
} // namespace

int main() {
    wchar_t name[64]{};
    std::swprintf(name, 64, L"OkApMenuFocus-%lu", GetCurrentProcessId());
    HDESK desktop = CreateDesktopW(name, nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop) {
        std::fprintf(stderr, "CreateDesktop failed: %lu\n", GetLastError());
        return 1;
    }
    HANDLE worker = CreateThread(nullptr, 0, testThread, desktop, 0, nullptr);
    DWORD result = 1;
    if (worker) {
        WaitForSingleObject(worker, INFINITE);
        GetExitCodeThread(worker, &result);
        CloseHandle(worker);
    }
    CloseDesktop(desktop);
    return static_cast<int>(result);
}
