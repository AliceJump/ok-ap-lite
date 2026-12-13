#include "schedule.h"
#include "../i18n/text.h"
#include <algorithm>
#include <cwchar>

namespace lite::schedule {
namespace {
enum ID {
    title = 1101,
    refreshId,
    listId,
    infoId,
    freqLabel,
    freqCombo,
    timeLabel,
    hourId,
    colonId,
    minuteId,
    daysLabel,
    daysId,
    hoursLabel,
    hoursId,
    limitLabel,
    limitId,
    exitId,
    hideId,
    createId,
    saveId,
    toggleId,
    deleteId,
    messageId
};
constexpr const wchar_t* labels[]{L"每天", L"每周一", L"每月 1 日", L"单次", L"自定义间隔"};
struct View {
    HWND w{};
    Backend& api;
    std::unique_ptr<Backend> owned;
    std::vector<Entry> items;
    HFONT font{};
    UINT dpi = 96;
    explicit View(Backend& b) : api(b) {}
    ~View() {
        if (font)
            DeleteObject(font);
    }
    HWND h(int id) const { return GetDlgItem(w, id); }
    int px(int d) const { return MulDiv(d, dpi, 96); }
    bool control(int id, const wchar_t* cls, const wchar_t* text, DWORD style = 0, DWORD ex = 0) {
        return CreateWindowExW(ex, cls, i18n::tr(text), WS_CHILD | WS_VISIBLE | style, 0, 0, 1, 1, w,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr),
                               nullptr) != nullptr;
    }
    bool edit(int id, int max) {
        if (!control(id, L"EDIT", L"", WS_TABSTOP | ES_NUMBER | ES_CENTER, WS_EX_CLIENTEDGE))
            return false;
        SendDlgItemMessageW(w, id, EM_SETLIMITTEXT, max, 0);
        return true;
    }
    void status(const wchar_t* value) { SetWindowTextW(h(messageId), i18n::tr(value)); }
    void fonts() {
        NONCLIENTMETRICSW m{};
        m.cbSize = sizeof(m);
        if (!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(m), &m, 0, dpi))
            return;
        auto next = CreateFontIndirectW(&m.lfMessageFont);
        if (!next)
            return;
        for (HWND c = GetWindow(w, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT))
            SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(next), TRUE);
        if (font)
            DeleteObject(font);
        font = next;
    }
    const Entry* chosen() const {
        const auto i = SendDlgItemMessageW(w, listId, LB_GETCURSEL, 0, 0);
        return i >= 0 && i < static_cast<LRESULT>(items.size()) ? &items[static_cast<size_t>(i)] : nullptr;
    }
    void interval() {
        const bool custom =
            SendDlgItemMessageW(w, freqCombo, CB_GETCURSEL, 0, 0) == static_cast<int>(Frequency::custom);
        for (int id : {daysLabel, daysId, hoursLabel, hoursId})
            ShowWindow(h(id), custom ? SW_SHOW : SW_HIDE);
    }
    void number(int id, int value, bool pad = false) {
        wchar_t txt[16]{};
        std::swprintf(txt, 16, pad ? L"%02d" : L"%d", value);
        SetDlgItemTextW(w, id, txt);
    }
    void select() {
        const auto* e = chosen();
        const bool writable = e && e->editable;
        Timing t = writable ? e->timing : Timing{};
        SendDlgItemMessageW(w, freqCombo, CB_SETCURSEL, static_cast<int>(t.frequency), 0);
        number(hourId, t.hour, true);
        number(minuteId, t.minute, true);
        number(daysId, t.days);
        number(hoursId, t.hours);
        number(limitId, t.timeoutHours);
        CheckDlgButton(w, exitId, t.exitAfter ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(w, hideId, t.headless ? BST_CHECKED : BST_UNCHECKED);
        for (int id : {saveId, toggleId, deleteId})
            EnableWindow(h(id), writable);
        SetWindowTextW(h(toggleId), i18n::tr(writable && e->enabled ? L"停用" : L"启用"));
        std::wstring info;
        if (e) {
            if (!e->editable)
                info = std::wstring(i18n::tr(L"其他计划（只读）"))+L"  ";
            info += std::wstring(i18n::tr(L"下次"))+L"  " + (e->nextRun.empty() ? std::wstring(L"—") : e->nextRun);
            if (!e->lastRun.empty())
                info += std::wstring(L"    ")+i18n::tr(L"上次")+L"  "+e->lastRun+L"    "+i18n::tr(L"结果")+L"  "+std::to_wstring(e->lastResult);
        }
        SetWindowTextW(h(infoId), info.c_str());
        interval();
    }
    void reload(std::wstring key = {}, std::wstring group = {}) {
        if (key.empty())
            if (const auto* prev = chosen()) {
                key = prev->key;
                group = prev->group;
            }
        std::vector<Entry> updated;
        if (!api.list(updated)) {
            status(api.message().c_str());
            return;
        }
        items = std::move(updated);
        SendDlgItemMessageW(w, listId, LB_RESETCONTENT, 0, 0);
        int selectIndex = -1;
        for (size_t i = 0; i < items.size(); ++i) {
            const auto& e = items[i];
            std::wstring label = e.group + L"   " + e.name;
            if (e.editable) {
                const auto& t = e.timing;
                wchar_t clock[12]{};
                std::swprintf(clock, 12, L"%02d:%02d", t.hour, t.minute);
                label += L"   " + std::wstring(i18n::tr(labels[static_cast<int>(t.frequency)])) + L" " + clock;
            }
            label += L"   " + std::wstring(i18n::tr(e.state.c_str()));
            if (!e.editable)
                label += std::wstring(L"  · ")+i18n::tr(L"只读");
            SendDlgItemMessageW(w, listId, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
            if (e.key == key && (group.empty() || e.group == group))
                selectIndex = static_cast<int>(i);
        }
        if (!items.empty())
            SendDlgItemMessageW(w, listId, LB_SETCURSEL, std::max(0, selectIndex), 0);
        select();
    }
    bool init() {
        dpi = GetDpiForWindow(w);
        if (!control(title, L"STATIC", L"定时日常", SS_CENTERIMAGE) ||
            !control(refreshId, L"BUTTON", L"刷新", WS_TABSTOP) ||
            !control(listId, L"LISTBOX", L"", LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_VSCROLL | WS_TABSTOP,
                     WS_EX_CLIENTEDGE) ||
            !control(infoId, L"STATIC", L"", SS_LEFT | SS_CENTERIMAGE) ||
            !control(freqLabel, L"STATIC", L"执行频率", SS_CENTERIMAGE) ||
            !control(freqCombo, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP) ||
            !control(timeLabel, L"STATIC", L"开始时间", SS_CENTERIMAGE) || !edit(hourId, 2) ||
            !control(colonId, L"STATIC", L"∶", SS_CENTERIMAGE | SS_CENTER) || !edit(minuteId, 2) ||
            !control(daysLabel, L"STATIC", L"间隔天数", SS_CENTERIMAGE) || !edit(daysId, 3) ||
            !control(hoursLabel, L"STATIC", L"间隔小时", SS_CENTERIMAGE) || !edit(hoursId, 2) ||
            !control(limitLabel, L"STATIC", L"执行时限（小时，0 表示不限）", SS_CENTERIMAGE) ||
            !edit(limitId, 2) || !control(exitId, L"BUTTON", L"完成后退出程序", BS_AUTOCHECKBOX | WS_TABSTOP) ||
            !control(hideId, L"BUTTON", L"后台启动", BS_AUTOCHECKBOX | WS_TABSTOP) ||
            !control(createId, L"BUTTON", L"新增计划", WS_TABSTOP) ||
            !control(saveId, L"BUTTON", L"更新所选", WS_TABSTOP) ||
            !control(toggleId, L"BUTTON", L"停用", WS_TABSTOP) ||
            !control(deleteId, L"BUTTON", L"删除", WS_TABSTOP) ||
            !control(messageId, L"STATIC", L"", SS_CENTERIMAGE))
            return false;
        for (auto s : labels)
            SendDlgItemMessageW(w, freqCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(i18n::tr(s)));
        fonts();
        select();
        reload();
        return true;
    }
    void layout() {
        RECT box{};
        GetClientRect(w, &box);
        const int width = MulDiv(box.right, 96, dpi), height = MulDiv(box.bottom, 96, dpi), m = 14;
        const int listHeight = std::max(57, height - 276), y = listHeight + 76;
        auto move = [&](int id, int x, int top, int ww, int hh) {
            MoveWindow(h(id), px(x), px(top), px(std::max(1, ww)), px(std::max(1, hh)), TRUE);
        };
        move(title, m, 7, 160, 24);
        move(refreshId, width - m - 70, 6, 70, 25);
        move(listId, m, 38, width - 2 * m, listHeight);
        move(infoId, m, 40 + listHeight, width - 2 * m, 26);
        move(freqLabel, m, y, 70, 24);
        move(freqCombo, m + 77, y, 128, 190);
        const int half = width / 2 + 5;
        move(timeLabel, half, y, 66, 24);
        move(hourId, half + 68, y, 41, 24);
        move(colonId, half + 109, y, 12, 24);
        move(minuteId, half + 120, y, 41, 24);
        move(daysLabel, m, y + 33, 72, 24);
        move(daysId, m + 77, y + 33, 55, 24);
        move(hoursLabel, half, y + 33, 70, 24);
        move(hoursId, half + 77, y + 33, 55, 24);
        move(limitLabel, m, y + 66, 214, 24);
        move(limitId, m + 218, y + 66, 48, 24);
        move(exitId, m, y + 96, 162, 25);
        move(hideId, m + 174, y + 96, 136, 25);
        const int bw = (width - 2 * m - 21) / 4;
        for (int id = createId; id <= deleteId; ++id)
            move(id, m + (id - createId) * (bw + 7), height - 60, bw, 25);
        move(messageId, m, height - 30, width - 2 * m, 22);
    }
    bool read(Timing& t) {
        t.frequency = static_cast<Frequency>(SendDlgItemMessageW(w, freqCombo, CB_GETCURSEL, 0, 0));
        for (auto pair : {std::pair{hourId, &t.hour}, std::pair{minuteId, &t.minute}, std::pair{daysId, &t.days},
                          std::pair{hoursId, &t.hours}, std::pair{limitId, &t.timeoutHours}}) {
            BOOL ok{};
            *pair.second = static_cast<int>(GetDlgItemInt(w, pair.first, &ok, FALSE));
            if (!ok) {
                SetFocus(h(pair.first));
                return false;
            }
        }
        t.exitAfter = IsDlgButtonChecked(w, exitId) == BST_CHECKED;
        t.headless = IsDlgButtonChecked(w, hideId) == BST_CHECKED;
        return valid(t);
    }
    void command(int id) {
        if (id == refreshId) {
            status(L"");
            reload();
            return;
        }
        const auto* old = chosen();
        if (id != createId && (!old || !old->editable))
            return;
        std::wstring key = id != createId ? old->key : L"";
        bool ok = false;
        if (id == createId || id == saveId) {
            Timing t;
            if (!read(t)) {
                status(L"请输入有效的时间、间隔和时限。");
                return;
            }
            ok = api.save(key, t);
        }
        if (id == toggleId)
            ok = api.enable(key, !old->enabled);
        if (id == deleteId) {
            if (MessageBoxW(w, i18n::tr(L"删除所选的定时日常计划？"), i18n::tr(L"定时日常"),
                            MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION) != IDYES)
                return;
            ok = api.erase(key);
            key.clear();
        }
        if (!ok) {
            status(api.message().c_str());
            return;
        }
        reload(key, L"ok-ap-lite");
        status(id == deleteId ? L"计划已删除。" : L"计划已更新。");
    }
};
std::unique_ptr<View> current;
LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    auto* v = reinterpret_cast<View*>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (m == WM_NCCREATE) {
        v = static_cast<View*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        v->w = w;
        SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(v));
    }
    if (!v)
        return DefWindowProcW(w, m, wp, lp);
    switch (m) {
    case WM_CREATE:
        return v->init() ? 0 : -1;
    case WM_SIZE:
        v->layout();
        return 0;
    case WM_GETMINMAXINFO: {
        auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
        mm->ptMinTrackSize = {v->px(500), v->px(396)};
        return 0;
    }
    case WM_DPICHANGED: {
        v->dpi = HIWORD(wp);
        v->fonts();
        auto* b = reinterpret_cast<RECT*>(lp);
        SetWindowPos(w, nullptr, b->left, b->top, b->right - b->left, b->bottom - b->top,
                     SWP_NOACTIVATE | SWP_NOZORDER);
        v->layout();
        return 0;
    }
    case WM_CTLCOLORSTATIC:
        SetBkMode(reinterpret_cast<HDC>(wp), TRANSPARENT);
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    case WM_COMMAND: {
        int id = LOWORD(wp), code = HIWORD(wp);
        if (id == IDCANCEL) {
            DestroyWindow(w);
            return 0;
        }
        if (id == listId && code == LBN_SELCHANGE)
            v->select();
        else if (id == freqCombo && code == CBN_SELCHANGE)
            v->interval();
        else if (code == BN_CLICKED && (id == refreshId || (id >= createId && id <= deleteId)))
            v->command(id);
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(w);
        return 0;
    case WM_NCDESTROY:
        SetWindowLongPtrW(w, GWLP_USERDATA, 0);
        current.reset();
        return DefWindowProcW(w, m, wp, lp);
    }
    return DefWindowProcW(w, m, wp, lp);
}
HWND show(HWND owner, Backend& backend, std::unique_ptr<Backend> owned) {
    if (current) {
        ShowWindow(current->w, SW_RESTORE);
        SetForegroundWindow(current->w);
        return current->w;
    }
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = proc;
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    wc.lpszClassName = L"OkApScheduleManager";
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return nullptr;
    current = std::make_unique<View>(backend);
    current->owned = std::move(owned);
    POINT pt{};
    GetCursorPos(&pt);
    MONITORINFO monitor{sizeof(MONITORINFO), {}, {}, 0};
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY), &monitor);
    const UINT dpi = owner ? GetDpiForWindow(owner) : GetDpiForSystem();
    const int width = std::min<int>(monitor.rcWork.right - monitor.rcWork.left, MulDiv(535, dpi, 96)),
              height = std::min<int>(monitor.rcWork.bottom - monitor.rcWork.top, MulDiv(460, dpi, 96));
    HWND window = CreateWindowExW(WS_EX_CONTROLPARENT, wc.lpszClassName, i18n::Label(L"定时日常 · ok-ap").get(),
                                  WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                  (monitor.rcWork.left + monitor.rcWork.right - width) / 2,
                                  (monitor.rcWork.top + monitor.rcWork.bottom - height) / 2, width, height, owner,
                                  nullptr, wc.hInstance, current.get());
    if (!window) {
        current.reset();
        return nullptr;
    }
    if (HICON hLg = static_cast<HICON>(LoadImageW(wc.hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED)))
        SendMessageW(window, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hLg));
    if (HICON hSm = static_cast<HICON>(LoadImageW(wc.hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED)))
        SendMessageW(window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hSm));
    ShowWindow(window, SW_SHOWNORMAL);
    SetForegroundWindow(window);
    return window;
}
} // namespace
HWND scheduleWindow() { return current ? current->w : nullptr; }
HWND showScheduleWindow(HWND owner, Backend& backend) { return show(owner, backend, {}); }
HWND showScheduleWindow(HWND owner) {
    if (current) {
        ShowWindow(current->w, SW_RESTORE);
        SetForegroundWindow(current->w);
        return current->w;
    }
    auto backend = windowsBackend();
    auto* raw = backend.get();
    return show(owner, *raw, std::move(backend));
}
} // namespace lite::schedule
