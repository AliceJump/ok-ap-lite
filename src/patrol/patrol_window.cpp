#include "patrol_window.h"
#include "../i18n/text.h"
#include "../menu_surface.h"
#include "../route/runtime_bridge.h"
#include "../tray_panel.h"
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace lite::patrol {
namespace {

constexpr wchar_t kClassName[] = L"OkApPatrolManager";
constexpr UINT kMsgProgress = WM_APP + 0x241;
constexpr UINT kMsgJobState = WM_APP + 0x242;
constexpr UINT kMsgCaptured = WM_APP + 0x243;

struct Hit {
    enum class Kind {
        none,
        patrolRow,
        queueRow,
        btnNew,
        btnMergeQueue,
        btnDelete,
        btnRefresh,
        btnAddToQueue,
        btnQueueUp,
        btnQueueDown,
        btnQueueRemove,
        btnRunSelected,
        btnRunQueue,
        btnNextArea,
        btnNextWaypoint,
        btnNextSubroute,
        btnAddSubroute,
        btnCapturePt,
        btnHeightPlus,
        btnHeightMinus,
        btnUndoPt,
        btnSave,
        btnOpenReports,
        mapCanvas
    };
    Kind kind{Kind::none};
    int index{-1};
    RECT rect{};
};

bool ptIn(const RECT& r, int x, int y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

struct WindowState {
    PatrolWindowCallbacks cb;
    route::VerifiedMapAssets assets;
    PatrolStore store;
    HWND hwnd{};
    HWND owner{};
    UINT dpi{96};
    HFONT font{};
    HFONT boldFont{};
    HFONT smallFont{};

    std::vector<Patrol> patrols;
    int selectedPatrol{-1};
    std::size_t activeSubroute{};
    std::optional<Patrol> draft;
    bool dirty{};

    std::vector<std::wstring> queue;
    int selectedQueue{-1};
    bool running{};
    std::optional<PatrolProgress> liveProgress;
    std::wstring statusText;
    std::vector<Hit> hits;
    Hit hover{};

    // Map viewport transform (world -> screen pixel inside mapRect)
    RECT mapRect{};
    double viewMinX{}, viewMinY{}, viewScale{1.0};
    bool viewValid{};

    WindowState(PatrolWindowCallbacks c, HWND o) : cb(std::move(c)), owner(o) {
        assets.open(/*requireVisionAssets=*/false);
        if (cb.loadQueue)
            queue = cb.loadQueue();
        if (cb.isRunning)
            running = cb.isRunning();
        reloadPatrols({});
    }
    ~WindowState() { destroyFonts(); }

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

    void reloadPatrols(const std::wstring& selectKey) {
        patrols.clear();
        const std::wstring keepKey = !selectKey.empty() ? selectKey : (draft ? draft->key : L"");
        for (const auto& k : store.folders()) {
            Patrol p;
            std::wstring err;
            if (store.load(k, assets.catalog, p, err))
                patrols.push_back(std::move(p));
        }
        selectedPatrol = -1;
        for (int i = 0; i < static_cast<int>(patrols.size()); ++i) {
            if (patrols[i].key == keepKey) {
                selectedPatrol = i;
                break;
            }
        }
        if (selectedPatrol < 0 && !patrols.empty())
            selectedPatrol = 0;
        if (selectedPatrol >= 0) {
            draft = patrols[selectedPatrol];
            activeSubroute = std::min(activeSubroute, draft->subroutes.empty() ? 0 : draft->subroutes.size() - 1);
        } else {
            draft.reset();
            activeSubroute = 0;
        }
        dirty = false;
    }

    const map::Area* currentArea() const {
        if (!draft || draft->subroutes.empty())
            return nullptr;
        const std::size_t si = std::min(activeSubroute, draft->subroutes.size() - 1);
        return assets.catalog.area(draft->subroutes[si].areaId);
    }

    void persistQueue() {
        if (cb.saveQueue)
            cb.saveQueue(queue);
    }

    void createDefaultPatrol() {
        for (const auto& area : assets.catalog.areas()) {
            const auto deps = departures(area);
            if (!deps.empty()) {
                Patrol created;
                std::wstring err;
                const std::wstring title =
                    std::wstring(i18n::tr(L"新巡游")) + L" " + std::to_wstring(patrols.size() + 1);
                if (store.create(title, area.id, deps[0]->id, assets.catalog, created, err)) {
                    reloadPatrols(created.key);
                    statusText = i18n::tr(L"已新建巡游，点击右侧地图或「采集当前坐标」添加途径点后保存。");
                } else {
                    statusText = err;
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
        }
        statusText = i18n::tr(L"未加载地图数据组件，无法创建巡游。请先在「功能组件」安装地图数据。");
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void saveDraft() {
        if (!draft)
            return;
        Patrol saved;
        std::wstring err;
        if (store.save(*draft, assets.catalog, saved, err)) {
            reloadPatrols(saved.key);
            statusText = i18n::tr(L"巡游已保存。");
        } else {
            statusText = err;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void cycleArea() {
        if (!draft || draft->subroutes.empty())
            return;
        auto& sub = draft->subroutes[std::min(activeSubroute, draft->subroutes.size() - 1)];
        const auto& areas = assets.catalog.areas();
        if (areas.empty())
            return;
        std::size_t idx = 0;
        for (std::size_t i = 0; i < areas.size(); ++i)
            if (areas[i].id == sub.areaId) {
                idx = i;
                break;
            }
        for (std::size_t step = 1; step <= areas.size(); ++step) {
            const auto& cand = areas[(idx + step) % areas.size()];
            const auto deps = departures(cand);
            if (!deps.empty()) {
                sub.areaId = cand.id;
                sub.waypointId = deps[0]->id;
                sub.points.clear();
                dirty = true;
                statusText = i18n::tr(L"已切换区域并清空当前子路线途径点，请重新添加并保存。");
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
        }
    }

    void cycleWaypoint() {
        if (!draft || draft->subroutes.empty())
            return;
        auto& sub = draft->subroutes[std::min(activeSubroute, draft->subroutes.size() - 1)];
        const auto* area = assets.catalog.area(sub.areaId);
        if (!area)
            return;
        const auto deps = departures(*area);
        if (deps.size() < 2)
            return;
        std::size_t idx = 0;
        for (std::size_t i = 0; i < deps.size(); ++i)
            if (deps[i]->id == sub.waypointId) {
                idx = i;
                break;
            }
        sub.waypointId = deps[(idx + 1) % deps.size()]->id;
        dirty = true;
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void addSubroute() {
        if (!draft || draft->subroutes.empty())
            return;
        const auto& cur = draft->subroutes[std::min(activeSubroute, draft->subroutes.size() - 1)];
        PatrolSubroute next{};
        next.areaId = cur.areaId;
        next.waypointId = cur.waypointId;
        next.name = std::wstring(i18n::tr(L"子路线")) + L" " + std::to_wstring(draft->subroutes.size() + 1);
        draft->subroutes.push_back(std::move(next));
        draft->multi = true;
        activeSubroute = draft->subroutes.size() - 1;
        dirty = true;
        statusText = i18n::tr(L"已添加新子路线，请在地图添加途径点并保存。");
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void addPointAtScreen(int sx, int sy) {
        if (!draft || draft->subroutes.empty() || !viewValid || running)
            return;
        const auto* area = currentArea();
        if (!area)
            return;
        const double pxX = viewMinX + (sx - mapRect.left) * viewScale;
        const double pxY = viewMinY + (sy - mapRect.top) * viewScale;
        if (pxX < 0.0 || pxX >= area->width || pxY < 0.0 || pxY >= area->height)
            return;
        const auto world = area->world({pxX, pxY});
        auto& sub = draft->subroutes[std::min(activeSubroute, draft->subroutes.size() - 1)];
        sub.points.push_back({world.x, world.y, 0.0, daily::json::Value::object()});
        dirty = true;
        statusText = L"已添加途径点 (" + std::to_wstring(static_cast<int>(std::lround(world.x))) + L", " +
                     std::to_wstring(static_cast<int>(std::lround(world.y))) + L")";
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void adjustLastHeight(double delta) {
        if (!draft || draft->subroutes.empty() || running)
            return;
        auto& sub = draft->subroutes[std::min(activeSubroute, draft->subroutes.size() - 1)];
        if (sub.points.empty()) {
            const double cur = sub.startHeight.value_or(12.0);
            sub.startHeight = std::clamp(cur + delta, -200.0, 200.0);
            statusText = L"起飞高度已调整为 " + std::to_wstring(static_cast<int>(std::lround(*sub.startHeight))) + L"m";
        } else {
            auto& last = sub.points.back();
            last.height = std::clamp(last.height + delta, -200.0, 200.0);
            statusText = L"末点高度已调整为 " + std::to_wstring(static_cast<int>(std::lround(last.height))) + L"m";
        }
        dirty = true;
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void undoLastPoint() {
        if (!draft || draft->subroutes.empty() || running)
            return;
        auto& sub = draft->subroutes[std::min(activeSubroute, draft->subroutes.size() - 1)];
        if (!sub.points.empty()) {
            sub.points.pop_back();
            dirty = true;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }

    void fillRound(HDC dc, const RECT& r, int rad, COLORREF fill, COLORREF border) {
        HBRUSH br = CreateSolidBrush(fill);
        HPEN pen = CreatePen(PS_SOLID, 1, border);
        HGDIOBJ ob = SelectObject(dc, br);
        HGDIOBJ op = SelectObject(dc, pen);
        RoundRect(dc, r.left, r.top, r.right, r.bottom, rad, rad);
        SelectObject(dc, op);
        SelectObject(dc, ob);
        DeleteObject(pen);
        DeleteObject(br);
    }

    void drawBtn(HDC dc, const menu::Palette& pal, Hit::Kind kind, const RECT& r, const wchar_t* label,
                 bool primary = false, bool disabled = false, int idx = -1) {
        const bool isHover = !disabled && hover.kind == kind && hover.index == idx;
        COLORREF fill = primary ? pal.accent : (isHover ? pal.hover : pal.surface);
        COLORREF border = primary ? pal.accent : pal.edge;
        if (disabled) {
            fill = pal.surface;
            border = pal.edge;
        }
        fillRound(dc, r, px(6), fill, border);
        SetTextColor(dc, disabled ? pal.muted : (primary ? RGB(255, 255, 255) : pal.ink));
        RECT tr = r;
        DrawTextW(dc, label, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (!disabled)
            hits.push_back({kind, idx, r});
    }

    void paintMapCanvas(HDC dc, const menu::Palette& pal, const RECT& areaRc) {
        mapRect = areaRc;
        viewValid = false;
        fillRound(dc, areaRc, px(8), RGB(17, 34, 52), pal.edge);
        const int saved = SaveDC(dc);
        IntersectClipRect(dc, areaRc.left + 2, areaRc.top + 2, areaRc.right - 2, areaRc.bottom - 2);

        // Background grid
        HPEN gridPen = CreatePen(PS_SOLID, 1, RGB(29, 56, 80));
        HGDIOBJ oldPen = SelectObject(dc, gridPen);
        const int step = px(32);
        for (int x = areaRc.left + step; x < areaRc.right; x += step) {
            MoveToEx(dc, x, areaRc.top, nullptr);
            LineTo(dc, x, areaRc.bottom);
        }
        for (int y = areaRc.top + step; y < areaRc.bottom; y += step) {
            MoveToEx(dc, areaRc.left, y, nullptr);
            LineTo(dc, areaRc.right, y);
        }
        SelectObject(dc, oldPen);
        DeleteObject(gridPen);

        const auto* area = currentArea();
        if (!draft || !area || draft->subroutes.empty()) {
            SelectObject(dc, font);
            SetTextColor(dc, pal.muted);
            RECT tr = areaRc;
            DrawTextW(dc, i18n::tr(L"请选择或新建巡游路线；左键点击地图即可添加飞行途径点。"), -1, &tr,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            RestoreDC(dc, saved);
            return;
        }

        const int mapW = std::max(1, static_cast<int>(areaRc.right - areaRc.left));
        const int mapH = std::max(1, static_cast<int>(areaRc.bottom - areaRc.top));
        const double scaleX = static_cast<double>(area->width) / mapW;
        const double scaleY = static_cast<double>(area->height) / mapH;
        viewScale = std::max(scaleX, scaleY);
        viewMinX = (area->width - mapW * viewScale) * 0.5;
        viewMinY = (area->height - mapH * viewScale) * 0.5;
        viewValid = true;
        hits.push_back({Hit::Kind::mapCanvas, -1, areaRc});

        auto toScreen = [&](map::XY world) -> POINT {
            const auto p = area->pixel(world);
            return {areaRc.left + static_cast<int>(std::lround((p.x - viewMinX) / viewScale)),
                    areaRc.top + static_cast<int>(std::lround((p.y - viewMinY) / viewScale))};
        };

        // Draw departure waypoints as subtle dots
        for (const auto* wp : departures(*area)) {
            if (!wp->spawn)
                continue;
            const POINT pt = toScreen(*wp->spawn);
            HBRUSH br = CreateSolidBrush(RGB(68, 108, 138));
            HGDIOBJ ob = SelectObject(dc, br);
            Ellipse(dc, pt.x - 4, pt.y - 4, pt.x + 4, pt.y + 4);
            SelectObject(dc, ob);
            DeleteObject(br);
        }

        const std::size_t curSub = std::min(activeSubroute, draft->subroutes.size() - 1);
        int globalOffset = 0;
        for (std::size_t si = 0; si < draft->subroutes.size(); ++si) {
            const auto& sub = draft->subroutes[si];
            if (sub.areaId == area->id) {
                const auto* wp = area->waypoint(sub.waypointId);
                const bool focusedSub = (si == curSub);
                if (wp && wp->spawn) {
                    POINT prev = toScreen(*wp->spawn);
                    for (std::size_t li = 0; li < sub.points.size(); ++li) {
                        const int gi = globalOffset + static_cast<int>(li);
                        const POINT cur = toScreen(sub.points[li].xz());
                        COLORREF col = focusedSub ? RGB(201, 226, 255) : RGB(110, 145, 175);
                        if (liveProgress && liveProgress->patrolKey == draft->key) {
                            if (std::find(liveProgress->completed.begin(), liveProgress->completed.end(), gi) !=
                                liveProgress->completed.end())
                                col = RGB(64, 227, 156);
                            else if (liveProgress->segment && *liveProgress->segment == gi)
                                col = RGB(255, 173, 57);
                        }
                        HPEN lp = CreatePen(PS_SOLID, focusedSub ? 3 : 2, col);
                        HGDIOBJ op = SelectObject(dc, lp);
                        MoveToEx(dc, prev.x, prev.y, nullptr);
                        LineTo(dc, cur.x, cur.y);
                        SelectObject(dc, op);
                        DeleteObject(lp);
                        prev = cur;
                    }
                    // Draw S origin
                    const POINT sPt = toScreen(*wp->spawn);
                    HBRUSH sb = CreateSolidBrush(RGB(64, 227, 156));
                    HGDIOBJ osb = SelectObject(dc, sb);
                    Ellipse(dc, sPt.x - 9, sPt.y - 9, sPt.x + 9, sPt.y + 9);
                    SelectObject(dc, osb);
                    DeleteObject(sb);
                    SelectObject(dc, smallFont);
                    SetTextColor(dc, RGB(17, 34, 52));
                    RECT sRc{sPt.x - 12, sPt.y - 9, sPt.x + 12, sPt.y + 9};
                    const std::wstring sLbl = draft->subroutes.size() > 1 ? L"S" + std::to_wstring(si + 1) : L"S";
                    DrawTextW(dc, sLbl.c_str(), -1, &sRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

                    // Draw numbered points
                    for (std::size_t li = 0; li < sub.points.size(); ++li) {
                        const POINT p = toScreen(sub.points[li].xz());
                        HBRUSH pb = CreateSolidBrush(focusedSub ? RGB(255, 255, 255) : RGB(195, 210, 225));
                        HGDIOBJ opb = SelectObject(dc, pb);
                        Ellipse(dc, p.x - 9, p.y - 9, p.x + 9, p.y + 9);
                        SelectObject(dc, opb);
                        DeleteObject(pb);
                        SetTextColor(dc, RGB(17, 34, 52));
                        RECT pRc{p.x - 14, p.y - 9, p.x + 14, p.y + 9};
                        const std::wstring num = std::to_wstring(globalOffset + li + 1);
                        DrawTextW(dc, num.c_str(), -1, &pRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                        if (std::abs(sub.points[li].height) >= 0.5) {
                            SetTextColor(dc, RGB(255, 224, 77));
                            RECT hRc{p.x + 11, p.y - 8, p.x + 65, p.y + 8};
                            const int hi = static_cast<int>(std::lround(sub.points[li].height));
                            const std::wstring hTxt = (hi > 0 ? L"+" : L"") + std::to_wstring(hi) + L"m";
                            DrawTextW(dc, hTxt.c_str(), -1, &hRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                        }
                    }
                }
            }
            globalOffset += static_cast<int>(sub.points.size());
        }

        // Live player & shiny discoveries
        if (liveProgress && liveProgress->patrolKey == draft->key) {
            if (liveProgress->position) {
                const POINT p = toScreen(*liveProgress->position);
                HBRUSH br = CreateSolidBrush(RGB(18, 223, 255));
                HGDIOBJ ob = SelectObject(dc, br);
                Ellipse(dc, p.x - 6, p.y - 6, p.x + 6, p.y + 6);
                SelectObject(dc, ob);
                DeleteObject(br);
            }
            for (const auto& d : liveProgress->discoveries) {
                if (d.areaId != area->id)
                    continue;
                const POINT p = toScreen(d.xz);
                HBRUSH br = CreateSolidBrush(d.source == L"minimap" ? RGB(255, 224, 77) : RGB(255, 148, 218));
                HGDIOBJ ob = SelectObject(dc, br);
                Ellipse(dc, p.x - 7, p.y - 7, p.x + 7, p.y + 7);
                SelectObject(dc, ob);
                DeleteObject(br);
            }
        }

        // Overlay HUD caption inside map corner
        const auto& sub = draft->subroutes[curSub];
        const auto* wp = area->waypoint(sub.waypointId);
        std::wstring overlay = area->name + L" · " + (wp ? wp->name : L"") + L" · " +
                               std::to_wstring(sub.points.size()) + L" 点";
        if (draft->subroutes.size() > 1)
            overlay = L"[子路线 " + std::to_wstring(curSub + 1) + L"/" + std::to_wstring(draft->subroutes.size()) +
                      L"] " + overlay;
        SelectObject(dc, smallFont);
        SetTextColor(dc, RGB(210, 232, 255));
        RECT capRc{areaRc.left + px(10), areaRc.top + px(8), areaRc.right - px(10), areaRc.top + px(26)};
        DrawTextW(dc, overlay.c_str(), -1, &capRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        RestoreDC(dc, saved);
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
        hits.clear();

        const int pad = px(12);
        const int gap = px(8);
        const int leftW = px(270);
        const int statusH = px(26);
        const int bodyBottom = h - pad - statusH - gap;

        // Left column: Patrols (top half) + Queue (bottom half)
        int ly = pad;
        SelectObject(dc, boldFont);
        SetTextColor(dc, pal.ink);
        RECT hPatrol{pad, ly, pad + leftW, ly + px(22)};
        DrawTextW(dc, i18n::tr(L"巡游列表"), -1, &hPatrol, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        ly += px(24);

        const int listH = std::max(px(100), (bodyBottom - pad - px(120)) / 2);
        RECT patrolBox{pad, ly, pad + leftW, ly + listH};
        fillRound(dc, patrolBox, px(6), pal.surface, pal.edge);
        SelectObject(dc, font);
        const int rowH = px(26);
        for (int i = 0; i < static_cast<int>(patrols.size()) && (i + 1) * rowH <= listH - px(6); ++i) {
            RECT rr{patrolBox.left + px(4), patrolBox.top + px(3) + i * rowH, patrolBox.right - px(4),
                    patrolBox.top + px(3) + (i + 1) * rowH};
            const bool sel = (i == selectedPatrol);
            if (sel || (hover.kind == Hit::Kind::patrolRow && hover.index == i))
                fillRound(dc, rr, px(4), sel ? pal.accent : pal.hover, sel ? pal.accent : pal.edge);
            SetTextColor(dc, sel ? RGB(255, 255, 255) : pal.ink);
            const std::wstring lbl = patrols[i].name + L" (" + std::to_wstring(patrols[i].points.size()) + L"点)";
            RECT tr{rr.left + px(6), rr.top, rr.right - px(6), rr.bottom};
            DrawTextW(dc, lbl.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            hits.push_back({Hit::Kind::patrolRow, i, rr});
        }
        ly = patrolBox.bottom + gap;

        // Patrol list buttons
        const int btnH = px(26);
        const int bw4 = (leftW - gap * 3) / 4;
        SelectObject(dc, smallFont);
        drawBtn(dc, pal, Hit::Kind::btnNew, {pad, ly, pad + bw4, ly + btnH}, i18n::tr(L"新建"), true, running);
        drawBtn(dc, pal, Hit::Kind::btnAddToQueue, {pad + bw4 + gap, ly, pad + bw4 * 2 + gap, ly + btnH},
                i18n::tr(L"入队"), false, running || !draft);
        drawBtn(dc, pal, Hit::Kind::btnDelete, {pad + (bw4 + gap) * 2, ly, pad + bw4 * 3 + gap * 2, ly + btnH},
                i18n::tr(L"删除"), false, running || !draft);
        drawBtn(dc, pal, Hit::Kind::btnRefresh, {pad + (bw4 + gap) * 3, ly, pad + leftW, ly + btnH},
                i18n::tr(L"刷新"), false, running);
        ly += btnH + gap + px(4);

        // Queue section
        SelectObject(dc, boldFont);
        SetTextColor(dc, pal.ink);
        RECT hQueue{pad, ly, pad + leftW, ly + px(22)};
        DrawTextW(dc, i18n::tr(L"巡游队列"), -1, &hQueue, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        ly += px(24);

        const int queueBoxBottom = bodyBottom - btnH * 2 - gap * 2;
        RECT queueBox{pad, ly, pad + leftW, std::max(ly + px(60), queueBoxBottom)};
        fillRound(dc, queueBox, px(6), pal.surface, pal.edge);
        SelectObject(dc, font);
        for (int i = 0; i < static_cast<int>(queue.size()) && (i + 1) * rowH <= (queueBox.bottom - queueBox.top) - px(6);
             ++i) {
            RECT rr{queueBox.left + px(4), queueBox.top + px(3) + i * rowH, queueBox.right - px(4),
                    queueBox.top + px(3) + (i + 1) * rowH};
            const bool sel = (i == selectedQueue);
            if (sel || (hover.kind == Hit::Kind::queueRow && hover.index == i))
                fillRound(dc, rr, px(4), sel ? pal.accent : pal.hover, sel ? pal.accent : pal.edge);
            SetTextColor(dc, sel ? RGB(255, 255, 255) : pal.ink);
            std::wstring name = queue[i];
            for (const auto& p : patrols)
                if (p.key == queue[i]) {
                    name = p.name;
                    break;
                }
            const std::wstring lbl = std::to_wstring(i + 1) + L". " + name;
            RECT tr{rr.left + px(6), rr.top, rr.right - px(6), rr.bottom};
            DrawTextW(dc, lbl.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            hits.push_back({Hit::Kind::queueRow, i, rr});
        }
        ly = queueBox.bottom + gap;

        SelectObject(dc, smallFont);
        drawBtn(dc, pal, Hit::Kind::btnQueueUp, {pad, ly, pad + bw4, ly + btnH}, L"↑", false,
                running || selectedQueue <= 0);
        drawBtn(dc, pal, Hit::Kind::btnQueueDown, {pad + bw4 + gap, ly, pad + bw4 * 2 + gap, ly + btnH}, L"↓", false,
                running || selectedQueue < 0 || selectedQueue + 1 >= static_cast<int>(queue.size()));
        drawBtn(dc, pal, Hit::Kind::btnQueueRemove, {pad + (bw4 + gap) * 2, ly, pad + bw4 * 3 + gap * 2, ly + btnH},
                i18n::tr(L"移出"), false, running || selectedQueue < 0);
        drawBtn(dc, pal, Hit::Kind::btnMergeQueue, {pad + (bw4 + gap) * 3, ly, pad + leftW, ly + btnH},
                i18n::tr(L"合并"), false, running || queue.size() < 2);
        ly += btnH + gap;

        const int halfW = (leftW - gap) / 2;
        SelectObject(dc, boldFont);
        drawBtn(dc, pal, Hit::Kind::btnRunSelected, {pad, ly, pad + halfW, ly + btnH},
                running ? i18n::tr(L"停止") : i18n::tr(L"运行选中"), false, !running && (!draft || !draft->runnable()));
        drawBtn(dc, pal, Hit::Kind::btnRunQueue, {pad + halfW + gap, ly, pad + leftW, ly + btnH},
                running ? i18n::tr(L"停止") : i18n::tr(L"运行队列"), true, !running && queue.empty());

        // Right column: Toolbar + Map canvas
        const int rx = pad + leftW + gap * 2;
        const int rw = std::max(px(280), w - rx - pad);
        int ry = pad;
        SelectObject(dc, smallFont);
        auto toolRow = [&](std::initializer_list<std::tuple<Hit::Kind, const wchar_t*, bool, bool>> btns) {
            const int n = static_cast<int>(btns.size());
            const int bw = (rw - gap * (n - 1)) / n;
            int x = rx;
            for (const auto& [k, lbl, pri, dis] : btns) {
                drawBtn(dc, pal, k, {x, ry, x + bw, ry + btnH}, lbl, pri, dis);
                x += bw + gap;
            }
            ry += btnH + gap;
        };
        const bool noDraft = !draft || running;
        toolRow({
            {Hit::Kind::btnNextArea, i18n::tr(L"切换区域"), false, noDraft},
            {Hit::Kind::btnNextWaypoint, i18n::tr(L"切换传送点"), false, noDraft},
            {Hit::Kind::btnNextSubroute, i18n::tr(L"切换子路线"), false, noDraft || draft->subroutes.size() < 2},
            {Hit::Kind::btnAddSubroute, i18n::tr(L"加子路线"), false, noDraft},
            {Hit::Kind::btnCapturePt, i18n::tr(L"采集坐标"), false, noDraft || !cb.capturePoint},
        });
        toolRow({
            {Hit::Kind::btnHeightPlus, L"高度 +4m", false, noDraft},
            {Hit::Kind::btnHeightMinus, L"高度 -4m", false, noDraft},
            {Hit::Kind::btnUndoPt, i18n::tr(L"撤销末点"), false, noDraft},
            {Hit::Kind::btnSave, dirty ? i18n::tr(L"保存 *") : i18n::tr(L"保存"), dirty, noDraft},
            {Hit::Kind::btnOpenReports, i18n::tr(L"报告目录"), false, false},
        });

        paintMapCanvas(dc, pal, {rx, ry, rx + rw, bodyBottom});

        // Bottom status bar
        RECT stRc{pad, bodyBottom + gap, w - pad, h - pad};
        fillRound(dc, stRc, px(5), pal.surface, pal.edge);
        SelectObject(dc, smallFont);
        SetTextColor(dc, pal.muted);
        std::wstring footer = statusText;
        if (liveProgress && running) {
            footer = L"[" + liveProgress->patrolName + L"] " + liveProgress->state;
            if (liveProgress->segment)
                footer += L" · 点 " + std::to_wstring(*liveProgress->segment + 1);
            if (liveProgress->remainingSec)
                footer += L" · 剩余 " + std::to_wstring(static_cast<int>(std::lround(*liveProgress->remainingSec))) + L"s";
            footer += L" · 特殊奇波 " + std::to_wstring(liveProgress->discoveries.size());
        }
        if (footer.empty())
            footer = i18n::tr(L"就绪 · 左键点击地图添加巡游途径点。");
        RECT stText{stRc.left + px(8), stRc.top, stRc.right - px(8), stRc.bottom};
        DrawTextW(dc, footer.c_str(), -1, &stText, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        BitBlt(screen, 0, 0, w, h, dc, 0, 0, SRCCOPY);
        SelectObject(dc, oldBmp);
        DeleteObject(bmp);
        DeleteDC(dc);
        EndPaint(hwnd, &ps);
    }

    Hit hitTest(int x, int y) const {
        for (auto it = hits.rbegin(); it != hits.rend(); ++it)
            if (ptIn(it->rect, x, y))
                return *it;
        return {};
    }

    void handleClick(int x, int y) {
        const Hit h = hitTest(x, y);
        switch (h.kind) {
        case Hit::Kind::patrolRow:
            if (h.index >= 0 && h.index < static_cast<int>(patrols.size())) {
                selectedPatrol = h.index;
                draft = patrols[h.index];
                activeSubroute = 0;
                dirty = false;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        case Hit::Kind::queueRow:
            selectedQueue = h.index;
            InvalidateRect(hwnd, nullptr, FALSE);
            break;
        case Hit::Kind::btnNew:
            createDefaultPatrol();
            break;
        case Hit::Kind::btnRefresh:
            reloadPatrols({});
            InvalidateRect(hwnd, nullptr, FALSE);
            break;
        case Hit::Kind::btnDelete:
            if (draft) {
                std::wstring err;
                if (store.remove(draft->key, err)) {
                    queue.erase(std::remove(queue.begin(), queue.end(), draft->key), queue.end());
                    persistQueue();
                    reloadPatrols({});
                    statusText = i18n::tr(L"已将巡游移入回收站。");
                } else {
                    statusText = err;
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        case Hit::Kind::btnAddToQueue:
            if (draft) {
                queue.push_back(draft->key);
                selectedQueue = static_cast<int>(queue.size()) - 1;
                persistQueue();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        case Hit::Kind::btnQueueUp:
            if (selectedQueue > 0 && selectedQueue < static_cast<int>(queue.size())) {
                std::swap(queue[selectedQueue], queue[selectedQueue - 1]);
                --selectedQueue;
                persistQueue();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        case Hit::Kind::btnQueueDown:
            if (selectedQueue >= 0 && selectedQueue + 1 < static_cast<int>(queue.size())) {
                std::swap(queue[selectedQueue], queue[selectedQueue + 1]);
                ++selectedQueue;
                persistQueue();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        case Hit::Kind::btnQueueRemove:
            if (selectedQueue >= 0 && selectedQueue < static_cast<int>(queue.size())) {
                queue.erase(queue.begin() + selectedQueue);
                if (selectedQueue >= static_cast<int>(queue.size()))
                    selectedQueue = static_cast<int>(queue.size()) - 1;
                persistQueue();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        case Hit::Kind::btnMergeQueue:
            if (queue.size() >= 2) {
                Patrol merged;
                std::wstring err;
                const std::wstring title =
                    std::wstring(i18n::tr(L"合并巡游")) + L" (" + std::to_wstring(queue.size()) + L")";
                if (store.merge(title, queue, assets.catalog, merged, err)) {
                    reloadPatrols(merged.key);
                    statusText = L"已合并为多子路线巡游：" + merged.name;
                } else {
                    statusText = err;
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        case Hit::Kind::btnRunSelected:
            if (running) {
                if (cb.stopPatrol) cb.stopPatrol();
            } else if (draft && cb.startPatrol) {
                if (dirty) saveDraft();
                if (draft && draft->runnable() && cb.startPatrol({}, draft->key)) {
                    running = true;
                    statusText = i18n::tr(L"正在启动巡游...");
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            break;
        case Hit::Kind::btnRunQueue:
            if (running) {
                if (cb.stopPatrol) cb.stopPatrol();
            } else if (!queue.empty() && cb.startPatrol) {
                if (dirty) saveDraft();
                if (cb.startPatrol(queue, L"")) {
                    running = true;
                    statusText = i18n::tr(L"正在启动巡游队列...");
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            break;
        case Hit::Kind::btnNextArea:
            cycleArea();
            break;
        case Hit::Kind::btnNextWaypoint:
            cycleWaypoint();
            break;
        case Hit::Kind::btnNextSubroute:
            if (draft && draft->subroutes.size() > 1) {
                activeSubroute = (activeSubroute + 1) % draft->subroutes.size();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        case Hit::Kind::btnAddSubroute:
            addSubroute();
            break;
        case Hit::Kind::btnCapturePt:
            if (draft && !draft->subroutes.empty() && cb.capturePoint) {
                const int areaId = draft->subroutes[std::min(activeSubroute, draft->subroutes.size() - 1)].areaId;
                HWND target = hwnd;
                statusText = i18n::tr(L"正在采集当前游戏坐标...");
                InvalidateRect(hwnd, nullptr, FALSE);
                cb.capturePoint(areaId, [target](std::optional<PatrolPoint> pt, std::wstring err) {
                    if (!IsWindow(target)) return;
                    auto* payload = new std::pair<std::optional<PatrolPoint>, std::wstring>(std::move(pt), std::move(err));
                    if (!PostMessageW(target, kMsgCaptured, 0, reinterpret_cast<LPARAM>(payload)))
                        delete payload;
                });
            }
            break;
        case Hit::Kind::btnHeightPlus:
            adjustLastHeight(4.0);
            break;
        case Hit::Kind::btnHeightMinus:
            adjustLastHeight(-4.0);
            break;
        case Hit::Kind::btnUndoPt:
            undoLastPoint();
            break;
        case Hit::Kind::btnSave:
            saveDraft();
            break;
        case Hit::Kind::btnOpenReports: {
            const auto dir = defaultPatrolReportsRoot();
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            if (HMODULE sh = LoadLibraryExW(L"shell32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
                using Fn = HINSTANCE(WINAPI*)(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, INT);
                Fn openFn{};
                const FARPROC addr = GetProcAddress(sh, "ShellExecuteW");
                std::memcpy(&openFn, &addr, sizeof(openFn));
                if (openFn)
                    openFn(hwnd, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                FreeLibrary(sh);
            }
            break;
        }
        case Hit::Kind::mapCanvas:
            addPointAtScreen(x, y);
            break;
        default:
            break;
        }
    }
};

HWND gWindow{};

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<WindowState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        self = static_cast<WindowState*>(cs->lpCreateParams);
        self->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    if (!self)
        return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_CREATE:
        self->dpi = GetDpiForWindow(hwnd);
        if (!self->dpi) self->dpi = 96;
        self->rebuildFonts();
        return 0;
    case WM_DPICHANGED:
        self->dpi = HIWORD(wp);
        self->rebuildFonts();
        if (const auto* r = reinterpret_cast<const RECT*>(lp))
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        self->paint();
        return 0;
    case WM_MOUSEMOVE: {
        const Hit h = self->hitTest(static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)));
        if (h.kind != self->hover.kind || h.index != self->hover.index) {
            self->hover = h;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONDOWN:
        self->handleClick(static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)));
        return 0;
    case kMsgProgress: {
        std::unique_ptr<PatrolProgress> p(reinterpret_cast<PatrolProgress*>(lp));
        if (p)
            self->liveProgress = std::move(*p);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case kMsgJobState: {
        std::unique_ptr<std::wstring> msgText(reinterpret_cast<std::wstring*>(lp));
        self->running = (wp != 0);
        if (msgText && !msgText->empty())
            self->statusText = std::move(*msgText);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case kMsgCaptured: {
        std::unique_ptr<std::pair<std::optional<PatrolPoint>, std::wstring>> res(
            reinterpret_cast<std::pair<std::optional<PatrolPoint>, std::wstring>*>(lp));
        if (res && res->first && self->draft && !self->draft->subroutes.empty()) {
            auto& sub = self->draft->subroutes[std::min(self->activeSubroute, self->draft->subroutes.size() - 1)];
            sub.points.push_back(*res->first);
            self->dirty = true;
            self->statusText = i18n::tr(L"已采集当前坐标并添加到巡游，请点击保存。");
        } else if (res && !res->second.empty()) {
            self->statusText = res->second;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_DESTROY:
        if (gWindow == hwnd) gWindow = nullptr;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        delete self;
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

bool ensureRegistered() {
    static bool ok = false;
    if (ok) return true;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hIcon = static_cast<HICON>(LoadImageW(wc.hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED));
    wc.hIconSm = static_cast<HICON>(LoadImageW(wc.hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClassName;
    ok = RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    return ok;
}

} // namespace

HWND showPatrolWindow(HWND owner, PatrolWindowCallbacks callbacks) {
    if (gWindow && IsWindow(gWindow)) {
        ShowWindow(gWindow, SW_SHOWNORMAL);
        SetForegroundWindow(gWindow);
        return gWindow;
    }
    if (!ensureRegistered())
        return nullptr;
    auto state = std::make_unique<WindowState>(std::move(callbacks), owner);
    const int dpi = owner ? static_cast<int>(GetDpiForWindow(owner)) : 96;
    const int w = MulDiv(880, dpi ? dpi : 96, 96);
    const int h = MulDiv(620, dpi ? dpi : 96, 96);
    HWND hwnd = CreateWindowExW(
        WS_EX_APPWINDOW, kClassName, i18n::tr(L"巡游管理"),
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_THICKFRAME,
        CW_USEDEFAULT, CW_USEDEFAULT, w, h, owner, nullptr, GetModuleHandleW(nullptr), state.get());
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

HWND patrolWindow() { return gWindow && IsWindow(gWindow) ? gWindow : nullptr; }

void closePatrolWindow() {
    if (gWindow && IsWindow(gWindow))
        DestroyWindow(gWindow);
    gWindow = nullptr;
}

void notifyPatrolWindowProgress(const PatrolProgress& progress) {
    if (HWND w = patrolWindow()) {
        auto* copy = new PatrolProgress(progress);
        if (!PostMessageW(w, kMsgProgress, 0, reinterpret_cast<LPARAM>(copy)))
            delete copy;
    }
}

void notifyPatrolWindowJobState(bool running, const std::wstring& status) {
    if (HWND w = patrolWindow()) {
        auto* copy = new std::wstring(status);
        if (!PostMessageW(w, kMsgJobState, running ? 1 : 0, reinterpret_cast<LPARAM>(copy)))
            delete copy;
    }
}

} // namespace lite::patrol
