#include "routes_window.h"

#include "../i18n/text.h"
#include "../local_files.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace lite::route {
namespace {

constexpr wchar_t kClassName[] = L"OkApRouteManager";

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
    newTypeComboId = 2011, // Static choices translated by i18n::text
    newStartBtnId = 2012,
    newCancelBtnId = 2013,

    typeLabelId = 2021,
    routeTypeComboId = 2022, // Static choices translated by i18n::text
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

std::wstring trimText(std::wstring_view text) {
    while (!text.empty() && (text.front() == L' ' || text.front() == L'\t' || text.front() == L'\r' || text.front() == L'\n'))
        text.remove_prefix(1);
    while (!text.empty() && (text.back() == L' ' || text.back() == L'\t' || text.back() == L'\r' || text.back() == L'\n'))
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

struct WindowState {
    HWND hwnd{};
    HWND owner{};
    RoutesWindowCallbacks callbacks;
    std::filesystem::path routesRoot;
    std::filesystem::path mapsRoot;

    std::unique_ptr<VerifiedMapAssets> verifiedMaps;
    map::Catalog fallbackCatalog;
    bool catalogLoaded{};

    HFONT font{};
    UINT dpi = 96;
    bool newFormVisible{};
    bool running{};
    bool recording{};

    std::vector<std::wstring> routeKeys;
    std::vector<Route> loadedRoutes;
    std::optional<Route> selectedRoute;
    std::vector<std::wstring> queueKeys;
    bool queueRepeat{};
    std::vector<std::wstring> plans;
    std::shared_ptr<RecordingControl> activeControl;

    ~WindowState() {
        if (font)
            DeleteObject(font);
    }

    int px(int d) const { return MulDiv(d, dpi, 96); }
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
        if (HWND s = h(statusId)) {
            const std::wstring localized = i18n::display(text);
            SetWindowTextW(s, localized.c_str());
        }
    }

    bool add(int id, const wchar_t* cls, const wchar_t* label, DWORD style, DWORD ex = 0) {
        return CreateWindowExW(ex, cls, label && *label ? i18n::tr(label) : L"", WS_CHILD | WS_VISIBLE | style, 0, 0,
                               1, 1, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr),
                               nullptr) != nullptr;
    }

    void updateFonts() {
        NONCLIENTMETRICSW m{};
        m.cbSize = sizeof(m);
        if (!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(m), &m, 0, dpi))
            return;
        HFONT next = CreateFontIndirectW(&m.lfMessageFont);
        if (!next)
            return;
        for (HWND child = GetWindow(hwnd, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(next), TRUE);
        if (font)
            DeleteObject(font);
        font = next;
    }

