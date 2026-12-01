#include "tray_panel.h"

#include <cstdio>
#include <cwchar>

namespace {
using namespace lite;

struct TestHost {
    TaskSwitches tasks{};
    StarOptions options{};
    unsigned toggles{};
};

LRESULT CALLBACK hostProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) {
        auto create = reinterpret_cast<const CREATESTRUCTW*>(l);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    if (message == kPanelToggle) {
        auto* state = reinterpret_cast<TestHost*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        for (const auto& task : trayTasks) {
            if (static_cast<WPARAM>(task.id) != w) continue;
            state->tasks.*task.enabled = !(state->tasks.*task.enabled);
            ++state->toggles;
            updateTrayPanel(state->tasks,L"ok-ap",false,state->options);
            return 1;
        }
    }
    return DefWindowProcW(window,message,w,l);
}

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

void exercise(HWND host, HWND other, TestHost& state) {
    constexpr POINT anchor{400, 300};
    const StarOptions options{};
    const DWORD staleEvent = GetTickCount() - 2000;
    require(showTrayPanel(host, anchor, {}, L"ok-ap", false, options, false, nullptr), "open failed");
    HWND root = trayPanelWindow();
    const HWND pickup = GetDlgItem(root,203), sprint = GetDlgItem(root,204);
    require(pickup && sprint && !GetDlgItem(root,104) && !GetDlgItem(root,105), "first-level task rows are incorrect");
    SendMessageW(pickup,BM_CLICK,0,0);
    require(state.tasks.pickup && !state.tasks.sprint && state.toggles==1 &&
            SendMessageW(pickup,BM_GETCHECK,0,0)==BST_CHECKED, "pickup did not toggle independently");
    SendMessageW(sprint,WM_KEYDOWN,VK_SPACE,0);
    SendMessageW(sprint,WM_KEYDOWN,VK_SPACE,1L<<30);
    SendMessageW(sprint,WM_KEYUP,VK_SPACE,0);
    require(state.tasks.pickup && state.tasks.sprint && state.toggles==2 &&
            SendMessageW(sprint,BM_GETCHECK,0,0)==BST_CHECKED, "sprint did not toggle exactly once");
    require(!FindWindowW(L"OkApTaskOptions", nullptr), "simple task unexpectedly opened a submenu");
    SendMessageW(sprint,BM_CLICK,0,0);
    SendMessageW(pickup,BM_CLICK,0,0);
    require(!state.tasks.any() && state.toggles==4, "failed to clear task switches");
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

    require(showTrayPanel(host, anchor, {}, L"ok-ap", false, options, true, nullptr), "reopen failed");
    root = trayPanelWindow();
    require(GetDlgItem(root,203) && GetDlgItem(root,204) && GetDlgItem(root,104) && GetDlgItem(root,105),
            "context commands collide with task rows");
    SendMessageW(root, WM_ACTIVATE, WA_INACTIVE, reinterpret_cast<LPARAM>(other));
    // Pin before the deferred close is delivered. That request belongs to
    // the previous unpinned watch and must not close this pinned menu.
    updateTrayPanel({}, L"ok-ap", true, options);
    trayForegroundChanged(other, GetTickCount());
    dispatchFor(180);
    require(trayPanelVisible(), "pinned menu dismissed on external focus");
    updateTrayPanel({}, L"ok-ap", false, options);
    expectDismissed("unpin did not recheck the existing outside focus");
}

DWORD WINAPI testThread(void* desktop) {
    HWND host{}, other{};
    TestHost state;
    DWORD result = 1;
    try {
        require(SetThreadDesktop(static_cast<HDESK>(desktop)) != FALSE, "failed to attach private test desktop");
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = hostProc;
        wc.lpszClassName = L"OkApMenuFocusTestHost";
        require(RegisterClassW(&wc)!=0, "could not register private test host");
        host = CreateWindowW(wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, wc.hInstance, &state);
        other = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 50, 50, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        require(host && other, "failed to create test windows");
        ShowWindow(other, SW_SHOWNOACTIVATE);
        exercise(host, other, state);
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
