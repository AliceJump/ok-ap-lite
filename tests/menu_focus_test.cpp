#include "tray_panel.h"
#include "tray_details.h"
#include "option_access.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string>
#include <vector>

namespace {
using namespace lite;

struct TestHost {
    TaskSwitches tasks{};
    TaskOptions options{};
    PanelCommands commands{};
    unsigned toggles{}, overlayChanges{}, pauseChanges{};
    unsigned textChanges{}, lastJob{};
    bool failSave{}, pinned{};
    TestHost(){commands.installedComponents=~0u;}
};

void refreshHost(TestHost& state) {
    const wchar_t* title = state.commands.settingsSaveFailed ? L"ok-ap · 设置保存失败"
        : state.commands.paused ? L"ok-ap · 全部任务已暂停" : L"ok-ap";
    updateTrayPanel(state.tasks, title, state.pinned, state.options, state.commands);
}

LRESULT CALLBACK hostProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) {
        auto create = reinterpret_cast<const CREATESTRUCTW*>(l);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* state = reinterpret_cast<TestHost*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == kPanelPageChanged) { state->commands.page = static_cast<PanelPage>(w); return TRUE; }
    if (message == kRunOneTime) { state->lastJob = static_cast<unsigned>(w); return TRUE; }
    if (message == WM_COPYDATA) {
        const auto* d = reinterpret_cast<const COPYDATASTRUCT*>(l);
        if (!d || !d->lpData || (d->dwData & 0xffff0000u) != textOptionTag ||
            d->cbData < sizeof(wchar_t) || d->cbData % sizeof(wchar_t)) return FALSE;
        const auto* value = static_cast<const wchar_t*>(d->lpData);
        const auto size = d->cbData / sizeof(wchar_t) - 1;
        if (value[size] || state->failSave || !state->options.setText(static_cast<OptionId>(d->dwData & 0xffffu),
            std::wstring(value, size))) return FALSE;
        ++state->textChanges;
        refreshHost(*state);
        return TRUE;
    }
    if (message == kPanelOverlay || message == kPanelPause) {
        if (message == kPanelOverlay) {
            if (w == 1) {
                const bool edit = !state->commands.overlayEditing;
                state->commands.overlayEnabled = true;
                state->commands.overlayEditing = edit;
            } else if (w == 2) {
                // Reset position action
            } else {
                const bool nextOn = !state->commands.overlayEnabled;
                state->commands.overlayEnabled = nextOn;
                if (!nextOn) state->commands.overlayEditing = false;
            }
            ++state->overlayChanges;
        } else {
            state->commands.paused = !state->commands.paused;
            ++state->pauseChanges;
        }
        refreshHost(*state);
        return 1;
    }
    if (message == kPanelToggle) {
        for (const auto& task : trayTasks) {
            if (static_cast<WPARAM>(task.id) != w) continue;
            state->tasks.*task.enabled = !(state->tasks.*task.enabled);
            ++state->toggles;
            state->commands.settingsSaveFailed = state->failSave;
            refreshHost(*state);
            return 1;
        }
    }
    if (message == kResetTaskOptions) {
        const auto group=static_cast<TaskGroup>(w);
        if(optionsLocked(group,state->tasks,state->commands) || !resetGroup(state->options,group))return FALSE;
        refreshHost(*state);
        return TRUE;
    }
    if (message == kPanelOption) {
        TaskOptions next = state->options;
        if (!next.set(static_cast<OptionId>(w), static_cast<int>(l))) return 0;
        state->commands.settingsSaveFailed = state->failSave;
        if (!state->failSave) state->options = next;
        refreshHost(*state);
        return !state->failSave;
    }
    if (message == kPanelPin) {
        state->pinned = !state->pinned;
        state->commands.settingsSaveFailed = state->failSave;
        refreshHost(*state);
        return 1;
    }
    return DefWindowProcW(window, message, w, l);
}

void require(bool ok, const char* why) { if (!ok) throw why; }

std::wstring textOf(HWND window) {
    wchar_t text[512]{};
    GetWindowTextW(window, text, 512);
    return text;
}

int rowsIn(HWND pane) {
    int count = 0;
    for (HWND row = GetWindow(pane, GW_CHILD); row; row = GetWindow(row, GW_HWNDNEXT)) ++count;
    return count;
}