    void populateTypeCombos() {
        for (int cid : {newTypeComboId, routeTypeComboId}) {
            HWND combo = h(cid);
            if (!combo)
                continue;
            SendMessageW(combo, CB_RESETCONTENT, 0, 0);
            for (const auto& info : kBuiltinRouteTypes)
                SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(i18n::tr(info.label)));
            SendMessageW(combo, CB_SETCURSEL, 0, 0);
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

    void refreshSelectionDetails() {
        selectedRoute.reset();
        SendDlgItemMessageW(hwnd, segListId, LB_RESETCONTENT, 0, 0);
        const std::wstring key = selectedRouteKey();
        if (key.empty()) {
            SetWindowTextW(h(originInfoId), i18n::tr(L"起点：未选择路线"));
            updateButtonStates();
            return;
        }
        for (const auto& r : loadedRoutes) {
            if (r.key == key) {
                selectedRoute = r;
                break;
            }
        }
        if (!selectedRoute) {
            SetWindowTextW(h(originInfoId), i18n::tr(L"起点：未能加载路线"));
            updateButtonStates();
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

        std::wstring areaText = std::to_wstring(selectedRoute->areaId);
        std::wstring wpText = std::to_wstring(selectedRoute->waypointId);
        if (const auto* area = catalog().area(selectedRoute->areaId)) {
            if (!area->name.empty())
                areaText = area->name;
            if (const auto* wp = area->waypoint(selectedRoute->waypointId); wp && !wp->name.empty())
                wpText = wp->name;
        }
        const std::wstring originLine = std::wstring(i18n::tr(L"起点")) + L": " + areaText + L" · " + wpText;
        SetWindowTextW(h(originInfoId), originLine.c_str());

        for (std::size_t i = 0; i < selectedRoute->points.size(); ++i) {
            const std::wstring row = formatPointLabel(i, selectedRoute->points[i]);
            SendDlgItemMessageW(hwnd, segListId, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row.c_str()));
        }
        if (!selectedRoute->points.empty())
            SendDlgItemMessageW(hwnd, segListId, LB_SETCURSEL, static_cast<WPARAM>(selectedRoute->points.size() - 1), 0);
        updateButtonStates();
    }

    void refreshQueueList() {
        const LRESULT prevSel = SendDlgItemMessageW(hwnd, queueListId, LB_GETCURSEL, 0, 0);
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
        if (prevSel >= 0 && static_cast<std::size_t>(prevSel) < queueKeys.size())
            SendDlgItemMessageW(hwnd, queueListId, LB_SETCURSEL, static_cast<WPARAM>(prevSel), 0);
        else if (!queueKeys.empty())
            SendDlgItemMessageW(hwnd, queueListId, LB_SETCURSEL, 0, 0);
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
                display = loaded.name + L" (" + key + L")";
                loadedRoutes.push_back(std::move(loaded));
            }
            SendDlgItemMessageW(hwnd, routeComboId, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(display.c_str()));
            SendDlgItemMessageW(hwnd, queueAddComboId, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(display.c_str()));
            if (key == wanted)
                selIndex = static_cast<int>(i);
        }
        if (!routeKeys.empty()) {
            SendDlgItemMessageW(hwnd, routeComboId, CB_SETCURSEL, selIndex, 0);
            SendDlgItemMessageW(hwnd, queueAddComboId, CB_SETCURSEL, 0, 0);
        }
        refreshSelectionDetails();
        refreshQueueList();
        refreshPlansList();
        updateButtonStates();
    }

    void updateButtonStates() {
        const bool busy = running || recording;
        const bool hasRoute = selectedRoute.has_value();
        const bool hasPoints = hasRoute && !selectedRoute->points.empty();
        const LRESULT segSel = SendDlgItemMessageW(hwnd, segListId, LB_GETCURSEL, 0, 0);
        const bool hasSegSel = hasPoints && segSel >= 0 && static_cast<std::size_t>(segSel) < selectedRoute->points.size();
        const LRESULT qSel = SendDlgItemMessageW(hwnd, queueListId, LB_GETCURSEL, 0, 0);
        const bool hasQueueSel = qSel >= 0 && static_cast<std::size_t>(qSel) < queueKeys.size();

        SetWindowTextW(h(runSingleBtnId), i18n::tr(running ? L"停止" : L"运行此路线"));
        SetWindowTextW(h(runQueueBtnId), i18n::tr(running ? L"停止" : L"运行队列"));

        EnableWindow(h(routeComboId), !busy);
        EnableWindow(h(refreshBtnId), !busy);
        EnableWindow(h(newBtnId), !busy);
        EnableWindow(h(runSingleBtnId), running || hasPoints);
        EnableWindow(h(openFolderBtnId), hasRoute || !routeKeys.empty());
        EnableWindow(h(deleteBtnId), !busy && hasRoute);
        EnableWindow(h(routeTypeComboId), !busy && hasRoute);
        EnableWindow(h(appendSegBtnId), !busy && hasRoute);
        EnableWindow(h(redoSegBtnId), !busy && hasSegSel);
        EnableWindow(h(previewSegBtnId), !busy && hasSegSel);

        EnableWindow(h(saveRecBtnId), recording);
        EnableWindow(h(cancelRecBtnId), recording);

        EnableWindow(h(queueAddComboId), !busy && !routeKeys.empty());
        EnableWindow(h(queueAddBtnId), !busy && !routeKeys.empty());
        EnableWindow(h(queueUpBtnId), !busy && hasQueueSel && qSel > 0);
        EnableWindow(h(queueDownBtnId), !busy && hasQueueSel && static_cast<std::size_t>(qSel + 1) < queueKeys.size());
        EnableWindow(h(queueRemoveBtnId), !busy && hasQueueSel);
        EnableWindow(h(repeatCheckId), !busy);
        EnableWindow(h(runQueueBtnId), running || !queueKeys.empty());

        const bool hasPlanSel = !plans.empty() && SendDlgItemMessageW(hwnd, planComboId, CB_GETCURSEL, 0, 0) >= 0;
        EnableWindow(h(planComboId), !busy);
        EnableWindow(h(planLoadBtnId), !busy && hasPlanSel);
        EnableWindow(h(planDeleteBtnId), !busy && hasPlanSel);
        EnableWindow(h(planSaveBtnId), !busy);

        for (int cid : {newNameLabelId, newNameEditId, newTypeLabelId, newTypeComboId, newStartBtnId, newCancelBtnId})
            ShowWindow(h(cid), newFormVisible ? SW_SHOW : SW_HIDE);
        layout();
    }

    void layout() {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const int pad = px(12);
        const int gap = px(8);
        const int rowH = px(26);
        const int statusH = px(22);
        const int totalW = std::max(px(620), static_cast<int>(rc.right - rc.left));
        const int totalH = std::max(px(460), static_cast<int>(rc.bottom - rc.top));
        const int colW = (totalW - pad * 3) / 2;
        const int leftX = pad;
        const int rightX = pad * 2 + colW;

        int ly = pad;
        MoveWindow(h(leftHeadingId), leftX, ly, colW, px(20), TRUE);
        ly += px(22);
        const int refW = px(68);
        MoveWindow(h(routeComboId), leftX, ly, colW - refW - gap, rowH, TRUE);
        MoveWindow(h(refreshBtnId), leftX + colW - refW, ly, refW, rowH, TRUE);
        ly += rowH + gap;

        const int actW = (colW - gap * 3) / 4;
        MoveWindow(h(newBtnId), leftX, ly, actW, rowH, TRUE);
        MoveWindow(h(runSingleBtnId), leftX + actW + gap, ly, actW, rowH, TRUE);
        MoveWindow(h(openFolderBtnId), leftX + (actW + gap) * 2, ly, actW, rowH, TRUE);
        MoveWindow(h(deleteBtnId), leftX + (actW + gap) * 3, ly, colW - (actW + gap) * 3, rowH, TRUE);
        ly += rowH + gap;

        if (newFormVisible) {
            const int lblW = px(62);
            const int typeW = px(92);
            MoveWindow(h(newNameLabelId), leftX, ly, lblW, rowH, TRUE);
            MoveWindow(h(newNameEditId), leftX + lblW + px(4), ly, colW - lblW - typeW - px(74), rowH, TRUE);
            MoveWindow(h(newTypeLabelId), leftX + colW - typeW - px(66), ly, px(62), rowH, TRUE);
            MoveWindow(h(newTypeComboId), leftX + colW - typeW, ly, typeW, rowH * 4, TRUE);
            ly += rowH + px(6);
            const int half = (colW - gap) / 2;
            MoveWindow(h(newStartBtnId), leftX, ly, half, rowH, TRUE);
            MoveWindow(h(newCancelBtnId), leftX + half + gap, ly, colW - half - gap, rowH, TRUE);
            ly += rowH + gap;
        }

        MoveWindow(h(typeLabelId), leftX, ly, px(64), rowH, TRUE);
        MoveWindow(h(routeTypeComboId), leftX + px(68), ly, px(108), rowH * 4, TRUE);
        MoveWindow(h(originInfoId), leftX + px(184), ly, std::max(px(60), colW - px(184)), rowH, TRUE);
        ly += rowH + gap;

        MoveWindow(h(segHeadingId), leftX, ly, colW, px(20), TRUE);
        ly += px(22);

        const int bottomBlockY = totalH - pad - statusH - gap - rowH * 2 - gap;
        const int segH = std::max(px(80), bottomBlockY - ly);
        MoveWindow(h(segListId), leftX, ly, colW, segH, TRUE);

        int sy = ly + segH + gap;
        const int segBtnW = (colW - gap * 2) / 3;
        MoveWindow(h(appendSegBtnId), leftX, sy, segBtnW, rowH, TRUE);
        MoveWindow(h(redoSegBtnId), leftX + segBtnW + gap, sy, segBtnW, rowH, TRUE);
        MoveWindow(h(previewSegBtnId), leftX + (segBtnW + gap) * 2, sy, colW - (segBtnW + gap) * 2, rowH, TRUE);
        sy += rowH + gap;

        const int halfRec = (colW - gap) / 2;
        MoveWindow(h(saveRecBtnId), leftX, sy, halfRec, rowH, TRUE);
        MoveWindow(h(cancelRecBtnId), leftX + halfRec + gap, sy, colW - halfRec - gap, rowH, TRUE);

        // Right column
        int ry = pad;
        MoveWindow(h(queueHeadingId), rightX, ry, colW, px(20), TRUE);
        ry += px(22);
        const int rightBottomReserve = rowH * 4 + px(22) + gap * 4 + statusH + pad;
        const int qListH = std::max(px(90), totalH - ry - rightBottomReserve);
        MoveWindow(h(queueListId), rightX, ry, colW, qListH, TRUE);
        ry += qListH + gap;

        const int addBtnW = px(82);
        MoveWindow(h(queueAddComboId), rightX, ry, colW - addBtnW - gap, rowH * 6, TRUE);
        MoveWindow(h(queueAddBtnId), rightX + colW - addBtnW, ry, addBtnW, rowH, TRUE);
        ry += rowH + gap;

        const int qActW = px(64);
        const int checkW = px(92);
        MoveWindow(h(queueUpBtnId), rightX, ry, qActW, rowH, TRUE);
        MoveWindow(h(queueDownBtnId), rightX + qActW + px(4), ry, qActW, rowH, TRUE);
        MoveWindow(h(queueRemoveBtnId), rightX + (qActW + px(4)) * 2, ry, qActW, rowH, TRUE);
        MoveWindow(h(repeatCheckId), rightX + (qActW + px(4)) * 3 + px(4), ry, checkW, rowH, TRUE);
        const int rqX = rightX + (qActW + px(4)) * 3 + checkW + px(8);
        MoveWindow(h(runQueueBtnId), rqX, ry, std::max(px(72), rightX + colW - rqX), rowH, TRUE);
        ry += rowH + gap;

        MoveWindow(h(planHeadingId), rightX, ry, colW, px(20), TRUE);
        ry += px(22);
        const int planBtnW = px(78);
        MoveWindow(h(planComboId), rightX, ry, std::max(px(80), colW - planBtnW * 2 - gap * 2), rowH * 6, TRUE);
        MoveWindow(h(planLoadBtnId), rightX + colW - planBtnW * 2 - gap, ry, planBtnW, rowH, TRUE);
        MoveWindow(h(planDeleteBtnId), rightX + colW - planBtnW, ry, planBtnW, rowH, TRUE);
        ry += rowH + gap;

        MoveWindow(h(planNameEditId), rightX, ry, colW - planBtnW - gap, rowH, TRUE);
        MoveWindow(h(planSaveBtnId), rightX + colW - planBtnW, ry, planBtnW, rowH, TRUE);

        MoveWindow(h(statusId), pad, totalH - pad - statusH, totalW - pad * 2, statusH, TRUE);
    }

    bool init() {
        dpi = GetDpiForWindow(hwnd);
        const DWORD listStyle = WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT;
        const DWORD comboStyle = WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL;
        if (!add(leftHeadingId, L"STATIC", L"路线列表", SS_CENTERIMAGE) ||
            !add(routeComboId, L"COMBOBOX", L"", comboStyle) ||
            !add(refreshBtnId, L"BUTTON", L"刷新", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(newBtnId, L"BUTTON", L"新建路线", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(runSingleBtnId, L"BUTTON", L"运行此路线", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(openFolderBtnId, L"BUTTON", L"打开目录", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(deleteBtnId, L"BUTTON", L"删除路线", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(newNameLabelId, L"STATIC", L"路线名称", SS_CENTERIMAGE) ||
            !add(newNameEditId, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE) ||
            !add(newTypeLabelId, L"STATIC", L"路线类型", SS_CENTERIMAGE) ||
            !add(newTypeComboId, L"COMBOBOX", L"", comboStyle) ||
            !add(newStartBtnId, L"BUTTON", L"开始录制", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(newCancelBtnId, L"BUTTON", L"取消", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(typeLabelId, L"STATIC", L"当前类型", SS_CENTERIMAGE) ||
            !add(routeTypeComboId, L"COMBOBOX", L"", comboStyle) ||
            !add(originInfoId, L"STATIC", L"", SS_CENTERIMAGE | SS_ENDELLIPSIS) ||
            !add(segHeadingId, L"STATIC", L"路段列表", SS_CENTERIMAGE) ||
            !add(segListId, L"LISTBOX", L"", listStyle, WS_EX_CLIENTEDGE) ||
            !add(appendSegBtnId, L"BUTTON", L"追加路段", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(redoSegBtnId, L"BUTTON", L"重录选中段", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(previewSegBtnId, L"BUTTON", L"预览选中段", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(saveRecBtnId, L"BUTTON", L"保存录制", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(cancelRecBtnId, L"BUTTON", L"取消录制", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(queueHeadingId, L"STATIC", L"运行队列", SS_CENTERIMAGE) ||
            !add(queueListId, L"LISTBOX", L"", listStyle, WS_EX_CLIENTEDGE) ||
            !add(queueAddComboId, L"COMBOBOX", L"", comboStyle) ||
            !add(queueAddBtnId, L"BUTTON", L"加入队列", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(queueUpBtnId, L"BUTTON", L"上移", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(queueDownBtnId, L"BUTTON", L"下移", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(queueRemoveBtnId, L"BUTTON", L"移除", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(repeatCheckId, L"BUTTON", L"循环运行", WS_TABSTOP | BS_AUTOCHECKBOX) ||
            !add(runQueueBtnId, L"BUTTON", L"运行队列", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(planHeadingId, L"STATIC", L"路线方案", SS_CENTERIMAGE) ||
            !add(planComboId, L"COMBOBOX", L"", comboStyle) ||
            !add(planLoadBtnId, L"BUTTON", L"加载方案", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(planDeleteBtnId, L"BUTTON", L"删除方案", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(planNameEditId, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE) ||
            !add(planSaveBtnId, L"BUTTON", L"保存方案", WS_TABSTOP | BS_PUSHBUTTON) ||
            !add(statusId, L"STATIC", L"", SS_CENTERIMAGE | SS_ENDELLIPSIS)) {
            return false;
        }
        updateFonts();
        populateTypeCombos();
        loadOptionsFromHost();
        if (callbacks.isJobRunning)
            running = callbacks.isJobRunning();
        if (callbacks.isRecording)
            recording = callbacks.isRecording();
        reloadAll();
        return true;
    }

    void startRouteRequest(RouteRequest req) {
        if (!callbacks.startRequest)
            return;
        req.routesRoot = routesRoot.empty() ? defaultRoutesRoot() : routesRoot;
        activeControl = std::make_shared<RecordingControl>();
        req.control = activeControl;
        if (!callbacks.startRequest(std::move(req))) {
            activeControl.reset();
            return;
        }
        running = true;
        recording = (req.mode == RouteRequest::Mode::createRoute || req.mode == RouteRequest::Mode::editSegment);
        updateButtonStates();
    }

    void handleCommand(int id, int code) {
        if (id == routeComboId && code == CBN_SELCHANGE) {
            refreshSelectionDetails();
        } else if (id == segListId && code == LBN_SELCHANGE) {
            updateButtonStates();
        } else if (id == queueListId && code == LBN_SELCHANGE) {
            updateButtonStates();
        } else if (id == refreshBtnId && code == BN_CLICKED) {
            reloadAll();
            setStatus(L"已刷新路线列表。");
        } else if (id == newBtnId && code == BN_CLICKED) {
            newFormVisible = !newFormVisible;
            if (newFormVisible)
                SetFocus(h(newNameEditId));
            updateButtonStates();
        } else if (id == newCancelBtnId && code == BN_CLICKED) {
            newFormVisible = false;
            updateButtonStates();
        } else if (id == newStartBtnId && code == BN_CLICKED) {
            const std::wstring name = trimText(controlText(hwnd, newNameEditId));
            if (name.empty()) {
                setStatus(L"请输入路线名称。");
                SetFocus(h(newNameEditId));
                return;
            }
            const LRESULT tSel = SendDlgItemMessageW(hwnd, newTypeComboId, CB_GETCURSEL, 0, 0);
            const std::size_t tIdx =
                (tSel >= 0 && static_cast<std::size_t>(tSel) < std::size(kBuiltinRouteTypes)) ? static_cast<std::size_t>(tSel)
                                                                                              : 0;
            RouteRequest req;
            req.mode = RouteRequest::Mode::createRoute;
            req.newName = name;
            req.newType = kBuiltinRouteTypes[tIdx].id;
            newFormVisible = false;
            startRouteRequest(std::move(req));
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
            if (!selectedRoute)
                return;
            RouteRequest req;
            req.mode = RouteRequest::Mode::singleRoute;
            req.routeKey = selectedRoute->key;
            startRouteRequest(std::move(req));
        } else if (id == openFolderBtnId && code == BN_CLICKED) {
            const auto dir = selectedRoute ? selectedRoute->directory : (routesRoot.empty() ? defaultRoutesRoot() : routesRoot);
            if (!dir.empty()) {
                std::error_code ec;
                std::filesystem::create_directories(dir, ec);
                openFolder(hwnd, dir);
            }
        } else if (id == deleteBtnId && code == BN_CLICKED && selectedRoute) {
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
        } else if (id == appendSegBtnId && code == BN_CLICKED && selectedRoute) {
            RouteRequest req;
            req.mode = RouteRequest::Mode::editSegment;
            req.routeKey = selectedRoute->key;
            req.segmentIndex = selectedRoute->points.size();
            startRouteRequest(std::move(req));
        } else if ((id == redoSegBtnId || id == previewSegBtnId) && code == BN_CLICKED && selectedRoute) {
            const LRESULT segSel = SendDlgItemMessageW(hwnd, segListId, LB_GETCURSEL, 0, 0);
            if (segSel < 0 || static_cast<std::size_t>(segSel) >= selectedRoute->points.size())
                return;
            RouteRequest req;
            req.mode = (id == redoSegBtnId) ? RouteRequest::Mode::editSegment : RouteRequest::Mode::previewSegment;
            req.routeKey = selectedRoute->key;
            req.segmentIndex = static_cast<std::size_t>(segSel);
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
            const LRESULT sel = SendDlgItemMessageW(hwnd, queueAddComboId, CB_GETCURSEL, 0, 0);
            if (sel >= 0 && static_cast<std::size_t>(sel) < routeKeys.size()) {
                queueKeys.push_back(routeKeys[static_cast<std::size_t>(sel)]);
                persistQueueOptions();
                refreshQueueList();
                SendDlgItemMessageW(hwnd, queueListId, LB_SETCURSEL, static_cast<WPARAM>(queueKeys.size() - 1), 0);
                updateButtonStates();
            }
        } else if (id == queueUpBtnId && code == BN_CLICKED) {
            const LRESULT sel = SendDlgItemMessageW(hwnd, queueListId, LB_GETCURSEL, 0, 0);
            if (sel > 0 && static_cast<std::size_t>(sel) < queueKeys.size()) {
                const auto i = static_cast<std::size_t>(sel);
                std::swap(queueKeys[i], queueKeys[i - 1]);
                persistQueueOptions();
                refreshQueueList();
                SendDlgItemMessageW(hwnd, queueListId, LB_SETCURSEL, static_cast<WPARAM>(i - 1), 0);
                updateButtonStates();
            }
        } else if (id == queueDownBtnId && code == BN_CLICKED) {
            const LRESULT sel = SendDlgItemMessageW(hwnd, queueListId, LB_GETCURSEL, 0, 0);
            if (sel >= 0 && static_cast<std::size_t>(sel + 1) < queueKeys.size()) {
                const auto i = static_cast<std::size_t>(sel);
                std::swap(queueKeys[i], queueKeys[i + 1]);
                persistQueueOptions();
                refreshQueueList();
                SendDlgItemMessageW(hwnd, queueListId, LB_SETCURSEL, static_cast<WPARAM>(i + 1), 0);
                updateButtonStates();
            }
        } else if (id == queueRemoveBtnId && code == BN_CLICKED) {
            const LRESULT sel = SendDlgItemMessageW(hwnd, queueListId, LB_GETCURSEL, 0, 0);
            if (sel >= 0 && static_cast<std::size_t>(sel) < queueKeys.size()) {
                queueKeys.erase(queueKeys.begin() + sel);
                persistQueueOptions();
                refreshQueueList();
                updateButtonStates();
            }
        } else if (id == repeatCheckId && code == BN_CLICKED) {
            queueRepeat = IsDlgButtonChecked(hwnd, repeatCheckId) == BST_CHECKED;
            persistQueueOptions();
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
                    CheckDlgButton(hwnd, repeatCheckId, queueRepeat ? BST_CHECKED : BST_UNCHECKED);
                    persistQueueOptions();
                    refreshQueueList();
                    updateButtonStates();
                    setStatus(i18n::format(L"已加载方案「{0}」。", {plans[static_cast<std::size_t>(sel)]}));
                } else {
                    setStatus(err);
                }
            }
        } else if (id == planSaveBtnId && code == BN_CLICKED) {
            const std::wstring name = trimText(controlText(hwnd, planNameEditId));
            if (name.empty()) {
                setStatus(L"请输入方案名称。");
                SetFocus(h(planNameEditId));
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
                refreshPlansList(name);
                SetWindowTextW(h(planNameEditId), L"");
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
        if (!self->init())
            return -1;
        return 0;
    case WM_SIZE:
        self->layout();
        return 0;
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        mmi->ptMinTrackSize.x = self->px(680);
        mmi->ptMinTrackSize.y = self->px(480);
        return 0;
    }
    case WM_DPICHANGED: {
        self->dpi = HIWORD(wp);
        const RECT* suggested = reinterpret_cast<const RECT*>(lp);
        self->updateFonts();
        SetWindowPos(w, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                     suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        self->layout();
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
        ShowWindow(current->hwnd, SW_RESTORE);
        SetForegroundWindow(current->hwnd);
        current->reloadAll();
        return current->hwnd;
    }
    WNDCLASSW wc{};
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = windowProc;
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    wc.lpszClassName = kClassName;
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return nullptr;

    POINT pt{};
    GetCursorPos(&pt);
    MONITORINFO mon{sizeof(MONITORINFO), {}, {}, 0};
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY), &mon);
    const UINT dpi = owner ? GetDpiForWindow(owner) : GetDpiForSystem();
    const int width = std::min<int>(mon.rcWork.right - mon.rcWork.left, MulDiv(840, dpi, 96));
    const int height = std::min<int>(mon.rcWork.bottom - mon.rcWork.top, MulDiv(560, dpi, 96));

    auto state = std::make_unique<WindowState>();
    state->owner = owner;
    state->callbacks = std::move(callbacks);
    state->routesRoot = routesRoot;
    state->mapsRoot = mapsRoot;
    current = std::move(state);

    HWND w = CreateWindowExW(
        WS_EX_CONTROLPARENT, kClassName, i18n::Label(L"路线管理 · ok-ap").get(), WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        (mon.rcWork.left + mon.rcWork.right - width) / 2, (mon.rcWork.top + mon.rcWork.bottom - height) / 2, width,
        height, owner, nullptr, wc.hInstance, current.get());
    if (!w) {
        current.reset();
        return nullptr;
    }
    ShowWindow(w, SW_SHOWNORMAL);
    SetForegroundWindow(w);
    return w;
}

void notifyRoutesWindowJobState(bool running, bool recording, std::wstring_view, std::wstring_view statusText,
                                 const std::optional<Route>& savedRoute) {
    if (!current || !IsWindow(current->hwnd))
        return;
    const bool wasRecording = current->recording;
    current->running = running;
    current->recording = recording;
    if (!statusText.empty())
        current->setStatus(statusText);
    if (savedRoute)
        current->reloadAll(savedRoute->key);
    else if (wasRecording && !recording)
        current->reloadAll();
    else
        current->updateButtonStates();
}

} // namespace lite::route
