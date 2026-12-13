#include "key_mapping_window.h"
#include "i18n/text.h"
#include "menu_surface.h"
#include "tray_panel.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace lite {
namespace {

constexpr wchar_t kClassName[] = L"OkApKeyMappingWindow";

struct RowItem {
    std::string source;
    std::string target;
    bool persisted{};
};

struct HitZone {
    enum class Kind { none, sourceBtn, targetBtn, deleteBtn, addBtn, resetBtn };
    Kind kind{Kind::none};
    int row{-1};
    RECT rect{};
};

bool ptInRect(const RECT& r, int x, int y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

struct EditorState {
    KeyMapping& mapping;
    HWND hwnd{};
    HWND owner{};
    UINT dpi{96};
    HFONT font{};
    HFONT boldFont{};
    HFONT smallFont{};
    std::vector<RowItem> rows;
    int listeningRow{-1};
    bool listeningTarget{};
    int scrollY{};
    int contentHeight{};
    HitZone hover{};
    std::wstring errorText;
    std::vector<HitZone> zones;

    EditorState(KeyMapping& m, HWND o) : mapping(m), owner(o) { reloadRows(); }
    ~EditorState() { destroyFonts(); }

    int px(int v) const { return MulDiv(v, static_cast<int>(dpi), 96); }

    void destroyFonts() {
        if (font) DeleteObject(font);
        if (boldFont) DeleteObject(boldFont);
        if (smallFont) DeleteObject(smallFont);
        font = boldFont = smallFont = nullptr;
    }

    void rebuildFonts() {
        destroyFonts();
        LOGFONTW lf = trayMenuFont(static_cast<int>(dpi));
        font = CreateFontIndirectW(&lf);
        LOGFONTW bf = lf;
        bf.lfWeight = FW_SEMIBOLD;
        boldFont = CreateFontIndirectW(&bf);
        LOGFONTW sf = lf;
        sf.lfHeight = -MulDiv(10, static_cast<int>(dpi), 96);
        smallFont = CreateFontIndirectW(&sf);
    }

    void reloadRows() {
        rows.clear();
        for (const auto& b : mapping.bindings())
            rows.push_back({b.source, b.target, true});
        listeningRow = -1;
        listeningTarget = false;
    }

    bool hasIncompleteRow() const {
        for (const auto& r : rows)
            if (r.source.empty() || r.target.empty())
                return true;
        return false;
    }

    bool saveAll() {
        std::vector<KeyBinding> out;
        for (const auto& r : rows) {
            if (!r.source.empty() && !r.target.empty())
                out.push_back({r.source, r.target});
        }
        if (!mapping.save(out)) {
            errorText = i18n::tr(L"无法保存按键映射。");
            return false;
        }
        for (auto& r : rows)
            r.persisted = !r.source.empty() && !r.target.empty();
        errorText.clear();
        return true;
    }

    void startAddRow() {
        if (hasIncompleteRow())
            return;
        errorText.clear();
        rows.push_back({"", "", false});
        listeningRow = static_cast<int>(rows.size()) - 1;
        listeningTarget = false;
        ensureRowVisible(listeningRow);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void deleteRow(int idx) {
        if (idx < 0 || idx >= static_cast<int>(rows.size()))
            return;
        const bool wasPersisted = rows[idx].persisted;
        auto backup = rows;
        rows.erase(rows.begin() + idx);
        if (listeningRow == idx)
            listeningRow = -1;
        else if (listeningRow > idx)
            --listeningRow;
        if (wasPersisted && !saveAll()) {
            rows = std::move(backup);
        } else {
            errorText.clear();
        }
        clampScroll();
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void resetAll() {
        if (rows.empty())
            return;
        auto backup = rows;
        rows.clear();
        listeningRow = -1;
        if (!saveAll())
            rows = std::move(backup);
        clampScroll();
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void handleCapturedKey(const std::optional<std::string>& key) {
        if (listeningRow < 0 || listeningRow >= static_cast<int>(rows.size()))
            return;
        if (!key || key->empty()) {
            errorText = i18n::tr(L"暂不支持这个键，请按其他键。");
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }
        auto& row = rows[listeningRow];
        const std::string newSource = listeningTarget ? row.source : *key;
        const std::string newTarget = listeningTarget ? *key : row.target;

        for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
            if (i == listeningRow)
                continue;
            if (!newSource.empty() && rows[i].source == newSource) {
                errorText = i18n::tr(L"这个程序按键已有映射，请修改对应行。");
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
        }
        if (!newSource.empty() && newSource == newTarget) {
            errorText = i18n::tr(L"请按不同的键。要恢复默认按键，请删除这一行。");
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }

        const std::string prevSource = row.source;
        const std::string prevTarget = row.target;
        row.source = newSource;
        row.target = newTarget;

        if (!row.source.empty() && !row.target.empty()) {
            if (!saveAll()) {
                row.source = prevSource;
                row.target = prevTarget;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            listeningRow = -1;
            listeningTarget = false;
        } else {
            errorText.clear();
            listeningTarget = !row.source.empty();
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void clampScroll() {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const int viewH = std::max(0, static_cast<int>(rc.bottom - rc.top) - px(152));
        const int maxScroll = std::max(0, contentHeight - viewH);
        scrollY = std::clamp(scrollY, 0, maxScroll);
    }

    void ensureRowVisible(int row) {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const int rowStride = px(38);
        const int top = row * rowStride;
        const int bottom = top + rowStride;
        const int viewH = std::max(1, static_cast<int>(rc.bottom - rc.top) - px(152));
        if (top < scrollY)
            scrollY = top;
        else if (bottom > scrollY + viewH)
            scrollY = bottom - viewH;
        clampScroll();
    }

    void fillRoundRect(HDC dc, const RECT& r, int radius, COLORREF fill, COLORREF border) {
        HBRUSH br = CreateSolidBrush(fill);
        HPEN pen = CreatePen(PS_SOLID, 1, border);
        HGDIOBJ oldBr = SelectObject(dc, br);
        HGDIOBJ oldPen = SelectObject(dc, pen);
        RoundRect(dc, r.left, r.top, r.right, r.bottom, radius, radius);
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBr);
        DeleteObject(pen);
        DeleteObject(br);
    }

    void paint() {
        PAINTSTRUCT ps{};
        HDC screen = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const int w = rc.right - rc.left, h = rc.bottom - rc.top;
        if (w <= 0 || h <= 0) {
            EndPaint(hwnd, &ps);
            return;
        }

        HDC dc = CreateCompatibleDC(screen);
        HBITMAP bmp = CreateCompatibleBitmap(screen, w, h);
        HGDIOBJ oldBmp = SelectObject(dc, bmp);

        auto pal = menu::palette();
        if (pal.accent == CLR_INVALID) pal.accent = RGB(78, 152, 245);
        if (pal.error == CLR_INVALID) pal.error = RGB(235, 92, 92);
        HBRUSH bg = CreateSolidBrush(pal.surface);
        FillRect(dc, &rc, bg);
        DeleteObject(bg);
        SetBkMode(dc, TRANSPARENT);

        zones.clear();
        const int pad = px(16);
        int y = pad;

        // Title
        SelectObject(dc, boldFont);
        SetTextColor(dc, pal.ink);
        RECT titleRc{pad, y, w - pad, y + px(24)};
        DrawTextW(dc, i18n::tr(L"按键映射"), -1, &titleRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        y += px(26);

        // Help description
        SelectObject(dc, smallFont);
        SetTextColor(dc, pal.muted);
        RECT helpRc{pad, y, w - pad, y + px(48)};
        DrawTextW(dc,
                  i18n::tr(L"添加映射后，依次按下程序默认键和游戏中的实际键。例如将 F 改为 G，就先按 F，再按 G。"
                           L"点击已有按键可重新录入，修改自动保存。请避开启动和停止等全局快捷键。"),
                  -1, &helpRc, DT_LEFT | DT_WORDBREAK);
        y += px(52);

        // Column headers
        const int delW = px(56);
        const int arrowW = px(28);
        const int gap = px(8);
        const int colW = std::max(px(90), (w - pad * 2 - delW - arrowW - gap * 2) / 2);
        const int leftX = pad;
        const int arrowX = leftX + colW;
        const int rightX = arrowX + arrowW;
        const int delX = rightX + colW + gap;

        SelectObject(dc, boldFont);
        SetTextColor(dc, pal.ink);
        RECT hLeft{leftX, y, leftX + colW, y + px(22)};
        RECT hRight{rightX, y, rightX + colW, y + px(22)};
        DrawTextW(dc, i18n::tr(L"程序按键"), -1, &hLeft, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        DrawTextW(dc, i18n::tr(L"实际按键"), -1, &hRight, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        y += px(26);

        // Scrollable rows area
        const int footerH = px(56);
        const int listTop = y;
        const int listBottom = std::max(listTop + px(36), h - footerH);
        const int rowH = px(32);
        const int rowStride = px(38);
        contentHeight = static_cast<int>(rows.size()) * rowStride;
        clampScroll();

        const int savedClip = SaveDC(dc);
        IntersectClipRect(dc, 0, listTop, w, listBottom);
        SelectObject(dc, font);

        if (rows.empty()) {
            RECT emptyRc{pad, listTop + px(16), w - pad, listTop + px(48)};
            SetTextColor(dc, pal.muted);
            DrawTextW(dc, i18n::tr(L"暂无自定义按键映射，当前全部使用游戏默认键位。"), -1, &emptyRc,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }

        for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
            const int ry = listTop + i * rowStride - scrollY;
            if (ry + rowH < listTop || ry > listBottom)
                continue;
            const auto& row = rows[i];

            auto drawKeyBtn = [&](const RECT& br, HitZone::Kind kind, const std::string& key, bool active) {
                const bool hovered = hover.kind == kind && hover.row == i;
                const COLORREF fill = active ? pal.accent : (hovered ? pal.hover : pal.surface);
                const COLORREF border = active ? pal.accent : pal.edge;
                fillRoundRect(dc, br, px(6), fill, border);
                SetTextColor(dc, active ? RGB(255, 255, 255) : pal.ink);
                const std::wstring text =
                    active ? i18n::tr(L"请按键...") : (key.empty() ? L"—" : displayKeyName(key));
                RECT tr = br;
                DrawTextW(dc, text.c_str(), -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                zones.push_back({kind, i, br});
            };

            RECT srcRc{leftX, ry, leftX + colW, ry + rowH};
            RECT dstRc{rightX, ry, rightX + colW, ry + rowH};
            RECT delRc{delX, ry, delX + delW, ry + rowH};

            drawKeyBtn(srcRc, HitZone::Kind::sourceBtn, row.source, listeningRow == i && !listeningTarget);

            RECT arrRc{arrowX, ry, arrowX + arrowW, ry + rowH};
            SetTextColor(dc, pal.muted);
            DrawTextW(dc, L"→", -1, &arrRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

            drawKeyBtn(dstRc, HitZone::Kind::targetBtn, row.target, listeningRow == i && listeningTarget);

            const bool delHover = hover.kind == HitZone::Kind::deleteBtn && hover.row == i;
            fillRoundRect(dc, delRc, px(6), delHover ? pal.hover : pal.surface, pal.edge);
            SetTextColor(dc, delHover ? pal.error : pal.muted);
            DrawTextW(dc, i18n::tr(L"删除"), -1, &delRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            zones.push_back({HitZone::Kind::deleteBtn, i, delRc});
        }
        RestoreDC(dc, savedClip);

        // Error line + Footer buttons
        const int footerY = listBottom + px(6);
        if (!errorText.empty()) {
            SelectObject(dc, smallFont);
            SetTextColor(dc, pal.error);
            RECT errRc{pad, footerY, w - pad, footerY + px(16)};
            DrawTextW(dc, errorText.c_str(), -1, &errRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }

        const int btnY = h - px(38);
        const int btnH = px(28);
        const int addW = px(102);
        const int resetW = px(88);
        RECT addRc{pad, btnY, pad + addW, btnY + btnH};
        RECT resetRc{pad + addW + px(10), btnY, pad + addW + px(10) + resetW, btnY + btnH};

        SelectObject(dc, boldFont);
        const bool canAdd = !hasIncompleteRow();
        const bool addHover = canAdd && hover.kind == HitZone::Kind::addBtn;
        fillRoundRect(dc, addRc, px(6), canAdd ? (addHover ? pal.hover : pal.accent) : pal.surface,
                      canAdd ? pal.accent : pal.edge);
        SetTextColor(dc, canAdd ? RGB(255, 255, 255) : pal.muted);
        DrawTextW(dc, i18n::tr(L"添加映射"), -1, &addRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if (canAdd)
            zones.push_back({HitZone::Kind::addBtn, -1, addRc});

        SelectObject(dc, font);
        const bool canReset = !rows.empty();
        const bool resetHover = canReset && hover.kind == HitZone::Kind::resetBtn;
        fillRoundRect(dc, resetRc, px(6), resetHover ? pal.hover : pal.surface, pal.edge);
        SetTextColor(dc, canReset ? pal.ink : pal.muted);
        DrawTextW(dc, i18n::tr(L"恢复默认"), -1, &resetRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if (canReset)
            zones.push_back({HitZone::Kind::resetBtn, -1, resetRc});

        BitBlt(screen, 0, 0, w, h, dc, 0, 0, SRCCOPY);
        SelectObject(dc, oldBmp);
        DeleteObject(bmp);
        DeleteDC(dc);
        EndPaint(hwnd, &ps);
    }

    HitZone hitTest(int x, int y) const {
        for (const auto& z : zones)
            if (ptInRect(z.rect, x, y))
                return z;
        return {};
    }
};

HWND gWindow{};

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<EditorState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        self = static_cast<EditorState*>(cs->lpCreateParams);
        self->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    if (!self)
        return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_CREATE:
        self->dpi = GetDpiForWindow(hwnd);
        if (!self->dpi)
            self->dpi = 96;
        self->rebuildFonts();
        return 0;
    case WM_DPICHANGED:
        self->dpi = HIWORD(wp);
        self->rebuildFonts();
        if (const auto* suggested = reinterpret_cast<const RECT*>(lp)) {
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                         suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        self->paint();
        return 0;
    case WM_MOUSEMOVE: {
        const auto z = self->hitTest(static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)));
        if (z.kind != self->hover.kind || z.row != self->hover.row) {
            self->hover = z;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONDOWN: {
        SetFocus(hwnd);
        const auto z = self->hitTest(static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)));
        if (z.kind == HitZone::Kind::addBtn) {
            self->startAddRow();
        } else if (z.kind == HitZone::Kind::resetBtn) {
            self->resetAll();
        } else if (z.kind == HitZone::Kind::deleteBtn) {
            self->deleteRow(z.row);
        } else if (z.kind == HitZone::Kind::sourceBtn || z.kind == HitZone::Kind::targetBtn) {
            const bool wantTarget = z.kind == HitZone::Kind::targetBtn;
            if (self->listeningRow == z.row && self->listeningTarget == wantTarget) {
                self->listeningRow = -1;
            } else {
                self->listeningRow = z.row;
                self->listeningTarget = wantTarget;
                self->errorText.clear();
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (self->listeningRow >= 0) {
            self->listeningRow = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        self->scrollY -= delta / 3;
        self->clampScroll();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        // Ignore auto-repeat while capturing a single physical key.
        if ((lp & 0x40000000L) != 0 && self->listeningRow >= 0)
            return 0;
        if (self->listeningRow >= 0) {
            self->handleCapturedKey(captureKeyFromMessage(wp, lp));
            return 0;
        }
        if (wp == VK_ESCAPE) {
            DestroyWindow(hwnd);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_KILLFOCUS:
        if (self->listeningRow >= 0) {
            self->listeningRow = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_DESTROY:
        if (gWindow == hwnd)
            gWindow = nullptr;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        delete self;
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

bool ensureClassRegistered() {
    static bool registered = false;
    if (registered)
        return true;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hIcon = static_cast<HICON>(LoadImageW(wc.hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED));
    wc.hIconSm = static_cast<HICON>(LoadImageW(wc.hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClassName;
    registered = RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    return registered;
}

} // namespace

HWND showKeyMappingWindow(HWND owner, KeyMapping& mapping) {
    if (gWindow && IsWindow(gWindow)) {
        ShowWindow(gWindow, SW_SHOWNORMAL);
        SetForegroundWindow(gWindow);
        return gWindow;
    }
    if (!ensureClassRegistered())
        return nullptr;
    auto state = std::make_unique<EditorState>(mapping, owner);
    const int dpi = owner ? static_cast<int>(GetDpiForWindow(owner)) : 96;
    const int w = MulDiv(440, dpi ? dpi : 96, 96);
    const int h = MulDiv(420, dpi ? dpi : 96, 96);
    POINT pt{CW_USEDEFAULT, CW_USEDEFAULT};
    if (owner && IsWindow(owner)) {
        RECT orc{};
        GetWindowRect(owner, &orc);
        pt.x = std::max(40, static_cast<int>((orc.left + orc.right - w) / 2));
        pt.y = std::max(40, static_cast<int>((orc.top + orc.bottom - h) / 2));
    }
    HWND hwnd = CreateWindowExW(
        WS_EX_APPWINDOW, kClassName, i18n::tr(L"按键映射"),
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_THICKFRAME,
        pt.x, pt.y, w, h, owner, nullptr, GetModuleHandleW(nullptr), state.get());
    if (!hwnd)
        return nullptr;
    HINSTANCE hi = GetModuleHandleW(nullptr);
    if (HICON hLg = static_cast<HICON>(LoadImageW(hi, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED)))
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hLg));
    if (HICON hSm = static_cast<HICON>(LoadImageW(hi, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED)))
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hSm));
    state.release();
    gWindow = hwnd;
    ShowWindow(hwnd, SW_SHOWNORMAL);
    UpdateWindow(hwnd);
    SetForegroundWindow(hwnd);
    return hwnd;
}

HWND keyMappingWindow() { return gWindow && IsWindow(gWindow) ? gWindow : nullptr; }

void closeKeyMappingWindow() {
    if (gWindow && IsWindow(gWindow))
        DestroyWindow(gWindow);
    gWindow = nullptr;
}

} // namespace lite