bool sameSelections(const TaskSwitches& before, const TaskSwitches& after) {
    for (const auto& task : trayTasks)
        if (before.*task.enabled != after.*task.enabled) return false;
    return true;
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

HWND visibleSubmenu() {
    HWND sub = FindWindowW(L"OkApTaskOptions", nullptr);
    return sub && IsWindowVisible(sub) ? sub : nullptr;
}

// This desktop has no physical pointer. Dispatch the real application timers
// while driving enter/leave messages explicitly for the row under test.
void dispatchHoverTimers(DWORD duration) {
    const auto end = GetTickCount64() + duration;
    do {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, WM_TIMER, WM_TIMER, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(5);
    } while (GetTickCount64() < end);
}

void testHoverHelp(HWND host, TestHost& state) {
    require(showTrayPanel(host, {400, 300}, state.tasks, L"ok-ap", false, state.options, nullptr,state.commands), "help menu failed to open");
    HWND root = trayPanelWindow();
    auto enter = [](HWND row) { SendMessageW(row, WM_MOUSEMOVE, 0, MAKELPARAM(54, 12)); };
    auto expect = [&](HWND row) {
        require(row != nullptr, "help row missing");
        enter(row);
        require(!visibleTip(), "tooltip displayed without a hover delay");
        const auto deadline = GetTickCount64() + 2000;
        while (!visibleTip() && GetTickCount64() < deadline) dispatchHoverTimers(10);
        HWND tip = visibleTip();
        require(tip != nullptr, "hover did not display a tooltip");
        wchar_t description[512]{}, label[96]{};
        GetWindowTextW(tip, description, 512);
        GetWindowTextW(row, label, 96);
        require(std::wcslen(description) > 2 && std::wcscmp(description, label) != 0, "tooltip only repeated the row label");
        require((GetWindowLongPtrW(tip, GWL_EXSTYLE) & WS_EX_NOACTIVATE) && GetForegroundWindow() != tip,
                "tooltip took focus");
        require(SendMessageW(tip, WM_NCHITTEST, 0, 0) == HTTRANSPARENT, "tooltip intercepts pointer input");

        RECT tipRect{};
        GetWindowRect(tip, &tipRect);
        POINT cursor{54, 12};
        ClientToScreen(row, &cursor);
        MONITORINFO monitor{sizeof(monitor), {}, {}, 0};
        require(GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &monitor) != FALSE,
                "monitor info unavailable");
        const RECT work = monitor.rcWork;
        require(tipRect.left >= work.left && tipRect.top >= work.top &&
                tipRect.right <= work.right && tipRect.bottom <= work.bottom,
                "tooltip escaped monitor work area");
        const int gapX = std::min(std::abs(tipRect.left - cursor.x), std::abs(tipRect.right - cursor.x));
        const int gapY = std::min(std::abs(tipRect.top - cursor.y), std::abs(tipRect.bottom - cursor.y));
        require(gapX <= 40 && gapY <= 40, "tooltip is not near the cursor");
        return std::wstring(description);
    };

    // A pass over a row must not leave a delayed popup behind.
    HWND story = GetDlgItem(root, 201);
    enter(story);
    SendMessageW(story, WM_MOUSELEAVE, 0, 0);
    dispatchHoverTimers(650);
    require(!visibleTip(), "tooltip appeared after leaving its row");

    std::wstring previous;
    int descriptions = 0;
    for (int id : {201, 203, 204, 205, 206, kPanelOverlayId, kPanelPauseId, 104, 105, 202}) {
        HWND row = GetDlgItem(root, id);
        auto content = expect(row);
        if (id >= 201 && id <= 204)
            require(content == trayTasks[id - 201].description, "wrong task description");
        if (id == kPanelOverlayId || id == kPanelPauseId) {
            const UINT command = id == kPanelOverlayId ? kPanelOverlay : kPanelPause;
            SendMessageW(host, command, 0, 0);
            if (id == kPanelPauseId) {
                require(visibleTip() && textOf(visibleTip()) != content, "external action left stale command help visible");
                require(textOf(row) == L"继续", "command label did not update");
            } else {
                require(textOf(row) == L"游戏浮层", "overlay row label changed unexpectedly");
            }
            SendMessageW(host, command, 0, 0);
            require(visibleTip() && textOf(visibleTip()) == content, "restored command showed stale help");
            bool& available = id == kPanelOverlayId ? state.commands.lockKeyAvailable : state.commands.pauseKeyAvailable;
            available = false;
            updateTrayPanel(state.tasks, L"ok-ap", false, state.options, state.commands);
            require(visibleTip() && textOf(visibleTip()).find(L"快捷键不可用，可直接使用此菜单") != std::wstring::npos,
                    "unavailable shortcut did not describe its menu alternative");
            available = true;
            updateTrayPanel(state.tasks, L"ok-ap", false, state.options, state.commands);
            require(visibleTip() && textOf(visibleTip()) == content, "stale shortcut conflict notice");
        }
        require(content != previous, "reused the last row's help");
        previous = content;
        ++descriptions;
        SendMessageW(row, WM_MOUSELEAVE, 0, 0);
        require(!visibleTip(), "root row kept its tooltip after leaving");
    }

    HWND star = GetDlgItem(root, 202);
    RECT starRect{};
    GetClientRect(star, &starRect);
    SendMessageW(star, WM_MOUSEMOVE, 0, MAKELPARAM(starRect.right - 6, 12));
    dispatchHoverTimers(50);
    SendMessageW(star, WM_MOUSELEAVE, 0, 0);
    // A heavily preempted test may already have opened it during the first pass.
    if (HWND earlier = visibleSubmenu())
        SendMessageW(GetDlgItem(earlier, static_cast<int>(OptionId::Green)), WM_KEYDOWN, VK_ESCAPE, 0);
    const auto reentered = GetTickCount64();
    SendMessageW(star, WM_MOUSEMOVE, 0, MAKELPARAM(starRect.right - 6, 12));
    while (GetTickCount64() - reentered < 60) {
        dispatchHoverTimers(5);
        require(GetTickCount64() - reentered >= 60 || !visibleSubmenu(),
                "split reentry reused the previous hover delay");
    }
    const auto deadline = GetTickCount64() + 2000;
    while (!visibleSubmenu() && GetTickCount64() < deadline) dispatchHoverTimers(10);
    HWND sub = visibleSubmenu();
    require(sub != nullptr, "Hovering split did not open Star Link submenu");
    {
        const int dpi = static_cast<int>(GetDpiForWindow(root));
        RECT rootBox{}, subBox{};
        GetWindowRect(root, &rootBox);
        GetWindowRect(sub, &subBox);
        const int minW = MulDiv(114, dpi, 96);
        const int ceilingW = MulDiv(220, dpi, 96);
        require(rootBox.right - rootBox.left >= minW && rootBox.right - rootBox.left <= ceilingW &&
                subBox.right - subBox.left >= minW && subBox.right - subBox.left <= ceilingW,
                "tray panels exceeded [114, 220] dip bounds");
    }

    for (auto option : visibleStarOptions) {
        HWND row = GetDlgItem(sub, static_cast<int>(option));
        auto content = expect(row);
        require(content == optionSpec(option)->description, "wrong option description");
        require(content != previous, "submenu showed stale help");
        previous = content;
        ++descriptions;
        SendMessageW(row, WM_MOUSELEAVE, 0, 0);
        require(!visibleTip(), "submenu row kept its tooltip after leaving");
    }
    require(descriptions == 4 + static_cast<int>(std::size(trayTasks) + visibleStarOptions.size()), "command and star option help coverage changed");
    for (const auto& spec : starOptionSpecs)
        if (!spec.visibleInMenu()) require(!GetDlgItem(sub, static_cast<int>(spec.id)), "internal setting exposed for hover");
    HWND first = GetDlgItem(sub, static_cast<int>(visibleStarOptions.front()));
    expect(first);
    {
        RECT beforeMove{}, afterMove{};
        GetWindowRect(visibleTip(), &beforeMove);
        SendMessageW(first, WM_MOUSEMOVE, 0, MAKELPARAM(86, 18));
        GetWindowRect(visibleTip(), &afterMove);
        require(afterMove.left != beforeMove.left || afterMove.top != beforeMove.top,
                "submenu tooltip did not follow cursor");
    }
    SendMessageW(first, WM_KEYDOWN, VK_ESCAPE, 0);
    require(!visibleTip() && !IsWindow(sub) && IsWindow(root), "Esc did not dismiss the submenu and its tooltip");
    expect(story);
    {
        RECT beforeMove{}, afterMove{};
        GetWindowRect(visibleTip(), &beforeMove);
        SendMessageW(story, WM_MOUSEMOVE, 0, MAKELPARAM(86, 18));
        GetWindowRect(visibleTip(), &afterMove);
        require(afterMove.left != beforeMove.left || afterMove.top != beforeMove.top,
                "root tooltip did not follow cursor");
    }
    SendMessageW(story, BM_CLICK, 0, 0);
    require(!visibleTip(), "clicking a task kept its tooltip open");
    // Hovering an expandable row must keep its tooltip alive past the 100ms submenu open.
    SendMessageW(star, WM_MOUSEMOVE, 0, MAKELPARAM(12, 12));
    dispatchHoverTimers(650);
    require(visibleSubmenu() && visibleTip() &&
            textOf(visibleTip()).find(trayTasks[1].description) != std::wstring::npos,
            "submenu auto-open cancelled hover tooltip on expandable row");
    SendMessageW(star, WM_MOUSELEAVE, 0, 0);

    // Rotary header: hovering must NOT auto-switch pages; clicking wings switches -1/+1, center pill stays put.
    HWND header = GetDlgItem(root, firstPageId);
    RECT hdrRc{};
    GetClientRect(header, &hdrRc);
    SendMessageW(header, WM_MOUSEMOVE, 0, MAKELPARAM(hdrRc.right - 8, hdrRc.bottom / 2));
    dispatchHoverTimers(450);
    require(state.commands.page == PanelPage::triggers, "rotary header auto-switched page on hover");
    SendMessageW(header, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(hdrRc.right / 2, hdrRc.bottom / 2));
    SendMessageW(header, WM_LBUTTONUP, 0, MAKELPARAM(hdrRc.right / 2, hdrRc.bottom / 2));
    require(state.commands.page == PanelPage::triggers, "clicking expanded center pill unexpectedly switched page");
    SendMessageW(header, WM_MOUSEMOVE, 0, MAKELPARAM(hdrRc.right - 8, hdrRc.bottom / 2));
    dispatchHoverTimers(120);
    SendMessageW(header, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(hdrRc.right - 8, hdrRc.bottom / 2));
    SendMessageW(header, WM_LBUTTONUP, 0, MAKELPARAM(hdrRc.right - 8, hdrRc.bottom / 2));
    require(state.commands.page == PanelPage::daily, "clicking right wing did not advance page");
    SendMessageW(header, WM_MOUSEMOVE, 0, MAKELPARAM(24, hdrRc.bottom / 2));
    dispatchHoverTimers(120);
    SendMessageW(header, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(24, hdrRc.bottom / 2));
    SendMessageW(header, WM_LBUTTONUP, 0, MAKELPARAM(24, hdrRc.bottom / 2));
    require(state.commands.page == PanelPage::triggers, "clicking left wing did not go back one page");

    enter(story);
    hideTrayPanel();
    dispatchHoverTimers(650);
    require(!visibleTip() && !trayPanelVisible(), "a closed menu retained or revived its tooltip");
}

