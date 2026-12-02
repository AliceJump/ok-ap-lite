#include "characters_window.h"
#include "../i18n/text.h"
#include "../i18n/layout.h"
#include "../capture.h"
#include <commctrl.h>
#include <algorithm>
#include <cwchar>
#include <map>
#include <memory>

namespace lite::combat {
namespace {
constexpr wchar_t klass[] = L"OkApCharacterLibrary";
enum Control {
    heading = 801,
    captureId,
    libraryHeading,
    listId,
    chosenId,
    bindId,
    eraseId,
    statusId,
    cardPreview = 820,
    cardChoice = 830,
    cardSave = 840
};
constexpr UINT_PTR captureTimer = 1;

std::wstring utf8(const std::string& s) {
    const int n =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (!n)
        return {};
    std::wstring result(n, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), result.data(), n);
    return result;
}
std::wstring display(const Template& entry) {
    const auto c = characterByName(entry.binding);
    if (c == Character::base && entry.binding != "BaseChar")
        return utf8(entry.binding);
    return i18n::tr(characters[static_cast<size_t>(c)].display);
}
struct Snapshot final : Reader {
    static constexpr Rect area{1768, 215, 111, 206};
    std::vector<unsigned> pixels;
    Image read(Rect r) override {
        if (r.x < area.x || r.y < area.y || r.x + r.w > area.x + area.w || r.y + r.h > area.y + area.h)
            return {};
        return {pixels.data() + (r.y - area.y) * area.w + r.x - area.x, area.w, r};
    }
    bool take(ScreenReader& source) {
        const auto img = source.read(area);
        if (!img || !source.stillCurrent())
            return false;
        pixels.resize(area.w * area.h);
        for (int y = 0; y < area.h; ++y)
            std::copy_n(img.pixels + y * img.stride, area.w, pixels.data() + y * area.w);
        return source.stillCurrent();
    }
};
struct Manager {
    CharacterLibrary& lib;
    HWND owner{}, gameHint{}, hwnd{}, target{};
    HFONT font{};
    UINT dpi = 96;
    bool capturing{};
    ULONGLONG started{}, firstForeground{};
    std::array<std::string, 3> slots;
    std::array<std::optional<Portrait>, 3> portraits;
    std::array<double, 3> confidence{};
    std::map<std::string, Character> drafts;

