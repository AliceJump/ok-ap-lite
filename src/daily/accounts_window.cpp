#include "accounts_window.h"
#include "../i18n/text.h"
#include "../i18n/layout.h"
#include <algorithm>
#include <memory>

namespace lite::daily {
namespace {
constexpr wchar_t className[] = L"OkApAccountManager";
enum Id {
    listCaption = 901,
    listEdit,
    listSave,
    accountCaption,
    accountCombo,
    taskCaption,
    taskCombo,
    sectionLabel,
    taskSave,
    taskReset,
    allSave,
    allReset,
    message,
    flags = 930,
    values = 940
};
struct Row {
    const wchar_t* label;
    std::optional<bool> AccountOverrides::* flag;
    bool inherited;
    bool stage = false;
};
struct View {
    HWND window{};
    AccountStore& store;
    DailyOptions defaults;
    CommissionOptions commission;
    ClaimOptions claim;
    std::vector<std::wstring> ids;
    HFONT font{};
    UINT dpi = 96;
    std::wstring previousAccount;
    int previousGroup{};
    bool dirty{};
    View(AccountStore& db, const DailyOptions& o, const CommissionOptions& c, const ClaimOptions& cl)
        : store(db), defaults(o), commission(c), claim(cl) {}
    ~View() {
        if (font)
            DeleteObject(font);
    }
    HWND item(int id) const { return GetDlgItem(window, id); }
    int selected(int id) const { return static_cast<int>(SendDlgItemMessageW(window, id, CB_GETCURSEL, 0, 0)); }
    void note(const wchar_t* text) { SetWindowTextW(item(message), i18n::tr(text)); }
    int px(int v) const { return MulDiv(v, dpi, 96); }
    bool add(int id, const wchar_t* cls, const wchar_t* name, DWORD style, DWORD ex = 0) {
        return CreateWindowExW(ex, cls, i18n::tr(name), WS_CHILD | WS_VISIBLE | style, 0, 0, 1, 1, window,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr),
                               nullptr) != nullptr;
    }
    bool combo(int id) { return add(id, L"COMBOBOX", L"", WS_VSCROLL | WS_TABSTOP | CBS_DROPDOWNLIST); }
    void entry(int id, const std::wstring& text) {
        const auto* label=id==accountCombo ? text.c_str() : i18n::tr(text.c_str());
        SendDlgItemMessageW(window, id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
    }
    void redrawFont() {
        NONCLIENTMETRICSW m{};
        m.cbSize = sizeof(m);
        if (!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(m), &m, 0, dpi))
            return;
        auto next = CreateFontIndirectW(&m.lfMessageFont);
        if (!next)
            return;
        for (HWND c = GetWindow(window, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT))
            SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(next), TRUE);
        if (font)
            DeleteObject(font);
        font = next;
    }
    std::wstring id() const {
        const int i = selected(accountCombo);
        return i < 0 || i >= static_cast<int>(ids.size()) ? std::wstring{} : ids[i];
    }
    const Account* account() const {
        const auto key = id();
        for (const auto& a : store.accounts())
            if (a.id == key)
                return &a;
        return nullptr;
    }
    std::vector<Row> rows(int group) const {
        switch (group) {
        case 0:
            return {{L"家园每日", &AccountOverrides::home, defaults.home},
                    {L"委托每日", &AccountOverrides::commission, defaults.commission},
                    {L"每日收菜", &AccountOverrides::claim, defaults.claim}};
        case 1:
            return {{L"选择委托", nullptr, false, true},
                    {L"使用游戏内自动战斗", &AccountOverrides::gameAuto, commission.gameAuto}};
        case 2:
            return {{L"删除已读邮件", &AccountOverrides::deleteReadMail, claim.deleteReadMail}};
        default:
            return {};
        }
    }
    void choices() {
        const auto* a = account();
        previousGroup = selected(taskCombo);
        previousAccount = id();
        dirty = false;
        const auto fields = rows(previousGroup);
        SetWindowTextW(item(sectionLabel),
                       i18n::tr(fields.empty() ? L"此任务沿用全局设置。" : L"勾选需要为本账号覆盖的设置"));
        for (int i = 0; i < 3; ++i) {
            const bool show = i < static_cast<int>(fields.size());
            ShowWindow(item(flags + i), show ? SW_SHOW : SW_HIDE);
            ShowWindow(item(values + i), show ? SW_SHOW : SW_HIDE);
            if (!show)
                continue;
            const auto& row = fields[i];
            const int ci = values + i;
            SetWindowTextW(item(flags + i), i18n::tr(row.label));
            SendDlgItemMessageW(window, ci, CB_RESETCONTENT, 0, 0);
            bool override = false;
            int sel = 0;
            if (row.stage) {
                override = a && a->overrides.stage.has_value();
                const auto& name = override ? *a->overrides.stage : commission.stage;
                int j = 0;
                for (const auto& stage : commissionStages) {
                    entry(ci, stage.name);
                    if (stage.name == name)
                        sel = j;
                    ++j;
                }
            } else {
                entry(ci, L"关闭");
                entry(ci, L"开启");
                const auto value = a ? a->overrides.*row.flag : std::optional<bool>{};
                override = value.has_value();
                sel = value.value_or(row.inherited) ? 1 : 0;
            }
            SendDlgItemMessageW(window, ci, CB_SETCURSEL, sel, 0);
            SendDlgItemMessageW(window, flags + i, BM_SETCHECK, override ? BST_CHECKED : BST_UNCHECKED, 0);
            EnableWindow(item(flags + i), a != nullptr);
            EnableWindow(item(ci), a && override);
        }
        for (int id : {taskSave, taskReset, allSave, allReset})
            EnableWindow(item(id), a && (!fields.empty() || id == allReset));
    }
    void refresh(bool resetText) {
        const auto key = id();
        ids.clear();
        SendDlgItemMessageW(window, accountCombo, CB_RESETCONTENT, 0, 0);
        if (resetText) {
            std::wstring text;
            for (auto c : store.listText()) {
                if (c == L'\n')
                    text += L'\r';
                text += c;
            }
            SetWindowTextW(item(listEdit), text.c_str());
        }
        auto push = [&](const Account& a, bool listed) {
            if (std::find(ids.begin(), ids.end(), a.id) != ids.end())
                return;
            ids.push_back(a.id);
            entry(accountCombo, a.username + (listed ? L"" : i18n::tr(L"（已有覆盖）")));
        };
        for (const auto& a : store.ordered())
            push(a, true);
        for (const auto& a : store.accounts())
            push(a, false);
        auto it = std::find(ids.begin(), ids.end(), key);
        if (!ids.empty())
            SendDlgItemMessageW(window, accountCombo, CB_SETCURSEL, it == ids.end() ? 0 : it - ids.begin(), 0);
        EnableWindow(item(accountCombo), !ids.empty());
        // A separate operation can merge new accounts while this editor is open.
        // Keep the current account's unsaved override controls intact.
        if(!dirty || previousAccount!=id())choices();
    }
    bool init() {
        dpi = GetDpiForWindow(window);
        if (!add(listCaption, L"STATIC", L"账号列表（每行一个）", SS_CENTERIMAGE) ||
            !add(listEdit, L"EDIT", L"", WS_TABSTOP | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL,
                 WS_EX_CLIENTEDGE) ||
            !add(listSave, L"BUTTON", L"保存列表", WS_TABSTOP) ||
            !add(accountCaption, L"STATIC", L"账号", SS_CENTERIMAGE) || !combo(accountCombo) ||
            !add(taskCaption, L"STATIC", L"任务", SS_CENTERIMAGE) || !combo(taskCombo) ||
            !add(sectionLabel, L"STATIC", L"", SS_CENTERIMAGE) ||
            !add(taskSave, L"BUTTON", L"保存本任务", WS_TABSTOP) ||
            !add(taskReset, L"BUTTON", L"本任务继承", WS_TABSTOP) ||
            !add(allSave, L"BUTTON", L"保存本任务快照", WS_TABSTOP) ||
            !add(allReset, L"BUTTON", L"清空账号覆盖", WS_TABSTOP) ||
            !add(message, L"STATIC", L"", SS_CENTERIMAGE))
            return false;
        for (int i = 0; i < 3; ++i)
            if (!add(flags + i, L"BUTTON", L"", WS_TABSTOP | BS_AUTOCHECKBOX) || !combo(values + i))
                return false;
        for (auto name : {L"一键日常", L"委托每日", L"每日收菜", L"家园每日"})
            entry(taskCombo, name);
        SendDlgItemMessageW(window, taskCombo, CB_SETCURSEL, 0, 0);
        redrawFont();
        if (!store.load())
            note(store.error().c_str());
        refresh(true);
        return true;
    }
    void layout() {
        RECT r{};
        GetClientRect(window, &r);
        const int w = MulDiv(r.right, 96, dpi), h = MulDiv(r.bottom, 96, dpi), pad = 14;
        auto place = [&](int id, int x, int y, int width, int height) {
            MoveWindow(item(id), px(x), px(y), std::max(1, px(width)), std::max(1, px(height)), TRUE);
        };
        const int listHeight = std::clamp(h - 302, 50, 140);
        const int listButton=std::min(w/2,i18n::captionWidth(item(listSave),80,18));
        place(listCaption, pad, 7, w-2*pad-listButton-8, 23);
        place(listSave, w - pad - listButton, 6, listButton, 25);
        place(listEdit, pad, 37, w - 2 * pad, listHeight);
        const int y = listHeight + 50, halfw = (w - 2 * pad - 10) / 2;
        place(accountCaption, pad, y, halfw, 22);
        place(taskCaption, pad + halfw + 10, y, halfw, 22);
        place(accountCombo, pad, y + 24, halfw, 250);
        place(taskCombo, pad + halfw + 10, y + 24, halfw, 150);
        place(sectionLabel, pad, y + 60, w - 2 * pad, 23);
        for (int i = 0; i < 3; ++i) {
            place(flags + i, pad + 3, y + 89 + i * 31, halfw, 25);
            place(values + i, pad + halfw + 10, y + 89 + i * 31, halfw, 240);
        }
        const int actionW = (w - 2 * pad - 18) / 4;
        for (int id = taskSave; id <= allReset; ++id)
            place(id, pad + (id - taskSave) * (actionW + 6), h - 66, actionW, 26);
        place(message, pad, h - 33, w - 2 * pad, 24);
    }
    void saveList() {
        if (dirty && !savePrevious(taskSave))
            return;
        const int n = GetWindowTextLengthW(item(listEdit));
        std::wstring text(n + 1, L'\0');
        GetWindowTextW(item(listEdit), text.data(), n + 1);
        text.resize(n);
        ListChanges changes;
        if (!store.setList(text, &changes)) {
            note(store.error().c_str());
            return;
        }
        refresh(true);
        const auto result = i18n::format(L"账号列表已保存。新增 {0} 个，复用 {1} 个。",
                                         {std::to_wstring(changes.created),std::to_wstring(changes.reused)});
        note(result.c_str());
    }
    bool savePrevious(int command) {
        const auto key = previousAccount;
        auto selectedAccount = std::find_if(store.accounts().begin(), store.accounts().end(),
                                            [&](const Account& a) { return a.id == key; });
        if (selectedAccount == store.accounts().end())
            return false;
        auto draft = selectedAccount->overrides;
        if (command == allReset) {
            if (!store.clearOverrides(key)) {
                note(store.error().c_str());
                return false;
            }
        } else {
            const auto fields = rows(previousGroup);
            for (size_t i = 0; i < fields.size(); ++i) {
                auto& row = fields[i];
                bool checked =
                    SendDlgItemMessageW(window, flags + static_cast<int>(i), BM_GETCHECK, 0, 0) == BST_CHECKED;
                if (command == taskReset)
                    checked = false;
                if (command == allSave)
                    checked = true;
                const int selection = selected(values + static_cast<int>(i));
                if (row.stage) {
                    if (checked && selection >= 0 && selection < static_cast<int>(commissionStages.size()))
                        draft.stage = commissionStages[selection].name;
                    else
                        draft.stage.reset();
                } else {
                    if (checked)
                        draft.*row.flag = selection == 1;
                    else
                        (draft.*row.flag).reset();
                }
            }
            if (!store.setOverrides(key, draft)) {
                note(store.error().c_str());
                return false;
            }
        }
        dirty = false;
        return true;
    }
    void changeGroup() {
        if (dirty && !savePrevious(taskSave)) {
            int i = static_cast<int>(std::find(ids.begin(), ids.end(), previousAccount) - ids.begin());
            SendDlgItemMessageW(window, accountCombo, CB_SETCURSEL, i, 0);
            SendDlgItemMessageW(window, taskCombo, CB_SETCURSEL, previousGroup, 0);
            return;
        }
        choices();
    }
    void commit(int command) {
        if (savePrevious(command)) {
            refresh(false);
            note(command == allReset ? L"本账号覆盖已清空。" : L"账号设置已保存。");
        }
    }
};
std::unique_ptr<View> view;
LRESULT CALLBACK windowProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    auto* v = reinterpret_cast<View*>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        v = static_cast<View*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        v->window = w;
        SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(v));
    }
    if (!v)
        return DefWindowProcW(w, msg, wp, lp);
    switch (msg) {
    case WM_CREATE:
        return v->init() ? 0 : -1;
    case WM_SIZE:
        v->layout();
        return 0;
    case WM_DPICHANGED: {
        v->dpi = HIWORD(wp);
        v->redrawFont();
        auto* r = reinterpret_cast<RECT*>(lp);
        SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOACTIVATE | SWP_NOZORDER);
        v->layout();
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
        mm->ptMinTrackSize = {v->px(510), v->px(420)};
        return 0;
    }
    case WM_CTLCOLORSTATIC:
        SetBkMode(reinterpret_cast<HDC>(wp), TRANSPARENT);
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    case WM_COMMAND: {
        const int id = LOWORD(wp), code = HIWORD(wp);
        if (id == IDCANCEL) {
            DestroyWindow(w);
            return 0;
        }
        if ((id == accountCombo || id == taskCombo) && code == CBN_SELCHANGE)
            v->changeGroup();
        else if (id == listSave && code == BN_CLICKED)
            v->saveList();
        else if (id >= taskSave && id <= allReset && code == BN_CLICKED)
            v->commit(id);
        else if (id >= flags && id < flags + 3 && code == BN_CLICKED) {
            v->dirty = true;
            EnableWindow(v->item(values + id - flags),
                         SendDlgItemMessageW(w, id, BM_GETCHECK, 0, 0) == BST_CHECKED);
        } else if (id >= values && id < values + 3 && code == CBN_SELCHANGE)
            v->dirty = true;
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(w);
        return 0;
    case WM_NCDESTROY:
        SetWindowLongPtrW(w, GWLP_USERDATA, 0);
        view.reset();
        return DefWindowProcW(w, msg, wp, lp);
    }
    return DefWindowProcW(w, msg, wp, lp);
}
} // namespace
void refreshAccountsWindow(const DailyOptions& defaults,const CommissionOptions& commission,const ClaimOptions& claim) {
    if(!view)return;
    view->defaults=defaults;
    view->commission=commission;
    view->claim=claim;
    const bool listEdited=SendMessageW(view->item(listEdit),EM_GETMODIFY,0,0)!=0;
    view->refresh(!listEdited);
}
HWND accountsWindow() { return view ? view->window : nullptr; }
HWND showAccountsWindow(HWND owner, AccountStore& store, const DailyOptions& defaults,
                        const CommissionOptions& commission, const ClaimOptions& claim, bool editList) {
    if (view) {
        view->defaults = defaults;
        view->commission = commission;
        view->claim = claim;
        view->choices();
        ShowWindow(view->window, SW_RESTORE);
        SetForegroundWindow(view->window);
        SetFocus(view->item(editList ? listEdit : accountCombo));
        return view->window;
    }
    WNDCLASSW wc{};
    wc.lpfnWndProc = windowProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = className;
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return nullptr;
    POINT pos{};
    GetCursorPos(&pos);
    MONITORINFO monitor{sizeof(MONITORINFO), {}, {}, 0};
    GetMonitorInfoW(MonitorFromPoint(pos, MONITOR_DEFAULTTOPRIMARY), &monitor);
    const int d = owner ? GetDpiForWindow(owner) : GetDpiForSystem();
    const int w = std::min<int>(monitor.rcWork.right - monitor.rcWork.left, MulDiv(i18n::lookup?660:540, d, 96));
    const int h = std::min<int>(monitor.rcWork.bottom - monitor.rcWork.top, MulDiv(480, d, 96));
    view = std::make_unique<View>(store, defaults, commission, claim);
    HWND window = CreateWindowExW(
        WS_EX_CONTROLPARENT, className, i18n::Label(L"账号配置 · ok-ap").get(), WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        (monitor.rcWork.left + monitor.rcWork.right - w) / 2, (monitor.rcWork.top + monitor.rcWork.bottom - h) / 2,
        w, h, owner, nullptr, wc.hInstance, view.get());
    if (!window) {
        view.reset();
        return nullptr;
    }
    if (HICON hLg = static_cast<HICON>(LoadImageW(wc.hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED)))
        SendMessageW(window, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hLg));
    if (HICON hSm = static_cast<HICON>(LoadImageW(wc.hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED)))
        SendMessageW(window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hSm));
    ShowWindow(window, SW_SHOWNORMAL);
    SetForegroundWindow(window);
    SetFocus(view->item(editList ? listEdit : accountCombo));
    return window;
}
} // namespace lite::daily