void testRowDensity(HWND host) {
    const TaskOptions options{};
    for (const auto density : {MenuDensity::touch, MenuDensity::compact}) {
        require(showTrayPanel(host, {400, 300}, {}, L"ok-ap", false, options, nullptr, {}, density),
                "density test could not open menu");
        HWND root = trayPanelWindow();
        SendMessageW(GetDlgItem(root, 202), WM_KEYDOWN, VK_RIGHT, 0);
        HWND sub = visibleSubmenu();
        require(sub != nullptr, "density test could not open submenu");
        auto check = [density](HWND pane, const int* ids, int count, bool primary) {
            const UINT dpi = GetDpiForWindow(pane);
            const int dips = density == MenuDensity::touch ? 40 : 26;
            LONG last = 0;
            for (int i = 0; i < count; ++i) {
                RECT row{};
                require(GetWindowRect(GetDlgItem(pane, ids[i]), &row) != FALSE, "missing row bounds");
                const int taskCount = static_cast<int>(std::size(trayTasks));
                const int pixels = row.bottom-row.top;
                require(pixels >= dips*static_cast<int>(dpi)/96 &&
                        pixels <= (dips*static_cast<int>(dpi)+95)/96,
                        "incorrect DPI-scaled row height");
                if (i && !(primary && i == taskCount)) require(row.top == last, "adjacent hit targets have a gap or overlap");
                last = row.bottom;
            }
        };
        constexpr int tasks[]{201, 202, 203, 204, 205, 206, kPanelPauseId, kPanelOverlayId, 104, 105};
        constexpr int colors[]{301, 302, 303};
        check(root, tasks, static_cast<int>(std::size(tasks)), true);
        check(sub, colors, static_cast<int>(std::size(colors)), false);
        hideTrayPanel();
    }
}

constexpr int editRow=2198;
void testTaskSubmenus(HWND host, TestHost& state) {
    require(showTrayPanel(host, {400,300}, {}, L"ok-ap", false, state.options, nullptr,state.commands), "task menu did not open");
    HWND root = trayPanelWindow();
    SendDlgItemMessageW(root, 204, WM_KEYDOWN, VK_RIGHT, 0);
    HWND sub = visibleSubmenu();
    require(sub && rowsIn(sub) == 1 && !GetDlgItem(sub, static_cast<int>(OptionId::SprintInterval)) &&
                !GetDlgItem(sub, static_cast<int>(OptionId::SwitchInterval)),
            "sprint submenu should only show visible character count");
    SendDlgItemMessageW(sub, static_cast<int>(OptionId::SprintCharacters), BM_CLICK, 0, 0);
    auto edit=GetDlgItem(sub,editRow);
    require(edit && GetFocus()==edit && !FindWindowW(L"#32770",nullptr),"numeric field not edited in place");
    SetWindowTextW(edit,L"2");SendMessageW(edit,WM_KEYDOWN,VK_UP,0);
    require(GetDlgItemInt(sub,editRow,nullptr,FALSE)==3,"numeric step not applied");
    SendMessageW(edit,WM_KEYDOWN,VK_RETURN,0);
    require(!GetDlgItem(sub,editRow) && state.options.sprint.characterCount == 3, "numeric editor lost the adjustment");
    SendDlgItemMessageW(root, 205, WM_KEYDOWN, VK_RIGHT, 0);
    sub = visibleSubmenu();
    require(sub && rowsIn(sub) == 3 && GetDlgItem(sub,static_cast<int>(OptionId::Jenga)) &&
            !GetDlgItem(sub,static_cast<int>(OptionId::InputDelay)) &&
            !GetDlgItem(sub,static_cast<int>(OptionId::TreasureDebug)), "hidden minigame settings leaked");
    SendDlgItemMessageW(sub, static_cast<int>(OptionId::Rhythm), BM_CLICK, 0, 0);
    require(state.options.minigames.rhythm && !GetDlgItem(sub, static_cast<int>(OptionId::InputDelay)) &&
            !GetDlgItem(sub, static_cast<int>(OptionId::TreasureDebug)), "INI-only rhythm option leaked");
    SendDlgItemMessageW(sub, static_cast<int>(OptionId::Treasure), BM_CLICK, 0, 0);
    require(!GetDlgItem(sub, static_cast<int>(OptionId::TreasureDebug)), "INI-only treasure debug option leaked");
    state.options = {};
    refreshHost(state);
    hideTrayPanel();
}

HWND requiredRow(HWND pane, int id) {
    HWND row = GetDlgItem(pane, id);
    if (!row) std::fprintf(stderr, "Missing menu row %d (pane=%p)\n", id, static_cast<void*>(pane));
    require(row != nullptr, "missing task/category/option row");
    return row;
}
RECT windowBounds(HWND window) {
    RECT r{};
    require(GetWindowRect(window, &r) != FALSE, "window bounds unavailable");
    return r;
}

