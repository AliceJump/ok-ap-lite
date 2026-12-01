#include "tray_panel.h"

#include <cstdio>
#include <cwchar>
#include <string>

namespace {
using namespace lite;

struct TestHost {
    TaskSwitches tasks{};
    StarOptions options{};
    PanelCommands commands{};
    unsigned toggles{}, overlayChanges{}, pauseChanges{};
};

LRESULT CALLBACK hostProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) {
        auto create = reinterpret_cast<const CREATESTRUCTW*>(l);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* state = reinterpret_cast<TestHost*>(GetWindowLongPtrW(window,GWLP_USERDATA));
    if (message == kPanelOverlay || message == kPanelPause) {
        if (message == kPanelOverlay) {
            const bool edit = !(state->commands.overlayEnabled && state->commands.overlayEditing);
            state->commands.overlayEnabled = edit;
            state->commands.overlayEditing = edit;
            ++state->overlayChanges;
        } else {
            state->commands.paused = !state->commands.paused;
            ++state->pauseChanges;
        }
        updateTrayPanel(state->tasks,state->commands.paused ? L"ok-ap · 全部任务已暂停" : L"ok-ap",false,
                        state->options,state->commands);
        return 1;
    }
    if (message == kPanelToggle) {
        for (const auto& task : trayTasks) {
            if (static_cast<WPARAM>(task.id) != w) continue;
            state->tasks.*task.enabled = !(state->tasks.*task.enabled);
            ++state->toggles;
            updateTrayPanel(state->tasks,L"ok-ap",false,state->options,state->commands);
            return 1;
        }
    }
    return DefWindowProcW(window,message,w,l);
}

void require(bool ok, const char* why) { if (!ok) throw why; }

std::wstring textOf(HWND window) {
    wchar_t text[512]{};
    GetWindowTextW(window,text,512);
    return text;
}

int rowsIn(HWND pane) {
    int count=0;
    for (HWND row=GetWindow(pane,GW_CHILD); row; row=GetWindow(row,GW_HWNDNEXT)) ++count;
    return count;
}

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

HWND visibleTip() {
    HWND tip = FindWindowW(L"OkApMenuTip", nullptr);
    return tip && IsWindowVisible(tip) ? tip : nullptr;
}

