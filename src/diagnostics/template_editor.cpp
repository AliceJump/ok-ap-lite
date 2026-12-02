#include "template_editor.h"
#include "templates/canvas.h"
#include "templates/controls.h"
#include "../i18n/layout.h"
#include "../local_files.h"
#include <algorithm>
#include <array>
#include <memory>
#include <thread>

namespace lite::diagnostics {
namespace {
using namespace templates;
namespace ids = templates::controls;
constexpr wchar_t editorClass[] = L"OkApTemplateEditor";
constexpr const wchar_t* title = L"模板标注";
HWND activeWindow{};

struct Editor {
    HWND window{};
    HFONT font{};
    bool owns{}, syncing{}, draftDirty{}, exporting{}, closeAfter{};
    int imageIndex = -1, selected = -1;
    fs::path root;
    Project project;
    Pixels image;
    std::vector<Box> boxes;
    Canvas canvas;
    std::wstring exportError;
    std::thread worker;
    ~Editor() {
        if (worker.joinable())
            worker.join();
        if (font)
            DeleteObject(font);
    }
    int px(int dip) const { return MulDiv(dip, GetDpiForWindow(window), 96); }
    HWND child(int id) const { return GetDlgItem(window, id); }
    void status(const wchar_t* text) const { SetWindowTextW(child(ids::status), i18n::tr(text)); }
    int ask(const wchar_t* text, UINT flags) const {
        return MessageBoxW(window, i18n::tr(text), i18n::tr(title), flags);
    }
    bool add(int id, const wchar_t* cls, const wchar_t* text, DWORD style = 0, DWORD ex = 0) {
        auto w = CreateWindowExW(ex, cls, i18n::tr(text), WS_CHILD | WS_VISIBLE | style, 0, 0, 1, 1, window,
                                 reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
        if (w)
            SendMessageW(w, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
        return w != nullptr;
    }
    void refreshFont(UINT dpi) {
        LOGFONTW lf{};
        lf.lfHeight = -MulDiv(14, dpi, 96);
        lf.lfWeight = FW_NORMAL;
        wcscpy_s(lf.lfFaceName, L"Segoe UI");
        auto next = CreateFontIndirectW(&lf);
        if (!next)
            return;
        for (auto control = GetWindow(window, GW_CHILD); control; control = GetWindow(control, GW_HWNDNEXT))
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(next), TRUE);
        if (font)
            DeleteObject(font);
        font = next;
    }
    bool build() {
        refreshFont(GetDpiForWindow(window));
        auto button = [&](int id, const wchar_t* label) {
            return add(id, L"BUTTON", label, BS_PUSHBUTTON | WS_TABSTOP);
        };
        if (!canvas.create(window) ||
            !add(ids::images, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP) ||
            !button(ids::refresh, L"刷新") || !add(ids::boxLabel, L"STATIC", L"标注框") ||
            !add(ids::boxes, L"LISTBOX", L"", LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_VSCROLL | WS_TABSTOP,
                 WS_EX_CLIENTEDGE) ||
            !add(ids::nameLabel, L"STATIC", L"模板名称") ||
            !add(ids::name, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, WS_EX_CLIENTEDGE) ||
            !button(ids::create, L"新增标注") || !button(ids::apply, L"应用标注") ||
            !button(ids::erase, L"删除标注") || !button(ids::save, L"保存标注") ||
            !add(ids::generateEnum, L"BUTTON", L"生成 FeatureList.py", BS_AUTOCHECKBOX | WS_TABSTOP) ||
            !button(ids::exportCrops, L"导出拆分模板") ||
            !add(ids::status, L"STATIC", L"", SS_LEFTNOWORDWRAP | SS_PATHELLIPSIS))
            return false;
        const wchar_t* labels[]{L"X", L"Y", L"宽", L"高"};
        for (int j = 0; j < 4; ++j)
            if (!add(ids::axisLabels + j, L"STATIC", labels[j]) ||
                !add(ids::x + j, L"EDIT", L"", ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP, WS_EX_CLIENTEDGE))
                return false;
        SendMessageW(child(ids::name), EM_SETLIMITTEXT, 180, 0);
        populate({});
        return true;
    }
    void layout() {
        RECT c{};
        GetClientRect(window, &c);
        const int gap = px(8), margin = px(10), row = px(28), h = c.bottom, w = c.right;
        const int btn = px(26), side = std::min(w / 2, std::max(px(215), std::min(px(315), w / 3)));
        const int sx = w - margin - side, left = sx - margin - gap;
        auto place = [&](int id, int x, int y, int cx, int cy) {
            MoveWindow(child(id), x, y, std::max(1, cx), std::max(1, cy), TRUE);
        };
        int refresh = px(i18n::captionWidth(child(ids::refresh), 66, 18));
        place(ids::images, margin, margin, std::max(1, w - 2 * margin - refresh - gap), px(330));
        place(ids::refresh, w - margin - refresh, margin, refresh, row);
        const int top = margin + row + gap, foot = h - margin - row;
        MoveWindow(canvas.window, margin, top, std::max(1, left), std::max(1, foot - top - gap), TRUE);
        const int axis = foot - 3 * btn - 3 * gap;
        place(ids::boxLabel, sx, top, side, px(19));
        place(ids::boxes, sx, top + px(20), side, std::max(px(35), axis - top - px(105)));
        place(ids::nameLabel, sx, axis - px(74), side, px(19));
        place(ids::name, sx, axis - px(53), side, btn);
        int quarter = (side - 3 * gap) / 4;
        for (int j = 0; j < 4; ++j) {
            int x = sx + j * (quarter + gap);
            place(ids::axisLabels + j, x, axis - px(19), quarter, px(19));
            place(ids::x + j, x, axis, quarter, btn);
        }
        const int controls = axis + btn + gap, b1 = (side - gap) / 2;
        place(ids::create, sx, controls, b1, btn);
        place(ids::erase, sx + b1 + gap, controls, side - b1 - gap, btn);
        place(ids::apply, sx, controls + btn + gap, side, btn);
        const int exp = px(i18n::captionWidth(child(ids::exportCrops), 100, 18)),
                  save = px(i18n::captionWidth(child(ids::save), 82, 18));
        const int en = px(i18n::captionWidth(child(ids::generateEnum), 151, 24)), right = w - margin;
        place(ids::exportCrops, right - exp, foot, exp, row);
        place(ids::save, right - exp - gap - save, foot, save, row);
        place(ids::generateEnum, right - exp - 2 * gap - save - en, foot, en, row);
        place(ids::status, margin, foot + px(4), right - exp - 3 * gap - save - en - margin, row - px(2));
    }
    void fields(int id) {
        selected = id;
        syncing = true;
        const Box* found = nullptr;
        int i = 0;
        for (const auto& b : boxes) {
            if (b.id == id) {
                found = &b;
                break;
            }
            ++i;
        }
        SendMessageW(child(ids::boxes), LB_SETCURSEL, found ? i : -1, 0);
        SetWindowTextW(child(ids::name), found ? found->name.c_str() : L"");
        Rect r = found ? found->pixels : Rect{};
        for (auto [control, value] :
             {std::pair{ids::x, r.x}, {ids::y, r.y}, {ids::width, r.w}, {ids::height, r.h}})
            SetWindowTextW(child(control), found ? std::to_wstring(value).c_str() : L"");
        canvas.annotations(&boxes, selected);
        canvas.draft(found ? std::optional(r) : std::nullopt);
        syncing = false;
        draftDirty = false;
        enable();
    }
    void enable() {
        bool has = imageIndex >= 0 && !image.bgra.empty();
        for (int id : {ids::images, ids::refresh, ids::save, ids::generateEnum, ids::exportCrops})
            EnableWindow(child(id), !exporting);
        for (int id : {ids::boxes, ids::name, ids::x, ids::y, ids::width, ids::height, ids::create, ids::apply})
            EnableWindow(child(id), has && !exporting);
        EnableWindow(child(ids::erase), has && selected >= 0 && !exporting);
        EnableWindow(canvas.window, !exporting);
    }
    void listBoxes(int id) {
        boxes = imageIndex >= 0 ? project.boxes(static_cast<std::size_t>(imageIndex)) : std::vector<Box>{};
        SendMessageW(child(ids::boxes), LB_RESETCONTENT, 0, 0);
        for (const auto& b : boxes)
            SendMessageW(child(ids::boxes), LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(b.name.c_str()));
        fields(id);
    }
    void showImage(int index) {
        imageIndex = index;
        image = {};
        std::wstring error;
        bool okay = index >= 0 && project.view(static_cast<std::size_t>(index), image, error);
        canvas.source(okay ? &image : nullptr);
        listBoxes(-1);
        status(okay        ? L"拖动鼠标画框，滚轮缩放，右键拖动平移。"
               : index < 0 ? L"没有原图。可从调试菜单保存模板截图。"
                           : error.c_str());
    }
    void populate(std::wstring_view keep) {
        int i = 0, chosen = -1;
        SendMessageW(child(ids::images), CB_RESETCONTENT, 0, 0);
        for (const auto& s : project.images()) {
            SendMessageW(child(ids::images), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s.filename.c_str()));
            if (s.filename == keep || chosen < 0)
                chosen = i;
            ++i;
        }
        SendMessageW(child(ids::images), CB_SETCURSEL, chosen, 0);
        showImage(chosen);
    }
    std::optional<Rect> values() const {
        int v[4]{};
        for (int i = 0; i < 4; ++i) {
            BOOL good{};
            auto n = GetDlgItemInt(window, ids::x + i, &good, FALSE);
            if (!good || n > INT_MAX)
                return {};
            v[i] = static_cast<int>(n);
        }
        return Rect{v[0], v[1], v[2], v[3]};
    }
    bool applyDraft() {
        if (!draftDirty)
            return true;
        wchar_t name[185]{};
        GetDlgItemTextW(window, ids::name, name, static_cast<int>(std::size(name)));
        auto r = values();
        int id = selected;
        std::wstring error;
        if (!r || imageIndex < 0 || !project.put(static_cast<std::size_t>(imageIndex), id, name, *r, error)) {
            status(error.empty() ? L"标注框必须位于原图内，宽高须大于零。" : error.c_str());
            return false;
        }
        listBoxes(id);
        status(L"标注已应用，等待保存。");
        return true;
    }
    bool leaveDraft() {
        if (!draftDirty)
            return true;
        switch (ask(L"将当前标注应用到图片吗？", MB_YESNOCANCEL | MB_ICONQUESTION)) {
        case IDYES:
            return applyDraft();
        case IDNO:
            draftDirty = false;
            return true;
        default:
            return false;
        }
    }
    bool save() {
        if (!applyDraft())
            return false;
        std::wstring error;
        bool ok = project.save(error);
        status(ok ? L"标注已保存。" : error.c_str());
        return ok;
    }
    bool leaveProject() {
        if (!draftDirty && !project.changed())
            return true;
        switch (ask(L"保存对模板标注的更改吗？", MB_YESNOCANCEL | MB_ICONQUESTION)) {
        case IDYES:
            return save();
        case IDNO:
            return true;
        default:
            return false;
        }
    }
    void startExport() {
        if (!save())
            return;
        const bool enumerate = SendMessageW(child(ids::generateEnum), BM_GETCHECK, 0, 0) == BST_CHECKED;
        exporting = true;
        enable();
        status(L"正在导出模板…");
        try {
            worker = std::thread([this, model = project, enumerate]() mutable {
                try {
                    model.exportAssets(enumerate, exportError);
                } catch (const std::exception&) {
                    exportError = L"无法更新模板导出文件，请关闭正在使用这些文件的程序。";
                }
                PostMessageW(window, exportFinished, 0, 0);
            });
        } catch (const std::exception&) {
            exporting = false;
            enable();
            status(L"无法启动模板导出。");
        }
    }
    void command(int id, int action) {
        if (syncing || exporting)
            return;
        if (id == ids::images && action == CBN_SELCHANGE) {
            auto next = SendMessageW(child(id), CB_GETCURSEL, 0, 0);
            if (!leaveDraft()) {
                SendMessageW(child(id), CB_SETCURSEL, imageIndex, 0);
                return;
            }
            showImage(static_cast<int>(next));
            return;
        }
        if (id == ids::boxes && action == LBN_SELCHANGE) {
            auto i = SendMessageW(child(id), LB_GETCURSEL, 0, 0);
            if (i < 0 || static_cast<std::size_t>(i) >= boxes.size())
                return;
            auto next = boxes[i].id;
            auto old = selected;
            if (leaveDraft())
                fields(next);
            else {
                SendMessageW(child(id), LB_SETCURSEL, -1, 0);
                for (std::size_t j = 0; j < boxes.size(); ++j)
                    if (boxes[j].id == old)
                        SendMessageW(child(id), LB_SETCURSEL, j, 0);
            }
            return;
        }
        if (id >= ids::name && id <= ids::height && action == EN_CHANGE) {
            draftDirty = true;
            if (id != ids::name)
                canvas.draft(values());
            return;
        }
        if (action != BN_CLICKED)
            return;
        switch (id) {
        case ids::create:
            if (leaveDraft()) {
                fields(-1);
                SetFocus(child(ids::name));
            }
            break;
        case ids::apply:
            applyDraft();
            break;
        case ids::erase:
            if (selected >= 0 &&
                ask(L"从原图中删除所选标注吗？", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES) {
                std::wstring error;
                if (project.erase(imageIndex, selected, error)) {
                    listBoxes(-1);
                    status(L"标注已应用，等待保存。");
                } else
                    status(error.c_str());
            }
            break;
        case ids::refresh:
            if (leaveProject()) {
                const auto keep = imageIndex >= 0 ? project.images()[imageIndex].filename : L"";
                std::wstring error;
                if (project.open(root, error))
                    populate(keep);
                else
                    status(error.c_str());
            }
            break;
        case ids::save:
            save();
            break;
        case ids::exportCrops:
            startExport();
            break;
        }
    }
    static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            auto self = static_cast<Editor*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            self->window = w;
            SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        auto* self = reinterpret_cast<Editor*>(GetWindowLongPtrW(w, GWLP_USERDATA));
        if (!self)
            return DefWindowProcW(w, msg, wp, lp);
        auto& e = *self;
        switch (msg) {
        case WM_CREATE:
            return e.build() ? 0 : -1;
        case WM_SIZE:
            e.layout();
            return 0;
        case WM_GETMINMAXINFO: {
            auto* info = reinterpret_cast<MINMAXINFO*>(lp);
            info->ptMinTrackSize = {e.px(620), e.px(395)};
            return 0;
        }
        case WM_DPICHANGED: {
            auto r = reinterpret_cast<RECT*>(lp);
            e.refreshFont(HIWORD(wp));
            SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_COMMAND:
            e.command(LOWORD(wp), HIWORD(wp));
            return 0;
        case selectBox:
            if (!e.exporting && e.leaveDraft())
                e.fields(static_cast<int>(wp));
            return 0;
        case drawnBox:
            if (!e.exporting && lp) {
                auto& r = *reinterpret_cast<Rect*>(lp);
                e.syncing = true;
                for (auto [id, n] :
                     {std::pair{ids::x, r.x}, {ids::y, r.y}, {ids::width, r.w}, {ids::height, r.h}})
                    SetDlgItemInt(w, id, n, FALSE);
                e.syncing = false;
                e.draftDirty = true;
            }
            return 0;
        case exportFinished:
            if (e.worker.joinable())
                e.worker.join();
            e.exporting = false;
            e.enable();
            e.status(e.exportError.empty() ? L"已导出到 assets/templates。" : e.exportError.c_str());
            e.exportError.clear();
            if (e.closeAfter)
                PostMessageW(w, WM_CLOSE, 0, 0);
            return 0;
        case WM_CLOSE:
            if (e.exporting)
                e.closeAfter = true;
            else if (e.leaveProject())
                DestroyWindow(w);
            return 0;
        case WM_NCDESTROY:
            if (activeWindow == w)
                activeWindow = nullptr;
            SetWindowLongPtrW(w, GWLP_USERDATA, 0);
            if (e.owns)
                delete self;
            break;
        }
        return DefWindowProcW(w, msg, wp, lp);
    }
};
} // namespace
bool showTemplateEditor(HWND owner, const fs::path& root) {
    if (activeWindow && IsWindow(activeWindow)) {
        if (IsIconic(activeWindow))
            ShowWindow(activeWindow, SW_RESTORE);
        SetForegroundWindow(activeWindow);
        return true;
    }
    auto e = std::make_unique<Editor>();
    e->root = root.empty() ? files::dataRoot() : root;
    std::wstring error;
    if (!e->project.open(e->root, error)) {
        MessageBoxW(owner, i18n::tr(error.c_str()), i18n::tr(title), MB_OK | MB_ICONERROR);
        return false;
    }
    WNDCLASSW cls{};
    cls.lpfnWndProc = Editor::proc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    cls.lpszClassName = editorClass;
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;
    UINT dpi = owner ? GetDpiForWindow(owner) : GetDpiForSystem();
    if (!dpi)
        dpi = 96;
    MONITORINFO mon{sizeof(MONITORINFO), {}, {}, 0};
    GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &mon);
    const int w = std::min<int>(MulDiv(940, dpi, 96), mon.rcWork.right - mon.rcWork.left);
    const int h = std::min<int>(MulDiv(620, dpi, 96), mon.rcWork.bottom - mon.rcWork.top);
    auto handle =
        CreateWindowExW(WS_EX_APPWINDOW, editorClass, i18n::tr(title), WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                        mon.rcWork.left + (mon.rcWork.right - mon.rcWork.left - w) / 2,
                        mon.rcWork.top + (mon.rcWork.bottom - mon.rcWork.top - h) / 2, w, h, owner, nullptr,
                        cls.hInstance, e.get());
    if (!handle)
        return false;
    activeWindow = handle;
    e->owns = true;
    e.release();
    ShowWindow(handle, SW_SHOWNORMAL);
    return true;
}
HWND templateEditorWindow() {
    return activeWindow;
}
} // namespace lite::diagnostics