// Capture the full Rotary Ring header (which embeds the single top-left status lamp).
std::vector<DWORD> statusPixels(HWND root, HWND header) {
    RECT client{}, hdr = windowBounds(header);
    GetClientRect(root, &client);
    MapWindowPoints(nullptr, root, reinterpret_cast<POINT*>(&hdr), 2);
    require(hdr.right > hdr.left && hdr.bottom > hdr.top, "empty rotary header bounds");
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    auto& h = info.bmiHeader;
    h.biSize = sizeof(h);
    h.biWidth = client.right;
    h.biHeight = -client.bottom;
    h.biPlanes = 1;
    h.biBitCount = 32;
    h.biCompression = BI_RGB;
    void* pixels{};
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    require(dc && bitmap && pixels, "private status bitmap unavailable");
    const auto old = SelectObject(dc, bitmap);
    SendMessageW(root, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
    GdiFlush();
    std::vector<DWORD> result;
    for (LONG y = hdr.top; y < hdr.bottom; ++y) {
        const auto* line = static_cast<const DWORD*>(pixels) + y * client.right;
        result.insert(result.end(), line + hdr.left, line + hdr.right);
    }
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return result;
}

bool rowHasLeftMark(HWND pane, HWND row) {
    RECT client{}, rc = windowBounds(row);
    GetClientRect(pane, &client);
    MapWindowPoints(nullptr, pane, reinterpret_cast<POINT*>(&rc), 2);
    require(client.right > 0 && client.bottom > 0 && rc.right > rc.left && rc.bottom > rc.top,
            "empty pane or row bounds for left mark check");
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    auto& h = info.bmiHeader;
    h.biSize = sizeof(h);
    h.biWidth = client.right;
    h.biHeight = -client.bottom;
    h.biPlanes = 1;
    h.biBitCount = 32;
    h.biCompression = BI_RGB;
    void* pixels{};
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    require(dc && bitmap && pixels, "left-mark bitmap unavailable");
    const auto old = SelectObject(dc, bitmap);
    SendMessageW(pane, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
    GdiFlush();
    const int dpi = static_cast<int>(GetDpiForWindow(pane));
    const int x0 = std::clamp<int>(rc.left + MulDiv(5, dpi, 96), 0, client.right);
    const int x1 = std::clamp<int>(rc.left + MulDiv(17, dpi, 96), x0, client.right);
    const int y0 = std::clamp<int>(rc.top + MulDiv(6, dpi, 96), 0, client.bottom);
    const int y1 = std::clamp<int>(rc.bottom - MulDiv(6, dpi, 96), y0, client.bottom);
    const int refX = std::clamp<int>(rc.left + MulDiv(19, dpi, 96), 0, client.right - 1);
    const int refY = std::clamp<int>((rc.top + rc.bottom) / 2, 0, client.bottom - 1);
    const auto* buf = static_cast<const DWORD*>(pixels);
    const DWORD bg = buf[static_cast<std::size_t>(refY) * client.right + refX];
    bool hasMark = false;
    for (int y = y0; y < y1 && !hasMark; ++y) {
        const auto* line = buf + static_cast<std::size_t>(y) * client.right;
        for (int x = x0; x < x1; ++x) {
            if (line[x] != bg) {
                hasMark = true;
                break;
            }
        }
    }
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return hasMark;
}

void testCategoriesAndChoices(HWND host, TestHost& state) {
    state = {};
    state.options.setText(OptionId::PickupRules, L"晨花\n矿石");
    require(showTrayPanel(host, {500, 400}, state.tasks, L"ok-ap", false, state.options, nullptr, state.commands),
            "category menu did not open");
    HWND root = trayPanelWindow();
    HWND header = requiredRow(root, firstPageId);
    const int ids[]{kPanelPauseId, kPanelOverlayId, 104, 105};
    HWND footer[4]{};
    for (int i = 0; i < 4; ++i)
        footer[i] = requiredRow(root, ids[i]);
    auto permanent = [&] {
        require(trayPanelWindow() == root && GetDlgItem(root, firstPageId) == header && !GetDlgItem(root, 702) &&
                    !GetDlgItem(root, 703),
                "category strip has more than one button or replaced its HWND");
        const auto top = windowBounds(header);
        RECT prior{};
        for (int i = 0; i < 4; ++i) {
            require(GetDlgItem(root, ids[i]) == footer[i] && IsWindowVisible(footer[i]),
                    "permanent footer row replaced or hidden");
            auto r = windowBounds(footer[i]);
            require(r.right == top.right && r.left == top.left && r.top >= top.bottom &&
                        (!i || r.top == prior.bottom),
                    "footer commands not aligned with full-width rotary header");
            prior = r;
        }
    };
    auto cycle = [&](PanelPage category, const wchar_t* label) {
        SendMessageW(header, BM_CLICK, 0, 0);
        permanent();
        require(state.commands.page == category && textOf(header).find(label) != std::wstring::npos &&
                    !visibleSubmenu(),
                "category switch did not replace the body and close its side menu");
    };
    permanent();
    auto clientBounds = [](HWND parent, HWND child) {
        RECT r = windowBounds(child);
        MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&r), 2);
        return r;
    };
    const auto task = clientBounds(root, requiredRow(root, 201)), head = clientBounds(root, header);
    require(rowHasLeftMark(root, requiredRow(root, 201)), "unchecked task row lost its checkbox");
    const auto dpi = GetDpiForWindow(root);
    require(textOf(header).find(L"常驻") != std::wstring::npos && head.left == task.left &&
                head.right == task.right && head.bottom <= task.top &&
                head.bottom - head.top >= MulDiv(18, dpi, 96) && head.bottom - head.top <= MulDiv(28, dpi, 96),
            "rotary header is not aligned across full top width above tasks");
    std::vector<std::vector<DWORD>> statuses;
    for (int step = 0; step < 4; ++step) {
        state.tasks.dialogs = (step == 1);
        state.commands.paused = (step == 2);
        state.commands.settingsSaveFailed = (step == 3);
        updateTrayPanel(state.tasks, L"ok-ap", state.pinned, state.options, state.commands);
        const auto area = clientBounds(root, header);
        require(EqualRect(&head, &area), "changing lamp state moved the rotary header");
        auto shown = statusPixels(root, header);
        require(std::find(statuses.begin(), statuses.end(), shown) == statuses.end(),
                "different global lamp states (idle/active/paused/error) rendered identically");
        statuses.push_back(std::move(shown));
    }
    const auto& greenLamp = statuses[1];
    const int headerW = head.right - head.left;
    auto hasRedInLeftLamp = [&](const std::vector<DWORD>& buf) {
        const int maxX = std::max(1, headerW / 3);
        const int rows = headerW > 0 ? static_cast<int>(buf.size()) / headerW : 0;
        int redPx = 0;
        for (int y = 0; y < rows; ++y) {
            for (int x = 0; x < maxX; ++x) {
                const DWORD c = buf[static_cast<std::size_t>(y) * headerW + x];
                const int r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
                if (r > g + 50 && r > b + 50) ++redPx;
            }
        }
        return redPx >= 6;
    };
    state.tasks.dialogs = true;
    state.commands.paused = false;
    state.commands.settingsSaveFailed = false;
    state.commands.runningOneTime = 2;
    updateTrayPanel(state.tasks, L"ok-ap · 等待日常任务", state.pinned, state.options, state.commands);
    require(!hasRedInLeftLamp(statusPixels(root, header)), "active daily progress lit red error lamp");
    state.commands.runningOneTime = 0;
    for (const auto* okStatus : {L"ok-ap · 家园每日已完成", L"ok-ap · 诊断日志已导出", L"ok-ap · 已连接"}) {
        updateTrayPanel(state.tasks, okStatus, state.pinned, state.options, state.commands);
        require(statusPixels(root, header) == greenLamp, "non-error completion or notice changed green lamp to red");
    }
    updateTrayPanel(state.tasks, L"ok-ap · 请设为 16:9 窗口", state.pinned, state.options, state.commands);
    const auto warnHeader = statusPixels(root, header);
    require(warnHeader != greenLamp && hasRedInLeftLamp(warnHeader), "genuine 16:9 warning did not light red lamp");
    state.tasks = {};
    state.commands.runningOneTime = 0;
    state.commands.paused = false;
    state.commands.settingsSaveFailed = false;
    refreshHost(state);
    SendDlgItemMessageW(root, 203, WM_KEYDOWN, VK_RIGHT, 0);
    HWND side = visibleSubmenu();
    require(side && GetWindow(side, GW_OWNER) == root && GetDlgItem(root, 203),
            "nested settings replaced the parent list");
    SendMessageW(requiredRow(side, static_cast<int>(OptionId::PickupRules)), BM_CLICK, 0, 0);
    const auto inlineText=requiredRow(side,editRow);
    require(textOf(inlineText)==L"晨花\r\n矿石" && GetFocus()==inlineText,"inline multiline value");
    SetWindowTextW(inlineText,L"");SendMessageW(inlineText,WM_KEYDOWN,VK_RETURN,0);
    require(!GetDlgItem(side,editRow) && state.textChanges == 1 && state.options.text(OptionId::PickupRules)->empty() &&
                visibleSubmenu() == side,
            "editing a blacklist lost text or its side window");
    cycle(PanelPage::daily, L"日常");
    require(GetDlgItem(root, firstDailyId + 5) && !GetDlgItem(root, 201) && !GetDlgItem(root, firstDailyId + 6),
            "production daily page mixed debug jobs or trigger tasks");
    SendDlgItemMessageW(root, firstDailyId+4, WM_KEYDOWN, VK_RIGHT, 0);
    side=visibleSubmenu();
    require(side && !state.options.submitNormalOrders,"incorrect ordinary order default");
    SendMessageW(requiredRow(side,static_cast<int>(OptionId::HomeOrderNormal)),BM_CLICK,0,0);
    require(state.options.submitNormalOrders,"order settings not routed from production menu");
    SendDlgItemMessageW(root, firstDailyId + 2, WM_KEYDOWN, VK_RIGHT, 0);
    side = visibleSubmenu();
    require(side && GetWindow(side, GW_OWNER) == root, "commission side options not owned by the root");
    auto sideClick = [&](int id) {
        auto target=id>=1500?(FindWindowW(L"OkApTaskChoiceGroup",nullptr)?FindWindowW(L"OkApTaskChoiceGroup",nullptr):FindWindowW(L"OkApTaskChoices",nullptr)):side;
        SendMessageW(requiredRow(target, id), BM_CLICK, 0, 0);
        require(visibleSubmenu() == side, "choice recreated the side HWND");
        permanent();
    };
    sideClick(static_cast<int>(OptionId::CommissionStage));
    const auto values = optionChoices(OptionId::CommissionStage);
    std::size_t second = 1;
    while (second < values.size() && std::wcscmp(values[0].group, values[second].group) == 0)
        ++second;
    require(second < values.size(), "missing distinct commission groups");
    constexpr int groupBase = 1600, valueBase = 1500;
    const int group = groupBase + static_cast<int>(second), value = valueBase + static_cast<int>(second);
    HWND firstList=FindWindowW(L"OkApTaskChoices",nullptr);
    require(firstList && GetWindow(firstList,GW_OWNER)==side && GetDlgItem(firstList,groupBase) && GetDlgItem(firstList,group) && !GetDlgItem(side, valueBase),
            "commission categories absent");
    require(!rowHasLeftMark(side, requiredRow(side, static_cast<int>(OptionId::CommissionStage))),
            "choice option row unexpectedly drew a left mark");
    require(!rowHasLeftMark(firstList, requiredRow(firstList, groupBase)) &&
            !rowHasLeftMark(firstList, requiredRow(firstList, group)),
            "commission group cascade row unexpectedly drew a checkbox or mark");
    sideClick(group);
    HWND groupList=FindWindowW(L"OkApTaskChoiceGroup",nullptr);
    require(groupList && GetWindow(groupList,GW_OWNER)==firstList && GetDlgItem(groupList, value) && !GetDlgItem(groupList, valueBase), "another category leaked into the stage list");
    require(rowHasLeftMark(groupList, requiredRow(groupList, value)),
            "commission choice leaf row lost its radio mark");
    SendMessageW(requiredRow(groupList,value),WM_KEYDOWN,VK_LEFT,0);
    require(GetDlgItem(firstList, group) && !IsWindow(groupList), "return skipped the stage category");
    sideClick(group);
    sideClick(value);
    require(state.options.get(OptionId::CommissionStage) == values[second].value &&
                GetDlgItem(side, static_cast<int>(OptionId::CommissionStage)),
            "choice was not saved or restored to settings");
    cycle(PanelPage::manage, L"管理");
    require(GetDlgItem(root, kCharactersRow) && GetDlgItem(root, kAccountsRow) && GetDlgItem(root, kGeneralRow) &&
                !GetDlgItem(root, firstDailyId),
            "management content did not replace daily jobs");
    for (int mgmtId : {kComponentsRow, kCharactersRow, kAccountsRow, kScheduleRow, kRoutesRow, kImportRow, kExportLogsRow, kGeneralRow}) {
        require(!rowHasLeftMark(root, requiredRow(root, mgmtId)),
                "management row unexpectedly drew a checkbox or mark");
    }
    SendDlgItemMessageW(root, kGeneralRow, WM_KEYDOWN, VK_RIGHT, 0);
    side = visibleSubmenu();
    require(side != nullptr, "general options did not open lateral menu");
    sideClick(static_cast<int>(OptionId::Language));
    firstList=FindWindowW(L"OkApTaskChoices",nullptr);
    require(SendMessageW(requiredRow(firstList, valueBase), BM_GETCHECK, 0, 0) == BST_CHECKED,
            "default language not selected");
    state.failSave = true;
    sideClick(valueBase + 2);
    require(state.commands.settingsSaveFailed &&
                SendMessageW(requiredRow(firstList, valueBase), BM_GETCHECK, 0, 0) == BST_CHECKED &&
                SendMessageW(requiredRow(firstList, valueBase + 2), BM_GETCHECK, 0, 0) == BST_UNCHECKED,
            "failed choice write lost previous selection");
    state.failSave = false;
    sideClick(valueBase + 2);
    require(state.options.language == 2 && GetDlgItem(side, static_cast<int>(OptionId::Language)),
            "language choice not saved");
    sideClick(static_cast<int>(OptionId::Language));
    firstList=FindWindowW(L"OkApTaskChoices",nullptr);
    require(SendMessageW(requiredRow(firstList, valueBase), BM_GETCHECK, 0, 0) == BST_UNCHECKED &&
                SendMessageW(requiredRow(firstList, valueBase + 2), BM_GETCHECK, 0, 0) == BST_CHECKED,
            "multiple radio selections");
    cycle(PanelPage::triggers, L"常驻");
    require(GetDlgItem(root, 201) && !GetDlgItem(root, kCharactersRow), "category wraparound failed");
    cycle(PanelPage::daily, L"日常");
    hideTrayPanel();
    state.commands.debug = true; // Debug is selected at process launch.
    require(showTrayPanel(host, {500, 400}, state.tasks, L"ok-ap", false, state.options, nullptr, state.commands),
            "category reopen");
    root = trayPanelWindow();
    header = requiredRow(root, firstPageId);
    for (int i = 0; i < 4; ++i)
        footer[i] = requiredRow(root, ids[i]);
    require(GetDlgItem(root, firstDailyId) && !GetDlgItem(root, 201), "last category not restored on reopen");
    permanent();
    const auto bounds = windowBounds(root);
    SetWindowPos(root, nullptr, 0, 0, bounds.right - bounds.left, MulDiv(206, GetDpiForWindow(root), 96),
                 SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOZORDER);
    SendMessageW(root, WM_VSCROLL, SB_TOP, 0);
    RECT headerBefore = windowBounds(header), fixed[4]{};
    for (int i = 0; i < 4; ++i)
        fixed[i] = windowBounds(footer[i]);
    require(!IsWindowVisible(requiredRow(root, firstDailyId + 10)), "test viewport did not require body scrolling");
    SendMessageW(root, WM_VSCROLL, SB_BOTTOM, 0);
    permanent();
    RECT headerAfter = windowBounds(header);
    require(EqualRect(&headerBefore, &headerAfter), "scroll moved category control");
    for (int i = 0; i < 4; ++i) {
        auto r = windowBounds(footer[i]);
        require(EqualRect(&fixed[i], &r), "scroll moved permanent command");
    }
    auto tail = windowBounds(requiredRow(root, firstDailyId + 10));
    require(IsWindowVisible(requiredRow(root, firstDailyId + 10)) && tail.top >= headerAfter.bottom &&
                tail.bottom <= fixed[0].top,
            "last daily row is obscured by fixed controls");
    SendDlgItemMessageW(root,firstDailyId+10,WM_KEYDOWN,VK_RIGHT,0);
    side=visibleSubmenu();
    sideClick(static_cast<int>(OptionId::TeleportPoint));
    const auto waypoints=optionChoices(OptionId::TeleportPoint);
    const auto home=std::find_if(waypoints.begin(),waypoints.end(),[](auto& p){return std::wstring_view(p.group)==L"家园";});
    require(home!=waypoints.end(),"home map group missing");
    HWND mapGroups = FindWindowW(L"OkApTaskChoices", nullptr);
    require(mapGroups && !rowHasLeftMark(mapGroups, requiredRow(mapGroups, groupBase + home->value)),
            "teleport group cascade row unexpectedly drew a checkbox or mark");
    sideClick(groupBase+home->value);
    sideClick(valueBase+home->value);
    require(state.options.debug.teleportPoint==lite::waypoints::destinations[home->value].key &&
            std::wstring_view(state.options.choiceLabel(OptionId::TeleportPoint))==home->label,"teleport did not retain stable ID");
    SendDlgItemMessageW(side,static_cast<int>(OptionId::TeleportPoint),WM_KEYDOWN,VK_ESCAPE,0);
    SendMessageW(root, WM_MOUSEWHEEL, MAKEWPARAM(0, 8 * WHEEL_DELTA), 0);
    require(IsWindowVisible(requiredRow(root, firstDailyId)), "body did not scroll back to beginning");
    state.commands.runningOneTime = 2;
    refreshHost(state);
    SendDlgItemMessageW(root, firstDailyId, BM_CLICK, 0, 0);
    require(!state.lastJob && trayPanelVisible(), "running daily job replaced");
    SendDlgItemMessageW(root, firstDailyId + 1, BM_CLICK, 0, 0);
    dispatchFor(30);
    require(state.lastJob == 2 && !trayPanelVisible(), "stop command for active daily was lost");
    state = {};
}