    Manager(CharacterLibrary& l, HWND o, HWND hint) : lib(l), owner(o), gameHint(hint) {}
    ~Manager() {
        if (font)
            DeleteObject(font);
    }
    int px(int v) const { return MulDiv(v, dpi, 96); }
    HWND child(int id) const { return GetDlgItem(hwnd, id); }
    int item(int id, UINT message) const { return static_cast<int>(SendDlgItemMessageW(hwnd, id, message, 0, 0)); }
    void status(const wchar_t* value) { SetWindowTextW(child(statusId), i18n::tr(value)); }
    bool add(int id, const wchar_t* type, const wchar_t* label, DWORD style, DWORD ex = 0) {
        return CreateWindowExW(ex, type, i18n::tr(label), WS_CHILD | WS_VISIBLE | style, 0, 0, 1, 1, hwnd,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr),
                               nullptr) != nullptr;
    }
    bool combo(int id) {
        if (!add(id, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL))
            return false;
        for (const auto& c : characters)
            SendDlgItemMessageW(hwnd, id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(i18n::tr(c.display)));
        return true;
    }
    void setFont() {
        NONCLIENTMETRICSW m{};
        m.cbSize = sizeof(m);
        if (!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(m), &m, 0, dpi))
            return;
        auto next = CreateFontIndirectW(&m.lfMessageFont);
        if (!next)
            return;
        for (HWND c = GetWindow(hwnd, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT))
            SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(next), TRUE);
        if (font)
            DeleteObject(font);
        font = next;
        SendDlgItemMessageW(hwnd, listId, LB_SETITEMHEIGHT, 0, px(48));
    }
    bool init() {
        dpi = GetDpiForWindow(hwnd);
        if (!add(heading, L"STATIC", L"当前队伍", SS_CENTERIMAGE) ||
            !add(captureId, L"BUTTON", L"截取队伍头像", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(libraryHeading, L"STATIC", L"全部头像模板", SS_CENTERIMAGE) ||
            !add(listId, L"LISTBOX", L"",
                 WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS,
                 WS_EX_CLIENTEDGE) ||
            !combo(chosenId) || !add(bindId, L"BUTTON", L"保存绑定", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(eraseId, L"BUTTON", L"删除模板", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(statusId, L"STATIC", L"", SS_LEFT | SS_CENTERIMAGE))
            return false;
        for (int i = 0; i < 3; ++i)
            if (!add(cardPreview + i, L"STATIC", L"", SS_OWNERDRAW) || !combo(cardChoice + i) ||
                !add(cardSave + i, L"BUTTON", L"保存", WS_TABSTOP | BS_PUSHBUTTON))
                return false;
        setFont();
        if (!lib.reload())
            status(L"读取头像库失败，请检查配置文件。");
        if (const auto* recent = lib.recent())
            for (int i = 0; i < 3; ++i) {
                slots[i] = (*recent)[i].id;
                confidence[i] = (*recent)[i].similarity;
                portraits[i] = (*recent)[i].image;
            }
        refresh();
        return true;
    }
    void layout() const {
        RECT rect{};
        GetClientRect(hwnd, &rect);
        const int W = MulDiv(rect.right, 96, dpi), H = MulDiv(rect.bottom, 96, dpi);
        constexpr int pad = 14, gap = 8;
        const int x2 = W - pad;
        auto place = [&](int id, int x, int y, int w, int h) {
            MoveWindow(child(id), px(x), px(y), std::max(1, px(w)), std::max(1, px(h)), TRUE);
        };
        int captureWidth = std::min(W / 2, 108);
        if (i18n::lookup) {
            const auto capture = child(captureId);
            int desired = i18n::captionWidth(capture, 108, 22);
            // A themed button can add margins or select a linked font for these glyphs.
            SIZE ideal{};
            if (SendMessageW(capture, BCM_GETIDEALSIZE, 0, reinterpret_cast<LPARAM>(&ideal)) && ideal.cx > 0)
                desired = std::max(desired, MulDiv(ideal.cx, 96, dpi));
            const int available = std::max(1, W - 2 * pad - gap);
            const int headingWidth = std::min(available / 2, i18n::captionWidth(child(heading), 0, 0));
            captureWidth = std::min(desired, available - headingWidth);
        }
        place(heading, pad, 8, W-2*pad-captureWidth-gap, 26);
        place(captureId, x2 - captureWidth, 8, captureWidth, 26);
        for (int i = 0; i < 3; ++i) {
            const int x = pad + (W - 2 * pad + gap) * i / 3;
            const int right = pad + (W - 2 * pad + gap) * (i + 1) / 3 - gap;
            const int width = right - x;
            place(cardPreview + i, x, 40, width, 49);
            const int saveWidth=std::min(width/2,i18n::captionWidth(child(cardSave+i),44,12));
            place(cardChoice + i, x, 94, width - saveWidth - 4, 270);
            place(cardSave + i, right - saveWidth, 93, saveWidth, 25);
        }
        place(libraryHeading, pad, 129, W-2*pad, 23);
        place(listId, pad, 156, W - 2 * pad, H - 232);
        const int bindWidth=std::min(W/3,i18n::captionWidth(child(bindId),74,16));
        const int eraseWidth=std::min(W/3,i18n::captionWidth(child(eraseId),74,16));
        place(chosenId, pad, H - 64, W - 2 * pad - bindWidth - eraseWidth - 2*gap, 270);
        place(bindId, x2 - eraseWidth-gap-bindWidth, H - 65, bindWidth, 26);
        place(eraseId, x2 - eraseWidth, H - 65, eraseWidth, 26);
        place(statusId, pad, H - 31, W - 2 * pad, 23);
    }
    int find(const std::string& id) const {
        const auto& es = lib.entries();
        auto it = std::find_if(es.begin(), es.end(), [&](const auto& e) { return e.id == id; });
        return it == es.end() ? -1 : static_cast<int>(it - es.begin());
    }
    std::string selected() const {
        const int i = item(listId, LB_GETCURSEL);
        if (i < 0)
            return {};
        // IDs stored as strings in the list remain valid when the model is reloaded.
        if (SendDlgItemMessageW(hwnd, listId, LB_GETTEXTLEN, i, 0) != 36)
            return {};
        wchar_t key[37]{};
        if (SendDlgItemMessageW(hwnd, listId, LB_GETTEXT, i, reinterpret_cast<LPARAM>(key)) != 36)
            return {};
        return std::string(key, key + 36);
    }
    void choice(int comboId, int save, const std::string& id) {
        const int idx = find(id);
        const bool enabled = !capturing && idx >= 0;
        const auto d = drafts.find(id);
        const auto selectedChar = d != drafts.end() ? d->second
                                  : idx >= 0        ? characterByName(lib.entries()[idx].binding)
                                                    : Character::base;
        SendDlgItemMessageW(hwnd, comboId, CB_SETCURSEL, static_cast<WPARAM>(selectedChar), 0);
        EnableWindow(child(comboId), enabled);
        EnableWindow(child(save), enabled && d != drafts.end());
    }
    void refresh(std::string select = {}) {
        if (select.empty())
            select = selected();
        auto list = child(listId);
        const int before = item(listId, LB_GETCURSEL), scroll = item(listId, LB_GETTOPINDEX);
        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        SendMessageW(list, LB_RESETCONTENT, 0, 0);
        for (const auto& entry : lib.entries()) {
            const auto label = utf8(entry.id);
            SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        const int count = static_cast<int>(lib.entries().size()), idx = find(select);
        if (count) {
            SendMessageW(list, LB_SETCURSEL, idx < 0 ? std::clamp(before, 0, count - 1) : idx, 0);
            SendMessageW(list, LB_SETTOPINDEX, std::clamp(scroll, 0, count - 1), 0);
        }
        SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(list, nullptr, TRUE);
        updateChoices();
    }
    void updateChoices() {
        for (int i = 0; i < 3; ++i) {
            choice(cardChoice + i, cardSave + i, slots[i]);
            InvalidateRect(child(cardPreview + i), nullptr, TRUE);
        }
        const auto id = selected();
        choice(chosenId, bindId, id);
        EnableWindow(child(eraseId), !capturing && find(id) >= 0);
        EnableWindow(child(listId), !capturing);
        EnableWindow(child(captureId), !capturing);
    }
    void edit(int comboId, const std::string& id) {
        const int value = item(comboId, CB_GETCURSEL), idx = find(id);
        if (value < 0 || value >= static_cast<int>(characters.size()) || idx < 0)
            return;
        const auto c = static_cast<Character>(value);
        if (lib.entries()[idx].binding == characters[value].name)
            drafts.erase(id);
        else
            drafts[id] = c;
        updateChoices();
    }
    void save(const std::string& id) {
        const auto d = drafts.find(id);
        if (d == drafts.end())
            return;
        if (!lib.bind(id, d->second)) {
            status(L"保存绑定失败，请检查头像库后重试。");
            return;
        }
        drafts.erase(id);
        status(L"角色绑定已保存。");
        refresh(id);
    }
    void erase() {
        const auto id = selected();
        if (find(id) < 0)
            return;
        if (!lib.erase(id)) {
            status(L"删除模板失败，请检查头像库后重试。");
            return;
        }
        drafts.erase(id);
        for (auto& slot : slots)
            if (slot == id)
                slot.clear();
        status(L"头像模板已删除。");
        refresh();
    }
    void draw(const DRAWITEMSTRUCT& d) const {
        const bool list = d.CtlID == listId;
        if (!list && (d.CtlID < cardPreview || d.CtlID >= cardPreview + 3))
            return;
        const int index = list ? static_cast<int>(d.itemID) : find(slots[d.CtlID - cardPreview]);
        const auto& entries = lib.entries();
        const Template* entry = index >= 0 && index < static_cast<int>(entries.size()) ? &entries[index] : nullptr;
        const bool highlight = list && (d.itemState & ODS_SELECTED);
        FillRect(d.hDC, &d.rcItem, GetSysColorBrush(highlight ? COLOR_HIGHLIGHT : COLOR_WINDOW));
        SetBkMode(d.hDC, TRANSPARENT);
        SetTextColor(d.hDC, GetSysColor(highlight ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT));
        const int size = px(list ? 38 : 44), left = d.rcItem.left + px(4),
                  top = (d.rcItem.top + d.rcItem.bottom - size) / 2;
        const Portrait* portrait = entry && entry->image ? &*entry->image : nullptr;
        if (!list) {
            const auto& live = portraits[d.CtlID - cardPreview];
            if (live)
                portrait = &*live;
        }
        if (portrait) {
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = 56;
            info.bmiHeader.biHeight = -56;
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            info.bmiHeader.biCompression = BI_RGB;
            const int mode = SetStretchBltMode(d.hDC, HALFTONE);
            SetBrushOrgEx(d.hDC, 0, 0, nullptr);
            StretchDIBits(d.hDC, left, top, size, size, 0, 0, 56, 56, portrait->pixels.data(), &info,
                          DIB_RGB_COLORS, SRCCOPY);
            SetStretchBltMode(d.hDC, mode);
        }
        RECT label{left + size + px(8), d.rcItem.top + px(2), d.rcItem.right - px(4),
                   (d.rcItem.bottom + d.rcItem.top) / 2};
        RECT sub = label;
        sub.top = label.bottom;
        sub.bottom = d.rcItem.bottom - px(2);
        const bool clip = label.right > label.left;
        if (list && entry && clip) {
            const auto title = display(*entry);
            DrawTextW(d.hDC, title.c_str(), -1, &label,
                      DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
            const auto key = utf8(entry->id) + L".png";
            DrawTextW(d.hDC, key.c_str(), -1, &sub, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        } else if (!list && clip) {
            const int slot = d.CtlID - cardPreview;
            const auto title = i18n::tr(L"槽位 ") + std::to_wstring(slot + 1);
            DrawTextW(d.hDC, title.c_str(), -1, &label, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            if (entry) {
                wchar_t text[48]{};
                std::swprintf(text, 48, i18n::tr(L"置信度 %.0f%%"),
                              characterByName(entry->binding) == Character::base ? 0 : confidence[slot] * 100);
                DrawTextW(d.hDC, text, -1, &sub, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
            }
        }
        if ((d.itemState & ODS_FOCUS) != 0)
            DrawFocusRect(d.hDC, &d.rcItem);
    }
    static BOOL CALLBACK findGame(HWND w, LPARAM l) {
        if (isGameWindow(w)) {
            auto& found = *reinterpret_cast<std::pair<HWND, int>*>(l);
            found.first = w;
            ++found.second;
        }
        return TRUE;
    }
    void notifyCapture() {
        if (owner && IsWindow(owner))
            SendMessageW(owner, kCharacterCaptureChanged, 0, 0);
    }
    void begin() {
        if (capturing)
            return;
        target = isGameWindow(gameHint) ? gameHint : nullptr;
        if (!target) {
            std::pair<HWND, int> found{};
            EnumDesktopWindows(GetThreadDesktop(GetCurrentThreadId()), findGame, reinterpret_cast<LPARAM>(&found));
            if (found.second != 1) {
                status(found.second ? L"请先切到要截图的游戏，再重新打开角色管理。"
                                    : L"请先打开游戏并显示队伍头像。");
                return;
            }
            target = found.first;
        }
        capturing = true;
        started = GetTickCount64();
        firstForeground = 0;
        status(L"正在截取队伍头像…");
        updateChoices();
        notifyCapture();
        if (!SetTimer(hwnd, captureTimer, 60, nullptr)) {
            finish(L"无法启动截图。");
            return;
        }
        SetForegroundWindow(target);
    }
    void finish(const wchar_t* message) {
        const HWND game = target;
        target = nullptr;
        KillTimer(hwnd, captureTimer);
        if (GetForegroundWindow() == game)
            SetForegroundWindow(hwnd);
        capturing = false;
        updateChoices();
        status(message);
        notifyCapture();
    }
    void poll() {
        if (!capturing)
            return;
        const auto now = GetTickCount64();
        const HWND active = GetForegroundWindow();
        if (!isGameWindow(target) || now - started > 2200 || (active && active != target && active != hwnd)) {
            finish(L"截图已取消，请在游戏显示队伍头像时重试。");
            return;
        }
        if (active != target) {
            firstForeground = 0;
            return;
        }
        if (!firstForeground) {
            firstForeground = now;
            return;
        }
        if (now - firstForeground < 120)
            return;
        ScreenReader screen;
        Snapshot snapshot;
        const auto bind = screen.bind(target);
        if (bind == BindResult::ready) {
            const auto bounds = screen.screenRect(Snapshot::area);
            for (int row = 0; row < 3; ++row)
                for (int col = 0; col < 3; ++col) {
                    const POINT p{bounds.left + (bounds.right - bounds.left - 1) * col / 2,
                                  bounds.top + (bounds.bottom - bounds.top - 1) * row / 2};
                    if (GetAncestor(WindowFromPoint(p), GA_ROOT) != target) {
                        finish(L"队伍头像被其他窗口遮挡，请移开后重试。");
                        return;
                    }
                }
        }
        if (bind != BindResult::ready || !snapshot.take(screen)) {
            finish(bind == BindResult::wrongAspectRatio ? L"请将游戏设置为 16:9 后重试。"
                                                        : L"游戏画面已切换，请重试。");
            return;
        }
        // Release the display DC and restore focus before PNG encoding/matching.
        screen.release();
        if (GetForegroundWindow() == target)
            SetForegroundWindow(hwnd);
        Team team;
        if (!lib.capture(snapshot, team)) {
            finish(L"保存队伍头像失败，请检查头像库后重试。");
            return;
        }
        bool seen = false;
        for (int i = 0; i < 3; ++i) {
            const auto& t = team[i];
            slots[i] = t.index >= 0 ? lib.entries()[t.index].id : std::string{};
            confidence[i] = t.similarity;
            seen |= t.index >= 0;
            portraits[i] = (*lib.recent())[i].image;
        }
        refresh();
        finish(seen ? L"队伍头像已更新。" : L"请在游戏中显示队伍头像后再截图。");
    }
};
std::unique_ptr<Manager> current;
LRESULT CALLBACK winProc(HWND w, UINT message, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<Manager*>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        self = static_cast<Manager*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->hwnd = w;
        SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self)
        return DefWindowProcW(w, message, wp, lp);
    switch (message) {
    case WM_CREATE:
        return self->init() ? 0 : -1;
    case WM_SIZE:
        self->layout();
        return 0;
    case WM_DPICHANGED: {
        self->dpi = HIWORD(wp);
        self->setFont();
        auto* box = reinterpret_cast<RECT*>(lp);
        SetWindowPos(w, nullptr, box->left, box->top, box->right - box->left, box->bottom - box->top,
                     SWP_NOACTIVATE | SWP_NOZORDER);
        self->layout();
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lp);
        info->ptMinTrackSize = {self->px(460), self->px(350)};
        return 0;
    }
    case WM_MEASUREITEM: {
        auto* d = reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
        if (d->CtlID == listId) {
            d->itemHeight = self->px(48);
            return TRUE;
        }
        break;
    }
    case WM_DRAWITEM:
        self->draw(*reinterpret_cast<DRAWITEMSTRUCT*>(lp));
        return TRUE;
    case WM_CTLCOLORSTATIC:
        SetBkMode(reinterpret_cast<HDC>(wp), TRANSPARENT);
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    case WM_COMMAND: {
        const int id = LOWORD(wp), event = HIWORD(wp);
        if (id == IDCANCEL) {
            DestroyWindow(w);
            return 0;
        }
        if (id == listId && event == LBN_SELCHANGE)
            self->updateChoices();
        else if (id == chosenId && event == CBN_SELCHANGE)
            self->edit(id, self->selected());
        else if (id >= cardChoice && id < cardChoice + 3 && event == CBN_SELCHANGE)
            self->edit(id, self->slots[id - cardChoice]);
        else if (id == captureId && event == BN_CLICKED)
            self->begin();
        else if (id == bindId && event == BN_CLICKED)
            self->save(self->selected());
        else if (id == eraseId && event == BN_CLICKED)
            self->erase();
        else if (id >= cardSave && id < cardSave + 3 && event == BN_CLICKED)
            self->save(self->slots[id - cardSave]);
        return 0;
    }
    case WM_TIMER:
        if (wp == captureTimer) {
            self->poll();
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(w);
        return 0;
    case WM_NCDESTROY: {
        const bool wasCapturing = self->capturing;
        const HWND owner = self->owner;
        SetWindowLongPtrW(w, GWLP_USERDATA, 0);
        const auto result = DefWindowProcW(w, message, wp, lp);
        current.reset();
        if (wasCapturing && IsWindow(owner))
            SendMessageW(owner, kCharacterCaptureChanged, 0, 0);
        return result;
    }
    }
    return DefWindowProcW(w, message, wp, lp);
}
} // namespace
HWND charactersWindow() { return current ? current->hwnd : nullptr; }
void refreshCharactersWindow() { if(current)current->refresh(); }
bool charactersCapturing() { return current && current->capturing; }
HWND showCharactersWindow(HWND owner, CharacterLibrary& library, HWND gameHint) {
    if (current) {
        if (isGameWindow(gameHint))
            current->gameHint = gameHint;
        ShowWindow(current->hwnd, SW_RESTORE);
        SetForegroundWindow(current->hwnd);
        return current->hwnd;
    }
    WNDCLASSW wc{};
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = winProc;
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    wc.lpszClassName = klass;
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return nullptr;
    POINT pt{};
    GetCursorPos(&pt);
    MONITORINFO mon{sizeof(MONITORINFO), {}, {}, 0};
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY), &mon);
    const UINT dpi = owner ? GetDpiForWindow(owner) : GetDpiForSystem();
    const int width = std::min<int>(mon.rcWork.right - mon.rcWork.left, MulDiv(620, dpi, 96)),
              height = std::min<int>(mon.rcWork.bottom - mon.rcWork.top, MulDiv(482, dpi, 96));
    current = std::make_unique<Manager>(library, owner, gameHint);
    HWND w = CreateWindowExW(
        WS_EX_CONTROLPARENT, klass, i18n::Label(L"角色管理 · ok-ap").get(), WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        (mon.rcWork.left + mon.rcWork.right - width) / 2, (mon.rcWork.top + mon.rcWork.bottom - height) / 2, width,
        height, owner, nullptr, wc.hInstance, current.get());
    if (!w) {
        current.reset();
        return nullptr;
    }
    ShowWindow(w, SW_SHOWNORMAL);
    SetForegroundWindow(w);
    SetFocus(GetDlgItem(w, captureId));
    return w;
}
} // namespace lite::combat
