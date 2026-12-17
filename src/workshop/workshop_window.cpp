#include "workshop_window.h"
#include "../i18n/text.h"
#include "../menu_surface.h"
#include "../tray_panel.h"

#include <commdlg.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace lite::workshop {
namespace {

constexpr wchar_t kClassName[] = L"OkApWorkshopWindow";
constexpr int kSearchEditId = 4101;
constexpr UINT kMsgCatalogDone = WM_APP + 0x261;
constexpr UINT kMsgDetailDone = WM_APP + 0x262;
constexpr UINT kMsgInstallDone = WM_APP + 0x263;
constexpr UINT kMsgUpdatesDone = WM_APP + 0x264;

struct Hit {
    enum class Kind {
        none,
        scopeBrowse,
        scopeInstalled,
        typeAll,
        typeRoute,
        typePatrol,
        typeCombat,
        sortCycle,
        btnSearch,
        btnRefresh,
        btnImportZip,
        itemRow,
        btnPrevPage,
        btnNextPage,
        btnPrimaryAction,
        btnApplyPreset,
        btnRollback,
        btnOpenFolder,
        btnUninstall
    };
    Kind kind{Kind::none};
    int index{-1};
    RECT rect{};
};

bool ptIn(const RECT& r, int x, int y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

const wchar_t* typeLabel(std::wstring_view t) {
    if (t == L"route") return L"路线";
    if (t == L"patrol") return L"巡游";
    if (t == L"combat") return L"战斗";
    return L"全部";
}

const wchar_t* sortLabel(std::wstring_view s) {
    if (s == L"downloads") return L"下载最多";
    if (s == L"likes") return L"点赞最多";
    if (s == L"rating") return L"评分最高";
    return L"最近更新";
}

void openFolderInExplorer(HWND hwnd, const std::filesystem::path& dir) {
    if (HMODULE sh = LoadLibraryExW(L"shell32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        using Fn = HINSTANCE(WINAPI*)(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, INT);
        Fn fn{};
        const FARPROC addr = GetProcAddress(sh, "ShellExecuteW");
        std::memcpy(&fn, &addr, sizeof(fn));
        if (fn)
            fn(hwnd, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        FreeLibrary(sh);
    }
}

std::optional<std::filesystem::path> pickZipFile(HWND owner) {
    HMODULE lib = LoadLibraryExW(L"comdlg32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!lib)
        return std::nullopt;
    using Fn = BOOL(WINAPI*)(LPOPENFILENAMEW);
    Fn fn{};
    const FARPROC addr = GetProcAddress(lib, "GetOpenFileNameW");
    std::memcpy(&fn, &addr, sizeof(fn));
    std::optional<std::filesystem::path> result;
    if (fn) {
        wchar_t buf[MAX_PATH * 4]{};
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = owner;
        ofn.lpstrFilter = L"Workshop ZIP (*.zip)\0*.zip\0All Files (*.*)\0*.*\0";
        ofn.lpstrFile = buf;
        ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (fn(&ofn))
            result = std::filesystem::path(buf);
    }
    FreeLibrary(lib);
    return result;
}

struct CatalogResult {
    int generation{};
    bool ok{};
    CatalogPage page;
    std::wstring error;
};

struct DetailResult {
    int generation{};
    bool ok{};
    WorkDetail detail;
    std::wstring error;
};

struct InstallResult {
    bool ok{};
    InstalledWork item;
    std::wstring error;
};

struct UpdatesResult {
    bool ok{};
    std::vector<UpdateCheckItem> items;
};

struct State {
    WorkshopWindowCallbacks cb;
    WorkshopClient client;
    WorkshopStore store;
    HWND hwnd{};
    HWND owner{};
    HWND searchEdit{};
    UINT dpi{96};
    HFONT font{};
    HFONT boldFont{};
    HFONT smallFont{};

    bool showInstalled{};
    std::wstring filterType; // empty, route, patrol, combat
    std::wstring sortKey = L"updated";
    int page{1};
    int generation{};
    bool busy{};

    CatalogPage catalog;
    std::vector<InstalledWork> installedItems;
    std::map<int, UpdateCheckItem> latestByWorkId;
    int selectedIndex{-1};
    std::optional<WorkDetail> detail;
    std::wstring statusText;

    std::vector<Hit> hits;
    Hit hover{};
    std::atomic<bool> alive{true};
    std::vector<std::thread> workers;

    State(WorkshopWindowCallbacks c, HWND o) : cb(std::move(c)), owner(o) {
        installedItems = store.installed();
    }
    ~State() {
        alive.store(false);
        for (auto& t : workers)
            if (t.joinable())
                t.join();
        destroyFonts();
    }

    int px(int v) const { return MulDiv(v, static_cast<int>(dpi), 96); }

    void pruneWorkers() {
        // Keep thread vector tidy by joining completed threads on destroy (threads are short-lived HTTP calls).
        if (workers.size() > 8) {
            for (auto& t : workers)
                if (t.joinable())
                    t.join();
            workers.clear();
        }
    }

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
        if (searchEdit)
            SendMessageW(searchEdit, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }

    std::wstring currentSearchQuery() const {
        if (!searchEdit)
            return {};
        const int len = GetWindowTextLengthW(searchEdit);
        if (len <= 0)
            return {};
        std::wstring s(static_cast<std::size_t>(len) + 1, L'\0');
        GetWindowTextW(searchEdit, s.data(), len + 1);
        s.resize(static_cast<std::size_t>(len));
        return s;
    }

    std::vector<InstalledWork> filteredInstalled() const {
        std::vector<InstalledWork> out;
        const std::wstring q = currentSearchQuery();
        for (const auto& item : installedItems) {
            if (!filterType.empty() && item.type != filterType)
                continue;
            if (!q.empty() && item.name.find(q) == std::wstring::npos &&
                item.manifest.description.find(q) == std::wstring::npos)
                continue;
            out.push_back(item);
        }
        return out;
    }

    const InstalledWork* findInstalledByWorkId(int workId) const {
        if (workId <= 0)
            return nullptr;
        for (const auto& item : installedItems)
            if (item.workId == workId && item.origin == client.origin())
                return &item;
        return nullptr;
    }

    void startFetchUpdates() {
        const auto tracked = store.trackedVersions(client.origin());
        if (tracked.empty())
            return;
        pruneWorkers();
        HWND target = hwnd;
        std::wstring origin = client.origin();
        workers.emplace_back([this, target, tracked, origin]() {
            WorkshopClient c(origin);
            auto* res = new UpdatesResult{};
            std::wstring err;
            res->ok = c.checkUpdates(tracked, res->items, err);
            if (!alive.load() || !IsWindow(target) ||
                !PostMessageW(target, kMsgUpdatesDone, 0, reinterpret_cast<LPARAM>(res))) {
                delete res;
            }
        });
    }

    void loadCatalog() {
        installedItems = store.installed();
        if (showInstalled) {
            selectedIndex = filteredInstalled().empty() ? -1 : 0;
            detail.reset();
            statusText = L"共 " + std::to_wstring(installedItems.size()) + L" 个已安装工坊作品。";
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }
        ++generation;
        const int gen = generation;
        CatalogQuery q{};
        q.type = filterType;
        q.sort = sortKey;
        q.query = currentSearchQuery();
        q.page = page;
        q.pageSize = 12;
        busy = true;
        detail.reset();
        selectedIndex = -1;
        statusText = i18n::tr(L"正在从创意工坊加载作品列表...");
        InvalidateRect(hwnd, nullptr, FALSE);

        pruneWorkers();
        HWND target = hwnd;
        std::wstring origin = client.origin();
        workers.emplace_back([this, target, q, gen, origin]() {
            WorkshopClient c(origin);
            auto* res = new CatalogResult{};
            res->generation = gen;
            res->ok = c.fetchCatalog(q, res->page, res->error);
            if (!alive.load() || !IsWindow(target) ||
                !PostMessageW(target, kMsgCatalogDone, 0, reinterpret_cast<LPARAM>(res))) {
                delete res;
            }
        });
    }

    void loadDetailForSelected() {
        if (showInstalled || selectedIndex < 0 || selectedIndex >= static_cast<int>(catalog.items.size()))
            return;
        const int workId = catalog.items[selectedIndex].id;
        const int gen = generation;
        detail.reset();
        statusText = i18n::tr(L"正在加载作品详情...");
        InvalidateRect(hwnd, nullptr, FALSE);

        pruneWorkers();
        HWND target = hwnd;
        std::wstring origin = client.origin();
        workers.emplace_back([this, target, workId, gen, origin]() {
            WorkshopClient c(origin);
            auto* res = new DetailResult{};
            res->generation = gen;
            res->ok = c.fetchDetail(workId, res->detail, res->error);
            if (!alive.load() || !IsWindow(target) ||
                !PostMessageW(target, kMsgDetailDone, 0, reinterpret_cast<LPARAM>(res))) {
                delete res;
            }
        });
    }

    void downloadAndInstall(int workId, int versionId) {
        if (busy || workId <= 0 || versionId <= 0)
            return;
        busy = true;
        statusText = i18n::tr(L"正在下载并校验 Ed25519 签名与 SHA-256...");
        InvalidateRect(hwnd, nullptr, FALSE);

        pruneWorkers();
        HWND target = hwnd;
        std::wstring origin = client.origin();
        workers.emplace_back([this, target, workId, versionId, origin]() {
            WorkshopClient c(origin);
            WorkshopStore st;
            auto* res = new InstallResult{};
            std::vector<unsigned char> zip;
            ReleaseMetadata rel;
            if (c.downloadRelease(workId, versionId, zip, rel, res->error)) {
                res->ok = st.installZip(zip, &rel, res->item, res->error);
            }
            if (!alive.load() || !IsWindow(target) ||
                !PostMessageW(target, kMsgInstallDone, 0, reinterpret_cast<LPARAM>(res))) {
                delete res;
            }
        });
    }

    void layoutControls() {
        if (!searchEdit)
            return;
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const int w = rc.right - rc.left;
        const int pad = px(12);
        const int gap = px(8);
        const int rowY = pad + px(36);
        const int btnH = px(26);
        const int rightBtns = px(64) * 3 + gap * 2;
        const int editW = std::max(px(140), w - pad * 2 - rightBtns - gap);
        MoveWindow(searchEdit, pad, rowY + 2, editW, btnH - 4, TRUE);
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
                 bool active = false, bool disabled = false, int idx = -1) {
        const bool hov = !disabled && hover.kind == kind && hover.index == idx;
        const COLORREF fill = active ? pal.accent : (hov ? pal.hover : pal.surface);
        const COLORREF border = active ? pal.accent : pal.edge;
        fillRound(dc, r, px(6), fill, border);
        SetTextColor(dc, disabled ? pal.muted : (active ? RGB(255, 255, 255) : pal.ink));
        RECT tr = r;
        DrawTextW(dc, label, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (!disabled)
            hits.push_back({kind, idx, r});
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
        if (pal.ok == CLR_INVALID) pal.ok = RGB(64, 214, 148);

        HBRUSH bg = CreateSolidBrush(pal.surface);
        FillRect(dc, &rc, bg);
        DeleteObject(bg);
        SetBkMode(dc, TRANSPARENT);
        hits.clear();

        const int pad = px(12);
        const int gap = px(8);
        const int btnH = px(26);
        int y = pad;

        // Top bar: Scope + Type pills + Sort
        SelectObject(dc, smallFont);
        int x = pad;
        auto addPill = [&](Hit::Kind k, const wchar_t* lbl, int bw, bool act, bool dis = false) {
            drawBtn(dc, pal, k, {x, y, x + bw, y + btnH}, lbl, act, dis);
            x += bw + px(6);
        };
        addPill(Hit::Kind::scopeBrowse, i18n::tr(L"浏览作品"), px(76), !showInstalled);
        addPill(Hit::Kind::scopeInstalled, i18n::tr(L"已安装"), px(66), showInstalled);
        x += px(8);
        addPill(Hit::Kind::typeAll, i18n::tr(L"全部"), px(48), filterType.empty());
        addPill(Hit::Kind::typeRoute, i18n::tr(L"路线"), px(48), filterType == L"route");
        addPill(Hit::Kind::typePatrol, i18n::tr(L"巡游"), px(48), filterType == L"patrol");
        addPill(Hit::Kind::typeCombat, i18n::tr(L"战斗"), px(48), filterType == L"combat");
        if (!showInstalled) {
            const std::wstring sortLbl = std::wstring(i18n::tr(L"排序: ")) + i18n::tr(sortLabel(sortKey));
            drawBtn(dc, pal, Hit::Kind::sortCycle, {w - pad - px(124), y, w - pad, y + btnH}, sortLbl.c_str());
        }

        // Row 2: Search edit (child HWND) + Search / Refresh / Import ZIP
        y += px(36);
        const int sbW = px(64);
        int bx = w - pad - sbW * 3 - gap * 2;
        drawBtn(dc, pal, Hit::Kind::btnSearch, {bx, y, bx + sbW, y + btnH}, i18n::tr(L"搜索"), true, busy);
        bx += sbW + gap;
        drawBtn(dc, pal, Hit::Kind::btnRefresh, {bx, y, bx + sbW, y + btnH}, i18n::tr(L"刷新"), false, busy);
        bx += sbW + gap;
        drawBtn(dc, pal, Hit::Kind::btnImportZip, {bx, y, bx + sbW, y + btnH}, i18n::tr(L"导入ZIP"), false, busy);

        // Main split: Left list + Right detail
        y += btnH + gap + px(4);
        const int statusH = px(26);
        const int bodyBottom = h - pad - statusH - gap;
        const int leftW = std::clamp(w * 46 / 100, px(300), px(420));
        const int pageBarH = showInstalled ? 0 : (btnH + gap);
        RECT listBox{pad, y, pad + leftW, bodyBottom - pageBarH};
        fillRound(dc, listBox, px(8), pal.surface, pal.edge);

        const int itemH = px(44);
        const int maxVisible = std::max(1, static_cast<int>(listBox.bottom - listBox.top - px(8)) / itemH);

        if (!showInstalled) {
            for (int i = 0; i < static_cast<int>(catalog.items.size()) && i < maxVisible; ++i) {
                const auto& item = catalog.items[i];
                RECT rr{listBox.left + px(5), listBox.top + px(4) + i * itemH, listBox.right - px(5),
                        listBox.top + px(4) + (i + 1) * itemH - px(3)};
                const bool sel = (i == selectedIndex);
                const bool hov = hover.kind == Hit::Kind::itemRow && hover.index == i;
                if (sel || hov)
                    fillRound(dc, rr, px(6), sel ? pal.accent : pal.hover, sel ? pal.accent : pal.edge);
                SelectObject(dc, boldFont);
                SetTextColor(dc, sel ? RGB(255, 255, 255) : pal.ink);
                RECT titleRc{rr.left + px(8), rr.top + px(3), rr.right - px(62), rr.top + px(21)};
                DrawTextW(dc, item.name.c_str(), -1, &titleRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                SelectObject(dc, smallFont);
                const auto* inst = findInstalledByWorkId(item.id);
                const std::wstring badge = inst ? i18n::tr(L"已安装") : i18n::tr(typeLabel(item.type));
                SetTextColor(dc, sel ? RGB(230, 244, 255) : (inst ? pal.ok : pal.accent));
                RECT bRc{rr.right - px(58), rr.top + px(3), rr.right - px(6), rr.top + px(21)};
                DrawTextW(dc, badge.c_str(), -1, &bRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

                SetTextColor(dc, sel ? RGB(230, 240, 255) : pal.muted);
                std::wstring meta = L"@" + item.author + L" · v" + item.latestVersion + L" · ↓" +
                                    std::to_wstring(item.downloads) + L" · ♥" + std::to_wstring(item.likes);
                RECT mRc{rr.left + px(8), rr.top + px(21), rr.right - px(8), rr.bottom - px(2)};
                DrawTextW(dc, meta.c_str(), -1, &mRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                hits.push_back({Hit::Kind::itemRow, i, rr});
            }
            if (catalog.items.empty() && !busy) {
                SelectObject(dc, font);
                SetTextColor(dc, pal.muted);
                RECT tr = listBox;
                DrawTextW(dc, i18n::tr(L"未找到匹配的工坊作品。"), -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
            // Pagination bar
            const int py = listBox.bottom + gap;
            const int totalPages = std::max(1, (catalog.total + catalog.pageSize - 1) / std::max(1, catalog.pageSize));
            SelectObject(dc, smallFont);
            drawBtn(dc, pal, Hit::Kind::btnPrevPage, {pad, py, pad + px(72), py + btnH}, i18n::tr(L"上一页"), false,
                    busy || page <= 1);
            drawBtn(dc, pal, Hit::Kind::btnNextPage, {pad + leftW - px(72), py, pad + leftW, py + btnH},
                    i18n::tr(L"下一页"), false, busy || page >= totalPages);
            SetTextColor(dc, pal.muted);
            RECT pgRc{pad + px(76), py, pad + leftW - px(76), py + btnH};
            const std::wstring pgTxt =
                std::to_wstring(page) + L" / " + std::to_wstring(totalPages) + L"  (" + std::to_wstring(catalog.total) + L")";
            DrawTextW(dc, pgTxt.c_str(), -1, &pgRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else {
            const auto list = filteredInstalled();
            for (int i = 0; i < static_cast<int>(list.size()) && i < maxVisible; ++i) {
                const auto& item = list[i];
                RECT rr{listBox.left + px(5), listBox.top + px(4) + i * itemH, listBox.right - px(5),
                        listBox.top + px(4) + (i + 1) * itemH - px(3)};
                const bool sel = (i == selectedIndex);
                const bool hov = hover.kind == Hit::Kind::itemRow && hover.index == i;
                if (sel || hov)
                    fillRound(dc, rr, px(6), sel ? pal.accent : pal.hover, sel ? pal.accent : pal.edge);
                SelectObject(dc, boldFont);
                SetTextColor(dc, sel ? RGB(255, 255, 255) : pal.ink);
                RECT titleRc{rr.left + px(8), rr.top + px(3), rr.right - px(62), rr.top + px(21)};
                DrawTextW(dc, item.name.c_str(), -1, &titleRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                SelectObject(dc, smallFont);
                SetTextColor(dc, sel ? RGB(230, 244, 255) : (item.revoked ? pal.error : pal.accent));
                RECT bRc{rr.right - px(58), rr.top + px(3), rr.right - px(6), rr.top + px(21)};
                DrawTextW(dc, item.revoked ? i18n::tr(L"已撤销") : i18n::tr(typeLabel(item.type)), -1, &bRc,
                          DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

                SetTextColor(dc, sel ? RGB(230, 240, 255) : pal.muted);
                std::wstring meta = L"v" + item.version + L" · " + item.combatHint.summary;
                RECT mRc{rr.left + px(8), rr.top + px(21), rr.right - px(8), rr.bottom - px(2)};
                DrawTextW(dc, meta.c_str(), -1, &mRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                hits.push_back({Hit::Kind::itemRow, i, rr});
            }
            if (list.empty()) {
                SelectObject(dc, font);
                SetTextColor(dc, pal.muted);
                RECT tr = listBox;
                DrawTextW(dc, i18n::tr(L"尚未安装任何工坊作品，可在「浏览作品」下载或导入本地 ZIP。"), -1, &tr,
                          DT_CENTER | DT_VCENTER | DT_WORDBREAK);
            }
        }

        // Right Detail Pane
        const int rx = pad + leftW + gap;
        RECT detBox{rx, y, w - pad, bodyBottom};
        fillRound(dc, detBox, px(8), pal.surface, pal.edge);
        const int dpad = px(14);
        int dy = detBox.top + dpad;
        const int dLeft = detBox.left + dpad;
        const int dRight = detBox.right - dpad;

        if (!showInstalled && selectedIndex >= 0 && selectedIndex < static_cast<int>(catalog.items.size())) {
            const auto& sum = detail ? detail->summary : catalog.items[selectedIndex];
            SelectObject(dc, boldFont);
            SetTextColor(dc, pal.ink);
            RECT tRc{dLeft, dy, dRight, dy + px(24)};
            DrawTextW(dc, sum.name.c_str(), -1, &tRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            dy += px(26);

            SelectObject(dc, smallFont);
            SetTextColor(dc, pal.muted);
            std::wstring sub = std::wstring(i18n::tr(typeLabel(sum.type))) + L" · @" + sum.author + L" · v" +
                               sum.latestVersion + L" · ↓" + std::to_wstring(sum.downloads) + L" · ♥" +
                               std::to_wstring(sum.likes);
            RECT sRc{dLeft, dy, dRight, dy + px(18)};
            DrawTextW(dc, sub.c_str(), -1, &sRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            dy += px(22);

            if (!sum.tags.empty()) {
                std::wstring tagStr = L"标签: ";
                for (std::size_t i = 0; i < sum.tags.size(); ++i) {
                    if (i) tagStr += L", ";
                    tagStr += sum.tags[i];
                }
                SetTextColor(dc, pal.accent);
                RECT tgRc{dLeft, dy, dRight, dy + px(18)};
                DrawTextW(dc, tagStr.c_str(), -1, &tgRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                dy += px(22);
            }

            const std::wstring desc = sum.description.empty() ? i18n::tr(L"暂无简介。") : sum.description;
            const std::wstring body =
                (detail && !detail->changelog.empty()) ? (desc + L"\r\n\r\n更新日志：\r\n" + detail->changelog) : desc;
            SelectObject(dc, font);
            SetTextColor(dc, pal.ink);
            RECT bodyRc{dLeft, dy, dRight, detBox.bottom - btnH - dpad * 2};
            DrawTextW(dc, body.c_str(), -1, &bodyRc, DT_LEFT | DT_WORDBREAK | DT_EDITCONTROL);

            const auto* inst = findInstalledByWorkId(sum.id);
            const bool hasUpd = inst && sum.latestVersionId > 0 && inst->versionId != sum.latestVersionId;
            const std::wstring cta =
                hasUpd ? (std::wstring(i18n::tr(L"更新到 v")) + sum.latestVersion)
                       : (inst ? i18n::tr(L"重新安装") : i18n::tr(L"下载并安装"));
            SelectObject(dc, boldFont);
            drawBtn(dc, pal, Hit::Kind::btnPrimaryAction,
                    {dLeft, detBox.bottom - dpad - btnH, dLeft + px(136), detBox.bottom - dpad}, cta.c_str(), true,
                    busy || sum.latestVersionId <= 0);
        } else if (showInstalled) {
            const auto list = filteredInstalled();
            if (selectedIndex >= 0 && selectedIndex < static_cast<int>(list.size())) {
                const auto& item = list[selectedIndex];
                SelectObject(dc, boldFont);
                SetTextColor(dc, pal.ink);
                RECT tRc{dLeft, dy, dRight, dy + px(24)};
                DrawTextW(dc, (item.name + L"  v" + item.version).c_str(), -1, &tRc,
                          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                dy += px(26);

                SelectObject(dc, smallFont);
                SetTextColor(dc, item.revoked ? pal.error : (item.combatHint.nativeCompatible ? pal.ok : pal.muted));
                RECT cRc{dLeft, dy, dRight, dy + px(20)};
                const std::wstring compat = item.revoked ? i18n::tr(L"此版本已被工坊撤销，建议回退或卸载。")
                                                         : item.combatHint.summary;
                DrawTextW(dc, compat.c_str(), -1, &cRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                dy += px(22);

                SetTextColor(dc, pal.muted);
                RECT pRc{dLeft, dy, dRight, dy + px(18)};
                DrawTextW(dc, item.installPath.c_str(), -1, &pRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_PATH_ELLIPSIS);
                dy += px(24);

                SelectObject(dc, font);
                SetTextColor(dc, pal.ink);
                RECT bodyRc{dLeft, dy, dRight, detBox.bottom - btnH - dpad * 2};
                const std::wstring desc =
                    item.manifest.description.empty() ? i18n::tr(L"已安装到本地，可在对应管理界面中使用。")
                                                      : item.manifest.description;
                DrawTextW(dc, desc.c_str(), -1, &bodyRc, DT_LEFT | DT_WORDBREAK | DT_EDITCONTROL);

                int ax = dLeft;
                const int ay = detBox.bottom - dpad - btnH;
                SelectObject(dc, smallFont);
                if (auto it = latestByWorkId.find(item.workId);
                    item.workId > 0 && it != latestByWorkId.end() && it->second.latestVersionId > 0 &&
                    it->second.latestVersionId != item.versionId) {
                    const std::wstring uLbl = std::wstring(i18n::tr(L"更新 v")) + it->second.latestVersion;
                    drawBtn(dc, pal, Hit::Kind::btnPrimaryAction, {ax, ay, ax + px(96), ay + btnH}, uLbl.c_str(), true,
                            busy);
                    ax += px(102);
                }
                if (item.type == L"combat" && item.combatHint.suggestedPreset >= 0 && cb.applyCombatPreset) {
                    drawBtn(dc, pal, Hit::Kind::btnApplyPreset, {ax, ay, ax + px(88), ay + btnH},
                            i18n::tr(L"应用预设"), true, busy);
                    ax += px(94);
                }
                if (item.canRollback) {
                    drawBtn(dc, pal, Hit::Kind::btnRollback, {ax, ay, ax + px(72), ay + btnH},
                            i18n::tr(L"回退版本"), false, busy);
                    ax += px(78);
                }
                drawBtn(dc, pal, Hit::Kind::btnOpenFolder, {ax, ay, ax + px(72), ay + btnH}, i18n::tr(L"打开目录"),
                        false, false);
                ax += px(78);
                drawBtn(dc, pal, Hit::Kind::btnUninstall, {ax, ay, ax + px(58), ay + btnH}, i18n::tr(L"卸载"), false,
                        busy);
            }
        } else {
            SelectObject(dc, font);
            SetTextColor(dc, pal.muted);
            RECT tr = detBox;
            DrawTextW(dc, i18n::tr(L"点击左侧作品查看详情与下载安装。"), -1, &tr,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }

        // Bottom status bar
        RECT stRc{pad, bodyBottom + gap, w - pad, h - pad};
        fillRound(dc, stRc, px(5), pal.surface, pal.edge);
        SelectObject(dc, smallFont);
        SetTextColor(dc, pal.muted);
        RECT stTxt{stRc.left + px(8), stRc.top, stRc.right - px(8), stRc.bottom};
        DrawTextW(dc, statusText.empty() ? client.origin().c_str() : statusText.c_str(), -1, &stTxt,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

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
        case Hit::Kind::scopeBrowse:
            showInstalled = false;
            page = 1;
            loadCatalog();
            break;
        case Hit::Kind::scopeInstalled:
            showInstalled = true;
            loadCatalog();
            break;
        case Hit::Kind::typeAll:
            filterType.clear();
            page = 1;
            loadCatalog();
            break;
        case Hit::Kind::typeRoute:
            filterType = L"route";
            page = 1;
            loadCatalog();
            break;
        case Hit::Kind::typePatrol:
            filterType = L"patrol";
            page = 1;
            loadCatalog();
            break;
        case Hit::Kind::typeCombat:
            filterType = L"combat";
            page = 1;
            loadCatalog();
            break;
        case Hit::Kind::sortCycle:
            if (sortKey == L"updated") sortKey = L"downloads";
            else if (sortKey == L"downloads") sortKey = L"likes";
            else if (sortKey == L"likes") sortKey = L"rating";
            else sortKey = L"updated";
            page = 1;
            loadCatalog();
            break;
        case Hit::Kind::btnSearch:
            page = 1;
            loadCatalog();
            break;
        case Hit::Kind::btnRefresh:
            loadCatalog();
            startFetchUpdates();
            break;
        case Hit::Kind::btnImportZip:
            if (auto path = pickZipFile(hwnd)) {
                InstalledWork item;
                std::wstring err;
                if (store.installLocalFile(*path, item, err)) {
                    installedItems = store.installed();
                    statusText = L"已导入本地作品：" + item.name + L" v" + item.version;
                    if (cb.onInstalledChanged) cb.onInstalledChanged(item.type);
                } else {
                    statusText = err;
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        case Hit::Kind::itemRow:
            selectedIndex = h.index;
            if (!showInstalled)
                loadDetailForSelected();
            else
                InvalidateRect(hwnd, nullptr, FALSE);
            break;
        case Hit::Kind::btnPrevPage:
            if (page > 1) {
                --page;
                loadCatalog();
            }
            break;
        case Hit::Kind::btnNextPage:
            ++page;
            loadCatalog();
            break;
        case Hit::Kind::btnPrimaryAction:
            if (!showInstalled && selectedIndex >= 0 && selectedIndex < static_cast<int>(catalog.items.size())) {
                const auto& sum = detail ? detail->summary : catalog.items[selectedIndex];
                downloadAndInstall(sum.id, sum.latestVersionId);
            } else if (showInstalled) {
                const auto list = filteredInstalled();
                if (selectedIndex >= 0 && selectedIndex < static_cast<int>(list.size())) {
                    const auto& item = list[selectedIndex];
                    if (auto it = latestByWorkId.find(item.workId);
                        it != latestByWorkId.end() && it->second.latestVersionId > 0)
                        downloadAndInstall(item.workId, it->second.latestVersionId);
                }
            }
            break;
        case Hit::Kind::btnApplyPreset: {
            const auto list = filteredInstalled();
            if (selectedIndex >= 0 && selectedIndex < static_cast<int>(list.size()) && cb.applyCombatPreset) {
                const auto& item = list[selectedIndex];
                cb.applyCombatPreset(item.combatHint.suggestedPreset, item.name);
                statusText = L"已将战斗策略预设切换为：" + item.name;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        }
        case Hit::Kind::btnRollback: {
            const auto list = filteredInstalled();
            if (selectedIndex >= 0 && selectedIndex < static_cast<int>(list.size())) {
                InstalledWork rolled;
                std::wstring err;
                if (store.rollback(list[selectedIndex].id, rolled, err)) {
                    installedItems = store.installed();
                    statusText = L"已回退至版本 v" + rolled.version;
                    if (cb.onInstalledChanged) cb.onInstalledChanged(rolled.type);
                } else {
                    statusText = err;
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        }
        case Hit::Kind::btnOpenFolder: {
            const auto list = filteredInstalled();
            if (selectedIndex >= 0 && selectedIndex < static_cast<int>(list.size()))
                openFolderInExplorer(hwnd, list[selectedIndex].installPath);
            break;
        }
        case Hit::Kind::btnUninstall: {
            const auto list = filteredInstalled();
            if (selectedIndex >= 0 && selectedIndex < static_cast<int>(list.size())) {
                const std::wstring type = list[selectedIndex].type;
                std::wstring err;
                if (store.uninstall(list[selectedIndex].id, err)) {
                    installedItems = store.installed();
                    selectedIndex = filteredInstalled().empty() ? -1 : 0;
                    statusText = i18n::tr(L"已卸载工坊作品。");
                    if (cb.onInstalledChanged) cb.onInstalledChanged(type);
                } else {
                    statusText = err;
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        }
        default:
            break;
        }
    }
};

HWND gWindow{};

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<State*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        self = static_cast<State*>(cs->lpCreateParams);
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
        self->searchEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                           WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP, 0, 0, 100, 22, hwnd,
                                           reinterpret_cast<HMENU>(static_cast<INT_PTR>(kSearchEditId)),
                                           GetModuleHandleW(nullptr), nullptr);
        self->rebuildFonts();
        self->layoutControls();
        self->loadCatalog();
        self->startFetchUpdates();
        return 0;
    case WM_SIZE:
        self->layoutControls();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_DPICHANGED:
        self->dpi = HIWORD(wp);
        self->rebuildFonts();
        if (const auto* r = reinterpret_cast<const RECT*>(lp))
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        self->layoutControls();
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
    case kMsgCatalogDone: {
        std::unique_ptr<CatalogResult> res(reinterpret_cast<CatalogResult*>(lp));
        if (res && res->generation == self->generation) {
            self->busy = false;
            if (res->ok) {
                self->catalog = std::move(res->page);
                self->statusText = L"已加载 " + std::to_wstring(self->catalog.items.size()) + L" / " +
                                   std::to_wstring(self->catalog.total) + L" 个工坊作品。";
                if (!self->catalog.items.empty()) {
                    self->selectedIndex = 0;
                    self->loadDetailForSelected();
                }
            } else {
                self->statusText = res->error;
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case kMsgDetailDone: {
        std::unique_ptr<DetailResult> res(reinterpret_cast<DetailResult*>(lp));
        if (res && res->generation == self->generation) {
            if (res->ok) {
                self->detail = std::move(res->detail);
                self->statusText = self->detail->summary.name + L" · v" + self->detail->summary.latestVersion;
            } else {
                self->statusText = res->error;
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case kMsgInstallDone: {
        std::unique_ptr<InstallResult> res(reinterpret_cast<InstallResult*>(lp));
        self->busy = false;
        if (res && res->ok) {
            self->installedItems = self->store.installed();
            self->statusText = L"安装成功：" + res->item.name + L" v" + res->item.version + L" (" +
                               res->item.combatHint.summary + L")";
            if (self->cb.onInstalledChanged)
                self->cb.onInstalledChanged(res->item.type);
        } else if (res) {
            self->statusText = res->error;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case kMsgUpdatesDone: {
        std::unique_ptr<UpdatesResult> res(reinterpret_cast<UpdatesResult*>(lp));
        if (res && res->ok) {
            self->store.applyUpdates(res->items, self->client.origin());
            self->latestByWorkId.clear();
            for (const auto& u : res->items)
                if (u.workId > 0)
                    self->latestByWorkId[u.workId] = u;
            self->installedItems = self->store.installed();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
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

HWND showWorkshopWindow(HWND owner, WorkshopWindowCallbacks callbacks) {
    if (gWindow && IsWindow(gWindow)) {
        ShowWindow(gWindow, SW_SHOWNORMAL);
        SetForegroundWindow(gWindow);
        return gWindow;
    }
    if (!ensureRegistered())
        return nullptr;
    auto state = std::make_unique<State>(std::move(callbacks), owner);
    const int dpi = owner ? static_cast<int>(GetDpiForWindow(owner)) : 96;
    const int w = MulDiv(900, dpi ? dpi : 96, 96);
    const int h = MulDiv(620, dpi ? dpi : 96, 96);
    HWND hwnd = CreateWindowExW(
        WS_EX_APPWINDOW, kClassName, i18n::tr(L"创意工坊"),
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

HWND workshopWindow() { return gWindow && IsWindow(gWindow) ? gWindow : nullptr; }

void closeWorkshopWindow() {
    if (gWindow && IsWindow(gWindow))
        DestroyWindow(gWindow);
    gWindow = nullptr;
}

} // namespace lite::workshop