void exercise(HWND host, HWND other, TestHost& state) {
    constexpr POINT anchor{400, 300};
    const TaskOptions options{};
    const DWORD staleEvent = GetTickCount() - 2000;
    require(showTrayPanel(host, anchor, {}, L"ok-ap", false, options, nullptr,state.commands), "open failed");
    HWND root = trayPanelWindow();
    const HWND pickup = GetDlgItem(root, 203), sprint = GetDlgItem(root, 204);
    require(rowsIn(root) == static_cast<int>(std::size(trayTasks)) + 5 && pickup && sprint && GetDlgItem(root, kPanelOverlayId) && GetDlgItem(root, kPanelPauseId)
            && GetDlgItem(root, 104) && GetDlgItem(root, 105), "unified menu rows are incorrect");
    SendMessageW(pickup, BM_CLICK, 0, 0);
    require(state.tasks.pickup && !state.tasks.sprint && state.toggles == 1 &&
            SendMessageW(pickup, BM_GETCHECK, 0, 0) == BST_CHECKED, "pickup did not toggle independently");
    SendMessageW(sprint, WM_KEYDOWN, VK_SPACE, 0);
    SendMessageW(sprint, WM_KEYDOWN, VK_SPACE, 1L << 30);
    SendMessageW(sprint, WM_KEYUP, VK_SPACE, 0);
    require(state.tasks.pickup && state.tasks.sprint && state.toggles == 2 &&
            SendMessageW(sprint, BM_GETCHECK, 0, 0) == BST_CHECKED, "sprint did not toggle exactly once");
    require(!FindWindowW(L"OkApTaskOptions", nullptr), "simple task unexpectedly opened a submenu");
    SendMessageW(sprint, BM_CLICK, 0, 0);
    SendMessageW(pickup, BM_CLICK, 0, 0);
    require(!state.tasks.any() && state.toggles == 4, "failed to clear task switches");

    const HWND star = GetDlgItem(root, 202);
    require(star != nullptr, "Star Link row missing");
    SendMessageW(star, BM_CLICK, 0, 0);
    require(state.tasks.star && !FindWindowW(L"OkApTaskOptions", nullptr), "clicking Star Link row did not toggle task");
    SendMessageW(star, BM_CLICK, 0, 0);
    require(!state.tasks.star, "clicking Star Link row failed to toggle off");

    SendMessageW(star, WM_KEYDOWN, VK_RIGHT, 0);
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

    trayForegroundChanged(other, GetTickCount());
    expectDismissed("outside foreground did not close the unpinned group");
    require(!IsWindow(sub), "submenu survived dismissal of its owner");

    state.commands.overlayEnabled = true;
    require(showTrayPanel(host, anchor, {}, L"ok-ap", false, options, nullptr, state.commands), "reopen failed");
    root = trayPanelWindow();
    const HWND overlay = GetDlgItem(root, kPanelOverlayId), pause = GetDlgItem(root, kPanelPauseId);
    require(rowsIn(root) == static_cast<int>(std::size(trayTasks)) + 5 && overlay && pause && GetDlgItem(root, 203) && GetDlgItem(root, 204)
            && GetDlgItem(root, 104) && GetDlgItem(root, 105),
            "context commands collide with task rows");
    require(textOf(overlay) == L"游戏浮层" && SendMessageW(overlay, BM_GETCHECK, 0, 0) == BST_CHECKED &&
            textOf(pause) == L"暂停" && SendMessageW(pause, BM_GETCHECK, 0, 0) == BST_UNCHECKED,
            "menu did not use initial command state");
    SendMessageW(overlay, WM_KEYDOWN, VK_RIGHT, 0);
    HWND ovSub = visibleSubmenu();
    require(ovSub && GetDlgItem(ovSub, 2960) && GetDlgItem(ovSub, 2961), "overlay split submenu missing actions");
    SendMessageW(GetDlgItem(ovSub, 2960), BM_CLICK, 0, 0);
    require(state.overlayChanges == 1 && state.commands.overlayEditing && textOf(GetDlgItem(ovSub, 2960)) == L"锁定浮层",
            "locked overlay could not be unlocked using the submenu");
    SendMessageW(overlay, BM_CLICK, 0, 0);
    SendMessageW(GetDlgItem(root, 203), BM_CLICK, 0, 0);
    const TaskSwitches selected = state.tasks;
    require(selected.pickup && state.toggles == 7, "pause test did not enable a task");
    SendMessageW(pause, WM_KEYDOWN, VK_RETURN, 0);
    SendMessageW(pause, WM_KEYDOWN, VK_RETURN, 1L << 30);
    SendMessageW(pause, WM_KEYUP, VK_RETURN, 0);
    require(state.overlayChanges == 2 && state.pauseChanges == 1 && !state.commands.overlayEnabled && state.commands.paused &&
            SendMessageW(overlay, BM_GETCHECK, 0, 0) == BST_UNCHECKED &&
            textOf(pause) == L"继续" && SendMessageW(pause, BM_GETCHECK, 0, 0) == BST_CHECKED,
            "mouse and keyboard commands did not update independently");
    require(sameSelections(selected, state.tasks) && state.toggles == 7, "pause changed saved task switches");
    SendMessageW(pause, WM_KEYDOWN, VK_RETURN, 0);
    SendMessageW(pause, WM_KEYDOWN, VK_RETURN, 1L << 30);
    SendMessageW(pause, WM_KEYUP, VK_RETURN, 0);
    require(!state.commands.paused && state.pauseChanges == 2 && sameSelections(selected, state.tasks) && state.toggles == 7,
            "resume changed saved task switches or fired twice");
    SendMessageW(root, WM_ACTIVATE, WA_INACTIVE, reinterpret_cast<LPARAM>(other));
    updateTrayPanel({}, L"ok-ap", true, options);
    trayForegroundChanged(other, GetTickCount());
    dispatchFor(180);
    require(trayPanelVisible(), "pinned menu dismissed on external focus");
    updateTrayPanel({}, L"ok-ap", false, options);
    expectDismissed("unpin did not recheck the existing outside focus");
}

