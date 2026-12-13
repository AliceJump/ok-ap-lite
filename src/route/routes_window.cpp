#include "routes_window.h"

#include "../i18n/text.h"
#include "../local_files.h"
#include "../menu_surface.h"
#include "../theme_config.h"
#include "../tray_panel.h"
#include "../ui_canvas.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace lite::route {
namespace {

constexpr wchar_t kClassName[] = L"OkApRouteManager";
constexpr UINT_PTR kThemeWatchTimer = 1;
constexpr UINT kMsgSwitchTab = WM_APP + 70;
constexpr UINT kMsgQueryHitCenter = WM_APP + 71;

void openFolder(HWND hwnd, const std::filesystem::path& path) {
    HMODULE shell = LoadLibraryExW(L"shell32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!shell)
        return;
    FARPROC proc = GetProcAddress(shell, "ShellExecuteW");
    HINSTANCE(WINAPI * open)(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, INT) = nullptr;
    static_assert(sizeof(proc) == sizeof(open));
    std::memcpy(&open, &proc, sizeof(open));
    if (open)
        open(hwnd, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    FreeLibrary(shell);
}

// Preserved backing dialog IDs for WM_COMMAND and integration_test compatibility.
enum ControlId {
    leftHeadingId = 2001,
    routeComboId = 2002,
    refreshBtnId = 2003,
    newBtnId = 2004,
    runSingleBtnId = 2005,
    openFolderBtnId = 2006,
    deleteBtnId = 2007,

    newNameLabelId = 2008,
    newNameEditId = 2009,
    newTypeLabelId = 2010,
    newTypeComboId = 2011,
    newStartBtnId = 2012,
    newCancelBtnId = 2013,

    typeLabelId = 2021,
    routeTypeComboId = 2022,
    originInfoId = 2023,
    segHeadingId = 2024,
    segListId = 2025,
    appendSegBtnId = 2026,
    redoSegBtnId = 2027,
    previewSegBtnId = 2028,
    saveRecBtnId = 2029,
    cancelRecBtnId = 2030,

    queueHeadingId = 2040,
    queueListId = 2041,
    queueAddComboId = 2042,
    queueAddBtnId = 2043,
    queueUpBtnId = 2044,
    queueDownBtnId = 2045,
    queueRemoveBtnId = 2046,
    repeatCheckId = 2047,
    runQueueBtnId = 2048,

    planHeadingId = 2049,
    planComboId = 2050,
    planLoadBtnId = 2051,
    planDeleteBtnId = 2052,
    planNameEditId = 2053,
    planSaveBtnId = 2054,

    statusId = 2060,
};

// Custom-drawn surface hit targets (also queryable via WM_APP + 71 for UI tests/demos).
enum HitId : int {
    hitNone = 0,
    hitTabRoutes = 101,
    hitTabQueue = 102,
    hitMinimize = 103,
    hitClose = 104,

    hitRouteDropdown = 201,
    hitNewToggle = 202,
    hitRunSingle = 203,
    hitRefresh = 204,
    hitOpenFolder = 205,
    hitDeleteRoute = 206,
    hitNewTypeToggle = 207,
    hitNewStart = 208,
    hitNewCancel = 209,
    hitTypeWalk = 210,
    hitTypeShiny = 211,
    hitAppendSeg = 212,
    hitQuickQueueCurrent = 213,
    hitSaveRec = 214,
    hitCancelRec = 215,

    hitPlanDropdown = 301,
    hitPlanLoad = 302,
    hitPlanSaveToggle = 303,
    hitPlanDelete = 304,
    hitPlanSaveCommit = 305,
    hitPlanSaveCancel = 306,
    hitQueueAddDropdown = 307,
    hitQueueAddBtn = 308,
    hitRepeatToggle = 309,
    hitRunQueue = 310,
    hitQueueMerge = 311,

    hitSegRowBase = 4000,
    hitSegPreviewBase = 4500,
    hitSegRedoBase = 5000,

    hitQueueRowBase = 6000,
    hitQueueUpBase = 6500,
    hitQueueDownBase = 7000,
    hitQueueRemoveBase = 7500,

    hitDropItemBase = 9000,
};

enum class DropdownKind { none, routeSelect, planSelect, queueAddSelect };

struct HitBox {
    int id{};
    RECT rc{};
    bool disabled{};
};

std::wstring trimText(std::wstring_view text) {
    while (!text.empty() &&
           (text.front() == L' ' || text.front() == L'\t' || text.front() == L'\r' || text.front() == L'\n'))
        text.remove_prefix(1);
    while (!text.empty() &&
           (text.back() == L' ' || text.back() == L'\t' || text.back() == L'\r' || text.back() == L'\n'))
        text.remove_suffix(1);
    return std::wstring(text);
}

std::wstring controlText(HWND parent, int id) {
    HWND ctrl = GetDlgItem(parent, id);
    if (!ctrl)
        return {};
    const int len = GetWindowTextLengthW(ctrl);
    if (len <= 0)
        return {};
    std::wstring buf(static_cast<std::size_t>(len) + 1, L'\0');
    const int copied = GetWindowTextW(ctrl, buf.data(), len + 1);
    if (copied <= 0)
        return {};
    buf.resize(static_cast<std::size_t>(copied));
    return buf;
}

std::wstring formatPointLabel(std::size_t index, const Point& pt) {
    wchar_t buf[96]{};
    std::swprintf(buf, std::size(buf), L"%zu. (%.1f, %.1f)", index + 1, pt.xz.x, pt.xz.y);
    return buf;
}

std::wstring formatCoordOnly(const Point& pt) {
    wchar_t buf[64]{};
    std::swprintf(buf, std::size(buf), L"(%.1f, %.1f)", pt.xz.x, pt.xz.y);
    return buf;
}

COLORREF lerpColor(COLORREF a, COLORREF b, float t) {
    const float k = std::clamp(t, 0.0f, 1.0f);
    auto ch = [k](BYTE x, BYTE y) { return static_cast<BYTE>(std::lround(x + (y - x) * k)); };
    return RGB(ch(GetRValue(a), GetRValue(b)), ch(GetGValue(a), GetGValue(b)), ch(GetBValue(a), GetBValue(b)));
}

COLORREF accentOf(const menu::Palette& p) {
    if (p.highContrast)
        return GetSysColor(COLOR_HIGHLIGHT);
    return p.accent != CLR_INVALID ? p.accent : (p.light ? RGB(37, 139, 230) : RGB(63, 169, 245));
}

COLORREF okOf(const menu::Palette& p) {
    if (p.highContrast)
        return p.ink;
    return p.ok != CLR_INVALID ? p.ok : (p.light ? RGB(16, 185, 129) : RGB(56, 211, 153));
}

COLORREF warnOf(const menu::Palette& p) {
    if (p.highContrast)
        return p.ink;
    return p.warn != CLR_INVALID ? p.warn : (p.light ? RGB(217, 119, 6) : RGB(251, 191, 36));
}

COLORREF errorOf(const menu::Palette& p) {
    if (p.highContrast)
        return GetSysColor(COLOR_HIGHLIGHT);
    return p.error != CLR_INVALID ? p.error : (p.light ? RGB(220, 38, 38) : RGB(248, 113, 113));
}

COLORREF contrastInkFor(COLORREF bg, const menu::Palette& p) {
    if (p.highContrast)
        return GetSysColor(COLOR_HIGHLIGHTTEXT);
    const int lum = (299 * GetRValue(bg) + 587 * GetGValue(bg) + 114 * GetBValue(bg)) / 1000;
    return lum >= 152 ? RGB(12, 18, 28) : RGB(255, 255, 255);
}

bool ptIn(const RECT& r, POINT pt) {
    return pt.x >= r.left && pt.x < r.right && pt.y >= r.top && pt.y < r.bottom;
}

void bringToFront(HWND w) {
    if (!w || !IsWindow(w))
        return;
    ShowWindow(w, SW_RESTORE);
    SetWindowPos(w, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetWindowPos(w, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetForegroundWindow(w);
}

struct WindowState {
    HWND hwnd{};
    HWND owner{};
    RoutesWindowCallbacks callbacks;
    std::filesystem::path routesRoot;
    std::filesystem::path mapsRoot;

    std::unique_ptr<VerifiedMapAssets> verifiedMaps;
    map::Catalog fallbackCatalog;
    bool catalogLoaded{};

    HFONT fontRegular{};
    HFONT fontBold{};
    HFONT fontSmall{};
    HBRUSH editBrush{};
    COLORREF editBrushColor{CLR_INVALID};
    UINT dpi = 96;
    bool materialGlass{};
    menu::Palette lastPalette{};
    int lastThemePack = -1;
    unsigned lastLangGen = 0;
    menu::FrameBuffer frameBuf;

    int activeTab = 0; // 0 = 路线列表, 1 = 运行队列
    bool newFormVisible{};
    bool planFormVisible{};
    int newRouteTypeIdx = 0;
    bool running{};
    bool recording{};

    DropdownKind dropdown = DropdownKind::none;
    RECT dropdownAnchor{};
    RECT dropdownBox{};
    int dropdownScroll = 0;

    int segScroll = 0;
    int queueScroll = 0;
    RECT segCardRect{};
    RECT queueCardRect{};
    RECT editFrameRect{};

    POINT cursor{-9999, -9999};
    ULONGLONG lastMovePaint{};
    bool trackingMouse{};
    int hotHit = hitNone;
    int pressedHit = hitNone;
    std::vector<HitBox> hits;

    std::vector<std::wstring> routeKeys;
    std::vector<Route> loadedRoutes;
    std::optional<Route> selectedRoute;
    int selectedSegIdx = -1;
    int selectedQueueIdx = -1;
    std::vector<std::wstring> queueKeys;
    bool queueRepeat{};
    std::vector<std::wstring> plans;
    std::wstring statusRaw;
    std::shared_ptr<RecordingControl> activeControl;

    WNDPROC origNewEditProc{};
    WNDPROC origPlanEditProc{};

    ~WindowState() {
        destroyFonts();
        if (editBrush)
            DeleteObject(editBrush);
    }

    void destroyFonts() {
        if (fontRegular) {
            DeleteObject(fontRegular);
            fontRegular = nullptr;
        }
        if (fontBold) {
            DeleteObject(fontBold);
            fontBold = nullptr;
        }
        if (fontSmall) {
            DeleteObject(fontSmall);
            fontSmall = nullptr;
        }
    }

    int px(int d) const { return MulDiv(d, static_cast<int>(dpi), 96); }
    float scale() const { return static_cast<float>(dpi) / 96.0f; }
    HWND h(int id) const { return GetDlgItem(hwnd, id); }

    const map::Catalog& catalog() const {
        return verifiedMaps ? verifiedMaps->catalog : fallbackCatalog;
    }

    void ensureCatalog() {
        if (catalogLoaded)
            return;
        if (!mapsRoot.empty()) {
            catalogLoaded = fallbackCatalog.load(mapsRoot);
        } else {
            auto assets = std::make_unique<VerifiedMapAssets>();
            if (assets->open(false)) {
                verifiedMaps = std::move(assets);
                catalogLoaded = true;
            }
        }
    }

    RouteStore store() const {
        const auto root = routesRoot.empty() ? defaultRoutesRoot() : routesRoot;
        return RouteStore(root, root.parent_path() / L"route_plans.json");
    }

    void setStatus(std::wstring_view text) {
        statusRaw = std::wstring(text);
        const std::wstring localized = statusRaw.empty() ? std::wstring{} : i18n::display(statusRaw);
        if (HWND s = h(statusId))
            SetWindowTextW(s, localized.c_str());
        invalidate();
    }

    void invalidate() {
        if (hwnd && IsWindow(hwnd))
            InvalidateRect(hwnd, nullptr, FALSE);
    }

    bool addHidden(int id, const wchar_t* cls, DWORD style) {
        return CreateWindowExW(0, cls, L"", WS_CHILD | style, 0, 0, 0, 0, hwnd,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr),
                               nullptr) != nullptr;
    }

    void updateFonts() {
        destroyFonts();
        LOGFONTW lf = trayMenuFont(static_cast<int>(dpi));
        lf.lfHeight = -MulDiv(12, static_cast<int>(dpi), 96);
        lf.lfWeight = FW_NORMAL;
        fontRegular = CreateFontIndirectW(&lf);

        lf.lfWeight = FW_SEMIBOLD;
        fontBold = CreateFontIndirectW(&lf);

        lf.lfHeight = -MulDiv(11, static_cast<int>(dpi), 96);
        lf.lfWeight = FW_NORMAL;
        fontSmall = CreateFontIndirectW(&lf);

        for (int eid : {newNameEditId, planNameEditId}) {
            if (HWND e = h(eid); e && fontRegular)
                SendMessageW(e, WM_SETFONT, reinterpret_cast<WPARAM>(fontRegular), TRUE);
        }
    }

    void syncThemeMaterial(bool force = false) {
        const menu::Palette pal = menu::palette();
        const int pack = theme::activePackIndex();
        const unsigned gen = i18n::generation;
        if (!force && pack == lastThemePack && gen == lastLangGen && pal.surface == lastPalette.surface &&
            pal.ink == lastPalette.ink && pal.accent == lastPalette.accent && pal.edge == lastPalette.edge &&
            pal.light == lastPalette.light)
            return;
        lastPalette = pal;
        lastThemePack = pack;
        lastLangGen = gen;
        materialGlass = menu::applyMaterial(hwnd, pal);
        if (gen != 0)
            populateTypeCombos();
        positionInlineEdits();
        invalidate();
    }

    void populateTypeCombos() {
        for (int cid : {newTypeComboId, routeTypeComboId}) {
            HWND combo = h(cid);
            if (!combo)
                continue;
            const LRESULT prev = SendMessageW(combo, CB_GETCURSEL, 0, 0);
            SendMessageW(combo, CB_RESETCONTENT, 0, 0);
            for (const auto& info : kBuiltinRouteTypes)
                SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(i18n::tr(info.label)));
            SendMessageW(combo, CB_SETCURSEL, prev >= 0 ? prev : 0, 0);
        }
    }

    void loadOptionsFromHost() {
        if (callbacks.readOptions) {
            const RouteOptions opts = callbacks.readOptions();
            queueKeys = splitRouteQueue(opts.queue);
            queueRepeat = opts.repeat;
        }
        CheckDlgButton(hwnd, repeatCheckId, queueRepeat ? BST_CHECKED : BST_UNCHECKED);
    }

    void persistQueueOptions() {
        CheckDlgButton(hwnd, repeatCheckId, queueRepeat ? BST_CHECKED : BST_UNCHECKED);
        if (!callbacks.saveOptions)
            return;
        RouteOptions opts;
        opts.queue = joinRouteQueue(queueKeys);
        opts.repeat = queueRepeat;
        if (!callbacks.saveOptions(opts))
            setStatus(L"保存路线队列设置失败");
    }

    std::wstring selectedRouteKey() const {
        const LRESULT sel = SendDlgItemMessageW(hwnd, routeComboId, CB_GETCURSEL, 0, 0);
        if (sel < 0 || static_cast<std::size_t>(sel) >= routeKeys.size())
            return {};
        return routeKeys[static_cast<std::size_t>(sel)];
    }

    std::wstring originSummaryText() const {
        const std::wstring key = selectedRouteKey();
        if (key.empty())
            return i18n::tr(L"起点：未选择路线");
        if (!selectedRoute)
            return i18n::tr(L"起点：未能加载路线");
        std::wstring areaText = std::to_wstring(selectedRoute->areaId);
        std::wstring wpText = std::to_wstring(selectedRoute->waypointId);
        if (const auto* area = catalog().area(selectedRoute->areaId)) {
            if (!area->name.empty())
                areaText = area->name;
            if (const auto* wp = area->waypoint(selectedRoute->waypointId); wp && !wp->name.empty())
                wpText = wp->name;
        }
        return std::wstring(i18n::tr(L"起点")) + L": " + areaText + L" · " + wpText;
    }

    void refreshSelectionDetails() {
        selectedRoute.reset();
        SendDlgItemMessageW(hwnd, segListId, LB_RESETCONTENT, 0, 0);
        const std::wstring key = selectedRouteKey();
        if (!key.empty()) {
            for (const auto& r : loadedRoutes) {
                if (r.key == key) {
                    selectedRoute = r;
                    break;
                }
            }
        }
        const std::wstring originLine = originSummaryText();
        SetWindowTextW(h(originInfoId), originLine.c_str());

        if (!selectedRoute) {
            selectedSegIdx = -1;
            segScroll = 0;
            invalidate();
            return;
        }

        int typeIdx = 0;
        for (std::size_t i = 0; i < std::size(kBuiltinRouteTypes); ++i) {
            if (selectedRoute->typeId == kBuiltinRouteTypes[i].id) {
                typeIdx = static_cast<int>(i);
                break;
            }
        }
        SendDlgItemMessageW(hwnd, routeTypeComboId, CB_SETCURSEL, typeIdx, 0);

        for (std::size_t i = 0; i < selectedRoute->points.size(); ++i) {
            std::wstring row = formatPointLabel(i, selectedRoute->points[i]);
            if (selectedRoute->isMulti() && selectedRoute->subroutes.size() > 1) {
                const auto [si, li] = selectedRoute->subrouteOf(i);
                row = L"S" + std::to_wstring(si + 1) + L"·" + row;
            }
            SendDlgItemMessageW(hwnd, segListId, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row.c_str()));
        }
        if (!selectedRoute->points.empty()) {
            selectedSegIdx = static_cast<int>(selectedRoute->points.size()) - 1;
            SendDlgItemMessageW(hwnd, segListId, LB_SETCURSEL, static_cast<WPARAM>(selectedSegIdx), 0);
        } else {
            selectedSegIdx = -1;
        }
        segScroll = 0;
        invalidate();
    }

    void refreshQueueList() {
        const int prevSel = selectedQueueIdx;
        SendDlgItemMessageW(hwnd, queueListId, LB_RESETCONTENT, 0, 0);
        for (std::size_t i = 0; i < queueKeys.size(); ++i) {
            const auto& key = queueKeys[i];
            std::wstring label;
            const auto it = std::find_if(loadedRoutes.begin(), loadedRoutes.end(),
                                         [&](const Route& r) { return r.key == key; });
            if (it != loadedRoutes.end()) {
                label = std::to_wstring(i + 1) + L". " + it->name + L" [" + i18n::tr(routeTypeLabel(it->typeId)) + L"]";
            } else {
                label = std::to_wstring(i + 1) + L". " + i18n::tr(L"不可用") + L" · " + key;
            }
            SendDlgItemMessageW(hwnd, queueListId, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        if (queueKeys.empty()) {
            selectedQueueIdx = -1;
        } else if (prevSel >= 0 && static_cast<std::size_t>(prevSel) < queueKeys.size()) {
            selectedQueueIdx = prevSel;
            SendDlgItemMessageW(hwnd, queueListId, LB_SETCURSEL, static_cast<WPARAM>(selectedQueueIdx), 0);
        } else {
            selectedQueueIdx = 0;
            SendDlgItemMessageW(hwnd, queueListId, LB_SETCURSEL, 0, 0);
        }
        invalidate();
    }

    void refreshPlansList(std::wstring_view preferred = {}) {
        const std::wstring currentPlan =
            preferred.empty() ? controlText(hwnd, planComboId) : std::wstring(preferred);
        SendDlgItemMessageW(hwnd, planComboId, CB_RESETCONTENT, 0, 0);
        plans.clear();
        std::wstring err;
        store().planNames(plans, err);
        int pickIdx = 0;
        for (std::size_t i = 0; i < plans.size(); ++i) {
            SendDlgItemMessageW(hwnd, planComboId, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(plans[i].c_str()));
            if (plans[i] == currentPlan)
                pickIdx = static_cast<int>(i);
        }
        if (!plans.empty())
            SendDlgItemMessageW(hwnd, planComboId, CB_SETCURSEL, pickIdx, 0);
        invalidate();
    }

    void reloadAll(std::wstring_view selectKey = {}) {
        ensureCatalog();
        const std::wstring wanted = selectKey.empty() ? selectedRouteKey() : std::wstring(selectKey);
        const RouteStore st = store();
        routeKeys = st.folders();
        loadedRoutes.clear();

        SendDlgItemMessageW(hwnd, routeComboId, CB_RESETCONTENT, 0, 0);
        SendDlgItemMessageW(hwnd, queueAddComboId, CB_RESETCONTENT, 0, 0);

        int selIndex = 0;
        for (std::size_t i = 0; i < routeKeys.size(); ++i) {
            const auto& key = routeKeys[i];
            Route loaded;
            std::wstring err;
            std::wstring display = key;
            if (st.load(key, catalog(), loaded, err)) {
                display = loaded.name;
                loadedRoutes.push_back(std::move(loaded));
            }
            SendDlgItemMessageW(hwnd, routeComboId, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(display.c_str()));
            SendDlgItemMessageW(hwnd, queueAddComboId, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(display.c_str()));
            if (key == wanted)
                selIndex = static_cast<int>(i);
        }
        if (!routeKeys.empty()) {
            SendDlgItemMessageW(hwnd, routeComboId, CB_SETCURSEL, selIndex, 0);
            SendDlgItemMessageW(hwnd, queueAddComboId, CB_SETCURSEL, selIndex, 0);
        }
        refreshSelectionDetails();
        refreshQueueList();
        refreshPlansList();
        positionInlineEdits();
        invalidate();
    }

    void positionInlineEdits() {
        HWND newEd = h(newNameEditId);
        HWND planEd = h(planNameEditId);
        const bool showNew = (activeTab == 0 && newFormVisible && !running && !recording);
        const bool showPlan = (activeTab == 1 && planFormVisible && !running && !recording);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const int pad = px(12);
        const int totalW = std::max(px(380), static_cast<int>(rc.right - rc.left));

        editFrameRect = {};
        if (showNew && newEd) {
            const int y = px(82);
            const int rowH = px(28);
            const int rightBtnsW = px(78) + px(70) + px(48) + px(6) * 3;
            const int frameW = std::max(px(110), totalW - pad * 2 - rightBtnsW);
            editFrameRect = {pad, y, pad + frameW, y + rowH};
            const int eh = px(18);
            MoveWindow(newEd, editFrameRect.left + px(8), y + (rowH - eh) / 2,
                       std::max(px(40), frameW - px(16)), eh, TRUE);
            ShowWindow(newEd, SW_SHOW);
        } else if (newEd) {
            ShowWindow(newEd, SW_HIDE);
        }

        if (showPlan && planEd) {
            const int y = px(82);
            const int rowH = px(28);
            const int rightBtnsW = px(68) + px(48) + px(6) * 2;
            const int frameW = std::max(px(120), totalW - pad * 2 - rightBtnsW);
            editFrameRect = {pad, y, pad + frameW, y + rowH};
            const int eh = px(18);
            MoveWindow(planEd, editFrameRect.left + px(8), y + (rowH - eh) / 2,
                       std::max(px(40), frameW - px(16)), eh, TRUE);
            ShowWindow(planEd, SW_SHOW);
        } else if (planEd) {
            ShowWindow(planEd, SW_HIDE);
        }
    }

    static LRESULT CALLBACK editSubclassProc(HWND ed, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<WindowState*>(GetWindowLongPtrW(ed, GWLP_USERDATA));
        const int id = GetDlgCtrlID(ed);
        WNDPROC prev = self ? (id == newNameEditId ? self->origNewEditProc : self->origPlanEditProc) : nullptr;
        if (self && msg == WM_KEYDOWN) {
            if (wp == VK_RETURN) {
                self->handleCommand(id == newNameEditId ? newStartBtnId : planSaveBtnId, BN_CLICKED);
                return 0;
            }
            if (wp == VK_ESCAPE) {
                if (id == newNameEditId)
                    self->newFormVisible = false;
                else
                    self->planFormVisible = false;
                self->positionInlineEdits();
                self->invalidate();
                return 0;
            }
        }
        return prev ? CallWindowProcW(prev, ed, msg, wp, lp) : DefWindowProcW(ed, msg, wp, lp);
    }

    bool init() {
        dpi = GetDpiForWindow(hwnd);
        const DWORD comboStyle = CBS_DROPDOWNLIST;
        const DWORD listStyle = LBS_NOTIFY;
        if (!addHidden(routeComboId, L"COMBOBOX", comboStyle) ||
            !addHidden(newTypeComboId, L"COMBOBOX", comboStyle) ||
            !addHidden(routeTypeComboId, L"COMBOBOX", comboStyle) ||
            !addHidden(originInfoId, L"STATIC", 0) ||
            !addHidden(segListId, L"LISTBOX", listStyle) ||
            !addHidden(queueListId, L"LISTBOX", listStyle) ||
            !addHidden(queueAddComboId, L"COMBOBOX", comboStyle) ||
            !addHidden(repeatCheckId, L"BUTTON", BS_AUTOCHECKBOX) ||
            !addHidden(planComboId, L"COMBOBOX", comboStyle) ||
            !addHidden(statusId, L"STATIC", 0)) {
            return false;
        }

        for (int eid : {newNameEditId, planNameEditId}) {
            HWND ed = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                                      reinterpret_cast<HMENU>(static_cast<INT_PTR>(eid)), GetModuleHandleW(nullptr),
                                      nullptr);
            if (!ed)
                return false;
            SetWindowLongPtrW(ed, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            WNDPROC prev = reinterpret_cast<WNDPROC>(
                SetWindowLongPtrW(ed, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(editSubclassProc)));
            if (eid == newNameEditId)
                origNewEditProc = prev;
            else
                origPlanEditProc = prev;
        }

        updateFonts();
        syncThemeMaterial(true);
        populateTypeCombos();
        loadOptionsFromHost();
        if (callbacks.isJobRunning)
            running = callbacks.isJobRunning();
        if (callbacks.isRecording)
            recording = callbacks.isRecording();
        reloadAll();
        SetTimer(hwnd, kThemeWatchTimer, 250, nullptr);
        return true;
    }

    bool startRouteRequest(RouteRequest req) {
        if (!callbacks.startRequest)
            return false;
        const bool isRecording =
            (req.mode == RouteRequest::Mode::createRoute || req.mode == RouteRequest::Mode::editSegment);
        req.routesRoot = routesRoot.empty() ? defaultRoutesRoot() : routesRoot;
        activeControl = std::make_shared<RecordingControl>();
        req.control = activeControl;
        if (!callbacks.startRequest(std::move(req))) {
            activeControl.reset();
            positionInlineEdits();
            invalidate();
            return false;
        }
        running = true;
        recording = isRecording;
        dropdown = DropdownKind::none;
        newFormVisible = false;
        planFormVisible = false;
        positionInlineEdits();
        invalidate();
        return true;
    }

    void switchRouteTypeIndex(std::size_t tIdx) {
        if (!selectedRoute || running || recording || tIdx >= std::size(kBuiltinRouteTypes))
            return;
        SendDlgItemMessageW(hwnd, routeTypeComboId, CB_SETCURSEL, static_cast<WPARAM>(tIdx), 0);
        handleCommand(routeTypeComboId, CBN_SELCHANGE);
    }

    void handleCommand(int id, int code) {
        if (id == routeComboId && code == CBN_SELCHANGE) {
            refreshSelectionDetails();
        } else if (id == segListId && code == LBN_SELCHANGE) {
            selectedSegIdx = static_cast<int>(SendDlgItemMessageW(hwnd, segListId, LB_GETCURSEL, 0, 0));
            invalidate();
        } else if (id == queueListId && code == LBN_SELCHANGE) {
            selectedQueueIdx = static_cast<int>(SendDlgItemMessageW(hwnd, queueListId, LB_GETCURSEL, 0, 0));
            invalidate();
        } else if (id == refreshBtnId && code == BN_CLICKED) {
            reloadAll();
            setStatus(L"已刷新路线列表。");
        } else if (id == newBtnId && code == BN_CLICKED) {
            if (running || recording)
                return;
            newFormVisible = !newFormVisible;
            dropdown = DropdownKind::none;
            positionInlineEdits();
            if (newFormVisible)
                SetFocus(h(newNameEditId));
            invalidate();
        } else if (id == newCancelBtnId && code == BN_CLICKED) {
            newFormVisible = false;
            positionInlineEdits();
            invalidate();
        } else if (id == newStartBtnId && code == BN_CLICKED) {
            const std::wstring name = trimText(controlText(hwnd, newNameEditId));
            if (name.empty()) {
                setStatus(L"请输入路线名称。");
                if (newFormVisible)
                    SetFocus(h(newNameEditId));
                return;
            }
            SendDlgItemMessageW(hwnd, newTypeComboId, CB_SETCURSEL, newRouteTypeIdx, 0);
            const std::size_t tIdx =
                (newRouteTypeIdx >= 0 && static_cast<std::size_t>(newRouteTypeIdx) < std::size(kBuiltinRouteTypes))
                    ? static_cast<std::size_t>(newRouteTypeIdx)
                    : 0;
            RouteRequest req;
            req.mode = RouteRequest::Mode::createRoute;
            req.newName = name;
            req.newType = kBuiltinRouteTypes[tIdx].id;
            if (startRouteRequest(std::move(req)))
                SetWindowTextW(h(newNameEditId), L"");
        } else if (id == routeTypeComboId && code == CBN_SELCHANGE && selectedRoute) {
            const LRESULT tSel = SendDlgItemMessageW(hwnd, routeTypeComboId, CB_GETCURSEL, 0, 0);
            if (tSel >= 0 && static_cast<std::size_t>(tSel) < std::size(kBuiltinRouteTypes)) {
                Route updated;
                std::wstring err;
                if (store().setType(*selectedRoute, kBuiltinRouteTypes[tSel].id, catalog(), updated, err)) {
                    setStatus(L"已更新路线类型。");
                    reloadAll(updated.key);
                } else {
                    setStatus(err);
                }
            }
        } else if (id == runSingleBtnId && code == BN_CLICKED) {
            if (running && callbacks.stopActive) {
                callbacks.stopActive();
                return;
            }
            if (!selectedRoute || selectedRoute->points.empty())
                return;
            RouteRequest req;
            req.mode = RouteRequest::Mode::singleRoute;
            req.routeKey = selectedRoute->key;
            startRouteRequest(std::move(req));
        } else if (id == openFolderBtnId && code == BN_CLICKED) {
            const auto dir =
                selectedRoute ? selectedRoute->directory : (routesRoot.empty() ? defaultRoutesRoot() : routesRoot);
            if (!dir.empty()) {
                std::error_code ec;
                std::filesystem::create_directories(dir, ec);
                openFolder(hwnd, dir);
            }
        } else if (id == deleteBtnId && code == BN_CLICKED && selectedRoute && !running && !recording) {
            const std::wstring prompt =
                i18n::format(L"确认删除路线「{0}」？文件将移入回收站。", {selectedRoute->name});
            if (MessageBoxW(hwnd, prompt.c_str(), i18n::tr(L"路线管理"), MB_YESNO | MB_ICONQUESTION) == IDYES) {
                const std::wstring removedKey = selectedRoute->key;
                std::wstring err;
                if (store().remove(removedKey, err, true)) {
                    queueKeys.erase(std::remove(queueKeys.begin(), queueKeys.end(), removedKey), queueKeys.end());
                    persistQueueOptions();
                    reloadAll();
                    setStatus(L"已删除所选路线。");
                } else {
                    setStatus(err);
                }
            }
        } else if (id == appendSegBtnId && code == BN_CLICKED && selectedRoute && !running && !recording) {
            RouteRequest req;
            req.mode = RouteRequest::Mode::editSegment;
            req.routeKey = selectedRoute->key;
            if (!selectedRoute->subroutes.empty()) {
                req.subrouteIndex = selectedRoute->subroutes.size() - 1;
                req.segmentIndex = selectedRoute->subroutes.back().points.size();
            } else {
                req.segmentIndex = selectedRoute->points.size();
            }
            startRouteRequest(std::move(req));
        } else if ((id == redoSegBtnId || id == previewSegBtnId) && code == BN_CLICKED && selectedRoute && !running &&
                   !recording) {
            const LRESULT segSel = SendDlgItemMessageW(hwnd, segListId, LB_GETCURSEL, 0, 0);
            const int idx = segSel >= 0 ? static_cast<int>(segSel) : selectedSegIdx;
            if (idx < 0 || static_cast<std::size_t>(idx) >= selectedRoute->points.size())
                return;
            RouteRequest req;
            req.mode = (id == redoSegBtnId) ? RouteRequest::Mode::editSegment : RouteRequest::Mode::previewSegment;
            req.routeKey = selectedRoute->key;
            const auto [si, li] = selectedRoute->subrouteOf(static_cast<std::size_t>(idx));
            req.subrouteIndex = si;
            req.segmentIndex = li;
            startRouteRequest(std::move(req));
        } else if (id == saveRecBtnId && code == BN_CLICKED && recording) {
            if (activeControl)
                activeControl->save.store(true);
            if (callbacks.saveRecording)
                callbacks.saveRecording(activeControl);
            setStatus(L"正在结束并保存录制...");
        } else if (id == cancelRecBtnId && code == BN_CLICKED && recording) {
            if (activeControl)
                activeControl->cancel.store(true);
            if (callbacks.cancelRecording)
                callbacks.cancelRecording(activeControl);
        } else if (id == queueAddBtnId && code == BN_CLICKED) {
            LRESULT sel = SendDlgItemMessageW(hwnd, queueAddComboId, CB_GETCURSEL, 0, 0);
            if (sel < 0)
                sel = SendDlgItemMessageW(hwnd, routeComboId, CB_GETCURSEL, 0, 0);
            if (sel >= 0 && static_cast<std::size_t>(sel) < routeKeys.size()) {
                queueKeys.push_back(routeKeys[static_cast<std::size_t>(sel)]);
                selectedQueueIdx = static_cast<int>(queueKeys.size()) - 1;
                persistQueueOptions();
                refreshQueueList();
                SendDlgItemMessageW(hwnd, queueListId, LB_SETCURSEL, static_cast<WPARAM>(selectedQueueIdx), 0);
            }
        } else if (id == queueUpBtnId && code == BN_CLICKED) {
            const LRESULT lbSel = SendDlgItemMessageW(hwnd, queueListId, LB_GETCURSEL, 0, 0);
            const int sel = lbSel >= 0 ? static_cast<int>(lbSel) : selectedQueueIdx;
            if (sel > 0 && static_cast<std::size_t>(sel) < queueKeys.size()) {
                const auto i = static_cast<std::size_t>(sel);
                std::swap(queueKeys[i], queueKeys[i - 1]);
                selectedQueueIdx = static_cast<int>(i - 1);
                persistQueueOptions();
                refreshQueueList();
                SendDlgItemMessageW(hwnd, queueListId, LB_SETCURSEL, static_cast<WPARAM>(selectedQueueIdx), 0);
            }
        } else if (id == queueDownBtnId && code == BN_CLICKED) {
            const LRESULT lbSel = SendDlgItemMessageW(hwnd, queueListId, LB_GETCURSEL, 0, 0);
            const int sel = lbSel >= 0 ? static_cast<int>(lbSel) : selectedQueueIdx;
            if (sel >= 0 && static_cast<std::size_t>(sel + 1) < queueKeys.size()) {
                const auto i = static_cast<std::size_t>(sel);
                std::swap(queueKeys[i], queueKeys[i + 1]);
                selectedQueueIdx = static_cast<int>(i + 1);
                persistQueueOptions();
                refreshQueueList();
                SendDlgItemMessageW(hwnd, queueListId, LB_SETCURSEL, static_cast<WPARAM>(selectedQueueIdx), 0);
            }
        } else if (id == queueRemoveBtnId && code == BN_CLICKED) {
            const LRESULT lbSel = SendDlgItemMessageW(hwnd, queueListId, LB_GETCURSEL, 0, 0);
            const int sel = lbSel >= 0 ? static_cast<int>(lbSel) : selectedQueueIdx;
            if (sel >= 0 && static_cast<std::size_t>(sel) < queueKeys.size()) {
                queueKeys.erase(queueKeys.begin() + sel);
                if (selectedQueueIdx >= static_cast<int>(queueKeys.size()))
                    selectedQueueIdx = static_cast<int>(queueKeys.size()) - 1;
                persistQueueOptions();
                refreshQueueList();
            }
        } else if (id == repeatCheckId && code == BN_CLICKED) {
            queueRepeat = IsDlgButtonChecked(hwnd, repeatCheckId) == BST_CHECKED;
            persistQueueOptions();
            invalidate();
        } else if (id == runQueueBtnId && code == BN_CLICKED) {
            if (running && callbacks.stopActive) {
                callbacks.stopActive();
                return;
            }
            if (queueKeys.empty())
                return;
            RouteRequest req;
            req.mode = RouteRequest::Mode::queue;
            req.queue = queueKeys;
            req.repeat = queueRepeat;
            startRouteRequest(std::move(req));
        } else if (id == planLoadBtnId && code == BN_CLICKED) {
            const LRESULT sel = SendDlgItemMessageW(hwnd, planComboId, CB_GETCURSEL, 0, 0);
            if (sel >= 0 && static_cast<std::size_t>(sel) < plans.size()) {
                RoutePlan plan;
                std::wstring err;
                if (store().loadPlan(plans[static_cast<std::size_t>(sel)], plan, err)) {
                    queueKeys = plan.queue;
                    queueRepeat = plan.repeat;
                    persistQueueOptions();
                    refreshQueueList();
                    setStatus(i18n::format(L"已加载方案「{0}」。", {plans[static_cast<std::size_t>(sel)]}));
                } else {
                    setStatus(err);
                }
            }
        } else if (id == planSaveBtnId && code == BN_CLICKED) {
            const std::wstring name = trimText(controlText(hwnd, planNameEditId));
            if (name.empty()) {
                if (!planFormVisible) {
                    planFormVisible = true;
                    positionInlineEdits();
                    SetFocus(h(planNameEditId));
                    invalidate();
                } else {
                    setStatus(L"请输入方案名称。");
                    SetFocus(h(planNameEditId));
                }
                return;
            }
            const RoutePlan plan{queueKeys, queueRepeat};
            std::wstring err;
            auto res = store().savePlan(name, plan, false, err);
            if (res == RouteStore::SavePlanResult::existsNeedsOverwrite) {
                const std::wstring prompt = i18n::format(L"方案「{0}」已存在，是否覆盖？", {name});
                if (MessageBoxW(hwnd, prompt.c_str(), i18n::tr(L"保存方案"), MB_YESNO | MB_ICONQUESTION) != IDYES)
                    return;
                res = store().savePlan(name, plan, true, err);
            }
            if (res == RouteStore::SavePlanResult::saved) {
                planFormVisible = false;
                SetWindowTextW(h(planNameEditId), L"");
                positionInlineEdits();
                refreshPlansList(name);
                setStatus(i18n::format(L"已保存方案「{0}」。", {name}));
            } else {
                setStatus(err);
            }
        } else if (id == planDeleteBtnId && code == BN_CLICKED) {
            const LRESULT sel = SendDlgItemMessageW(hwnd, planComboId, CB_GETCURSEL, 0, 0);
            if (sel >= 0 && static_cast<std::size_t>(sel) < plans.size()) {
                const std::wstring target = plans[static_cast<std::size_t>(sel)];
                const std::wstring prompt = i18n::format(L"确认删除方案「{0}」？", {target});
                if (MessageBoxW(hwnd, prompt.c_str(), i18n::tr(L"删除方案"), MB_YESNO | MB_ICONQUESTION) == IDYES) {
                    std::wstring err;
                    if (store().deletePlan(target, err)) {
                        refreshPlansList();
                        setStatus(i18n::format(L"已删除方案「{0}」。", {target}));
                    } else {
                        setStatus(err);
                    }
                }
            }
        }
    }

    int hitAt(POINT pt) const {
        const bool dropOpen = dropdown != DropdownKind::none;
        for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
            if (it->disabled || !ptIn(it->rc, pt))
                continue;
            if (dropOpen) {
                const bool isDropItem = it->id >= hitDropItemBase && it->id < hitDropItemBase + 1024;
                const bool isDropTrigger =
                    it->id == hitRouteDropdown || it->id == hitPlanDropdown || it->id == hitQueueAddDropdown;
                if (!isDropItem && !isDropTrigger)
                    continue;
            }
            return it->id;
        }
        return hitNone;
    }

    void addHit(int id, RECT rc, bool disabled = false) {
        if (rc.right > rc.left && rc.bottom > rc.top)
            hits.push_back({id, rc, disabled});
    }

    std::vector<std::wstring> currentDropdownItems(int& selectedIdx) const {
        std::vector<std::wstring> items;
        selectedIdx = -1;
        if (dropdown == DropdownKind::routeSelect || dropdown == DropdownKind::queueAddSelect) {
            const int cid = (dropdown == DropdownKind::routeSelect) ? routeComboId : queueAddComboId;
            selectedIdx = static_cast<int>(SendDlgItemMessageW(hwnd, cid, CB_GETCURSEL, 0, 0));
            for (const auto& key : routeKeys) {
                const auto it = std::find_if(loadedRoutes.begin(), loadedRoutes.end(),
                                             [&](const Route& r) { return r.key == key; });
                items.push_back(it != loadedRoutes.end() ? it->name : key);
            }
        } else if (dropdown == DropdownKind::planSelect) {
            selectedIdx = static_cast<int>(SendDlgItemMessageW(hwnd, planComboId, CB_GETCURSEL, 0, 0));
            items = plans;
        }
        return items;
    }

    void activateHit(int id) {
        if (id == hitNone)
            return;

        if (id >= hitDropItemBase && id < hitDropItemBase + 500) {
            const int idx = id - hitDropItemBase;
            const DropdownKind kind = dropdown;
            dropdown = DropdownKind::none;
            if (kind == DropdownKind::routeSelect && idx >= 0 && static_cast<std::size_t>(idx) < routeKeys.size()) {
                SendDlgItemMessageW(hwnd, routeComboId, CB_SETCURSEL, idx, 0);
                SendDlgItemMessageW(hwnd, queueAddComboId, CB_SETCURSEL, idx, 0);
                handleCommand(routeComboId, CBN_SELCHANGE);
            } else if (kind == DropdownKind::queueAddSelect && idx >= 0 &&
                       static_cast<std::size_t>(idx) < routeKeys.size()) {
                SendDlgItemMessageW(hwnd, queueAddComboId, CB_SETCURSEL, idx, 0);
            } else if (kind == DropdownKind::planSelect && idx >= 0 && static_cast<std::size_t>(idx) < plans.size()) {
                SendDlgItemMessageW(hwnd, planComboId, CB_SETCURSEL, idx, 0);
            }
            invalidate();
            return;
        }

        switch (id) {
        case hitTabRoutes:
            if (activeTab != 0) {
                activeTab = 0;
                dropdown = DropdownKind::none;
                positionInlineEdits();
                invalidate();
            }
            return;
        case hitTabQueue:
            if (activeTab != 1) {
                activeTab = 1;
                dropdown = DropdownKind::none;
                positionInlineEdits();
                invalidate();
            }
            return;
        case hitMinimize:
            ShowWindow(hwnd, SW_MINIMIZE);
            return;
        case hitClose:
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return;

        case hitRouteDropdown:
            if (!routeKeys.empty() && !running && !recording) {
                dropdown = (dropdown == DropdownKind::routeSelect) ? DropdownKind::none : DropdownKind::routeSelect;
                dropdownScroll = 0;
                invalidate();
            }
            return;
        case hitPlanDropdown:
            if (!plans.empty() && !running && !recording) {
                dropdown = (dropdown == DropdownKind::planSelect) ? DropdownKind::none : DropdownKind::planSelect;
                dropdownScroll = 0;
                invalidate();
            }
            return;
        case hitQueueAddDropdown:
            if (!routeKeys.empty() && !running && !recording) {
                dropdown =
                    (dropdown == DropdownKind::queueAddSelect) ? DropdownKind::none : DropdownKind::queueAddSelect;
                dropdownScroll = 0;
                invalidate();
            }
            return;

        case hitNewToggle:
            handleCommand(newBtnId, BN_CLICKED);
            return;
        case hitNewTypeToggle:
            newRouteTypeIdx = (newRouteTypeIdx + 1) % static_cast<int>(std::size(kBuiltinRouteTypes));
            invalidate();
            return;
        case hitNewStart:
            handleCommand(newStartBtnId, BN_CLICKED);
            return;
        case hitNewCancel:
            handleCommand(newCancelBtnId, BN_CLICKED);
            return;
        case hitRunSingle:
            handleCommand(runSingleBtnId, BN_CLICKED);
            return;
        case hitRefresh:
            handleCommand(refreshBtnId, BN_CLICKED);
            return;
        case hitOpenFolder:
            handleCommand(openFolderBtnId, BN_CLICKED);
            return;
        case hitDeleteRoute:
            handleCommand(deleteBtnId, BN_CLICKED);
            return;
        case hitTypeWalk:
            switchRouteTypeIndex(1);
            return;
        case hitTypeShiny:
            switchRouteTypeIndex(0);
            return;
        case hitAppendSeg:
            handleCommand(appendSegBtnId, BN_CLICKED);
            return;
        case hitQuickQueueCurrent:
            if (selectedRoute && !running && !recording) {
                const LRESULT rSel = SendDlgItemMessageW(hwnd, routeComboId, CB_GETCURSEL, 0, 0);
                if (rSel >= 0)
                    SendDlgItemMessageW(hwnd, queueAddComboId, CB_SETCURSEL, rSel, 0);
                handleCommand(queueAddBtnId, BN_CLICKED);
                setStatus(i18n::format(L"已加入队列：{0}", {selectedRoute->name}));
            }
            return;
        case hitSaveRec:
            handleCommand(saveRecBtnId, BN_CLICKED);
            return;
        case hitCancelRec:
            handleCommand(cancelRecBtnId, BN_CLICKED);
            return;

        case hitPlanLoad:
            handleCommand(planLoadBtnId, BN_CLICKED);
            return;
        case hitPlanSaveToggle:
            if (!running && !recording) {
                planFormVisible = !planFormVisible;
                dropdown = DropdownKind::none;
                positionInlineEdits();
                if (planFormVisible)
                    SetFocus(h(planNameEditId));
                invalidate();
            }
            return;
        case hitPlanSaveCommit:
            handleCommand(planSaveBtnId, BN_CLICKED);
            return;
        case hitPlanSaveCancel:
            planFormVisible = false;
            positionInlineEdits();
            invalidate();
            return;
        case hitPlanDelete:
            handleCommand(planDeleteBtnId, BN_CLICKED);
            return;
        case hitQueueAddBtn:
            handleCommand(queueAddBtnId, BN_CLICKED);
            return;
        case hitRepeatToggle:
            if (!running && !recording) {
                queueRepeat = !queueRepeat;
                CheckDlgButton(hwnd, repeatCheckId, queueRepeat ? BST_CHECKED : BST_UNCHECKED);
                persistQueueOptions();
                invalidate();
            }
            return;
        case hitRunQueue:
            handleCommand(runQueueBtnId, BN_CLICKED);
            return;
        case hitQueueMerge: {
            if (running || recording || queueKeys.size() < 2)
                return;
            std::wstring mergedType = kRouteTypeWalk;
            for (const auto& r : loadedRoutes) {
                if (r.key == queueKeys[0]) {
                    mergedType = r.typeId;
                    break;
                }
            }
            const std::wstring mergedName =
                std::wstring(i18n::tr(L"合并路线")) + L" (" + std::to_wstring(queueKeys.size()) + L")";
            Route merged;
            std::wstring err;
            if (!store().merge(mergedName, queueKeys, mergedType, catalog(), merged, err)) {
                setStatus(err);
                return;
            }
            activeTab = 0;
            reloadAll(merged.key);
            setStatus(L"已将队列合并为多子路线：" + merged.name);
            return;
        }
        default:
            break;
        }

        if (id >= hitSegRowBase && id < hitSegPreviewBase) {
            selectedSegIdx = id - hitSegRowBase;
            SendDlgItemMessageW(hwnd, segListId, LB_SETCURSEL, selectedSegIdx, 0);
            invalidate();
        } else if (id >= hitSegPreviewBase && id < hitSegRedoBase) {
            selectedSegIdx = id - hitSegPreviewBase;
            SendDlgItemMessageW(hwnd, segListId, LB_SETCURSEL, selectedSegIdx, 0);
            handleCommand(previewSegBtnId, BN_CLICKED);
        } else if (id >= hitSegRedoBase && id < hitQueueRowBase) {
            selectedSegIdx = id - hitSegRedoBase;
            SendDlgItemMessageW(hwnd, segListId, LB_SETCURSEL, selectedSegIdx, 0);
            handleCommand(redoSegBtnId, BN_CLICKED);
        } else if (id >= hitQueueRowBase && id < hitQueueUpBase) {
            selectedQueueIdx = id - hitQueueRowBase;
            SendDlgItemMessageW(hwnd, queueListId, LB_SETCURSEL, selectedQueueIdx, 0);
            invalidate();
        } else if (id >= hitQueueUpBase && id < hitQueueDownBase) {
            selectedQueueIdx = id - hitQueueUpBase;
            SendDlgItemMessageW(hwnd, queueListId, LB_SETCURSEL, selectedQueueIdx, 0);
            handleCommand(queueUpBtnId, BN_CLICKED);
        } else if (id >= hitQueueDownBase && id < hitQueueRemoveBase) {
            selectedQueueIdx = id - hitQueueDownBase;
            SendDlgItemMessageW(hwnd, queueListId, LB_SETCURSEL, selectedQueueIdx, 0);
            handleCommand(queueDownBtnId, BN_CLICKED);
        } else if (id >= hitQueueRemoveBase && id < hitDropItemBase) {
            selectedQueueIdx = id - hitQueueRemoveBase;
            SendDlgItemMessageW(hwnd, queueListId, LB_SETCURSEL, selectedQueueIdx, 0);
            handleCommand(queueRemoveBtnId, BN_CLICKED);
        }
    }

    void drawChevronDown(ui::Canvas& c, float cx, float cy, COLORREF col) const {
        const float s = scale();
        c.line(cx - 3.2f * s, cy - 1.4f * s, cx, cy + 2.0f * s, 1.35f * s, col);
        c.line(cx, cy + 2.0f * s, cx + 3.2f * s, cy - 1.4f * s, 1.35f * s, col);
    }

    void drawPlayGlyph(ui::Canvas& c, float cx, float cy, COLORREF col) const {
        const float s = scale();
        const float lx = cx - 2.4f * s, rx = cx + 3.2f * s, hy = 3.4f * s;
        c.line(lx, cy - hy, rx, cy, 1.45f * s, col);
        c.line(rx, cy, lx, cy + hy, 1.45f * s, col);
        c.line(lx, cy + hy, lx, cy - hy, 1.45f * s, col);
    }

    void drawStopGlyph(ui::Canvas& c, float cx, float cy, COLORREF col) const {
        const int half = std::max(3, static_cast<int>(std::lround(3.4f * scale())));
        const int ix = static_cast<int>(std::lround(cx)), iy = static_cast<int>(std::lround(cy));
        c.fillRound({ix - half, iy - half, ix + half, iy + half}, 1.2f * scale(), col);
    }

    void drawPlusGlyph(ui::Canvas& c, float cx, float cy, COLORREF col) const {
        const float s = scale();
        c.line(cx - 3.6f * s, cy, cx + 3.6f * s, cy, 1.45f * s, col);
        c.line(cx, cy - 3.6f * s, cx, cy + 3.6f * s, 1.45f * s, col);
    }

    void drawRefreshGlyph(ui::Canvas& c, float cx, float cy, COLORREF col) const {
        const float s = scale();
        const int r = static_cast<int>(std::lround(4.6f * s));
        const int ix = static_cast<int>(std::lround(cx)), iy = static_cast<int>(std::lround(cy));
        c.strokeRound({ix - r, iy - r, ix + r, iy + r}, 4.6f * s, 1.35f * s, col, 230);
        c.line(cx + 2.2f * s, cy - 4.8f * s, cx + 5.0f * s, cy - 4.5f * s, 1.35f * s, col);
        c.line(cx + 5.0f * s, cy - 4.5f * s, cx + 4.4f * s, cy - 1.7f * s, 1.35f * s, col);
    }

    void drawFolderGlyph(ui::Canvas& c, float cx, float cy, COLORREF col) const {
        const float s = scale();
        const int l = static_cast<int>(std::lround(cx - 5.4f * s));
        const int r = static_cast<int>(std::lround(cx + 5.4f * s));
        const int t = static_cast<int>(std::lround(cy - 3.2f * s));
        const int b = static_cast<int>(std::lround(cy + 4.4f * s));
        c.strokeRound({l, t, r, b}, 1.8f * s, 1.3f * s, col, 235);
        c.line(cx - 4.8f * s, cy - 4.5f * s, cx - 1.0f * s, cy - 4.5f * s, 1.4f * s, col);
        c.line(cx - 1.0f * s, cy - 4.5f * s, cx + 0.4f * s, cy - 3.2f * s, 1.3f * s, col);
    }

    void drawTrashGlyph(ui::Canvas& c, float cx, float cy, COLORREF col) const {
        const float s = scale();
        const int l = static_cast<int>(std::lround(cx - 4.0f * s));
        const int r = static_cast<int>(std::lround(cx + 4.0f * s));
        const int t = static_cast<int>(std::lround(cy - 2.6f * s));
        const int b = static_cast<int>(std::lround(cy + 4.8f * s));
        c.strokeRound({l, t, r, b}, 1.5f * s, 1.25f * s, col, 235);
        c.line(cx - 5.2f * s, cy - 2.8f * s, cx + 5.2f * s, cy - 2.8f * s, 1.3f * s, col);
        c.line(cx - 1.8f * s, cy - 4.4f * s, cx + 1.8f * s, cy - 4.4f * s, 1.35f * s, col);
        c.line(cx - 1.4f * s, cy - 0.8f * s, cx - 1.4f * s, cy + 2.8f * s, 1.15f * s, col);
        c.line(cx + 1.4f * s, cy - 0.8f * s, cx + 1.4f * s, cy + 2.8f * s, 1.15f * s, col);
    }

    void drawButtonPill(ui::Canvas& c, const menu::Palette& p, int id, RECT rc, const wchar_t* label,
                        bool primary = false, bool danger = false, bool disabled = false,
                        int glyph = 0 /*1=plus,2=play,3=stop,4=refresh,5=folder,6=trash*/) {
        addHit(id, rc, disabled);
        const float s = scale();
        const float rad = 6.5f * s;
        const bool hot = !disabled && hotHit == id;
        const bool down = !disabled && pressedHit == id;

        const COLORREF acc = accentOf(p);
        const COLORREF err = errorOf(p);
        COLORREF fill = p.hover;
        COLORREF ink = disabled ? p.muted : p.ink;
        unsigned fillA = disabled ? 75u : (hot ? 240u : 165u);

        if (primary && !disabled) {
            fill = danger ? err : acc;
            fillA = down ? 215u : (hot ? 255u : 238u);
            ink = contrastInkFor(fill, p);
        } else if (danger && hot && !disabled) {
            fill = err;
            fillA = 38u;
            ink = err;
        } else if (danger && !disabled) {
            ink = lerpColor(p.muted, err, 0.72f);
        }

        c.fillRound(rc, rad, fill, fillA);
        if (!primary) {
            c.strokeRound(rc, rad, 1.0f * s, (danger && hot && !disabled) ? err : p.edge, disabled ? 90u : 195u);
            if (!disabled)
                menu::drawRevealBorder(c, rc, rad, cursor, p, s, danger ? err : acc, 0.85f);
        }

        const float cy = (rc.top + rc.bottom) * 0.5f;
        const bool hasText = label && *label;
        if (!hasText) {
            const float cx = (rc.left + rc.right) * 0.5f;
            if (glyph == 1) drawPlusGlyph(c, cx, cy, ink);
            else if (glyph == 2) drawPlayGlyph(c, cx, cy, ink);
            else if (glyph == 3) drawStopGlyph(c, cx, cy, ink);
            else if (glyph == 4) drawRefreshGlyph(c, cx, cy, ink);
            else if (glyph == 5) drawFolderGlyph(c, cx, cy, ink);
            else if (glyph == 6) drawTrashGlyph(c, cx, cy, ink);
            return;
        }

        HFONT f = primary ? fontBold : fontRegular;
        if (glyph == 0) {
            c.text({rc.left + px(5), rc.top, rc.right - px(5), rc.bottom}, label, f, ink,
                   DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_END_ELLIPSIS | DT_NOPREFIX, 255, true);
        } else {
            const int tw = ui::textWidth(f, label, true);
            const int iconSpan = px(13);
            const int totalSpan = iconSpan + tw;
            const int startX = std::max<int>(rc.left + px(6), (rc.left + rc.right - totalSpan) / 2);
            const float gcx = static_cast<float>(startX) + 4.5f * s;
            if (glyph == 1) drawPlusGlyph(c, gcx, cy, ink);
            else if (glyph == 2) drawPlayGlyph(c, gcx, cy, ink);
            else if (glyph == 3) drawStopGlyph(c, gcx, cy, ink);
            c.text({startX + iconSpan, rc.top, rc.right - px(5), rc.bottom}, label, f, ink,
                   DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX, 255, true);
        }
    }

    void drawDropdownPill(ui::Canvas& c, const menu::Palette& p, int id, RECT rc, const std::wstring& text,
                          bool open, bool disabled) {
        addHit(id, rc, disabled);
        const float s = scale();
        const float rad = 6.5f * s;
        const bool hot = !disabled && (hotHit == id || open);
        const COLORREF acc = accentOf(p);
        const COLORREF cardFill = p.light ? RGB(255, 255, 255) : lerpColor(p.surface, p.hover, 0.35f);
        c.fillRound(rc, rad, hot ? p.hover : cardFill, disabled ? 105u : 235u);
        c.strokeRound(rc, rad, 1.0f * s, open ? acc : p.edge, open ? 235u : 200u);
        if (!disabled)
            menu::drawRevealBorder(c, rc, rad, cursor, p, s, acc, 0.85f);

        c.text({rc.left + px(10), rc.top, rc.right - px(24), rc.bottom}, text.c_str(), fontRegular,
               disabled ? p.muted : p.ink, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX, 255,
               true);
        drawChevronDown(c, static_cast<float>(rc.right - px(12)), (rc.top + rc.bottom) * 0.5f,
                        open ? acc : p.muted);
    }

    void paintTabRoutes(ui::Canvas& c, const menu::Palette& p, int totalW, int contentBottom) {
        const float s = scale();
        const int pad = px(12);
        const int gap = px(6);
        const bool busy = running || recording;
        const bool hasRoute = selectedRoute.has_value();
        const bool hasPoints = hasRoute && !selectedRoute->points.empty();
        const COLORREF acc = accentOf(p);
        const COLORREF warn = warnOf(p);

        int y = px(48);
        const int rowH = px(28);
        const int iconBtnW = px(28);
        const wchar_t* newLbl = i18n::tr(L"新建路线");
        const wchar_t* runLbl = i18n::tr(running ? L"停止" : L"运行此路线");
        const int newW = std::clamp(ui::textWidth(fontRegular, newLbl, true) + px(24), px(64), px(96));
        const int runW = std::clamp(ui::textWidth(fontBold, runLbl, true) + px(26), px(72), px(108));
        const int rightTotal = newW + runW + iconBtnW * 3 + gap * 5;
        const int comboW = std::max(px(108), totalW - pad * 2 - rightTotal);

        RECT rcCombo{pad, y, pad + comboW, y + rowH};
        if (dropdown == DropdownKind::routeSelect)
            dropdownAnchor = rcCombo;
        std::wstring routeTitle = selectedRoute ? selectedRoute->name
                                                : (routeKeys.empty() ? std::wstring(i18n::tr(L"起点：未选择路线"))
                                                                     : selectedRouteKey());
        drawDropdownPill(c, p, hitRouteDropdown, rcCombo, routeTitle, dropdown == DropdownKind::routeSelect,
                         busy || routeKeys.empty());

        int x = rcCombo.right + gap;
        drawButtonPill(c, p, hitNewToggle, {x, y, x + newW, y + rowH}, newLbl, newFormVisible, false, busy, 1);
        x += newW + gap;
        drawButtonPill(c, p, hitRunSingle, {x, y, x + runW, y + rowH}, runLbl, true, running,
                       !running && !hasPoints, running ? 3 : 2);
        x += runW + gap;
        drawButtonPill(c, p, hitRefresh, {x, y, x + iconBtnW, y + rowH}, nullptr, false, false, busy, 4);
        x += iconBtnW + gap;
        drawButtonPill(c, p, hitOpenFolder, {x, y, x + iconBtnW, y + rowH}, nullptr, false, false, false, 5);
        x += iconBtnW + gap;
        drawButtonPill(c, p, hitDeleteRoute, {x, y, totalW - pad, y + rowH}, nullptr, false, true, busy || !hasRoute, 6);

        y += rowH + px(6);

        if (newFormVisible && !busy) {
            const int stripH = px(28);
            const COLORREF inputBg = p.light ? RGB(255, 255, 255) : lerpColor(p.surface, RGB(0, 0, 0), 0.22f);
            c.fillRound(editFrameRect, 6.0f * s, inputBg, 255);
            c.strokeRound(editFrameRect, 6.0f * s, 1.15f * s, acc, 220);

            int nx = editFrameRect.right + px(6);
            const wchar_t* typeLbl = i18n::tr(kBuiltinRouteTypes[newRouteTypeIdx].label);
            drawButtonPill(c, p, hitNewTypeToggle, {nx, y, nx + px(78), y + stripH}, typeLbl, false, false, false);
            nx += px(78) + px(6);
            drawButtonPill(c, p, hitNewStart, {nx, y, nx + px(70), y + stripH}, i18n::tr(L"开始录制"), true, false,
                           false);
            nx += px(70) + px(6);
            drawButtonPill(c, p, hitNewCancel, {nx, y, totalW - pad, y + stripH}, i18n::tr(L"取消"), false, false,
                           false);
            y += stripH + px(6);
        }

        const int metaH = px(24);
        const wchar_t* walkLbl = i18n::tr(L"单次导航");
        const wchar_t* shinyLbl = i18n::tr(L"刷闪");
        const int wWalk = ui::textWidth(fontSmall, walkLbl, true) + px(18);
        const int wShiny = ui::textWidth(fontSmall, shinyLbl, true) + px(18);
        const RECT segTrack{pad, y, pad + wWalk + wShiny + px(4), y + metaH};
        c.fillRound(segTrack, 6.0f * s, p.hover, 150);
        c.strokeRound(segTrack, 6.0f * s, 1.0f * s, p.edge, 175);

        const bool isShiny = selectedRoute && selectedRoute->typeId == kRouteTypeShiny;
        const RECT rWalk{segTrack.left + px(2), y + px(2), segTrack.left + px(2) + wWalk, y + metaH - px(2)};
        const RECT rShiny{rWalk.right, y + px(2), segTrack.right - px(2), y + metaH - px(2)};
        addHit(hitTypeWalk, rWalk, busy || !hasRoute);
        addHit(hitTypeShiny, rShiny, busy || !hasRoute);
        if (hasRoute && !isShiny)
            c.fillRound(rWalk, 4.8f * s, acc, 235);
        else if (hasRoute && isShiny)
            c.fillRound(rShiny, 4.8f * s, warn, 235);

        c.text(rWalk, walkLbl, fontSmall,
               (hasRoute && !isShiny) ? contrastInkFor(acc, p) : p.muted,
               DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX, 255, true);
        c.text(rShiny, shinyLbl, fontSmall,
               (hasRoute && isShiny) ? contrastInkFor(warn, p) : p.muted,
               DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX, 255, true);

        const std::wstring originLine = originSummaryText();
        c.text({segTrack.right + px(10), y, totalW - pad, y + metaH}, originLine.c_str(), fontSmall, p.muted,
               DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_END_ELLIPSIS | DT_NOPREFIX, 255, true);

        y += metaH + px(6);

        const int dockH = px(30);
        const int cardBottom = std::max(y + px(64), contentBottom - dockH - px(8));
        segCardRect = {pad, y, totalW - pad, cardBottom};
        const COLORREF cardBg = p.light ? RGB(255, 255, 255) : lerpColor(p.surface, p.hover, 0.28f);
        c.fillRound(segCardRect, 8.0f * s, cardBg, 220);
        c.strokeRound(segCardRect, 8.0f * s, 1.0f * s, p.edge, 195);

        const int itemH = px(28);
        const int itemGap = px(3);
        const int stepY = itemH + itemGap;
        const int innerTop = segCardRect.top + px(6);
        const int innerBot = segCardRect.bottom - px(6);
        const int visibleRows = std::max(1, (innerBot - innerTop + itemGap) / stepY);
        const int totalSegs = selectedRoute ? static_cast<int>(selectedRoute->points.size()) : 0;
        segScroll = std::clamp(segScroll, 0, std::max(0, totalSegs - visibleRows));

        c.setClip({segCardRect.left + 2, segCardRect.top + 2, segCardRect.right - 2, segCardRect.bottom - 2});
        if (totalSegs == 0) {
            c.text(segCardRect, i18n::tr(hasRoute ? L"路段列表" : L"起点：未选择路线"), fontRegular, p.muted,
                   DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
        } else {
            for (int vi = 0; vi < visibleRows && (segScroll + vi) < totalSegs; ++vi) {
                const int idx = segScroll + vi;
                const int ry = innerTop + vi * stepY;
                const RECT rowRc{segCardRect.left + px(6), ry, segCardRect.right - px(10), ry + itemH};
                const bool sel = (idx == selectedSegIdx);
                const bool rowHot = ptIn(rowRc, cursor) && dropdown == DropdownKind::none;
                addHit(hitSegRowBase + idx, rowRc, false);

                if (sel || rowHot) {
                    c.fillRound(rowRc, 5.5f * s, sel ? acc : p.hover, sel ? (p.light ? 28u : 42u) : 135u);
                    if (sel)
                        c.strokeRound(rowRc, 5.5f * s, 1.0f * s, acc, 145u);
                }

                const RECT badgeRc{rowRc.left + px(6), ry + px(5), rowRc.left + px(28), ry + itemH - px(5)};
                c.fillRound(badgeRc, 4.0f * s, sel ? acc : p.hover, sel ? 225u : 185u);
                const std::wstring numStr = std::to_wstring(idx + 1);
                c.text(badgeRc, numStr.c_str(), fontSmall, sel ? contrastInkFor(acc, p) : p.muted,
                       DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX, 255, true);

                int rightLim = rowRc.right - px(6);
                if (!busy && (sel || rowHot)) {
                    const wchar_t* redoLbl = i18n::tr(L"重录选中段");
                    const wchar_t* prevLbl = i18n::tr(L"预览选中段");
                    const int bwRedo = std::max(px(58), ui::textWidth(fontRegular, redoLbl, true) + px(14));
                    const int bwPrev = std::max(px(58), ui::textWidth(fontRegular, prevLbl, true) + px(14));
                    const RECT rRedo{rightLim - bwRedo, ry + px(3), rightLim, ry + itemH - px(3)};
                    rightLim = rRedo.left - px(4);
                    const RECT rPrev{rightLim - bwPrev, ry + px(3), rightLim, ry + itemH - px(3)};
                    rightLim = rPrev.left - px(6);
                    drawButtonPill(c, p, hitSegPreviewBase + idx, rPrev, prevLbl, false, false, false);
                    drawButtonPill(c, p, hitSegRedoBase + idx, rRedo, redoLbl, false, false, false);
                }

                const std::wstring coordTxt = formatCoordOnly(selectedRoute->points[static_cast<std::size_t>(idx)]);
                c.text({badgeRc.right + px(8), ry, rightLim, ry + itemH}, coordTxt.c_str(), fontRegular, p.ink,
                       DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX, 255, true);
            }

            if (totalSegs > visibleRows) {
                const int trackH = innerBot - innerTop;
                const int thumbH = std::max(px(18), trackH * visibleRows / totalSegs);
                const int maxScroll = totalSegs - visibleRows;
                const int thumbY = innerTop + (trackH - thumbH) * segScroll / std::max(1, maxScroll);
                c.fillRound({segCardRect.right - px(6), thumbY, segCardRect.right - px(3), thumbY + thumbH},
                            1.5f * s, p.muted, 130);
            }
        }
        c.clearClip();

        const int dy = contentBottom - dockH;
        if (recording) {
            const RECT bannerRc{pad, dy, totalW - pad, dy + dockH};
            c.fillRound(bannerRc, 7.0f * s, warn, p.light ? 30u : 38u);
            c.strokeRound(bannerRc, 7.0f * s, 1.15f * s, warn, 220u);
            c.fillCircle(static_cast<float>(bannerRc.left + px(12)), (bannerRc.top + bannerRc.bottom) * 0.5f,
                         3.6f * s, warn, 255);

            const int btnW = px(78);
            const RECT rCancel{bannerRc.right - px(4) - btnW, dy + px(3), bannerRc.right - px(4),
                               dy + dockH - px(3)};
            const RECT rSave{rCancel.left - px(5) - btnW, dy + px(3), rCancel.left - px(5), dy + dockH - px(3)};
            drawButtonPill(c, p, hitSaveRec, rSave, i18n::tr(L"保存录制"), true, false, false);
            drawButtonPill(c, p, hitCancelRec, rCancel, i18n::tr(L"取消录制"), false, false, false);

            const std::wstring recHint = statusRaw.empty() ? std::wstring(i18n::tr(L"开始录制")) : i18n::display(statusRaw);
            c.text({bannerRc.left + px(22), dy, rSave.left - px(6), dy + dockH}, recHint.c_str(), fontSmall, p.ink,
                   DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX, 255, true);
        } else {
            const int addSegW = std::clamp(ui::textWidth(fontBold, i18n::tr(L"追加路段"), true) + px(28), px(96), px(142));
            const int qAddW = std::clamp(ui::textWidth(fontRegular, i18n::tr(L"加入队列"), true) + px(26), px(92), px(136));
            drawButtonPill(c, p, hitAppendSeg, {pad, dy, pad + addSegW, dy + dockH}, i18n::tr(L"追加路段"), true,
                           false, busy || !hasRoute, 1);
            drawButtonPill(c, p, hitQuickQueueCurrent, {totalW - pad - qAddW, dy, totalW - pad, dy + dockH},
                           i18n::tr(L"加入队列"), false, false, busy || !hasRoute, 1);
        }
    }

    void paintTabQueue(ui::Canvas& c, const menu::Palette& p, int totalW, int contentBottom) {
        const float s = scale();
        const int pad = px(12);
        const int gap = px(6);
        const bool busy = running || recording;
        const COLORREF acc = accentOf(p);
        const COLORREF warn = warnOf(p);
        const COLORREF ok = okOf(p);
        const COLORREF err = errorOf(p);

        int y = px(48);
        const int rowH = px(28);
        const int loadW = std::clamp(ui::textWidth(fontRegular, i18n::tr(L"加载方案"), true) + px(18), px(64), px(92));
        const int saveW = std::clamp(ui::textWidth(fontRegular, i18n::tr(L"保存方案"), true) + px(18), px(64), px(92));
        const int delW = px(28);
        const int comboW = std::max(px(110), totalW - pad * 2 - loadW - saveW - delW - gap * 3);

        RECT rcPlan{pad, y, pad + comboW, y + rowH};
        if (dropdown == DropdownKind::planSelect)
            dropdownAnchor = rcPlan;
        const LRESULT pSel = SendDlgItemMessageW(hwnd, planComboId, CB_GETCURSEL, 0, 0);
        const bool hasPlan = !plans.empty() && pSel >= 0 && static_cast<std::size_t>(pSel) < plans.size();
        const std::wstring planLabel = hasPlan
                                           ? (std::wstring(i18n::tr(L"路线方案")) + L": " + plans[static_cast<std::size_t>(pSel)])
                                           : std::wstring(i18n::tr(L"路线方案"));
        drawDropdownPill(c, p, hitPlanDropdown, rcPlan, planLabel, dropdown == DropdownKind::planSelect,
                         busy || plans.empty());

        int x = rcPlan.right + gap;
        drawButtonPill(c, p, hitPlanLoad, {x, y, x + loadW, y + rowH}, i18n::tr(L"加载方案"), false, false,
                       busy || !hasPlan);
        x += loadW + gap;
        drawButtonPill(c, p, hitPlanSaveToggle, {x, y, x + saveW, y + rowH}, i18n::tr(L"保存方案"), planFormVisible,
                       false, busy || queueKeys.empty());
        x += saveW + gap;
        drawButtonPill(c, p, hitPlanDelete, {x, y, totalW - pad, y + rowH}, nullptr, false, true, busy || !hasPlan, 6);

        y += rowH + px(6);

        if (planFormVisible && !busy) {
            const int stripH = px(28);
            const COLORREF inputBg = p.light ? RGB(255, 255, 255) : lerpColor(p.surface, RGB(0, 0, 0), 0.22f);
            c.fillRound(editFrameRect, 6.0f * s, inputBg, 255);
            c.strokeRound(editFrameRect, 6.0f * s, 1.15f * s, acc, 220);

            int nx = editFrameRect.right + px(6);
            drawButtonPill(c, p, hitPlanSaveCommit, {nx, y, nx + px(68), y + stripH}, i18n::tr(L"保存方案"), true,
                           false, false);
            nx += px(68) + px(6);
            drawButtonPill(c, p, hitPlanSaveCancel, {nx, y, totalW - pad, y + stripH}, i18n::tr(L"取消"), false,
                           false, false);
            y += stripH + px(6);
        }

        const int dockH = px(32);
        const int addRowH = px(28);
        const int cardBottom = std::max(y + px(68), contentBottom - dockH - addRowH - px(14));
        queueCardRect = {pad, y, totalW - pad, cardBottom};
        const COLORREF cardBg = p.light ? RGB(255, 255, 255) : lerpColor(p.surface, p.hover, 0.28f);
        c.fillRound(queueCardRect, 8.0f * s, cardBg, 220);
        c.strokeRound(queueCardRect, 8.0f * s, 1.0f * s, p.edge, 195);

        const int itemH = px(28);
        const int itemGap = px(3);
        const int stepY = itemH + itemGap;
        const int innerTop = queueCardRect.top + px(6);
        const int innerBot = queueCardRect.bottom - px(6);
        const int visibleRows = std::max(1, (innerBot - innerTop + itemGap) / stepY);
        const int totalQ = static_cast<int>(queueKeys.size());
        queueScroll = std::clamp(queueScroll, 0, std::max(0, totalQ - visibleRows));

        c.setClip({queueCardRect.left + 2, queueCardRect.top + 2, queueCardRect.right - 2, queueCardRect.bottom - 2});
        if (totalQ == 0) {
            c.text(queueCardRect, i18n::tr(L"运行队列"), fontRegular, p.muted,
                   DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
        } else {
            for (int vi = 0; vi < visibleRows && (queueScroll + vi) < totalQ; ++vi) {
                const int idx = queueScroll + vi;
                const int ry = innerTop + vi * stepY;
                const RECT rowRc{queueCardRect.left + px(6), ry, queueCardRect.right - px(10), ry + itemH};
                const bool sel = (idx == selectedQueueIdx);
                const bool rowHot = ptIn(rowRc, cursor) && dropdown == DropdownKind::none;
                addHit(hitQueueRowBase + idx, rowRc, false);

                if (sel || rowHot) {
                    c.fillRound(rowRc, 5.5f * s, sel ? acc : p.hover, sel ? (p.light ? 28u : 42u) : 135u);
                    if (sel)
                        c.strokeRound(rowRc, 5.5f * s, 1.0f * s, acc, 145u);
                }

                const auto& key = queueKeys[static_cast<std::size_t>(idx)];
                const auto it = std::find_if(loadedRoutes.begin(), loadedRoutes.end(),
                                             [&](const Route& r) { return r.key == key; });
                const bool valid = (it != loadedRoutes.end());
                const bool shiny = valid && it->typeId == kRouteTypeShiny;

                c.fillCircle(static_cast<float>(rowRc.left + px(11)), (rowRc.top + rowRc.bottom) * 0.5f, 3.2f * s,
                             !valid ? err : (running ? acc : ok), 245);

                int rightLim = rowRc.right - px(4);
                if (!busy) {
                    const int mb = px(22);
                    const RECT rRem{rightLim - mb, ry + px(3), rightLim, ry + itemH - px(3)};
                    rightLim = rRem.left - px(3);
                    const RECT rDn{rightLim - mb, ry + px(3), rightLim, ry + itemH - px(3)};
                    rightLim = rDn.left - px(3);
                    const RECT rUp{rightLim - mb, ry + px(3), rightLim, ry + itemH - px(3)};
                    rightLim = rUp.left - px(6);

                    drawButtonPill(c, p, hitQueueUpBase + idx, rUp, L"↑", false, false, idx == 0);
                    drawButtonPill(c, p, hitQueueDownBase + idx, rDn, L"↓", false, false, idx + 1 >= totalQ);
                    drawButtonPill(c, p, hitQueueRemoveBase + idx, rRem, L"✕", false, true, false);
                }

                if (valid) {
                    const wchar_t* tagTxt = i18n::tr(routeTypeLabel(it->typeId));
                    const int tagW = ui::textWidth(fontSmall, tagTxt, true) + px(12);
                    const RECT tagRc{rightLim - tagW, ry + px(5), rightLim, ry + itemH - px(5)};
                    c.fillRound(tagRc, 4.0f * s, shiny ? warn : acc, p.light ? 30u : 42u);
                    c.text(tagRc, tagTxt, fontSmall, shiny ? warn : acc,
                           DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX, 255, true);
                    rightLim = tagRc.left - px(6);
                }

                const std::wstring rowTitle =
                    std::to_wstring(idx + 1) + L". " + (valid ? it->name : (std::wstring(i18n::tr(L"不可用")) + L" · " + key));
                c.text({rowRc.left + px(22), ry, rightLim, ry + itemH}, rowTitle.c_str(), fontRegular,
                       valid ? p.ink : err, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX, 255,
                       true);
            }

            if (totalQ > visibleRows) {
                const int trackH = innerBot - innerTop;
                const int thumbH = std::max(px(18), trackH * visibleRows / totalQ);
                const int maxScroll = totalQ - visibleRows;
                const int thumbY = innerTop + (trackH - thumbH) * queueScroll / std::max(1, maxScroll);
                c.fillRound({queueCardRect.right - px(6), thumbY, queueCardRect.right - px(3), thumbY + thumbH},
                            1.5f * s, p.muted, 130);
            }
        }
        c.clearClip();

        const int ay = queueCardRect.bottom + px(6);
        const int addBtnW = std::clamp(ui::textWidth(fontRegular, i18n::tr(L"加入队列"), true) + px(24), px(82), px(120));
        RECT rcAddCombo{pad, ay, totalW - pad - addBtnW - gap, ay + addRowH};
        if (dropdown == DropdownKind::queueAddSelect)
            dropdownAnchor = rcAddCombo;
        const LRESULT qaSel = SendDlgItemMessageW(hwnd, queueAddComboId, CB_GETCURSEL, 0, 0);
        std::wstring qaTitle = i18n::tr(L"路线列表");
        if (qaSel >= 0 && static_cast<std::size_t>(qaSel) < routeKeys.size()) {
            const auto& k = routeKeys[static_cast<std::size_t>(qaSel)];
            const auto it = std::find_if(loadedRoutes.begin(), loadedRoutes.end(),
                                         [&](const Route& r) { return r.key == k; });
            qaTitle = it != loadedRoutes.end() ? it->name : k;
        }
        drawDropdownPill(c, p, hitQueueAddDropdown, rcAddCombo, qaTitle, dropdown == DropdownKind::queueAddSelect,
                         busy || routeKeys.empty());
        drawButtonPill(c, p, hitQueueAddBtn, {rcAddCombo.right + gap, ay, totalW - pad, ay + addRowH},
                       i18n::tr(L"加入队列"), false, false, busy || routeKeys.empty(), 1);

        const int dy = contentBottom - dockH;
        const int swW = px(36), swH = px(20);
        const int swY = dy + (dockH - swH) / 2;
        const wchar_t* repLbl = i18n::tr(L"循环运行");
        const int repTextW = ui::textWidth(fontRegular, repLbl, true);
        const RECT repHit{pad, dy, pad + swW + px(8) + repTextW + px(6), dy + dockH};
        addHit(hitRepeatToggle, repHit, busy);

        const RECT swTrack{pad, swY, pad + swW, swY + swH};
        c.fillRound(swTrack, swH * 0.5f, queueRepeat ? acc : p.hover, busy ? 110u : 235u);
        if (!queueRepeat)
            c.strokeRound(swTrack, swH * 0.5f, 1.0f * s, p.edge, 200u);
        const float knobR = (swH - px(6)) * 0.5f;
        const float knobCx = queueRepeat ? static_cast<float>(swTrack.right - px(3)) - knobR
                                         : static_cast<float>(swTrack.left + px(3)) + knobR;
        c.fillCircle(knobCx, (swTrack.top + swTrack.bottom) * 0.5f, knobR,
                     queueRepeat ? contrastInkFor(acc, p) : p.muted, 255);
        c.text({swTrack.right + px(8), dy, repHit.right, dy + dockH}, repLbl, fontRegular,
               busy ? p.muted : p.ink, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX, 255, true);

        const wchar_t* ctaLbl = i18n::tr(running ? L"停止" : L"运行队列");
        const int ctaW = std::clamp(ui::textWidth(fontBold, ctaLbl, true) + px(42), px(118), px(164));
        const RECT ctaRc{totalW - pad - ctaW, dy, totalW - pad, dy + dockH};
        drawButtonPill(c, p, hitRunQueue, ctaRc, ctaLbl, true, running, !running && queueKeys.empty(), running ? 3 : 2);

        const wchar_t* mergeLbl = i18n::tr(L"合并队列");
        const int mergeW = std::clamp(ui::textWidth(fontRegular, mergeLbl, true) + px(22), px(74), px(108));
        if (ctaRc.left - gap - mergeW >= repHit.right + gap) {
            drawButtonPill(c, p, hitQueueMerge, {ctaRc.left - gap - mergeW, dy, ctaRc.left - gap, dy + dockH},
                           mergeLbl, false, false, busy || queueKeys.size() < 2, 1);
        }
    }

    void paintDropdownOverlay(ui::Canvas& c, const menu::Palette& p, int totalW, int totalH) {
        dropdownBox = {};
        if (dropdown == DropdownKind::none)
            return;
        int selIdx = -1;
        const auto items = currentDropdownItems(selIdx);
        if (items.empty()) {
            dropdown = DropdownKind::none;
            return;
        }
        const float s = scale();
        const int rowH = px(28);
        const int maxVis = std::min<int>(6, static_cast<int>(items.size()));
        const int boxH = maxVis * rowH + px(8);
        const int boxW = std::max(px(150), static_cast<int>(dropdownAnchor.right - dropdownAnchor.left));
        int bx = std::clamp<int>(dropdownAnchor.left, px(8), std::max(px(8), totalW - boxW - px(8)));
        int by = dropdownAnchor.bottom + px(4);
        if (by + boxH > totalH - px(8))
            by = std::max(px(8), static_cast<int>(dropdownAnchor.top) - boxH - px(4));
        dropdownBox = {bx, by, bx + boxW, by + boxH};

        dropdownScroll = std::clamp(dropdownScroll, 0, std::max(0, static_cast<int>(items.size()) - maxVis));
        const COLORREF popBg = p.light ? RGB(255, 255, 255) : lerpColor(p.surface, RGB(12, 16, 24), 0.35f);
        const COLORREF acc = accentOf(p);
        c.fillRound(dropdownBox, 8.0f * s, popBg, 252);
        c.strokeRound(dropdownBox, 8.0f * s, 1.2f * s, acc, 210);

        for (int vi = 0; vi < maxVis; ++vi) {
            const int idx = dropdownScroll + vi;
            const int ry = by + px(4) + vi * rowH;
            const RECT itemRc{bx + px(4), ry, bx + boxW - px(4), ry + rowH};
            const int hid = hitDropItemBase + idx;
            addHit(hid, itemRc, false);
            const bool isSel = (idx == selIdx);
            const bool isHot = (hotHit == hid);
            if (isHot || isSel)
                c.fillRound(itemRc, 5.0f * s, isHot ? p.hover : acc, isHot ? 210u : (p.light ? 26u : 40u));
            if (isSel) {
                const float cy = (itemRc.top + itemRc.bottom) * 0.5f;
                const float lx = static_cast<float>(itemRc.left + px(8));
                c.line(lx, cy, lx + 2.8f * s, cy + 2.8f * s, 1.5f * s, acc);
                c.line(lx + 2.8f * s, cy + 2.8f * s, lx + 7.6f * s, cy - 3.0f * s, 1.5f * s, acc);
            }
            c.text({itemRc.left + px(22), itemRc.top, itemRc.right - px(8), itemRc.bottom}, items[idx].c_str(),
                   isSel ? fontBold : fontRegular, isSel ? acc : p.ink,
                   DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX, 255, true);
        }
    }

    void paint(HDC targetDc, bool printing = false) {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const int w = rc.right - rc.left;
        const int hgt = rc.bottom - rc.top;
        if (w <= 0 || hgt <= 0)
            return;

        if (!frameBuf.begin(targetDc, w, hgt))
            return;

        const menu::Palette p = menu::palette();
        const float s = scale();
        const bool glass = materialGlass && !printing && !p.highContrast;
        const ui::Pixel baseFill = ui::premultiply(p.surface, glass ? (p.light ? 228u : 222u) : 255u);

        ui::Canvas c(frameBuf.dc(), frameBuf.pixels(), w, hgt);
        c.clear(baseFill);
        hits.clear();

        const COLORREF acc = accentOf(p);
        const COLORREF ok = okOf(p);
        const COLORREF warn = warnOf(p);
        const COLORREF err = errorOf(p);

        const int hdrH = px(40);
        const int pad = px(12);
        c.fillRound({pad, px(12), pad + px(4), px(28)}, 2.0f * s, acc, 245);
        const wchar_t* winTitle = i18n::tr(L"路线管理");
        const int titleLeft = pad + px(11);
        const int titleW = ui::textWidth(fontBold, winTitle, true);
        c.text({titleLeft, 0, titleLeft + titleW + px(4), hdrH}, winTitle, fontBold, p.ink,
               DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX, 255, true);

        const COLORREF stateCol = recording ? warn : (running ? acc : ok);
        c.fillCircle(static_cast<float>(titleLeft + titleW + px(11)), hdrH * 0.5f, 3.3f * s, stateCol, 240);

        const int sysBtnSz = px(26);
        const int sysY = (hdrH - sysBtnSz) / 2;
        const RECT rcClose{w - pad - sysBtnSz, sysY, w - pad, sysY + sysBtnSz};
        const RECT rcMin{rcClose.left - px(4) - sysBtnSz, sysY, rcClose.left - px(4), sysY + sysBtnSz};
        addHit(hitMinimize, rcMin, false);
        addHit(hitClose, rcClose, false);

        if (hotHit == hitMinimize)
            c.fillRound(rcMin, 5.5f * s, p.hover, 215);
        if (hotHit == hitClose)
            c.fillRound(rcClose, 5.5f * s, err, 225);

        const float minCx = (rcMin.left + rcMin.right) * 0.5f, minCy = (rcMin.top + rcMin.bottom) * 0.5f;
        c.line(minCx - 4.2f * s, minCy, minCx + 4.2f * s, minCy, 1.35f * s, p.ink);

        const float clsCx = (rcClose.left + rcClose.right) * 0.5f, clsCy = (rcClose.top + rcClose.bottom) * 0.5f;
        const COLORREF clsInk = (hotHit == hitClose) ? RGB(255, 255, 255) : p.ink;
        c.line(clsCx - 3.8f * s, clsCy - 3.8f * s, clsCx + 3.8f * s, clsCy + 3.8f * s, 1.35f * s, clsInk);
        c.line(clsCx + 3.8f * s, clsCy - 3.8f * s, clsCx - 3.8f * s, clsCy + 3.8f * s, 1.35f * s, clsInk);

        const std::wstring tab0Txt =
            std::wstring(i18n::tr(L"路线列表")) + L" · " + std::to_wstring(loadedRoutes.size());
        const std::wstring tab1Txt =
            std::wstring(i18n::tr(L"运行队列")) + L" · " + std::to_wstring(queueKeys.size());
        const int t0Want = ui::textWidth(fontSmall, tab0Txt.c_str(), true) + px(18);
        const int t1Want = ui::textWidth(fontSmall, tab1Txt.c_str(), true) + px(18);
        const int tabsRight = rcMin.left - px(10);
        const int minTabsLeft = titleLeft + titleW + px(14);
        const int maxTabsW = std::max(px(108), tabsRight - minTabsLeft);
        const int wantTotal = t0Want + t1Want + px(6);
        const int tabsW = std::min(wantTotal, maxTabsW);
        const int innerW = std::max(px(100), tabsW - px(6));
        const int t0W = (wantTotal <= maxTabsW)
                            ? t0Want
                            : std::clamp(innerW * t0Want / std::max(1, t0Want + t1Want), px(48), innerW - px(48));
        const int t1W = innerW - t0W;
        const int tabsLeft = std::max(0, tabsRight - tabsW);
        const int tabH = px(26);
        const int tabY = (hdrH - tabH) / 2;
        const RECT tabTrack{tabsLeft, tabY, tabsRight, tabY + tabH};
        c.fillRound(tabTrack, 6.5f * s, p.hover, 165);
        c.strokeRound(tabTrack, 6.5f * s, 1.0f * s, p.edge, 185);

        const RECT rcTab0{tabTrack.left + px(3), tabY + px(2), tabTrack.left + px(3) + t0W, tabY + tabH - px(2)};
        const RECT rcTab1{rcTab0.right, tabY + px(2), tabTrack.right - px(3), tabY + tabH - px(2)};
        addHit(hitTabRoutes, rcTab0, false);
        addHit(hitTabQueue, rcTab1, false);

        const RECT activePill = (activeTab == 0) ? rcTab0 : rcTab1;
        c.fillRound(activePill, 5.0f * s, acc, 238);
        c.text(rcTab0, tab0Txt.c_str(), activeTab == 0 ? fontBold : fontSmall,
               activeTab == 0 ? contrastInkFor(acc, p) : (hotHit == hitTabRoutes ? p.ink : p.muted),
               DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_END_ELLIPSIS | DT_NOPREFIX, 255, true);
        c.text(rcTab1, tab1Txt.c_str(), activeTab == 1 ? fontBold : fontSmall,
               activeTab == 1 ? contrastInkFor(acc, p) : (hotHit == hitTabQueue ? p.ink : p.muted),
               DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_END_ELLIPSIS | DT_NOPREFIX, 255, true);

        c.line(0.0f, static_cast<float>(hdrH), static_cast<float>(w), static_cast<float>(hdrH), 1.0f, p.edge, 170);

        const int footH = px(24);
        const int contentBottom = hgt - footH - px(8);
        c.line(0.0f, static_cast<float>(hgt - footH), static_cast<float>(w), static_cast<float>(hgt - footH), 1.0f,
               p.edge, 165);
        const std::wstring statusDisp =
            statusRaw.empty() ? originSummaryText() : i18n::display(statusRaw);
        const bool isErr = !statusRaw.empty() && menu::isErrorStatusText(statusRaw);
        const COLORREF footDot = isErr ? err : (recording ? warn : (running ? acc : ok));
        c.fillCircle(static_cast<float>(pad + px(4)), static_cast<float>(hgt - footH / 2), 3.0f * s, footDot, 235);
        c.text({pad + px(14), hgt - footH, w - pad, hgt}, statusDisp.c_str(), fontSmall, isErr ? err : p.muted,
               DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX, 255, true);

        if (activeTab == 0)
            paintTabRoutes(c, p, w, contentBottom);
        else
            paintTabQueue(c, p, w, contentBottom);

        paintDropdownOverlay(c, p, w, hgt);

        if (!glass)
            c.strokeRound({0, 0, w, hgt}, 8.0f * s, 1.0f * s, p.edge, 255);

        frameBuf.present(targetDc, w, hgt);
    }
};

std::unique_ptr<WindowState> current;

LRESULT CALLBACK windowProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        auto* self = static_cast<WindowState*>(cs->lpCreateParams);
        self->hwnd = w;
        SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    auto* self = reinterpret_cast<WindowState*>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (!self)
        return DefWindowProcW(w, msg, wp, lp);

    switch (msg) {
    case WM_CREATE:
        return self->init() ? 0 : -1;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(w, &ps);
        self->paint(dc, false);
        EndPaint(w, &ps);
        return 0;
    }

    case WM_PRINTCLIENT:
        if (wp)
            self->paint(reinterpret_cast<HDC>(wp), true);
        return 0;

    case WM_CTLCOLOREDIT: {
        HDC edDc = reinterpret_cast<HDC>(wp);
        const menu::Palette pal = menu::palette();
        const COLORREF bg = pal.light ? RGB(255, 255, 255) : lerpColor(pal.surface, RGB(0, 0, 0), 0.22f);
        SetTextColor(edDc, pal.ink);
        SetBkColor(edDc, bg);
        if (!self->editBrush || self->editBrushColor != bg) {
            if (self->editBrush)
                DeleteObject(self->editBrush);
            self->editBrush = CreateSolidBrush(bg);
            self->editBrushColor = bg;
        }
        return reinterpret_cast<LRESULT>(self->editBrush);
    }

    case WM_TIMER:
        if (wp == kThemeWatchTimer)
            self->syncThemeMaterial(false);
        return 0;

    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
        self->syncThemeMaterial(true);
        return 0;

    case WM_SIZE:
        self->dropdown = DropdownKind::none;
        self->positionInlineEdits();
        self->invalidate();
        return 0;

    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        mmi->ptMinTrackSize.x = self->px(430);
        mmi->ptMinTrackSize.y = self->px(328);
        return 0;
    }

    case WM_DPICHANGED: {
        self->dpi = HIWORD(wp);
        const RECT* suggested = reinterpret_cast<const RECT*>(lp);
        self->updateFonts();
        SetWindowPos(w, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                     suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        self->positionInlineEdits();
        self->invalidate();
        return 0;
    }

    case WM_NCHITTEST: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(w, &pt);
        RECT rc{};
        GetClientRect(w, &rc);
        if (self->dropdown == DropdownKind::none && !IsZoomed(w)) {
            const int b = self->px(5);
            const bool L = pt.x < b, R = pt.x >= rc.right - b;
            const bool T = pt.y < b, B = pt.y >= rc.bottom - b;
            if (T && L) return HTTOPLEFT;
            if (T && R) return HTTOPRIGHT;
            if (B && L) return HTBOTTOMLEFT;
            if (B && R) return HTBOTTOMRIGHT;
            if (L) return HTLEFT;
            if (R) return HTRIGHT;
            if (T) return HTTOP;
            if (B) return HTBOTTOM;
        }
        if (self->dropdown == DropdownKind::none && pt.y < self->px(40) && self->hitAt(pt) == hitNone)
            return HTCAPTION;
        return HTCLIENT;
    }

    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            return TRUE;
        }
        break;

    case WM_MOUSEMOVE: {
        self->cursor = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (!self->trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, w, 0};
            self->trackingMouse = TrackMouseEvent(&tme) != FALSE;
        }
        const int nextHot = self->hitAt(self->cursor);
        const ULONGLONG now = GetTickCount64();
        if (nextHot != self->hotHit || now - self->lastMovePaint >= 15) {
            self->hotHit = nextHot;
            self->lastMovePaint = now;
            self->invalidate();
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        self->trackingMouse = false;
        self->cursor = {-9999, -9999};
        if (self->hotHit != hitNone) {
            self->hotHit = hitNone;
            self->invalidate();
        }
        return 0;

    case WM_CAPTURECHANGED:
        if (self->pressedHit != hitNone) {
            self->pressedHit = hitNone;
            self->invalidate();
        }
        return 0;

    case WM_LBUTTONDOWN: {
        SetFocus(w);
        const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        self->cursor = pt;
        const int hit = self->hitAt(pt);
        if (self->dropdown != DropdownKind::none) {
            if (!ptIn(self->dropdownBox, pt) &&
                hit != hitRouteDropdown && hit != hitPlanDropdown && hit != hitQueueAddDropdown) {
                self->dropdown = DropdownKind::none;
                self->pressedHit = hitNone;
                self->invalidate();
                return 0;
            }
            if (ptIn(self->dropdownBox, pt) && hit == hitNone)
                return 0;
        }
        self->pressedHit = hit;
        if (hit != hitNone)
            SetCapture(w);
        self->invalidate();
        return 0;
    }

    case WM_LBUTTONUP: {
        const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        self->cursor = pt;
        const int hit = self->hitAt(pt);
        const int armed = self->pressedHit;
        self->pressedHit = hitNone;
        if (GetCapture() == w)
            ReleaseCapture();
        self->hotHit = hit;
        if (armed != hitNone && armed == hit)
            self->activateHit(hit);
        else
            self->invalidate();
        return 0;
    }

    case WM_MOUSEWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        const int step = (delta > 0) ? -1 : 1;
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(w, &pt);
        if (self->dropdown != DropdownKind::none && ptIn(self->dropdownBox, pt)) {
            self->dropdownScroll = std::max(0, self->dropdownScroll + step);
            self->invalidate();
        } else if (self->activeTab == 0 && ptIn(self->segCardRect, pt)) {
            self->segScroll = std::max(0, self->segScroll + step);
            self->invalidate();
        } else if (self->activeTab == 1 && ptIn(self->queueCardRect, pt)) {
            self->queueScroll = std::max(0, self->queueScroll + step);
            self->invalidate();
        }
        return 0;
    }

    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            if (self->dropdown != DropdownKind::none) {
                self->dropdown = DropdownKind::none;
                self->invalidate();
            } else if (self->newFormVisible || self->planFormVisible) {
                self->newFormVisible = false;
                self->planFormVisible = false;
                self->positionInlineEdits();
                self->invalidate();
            } else {
                PostMessageW(w, WM_CLOSE, 0, 0);
            }
            return 0;
        }
        if (wp == VK_TAB && GetKeyState(VK_CONTROL) < 0) {
            self->activeTab = 1 - self->activeTab;
            self->dropdown = DropdownKind::none;
            self->positionInlineEdits();
            self->invalidate();
            return 0;
        }
        break;

    case kMsgSwitchTab:
        self->activeTab = (wp != 0) ? 1 : 0;
        self->dropdown = DropdownKind::none;
        self->positionInlineEdits();
        self->invalidate();
        UpdateWindow(w);
        return 1;

    case kMsgQueryHitCenter: {
        HDC dc = GetDC(w);
        if (dc) {
            self->paint(dc, true);
            ReleaseDC(w, dc);
        }
        const int targetId = static_cast<int>(wp);
        for (const auto& hb : self->hits) {
            if (hb.id == targetId && !hb.disabled) {
                const int cx = (hb.rc.left + hb.rc.right) / 2;
                const int cy = (hb.rc.top + hb.rc.bottom) / 2;
                return ((cy & 0xFFFF) << 16) | (cx & 0xFFFF);
            }
        }
        return 0;
    }

    case WM_COMMAND:
        self->handleCommand(LOWORD(wp), HIWORD(wp));
        return 0;

    case WM_CLOSE:
        if (self->recording && self->callbacks.cancelRecording) {
            if (self->activeControl)
                self->activeControl->cancel.store(true);
            self->callbacks.cancelRecording(self->activeControl);
        }
        DestroyWindow(w);
        return 0;

    case WM_NCDESTROY: {
        KillTimer(w, kThemeWatchTimer);
        SetWindowLongPtrW(w, GWLP_USERDATA, 0);
        const auto result = DefWindowProcW(w, msg, wp, lp);
        current.reset();
        return result;
    }
    }
    return DefWindowProcW(w, msg, wp, lp);
}

} // namespace