// This desktop has no physical pointer. Dispatch the real application timers
// while driving enter/leave messages explicitly for the row under test.
void dispatchHoverTimers(DWORD duration) {
    const auto end = GetTickCount64() + duration;
    do {
        MSG msg{};
        while (PeekMessageW(&msg,nullptr,WM_TIMER,WM_TIMER,PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(5);
    } while (GetTickCount64() < end);
}

void testHoverHelp(HWND host, TestHost& state) {
    require(showTrayPanel(host,{400,300},state.tasks,L"ok-ap",false,state.options,true,nullptr),"help menu failed to open");
    HWND root = trayPanelWindow();
    auto enter = [](HWND row) { SendMessageW(row,WM_MOUSEMOVE,0,MAKELPARAM(54,12)); };
    auto expect = [&](HWND row) {
        require(row != nullptr,"help row missing");
        enter(row);
        require(!visibleTip(),"tooltip displayed without a hover delay");
        const auto deadline = GetTickCount64()+2000;
        while (!visibleTip() && GetTickCount64()<deadline) dispatchHoverTimers(10);
        HWND tip = visibleTip();
        require(tip != nullptr,"hover did not display a tooltip");
        wchar_t description[512]{}, label[96]{};
        GetWindowTextW(tip,description,512);
        GetWindowTextW(row,label,96);
        require(std::wcslen(description)>2 && std::wcscmp(description,label)!=0,"tooltip only repeated the row label");
        require((GetWindowLongPtrW(tip,GWL_EXSTYLE)&WS_EX_NOACTIVATE) && GetForegroundWindow()!=tip,
                "tooltip took focus");
        require(SendMessageW(tip,WM_NCHITTEST,0,0)==HTTRANSPARENT,"tooltip intercepts pointer input");
        return std::wstring(description);
    };

    // A pass over a row must not leave a delayed popup behind.
    HWND story = GetDlgItem(root,201);
    enter(story);
    SendMessageW(story,WM_MOUSELEAVE,0,0);
    dispatchHoverTimers(650);
    require(!visibleTip(),"tooltip appeared after leaving its row");

    std::wstring previous;
    int descriptions=0;
    for (int id : {201,203,204,kPanelOverlayId,kPanelPauseId,104,105,202}) {
        HWND row = GetDlgItem(root,id);
        auto content = expect(row);
        if (id>=201 && id<=204)
            require(content==trayTasks[id-201].description,"wrong task description");
        if (id==kPanelOverlayId || id==kPanelPauseId) {
            const UINT command=id==kPanelOverlayId ? kPanelOverlay : kPanelPause;
            SendMessageW(host,command,0,0);
            require(visibleTip() && textOf(visibleTip())!=content,"external action left stale command help visible");
            require(textOf(row)==(id==kPanelOverlayId ? L"关闭游戏浮层" : L"继续全部任务"),"command label did not update");
            SendMessageW(host,command,0,0);
            require(visibleTip() && textOf(visibleTip())==content,"restored command showed stale help");
            bool& available = id==kPanelOverlayId ? state.commands.lockKeyAvailable : state.commands.pauseKeyAvailable;
            available=false;
            updateTrayPanel(state.tasks,L"ok-ap",false,state.options,state.commands);
            require(visibleTip() && textOf(visibleTip()).find(L"快捷键不可用，可直接使用此菜单")!=std::wstring::npos,
                    "unavailable shortcut did not describe its menu alternative");
            available=true;
            updateTrayPanel(state.tasks,L"ok-ap",false,state.options,state.commands);
            require(visibleTip() && textOf(visibleTip())==content,"stale shortcut conflict notice");
        }
        require(content!=previous,"reused the last row's help");
        previous = content;
        ++descriptions;
        SendMessageW(row,WM_MOUSELEAVE,0,0);
        require(!visibleTip(),"root row kept its tooltip after leaving");
    }
    HWND sub = FindWindowW(L"OkApTaskOptions",nullptr);
    require(sub && IsWindowVisible(sub),"Star Link help blocked opening its submenu");
    for (auto option : visibleStarOptions) {
        HWND row = GetDlgItem(sub,static_cast<int>(option));
        auto content = expect(row);
        require(content==optionSpec(option)->description,"wrong option description");
        require(content!=previous,"submenu showed stale help");
        previous = content;
        ++descriptions;
        SendMessageW(row,WM_MOUSELEAVE,0,0);
        require(!visibleTip(),"submenu row kept its tooltip after leaving");
    }
    require(descriptions==14,"right-click and star option help coverage changed");
    for (const auto& spec : starOptionSpecs)
        if (!spec.visibleInMenu()) require(!GetDlgItem(sub,static_cast<int>(spec.id)),"internal setting exposed for hover");
    HWND first = GetDlgItem(sub,static_cast<int>(visibleStarOptions.front()));
    expect(first);
    SendMessageW(first,WM_KEYDOWN,VK_ESCAPE,0);
    require(!visibleTip() && !IsWindow(sub) && IsWindow(root),"Esc did not dismiss the submenu and its tooltip");
    expect(story);
    SendMessageW(story,BM_CLICK,0,0);
    require(!visibleTip(),"clicking a task kept its tooltip open");
    enter(story);
    hideTrayPanel();
    dispatchHoverTimers(650);
    require(!visibleTip() && !trayPanelVisible(),"a closed menu retained or revived its tooltip");
}

void exercise(HWND host, HWND other, TestHost& state) {
    constexpr POINT anchor{400, 300};
    const StarOptions options{};
    const DWORD staleEvent = GetTickCount() - 2000;
    require(showTrayPanel(host, anchor, {}, L"ok-ap", false, options, false, nullptr), "open failed");
    HWND root = trayPanelWindow();
    const HWND pickup = GetDlgItem(root,203), sprint = GetDlgItem(root,204);
    require(rowsIn(root)==4 && pickup && sprint && !GetDlgItem(root,kPanelOverlayId) && !GetDlgItem(root,kPanelPauseId)
            && !GetDlgItem(root,104) && !GetDlgItem(root,105), "first-level task rows are incorrect");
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

    state.commands.overlayEnabled=true;
    require(showTrayPanel(host,anchor,{},L"ok-ap",false,options,true,nullptr,state.commands), "reopen failed");
    root = trayPanelWindow();
    const HWND overlay=GetDlgItem(root,kPanelOverlayId), pause=GetDlgItem(root,kPanelPauseId);
    require(rowsIn(root)==8 && overlay && pause && GetDlgItem(root,203) && GetDlgItem(root,204)
            && GetDlgItem(root,104) && GetDlgItem(root,105),
            "context commands collide with task rows");
    require(textOf(overlay)==L"解锁游戏浮层" && SendMessageW(overlay,BM_GETCHECK,0,0)==BST_CHECKED &&
            textOf(pause)==L"暂停全部任务" && SendMessageW(pause,BM_GETCHECK,0,0)==BST_UNCHECKED,
            "context menu did not use initial command state");
    SendMessageW(overlay,BM_CLICK,0,0);
    require(state.overlayChanges==1 && state.commands.overlayEditing && textOf(overlay)==L"关闭游戏浮层",
            "locked overlay could not be unlocked using the menu");
    SendMessageW(overlay,BM_CLICK,0,0);
    SendMessageW(pause,WM_KEYDOWN,VK_RETURN,0);
    SendMessageW(pause,WM_KEYDOWN,VK_RETURN,1L<<30);
    SendMessageW(pause,WM_KEYUP,VK_RETURN,0);
    require(state.overlayChanges==2 && state.pauseChanges==1 && !state.commands.overlayEnabled && state.commands.paused &&
            textOf(overlay)==L"打开游戏浮层" && SendMessageW(overlay,BM_GETCHECK,0,0)==BST_UNCHECKED &&
            textOf(pause)==L"继续全部任务" && SendMessageW(pause,BM_GETCHECK,0,0)==BST_CHECKED,
            "mouse and keyboard commands did not update independently");
    SendMessageW(pause,WM_KEYDOWN,VK_RETURN,0);
    SendMessageW(pause,WM_KEYDOWN,VK_RETURN,1L<<30);
    SendMessageW(pause,WM_KEYUP,VK_RETURN,0);
    require(!state.commands.paused && state.pauseChanges==2 && !state.tasks.any() && state.toggles==4,
            "resume changed saved task switches or fired twice");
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
        testHoverHelp(host,state);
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