void testHoverCascadeAndInline(HWND host,TestHost& state) {
    state={};state.pinned=true;
    require(showTrayPanel(host,{350,300},state.tasks,L"ok-ap",true,state.options,nullptr,state.commands),"show hover test");
    HWND root=trayPanelWindow();
    auto hover=[&](HWND pane,int id){
        auto row=requiredRow(pane,id);
        SendMessageW(row,WM_MOUSEMOVE,0,MAKELPARAM(6,8));
        dispatchHoverTimers(170);
    };
    const HWND initialFocus=GetFocus();
    hover(root,202);
    HWND options=visibleSubmenu();
    require(options && GetDlgItem(options,int(OptionId::Green)) && GetFocus()==initialFocus,"whole-row hover took focus or failed to expand");
    hover(root,204);
    require(visibleSubmenu()==options && !GetDlgItem(options,int(OptionId::Green)) &&
             !GetDlgItem(options,int(OptionId::SprintInterval)) &&
             GetDlgItem(options,int(OptionId::SprintCharacters)),"sibling hover replaced or flashed its option window");
    auto number=requiredRow(options,int(OptionId::SprintCharacters));
    SendMessageW(number,BM_CLICK,0,0);
    HWND edit=requiredRow(options,editRow);
    auto initial=state.options.sprint.characterCount;
    SetWindowTextW(edit,L"bad");SendMessageW(edit,WM_KEYDOWN,VK_RETURN,0);
    require(IsWindow(edit) && state.options.sprint.characterCount==initial,"invalid number committed");
    SendMessageW(edit,WM_KEYDOWN,VK_ESCAPE,0);
    require(!IsWindow(edit) && state.options.sprint.characterCount==initial,"Escape did not cancel in place");
    SendMessageW(number,BM_CLICK,0,0);edit=requiredRow(options,editRow);SetWindowTextW(edit,L"3");
    SetFocus(number);dispatchFor(35);
    require(!IsWindow(edit) && state.options.sprint.characterCount==3,"focus loss did not commit in place");
    hover(root,203);
    const RECT sideBeforeMultiline = windowBounds(options);
    auto rule=requiredRow(options,int(OptionId::PickupRules));SendMessageW(rule,BM_CLICK,0,0);edit=requiredRow(options,editRow);
    const RECT sideDuringMultiline = windowBounds(options);
    require(sideDuringMultiline.bottom - sideDuringMultiline.top > sideBeforeMultiline.bottom - sideBeforeMultiline.top,
            "multiline card did not expand row height");
    SetWindowTextW(edit,L"鉱石\r\n晨花");
    SendMessageW(edit,WM_IME_STARTCOMPOSITION,0,0);SendMessageW(edit,WM_KEYDOWN,VK_RETURN,0);
    require(IsWindow(edit) && !state.textChanges,"IME conversion Enter prematurely submitted");
    SendMessageW(edit,WM_IME_ENDCOMPOSITION,0,0);SendMessageW(edit,WM_KEYDOWN,VK_RETURN,0);
    require(!IsWindow(edit) && state.textChanges==1 && *state.options.text(OptionId::PickupRules)==L"鉱石\n晨花","IME text did not survive commit");
    SendDlgItemMessageW(root,firstPageId,BM_CLICK,0,0);
    hover(root,firstDailyId+2);options=visibleSubmenu();
    hover(options,int(OptionId::CommissionStage));auto groups=FindWindowW(L"OkApTaskChoices",nullptr);
    require(groups && GetWindow(groups,GW_OWNER)==options && GetDlgItem(options,int(OptionId::CommissionStage)),"choice hover hid its parent");
    hover(groups,1600);auto values=FindWindowW(L"OkApTaskChoiceGroup",nullptr);
    require(values && GetWindow(values,GW_OWNER)==groups && GetDlgItem(groups,1600) && GetDlgItem(values,1500),"second hover did not open group values");
    SendMessageW(root,WM_ACTIVATE,WA_INACTIVE,reinterpret_cast<LPARAM>(values));trayForegroundChanged(values,GetTickCount());
    dispatchHoverTimers(120);require(IsWindowVisible(values),"transition into descendant closed the popup");
    SendDlgItemMessageW(values,1500,WM_KEYDOWN,VK_LEFT,0);
    require(!IsWindow(values) && IsWindowVisible(groups),"Left did not return one level");
    hideTrayPanel();state={};
    state.commands.installedComponents=0;
    require(showTrayPanel(host,{350,300},state.tasks,L"ok-ap",true,state.options,nullptr,state.commands),"show without components");
    root=trayPanelWindow();auto combat=requiredRow(root,206);
    SendMessageW(combat,BM_CLICK,0,0);SendMessageW(combat,WM_KEYDOWN,VK_SPACE,0);
    require(!state.tasks.combat && !state.toggles,"missing task started from mouse or keyboard");
    hideTrayPanel();state={};
}