HWND routesWindow() { return current ? current->hwnd : nullptr; }

HWND showRoutesWindow(HWND owner, RoutesWindowCallbacks callbacks, const std::filesystem::path& routesRoot,
                      const std::filesystem::path& mapsRoot) {
    if (current) {
        current->callbacks = std::move(callbacks);
        bringToFront(current->hwnd);
        current->syncThemeMaterial(true);
        current->loadOptionsFromHost();
        current->reloadAll();
        return current->hwnd;
    }
    WNDCLASSW wc{};
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = windowProc;
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kClassName;
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return nullptr;

    POINT pt{};
    GetCursorPos(&pt);
    MONITORINFO mon{sizeof(MONITORINFO), {}, {}, 0};
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY), &mon);
    const UINT dpi = owner ? GetDpiForWindow(owner) : GetDpiForSystem();
    const int width = std::min<int>(mon.rcWork.right - mon.rcWork.left, MulDiv(492, static_cast<int>(dpi), 96));
    const int height = std::min<int>(mon.rcWork.bottom - mon.rcWork.top, MulDiv(368, static_cast<int>(dpi), 96));

    auto state = std::make_unique<WindowState>();
    state->owner = owner;
    state->callbacks = std::move(callbacks);
    state->routesRoot = routesRoot;
    state->mapsRoot = mapsRoot;
    current = std::move(state);

    HWND w = CreateWindowExW(
        WS_EX_CONTROLPARENT | WS_EX_APPWINDOW, kClassName, i18n::Label(L"路线管理 · ok-ap").get(),
        WS_POPUP | WS_CLIPCHILDREN | WS_SYSMENU | WS_MINIMIZEBOX,
        (mon.rcWork.left + mon.rcWork.right - width) / 2, (mon.rcWork.top + mon.rcWork.bottom - height) / 2, width,
        height, owner, nullptr, wc.hInstance, current.get());
    if (!w) {
        current.reset();
        return nullptr;
    }
    if (HICON hLg = static_cast<HICON>(LoadImageW(wc.hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED)))
        SendMessageW(w, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hLg));
    if (HICON hSm = static_cast<HICON>(LoadImageW(wc.hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED)))
        SendMessageW(w, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hSm));
    ShowWindow(w, SW_SHOWNORMAL);
    bringToFront(w);
    return w;
}

void notifyRoutesWindowJobState(bool running, bool recording, std::wstring_view, std::wstring_view statusText,
                                 const std::optional<Route>& savedRoute) {
    if (!current || !IsWindow(current->hwnd))
        return;
    const bool wasRecording = current->recording;
    current->running = running;
    current->recording = recording;
    if (running) {
        current->dropdown = DropdownKind::none;
        current->newFormVisible = false;
        current->planFormVisible = false;
        current->positionInlineEdits();
    } else {
        current->activeControl.reset();
    }
    if (!statusText.empty())
        current->setStatus(statusText);
    if (savedRoute)
        current->reloadAll(savedRoute->key);
    else if (wasRecording && !recording)
        current->reloadAll();
    else
        current->invalidate();
}

} // namespace lite::route