struct EmbeddedAccounts {
    std::wstring selected=L"松露", added;
    static bool children(void* data,int row,std::vector<TrayDetailRow>& out){
        auto& model=*static_cast<EmbeddedAccounts*>(data);
        if(row==kAccountsRow){
            out={{4001,TrayRowKind::branch,L"账号",model.selected,{}},{4002,TrayRowKind::text,L"新增账号",{},{}},
                 {4003,TrayRowKind::branch,L"家园每日",L"继承",{}}};
        }else if(row==4001){
            out={{4010,TrayRowKind::choice,L"松露",{}, {},model.selected==L"松露"},
                 {4011,TrayRowKind::choice,L"小花",{}, {},model.selected==L"小花"}};
        }else if(row==4003)out={{4020,TrayRowKind::choice,L"继承",{},{},true},{4021,TrayRowKind::choice,L"开启",{},{}},{4022,TrayRowKind::choice,L"关闭",{},{}}};
        else return false;
        return true;
    }
    static bool activate(void* data,int id){
        auto& m=*static_cast<EmbeddedAccounts*>(data);
        if(id!=4010 && id!=4011)return false;
        m.selected=id==4010?L"松露":L"小花";return true;
    }
    static bool commit(void* data,int id,const std::wstring& name,std::wstring& error) {
        if(id!=4002 || name.empty() || name==L"bad"){error=L"用户名无效";return false;}
        static_cast<EmbeddedAccounts*>(data)->added=name;return true;
    }
};
void testEmbeddedRows(HWND host,TestHost& state) {
    EmbeddedAccounts data;
    setTrayMenuProvider({&data,EmbeddedAccounts::children,EmbeddedAccounts::activate,EmbeddedAccounts::commit});
    state={};state.pinned=true;
    require(showTrayPanel(host,{380,320},state.tasks,L"ok-ap",true,state.options,nullptr,state.commands) &&
            showTrayManagementRow(kAccountsRow),"open account rows in existing tray");
    auto options=visibleSubmenu();
    SendMessageW(requiredRow(options,4001),WM_MOUSEMOVE,0,MAKELPARAM(5,7));dispatchHoverTimers(180);
    auto list=FindWindowW(L"OkApTaskChoices",nullptr);
    require(list && GetWindow(list,GW_OWNER)==options && !FindWindowW(L"OkApAccountManager",nullptr),"account selector opened a separate form");
    SendMessageW(requiredRow(list,4011),BM_CLICK,0,0);
    require(data.selected==L"小花" && visibleSubmenu()==options && !IsWindow(list),"provider choice lost its parent");
    SendMessageW(requiredRow(options,4002),BM_CLICK,0,0);
    auto edit=requiredRow(options,editRow);SetWindowTextW(edit,L"bad");SendMessageW(edit,WM_KEYDOWN,VK_RETURN,0);
    require(IsWindow(edit) && data.added.empty(),"provider accepted an invalid name");
    SetWindowTextW(edit,L"新しい名前");SendMessageW(edit,WM_KEYDOWN,VK_RETURN,0);dispatchFor(30);
    require(data.added==L"新しい名前" && visibleSubmenu()==options && !IsWindow(edit),"provider text was not committed in place");
    hideTrayPanel();setTrayMenuProvider({});state={};
}

void testScopedReset(HWND host, TestHost& state) {
    state={};
    require(showTrayPanel(host,{400,300},state.tasks,L"ok-ap",false,state.options,nullptr,state.commands),
            "reset test could not open tray");
    const HWND root=trayPanelWindow();
    SendMessageW(GetDlgItem(root,202),WM_KEYDOWN,VK_RIGHT,0);
    const HWND sub=visibleSubmenu();
    const auto green=static_cast<int>(OptionId::Green);
    require(sub && !GetDlgItem(sub,kResetOptionsRow),"default submenu showed reset");
    const bool original=state.options.star.green;
    SendMessageW(GetDlgItem(sub,green),BM_CLICK,0,0);
    require(state.options.star.green!=original && GetDlgItem(sub,kResetOptionsRow) && !GetDlgItem(root,kResetOptionsRow),
            "changed task did not expose a submenu-only reset");
    state.commands.runningGroups=groupMask(TaskGroup::starLink);
    refreshHost(state);
    SendMessageW(GetDlgItem(sub,kResetOptionsRow),BM_CLICK,0,0);
    SendMessageW(GetDlgItem(sub,green),BM_CLICK,0,0);
    require(state.options.star.green!=original,"running task accepted an option change");
    state.commands.runningGroups=0;
    refreshHost(state);
    SendMessageW(GetDlgItem(sub,kResetOptionsRow),BM_CLICK,0,0);
    require(state.options.star.green!=original && textOf(GetDlgItem(sub,kResetOptionsRow))==L"确认恢复默认",
            "first reset click did not arm inline confirmation");
    SendMessageW(GetDlgItem(sub,kResetOptionsRow),BM_CLICK,0,0);
    require(state.options.star.green==original && !GetDlgItem(sub,kResetOptionsRow) &&
            GetDlgItem(root,kPanelPauseId) && GetDlgItem(root,kPanelOverlayId),"reset disturbed fixed tray controls");
    hideTrayPanel();
}

void testSaveFeedback(HWND host, TestHost& state) {
    state = {};
    require(showTrayPanel(host, {400, 300}, state.tasks, L"ok-ap", false, state.options, nullptr, state.commands),
            "save-feedback menu failed to open");
    HWND root = trayPanelWindow();
    HWND star = GetDlgItem(root, 202);
    SendMessageW(star, WM_KEYDOWN, VK_RIGHT, 0);
    HWND sub = visibleSubmenu();
    require(sub != nullptr, "save-feedback submenu missing");
    auto panelHeight = [](HWND pane) {
        RECT bounds{};
        GetWindowRect(pane, &bounds);
        return bounds.bottom - bounds.top;
    };
    const LONG cleanHeight = panelHeight(sub);
    for (int retryRow : {202, 104}) {
        state.failSave = true;
        SendMessageW(GetDlgItem(sub, static_cast<int>(OptionId::Green)), BM_CLICK, 0, 0);
        const LONG failedHeight = panelHeight(sub);
        require(state.commands.settingsSaveFailed && state.options.star.green && failedHeight > cleanHeight,
                "failed option save did not retain its value and show a warning");
        updateTrayPanel(state.tasks, L"ok-ap · 等待游戏", state.pinned, state.options, state.commands);
        require(panelHeight(sub) == failedHeight, "ordinary status update cleared an outstanding save warning");
        state.failSave = false;
        SendMessageW(GetDlgItem(root, retryRow), BM_CLICK, 0, 0);
        require(!state.commands.settingsSaveFailed && IsWindow(sub) && panelHeight(sub) == cleanHeight,
                "successful task or pin save left a stale submenu warning");
    }
    state.failSave = true;
    SendMessageW(GetDlgItem(sub, static_cast<int>(OptionId::Green)), BM_CLICK, 0, 0);
    SendMessageW(GetDlgItem(sub, static_cast<int>(OptionId::Green)), WM_KEYDOWN, VK_ESCAPE, 0);
    SendMessageW(star, WM_KEYDOWN, VK_RIGHT, 0);
    sub = visibleSubmenu();
    require(sub && panelHeight(sub) > cleanHeight, "reopening the submenu hid an outstanding save warning");
    hideTrayPanel();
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
        require(RegisterClassW(&wc) != 0, "could not register private test host");
        host = CreateWindowW(wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, wc.hInstance, &state);
        other = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 50, 50, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        require(host && other, "failed to create test windows");
        ShowWindow(other, SW_SHOWNOACTIVATE);
        testRowDensity(host);
        testHoverCascadeAndInline(host,state);
        testEmbeddedRows(host,state);
        testTaskSubmenus(host, state);
        testCategoriesAndChoices(host, state);
        exercise(host, other, state);
        testHoverHelp(host, state);
        testSaveFeedback(host, state);
        testScopedReset(host,state);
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
