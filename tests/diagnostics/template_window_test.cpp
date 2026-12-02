#include "diagnostics/template_editor.h"
#include "diagnostics/templates/controls.h"
#include "diagnostics/templates/project.h"
#include "native_png.h"
#include "local_files.h"
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace lite;
using namespace diagnostics;
using namespace diagnostics::templates;
namespace ids = templates::controls;
void check(bool value, const char* reason) {
    if (!value)
        throw std::runtime_error(reason);
}
void pump() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}
void click(HWND w, int id) {
    check(IsWindowEnabled(GetDlgItem(w, id)), "disabled template control");
    SendDlgItemMessageW(w, id, BM_CLICK, 0, 0);
    pump();
}
std::wstring text(HWND w, int id) {
    wchar_t s[256]{};
    GetDlgItemTextW(w, id, s, 256);
    return s;
}
int number(HWND w, int id) {
    BOOL ok{};
    auto n = GetDlgItemInt(w, id, &ok, FALSE);
    return ok ? static_cast<int>(n) : -1;
}
thread_local int response = IDYES;
VOID CALLBACK reply(HWND, UINT, UINT_PTR timer, DWORD) {
    if (auto modal = FindWindowW(L"#32770", L"模板标注")) {
        KillTimer(nullptr, timer);
        SendMessageW(modal, WM_COMMAND, response, 0);
    }
}
void awaitExport(HWND w) {
    auto limit = GetTickCount64() + 8000;
    while (!IsWindowEnabled(GetDlgItem(w, ids::exportCrops)) && GetTickCount64() < limit) {
        pump();
        MsgWaitForMultipleObjectsEx(0, nullptr, 20, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
    pump();
    check(text(w, ids::status) == L"已导出到 assets/templates。", "async local publication");
}
void test(const fs::path& root) {
    auto folder = root / L"ok_templates";
    fs::create_directories(folder);
    const int width = 200, height = 100;
    NativePng png;
    std::vector<std::uint32_t> pixels(width * height);
    for (unsigned i = 0; i < pixels.size(); ++i)
        pixels[i] = 0xff224466u + (i % 251) * 0x10203u;
    check(png.write(folder / L"0.png", pixels.data(), width, height, width), "seed private manual screenshot");
    auto owner = CreateWindowW(L"STATIC", L"Private owner", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr,
                               GetModuleHandleW(nullptr), nullptr);
    check(owner && showTemplateEditor(owner, root), "open editor");
    auto w = templateEditorWindow();
    check(w && IsWindowVisible(w) && showTemplateEditor(owner, root) && templateEditorWindow() == w,
          "single open editor");
    auto canvas = FindWindowExW(w, nullptr, L"OkApTemplateCanvas", nullptr);
    check(canvas && SendDlgItemMessageW(w, ids::images, CB_GETCOUNT, 0, 0) == 1, "selected source list");
    RECT b{};
    GetClientRect(canvas, &b);
    double scale = std::min(double(b.right) / width, double(b.bottom) / height);
    auto point = [&](int x, int y) {
        return MAKELPARAM(int((b.right - scale * width) / 2 + (x + 0.25) * scale),
                          int((b.bottom - scale * height) / 2 + (y + 0.25) * scale));
    };
    SendMessageW(canvas, WM_LBUTTONDOWN, MK_LBUTTON, point(20, 10));
    SendMessageW(canvas, WM_MOUSEMOVE, MK_LBUTTON, point(65, 58));
    SendMessageW(canvas, WM_LBUTTONUP, 0, point(65, 58));
    check(number(w, ids::x) == 20 && number(w, ids::y) == 10 && number(w, ids::width) == 45 &&
              number(w, ids::height) == 48,
          "drag positions in physical pixels");
    SetDlgItemTextW(w, ids::name, L"test_item");
    click(w, ids::apply);
    click(w, ids::save);
    Project source;
    std::wstring error;
    check(source.open(root, error) && source.boxes(0).size() == 1 && source.boxes(0)[0].name == L"test_item",
          "saved native edit");
    const auto id = source.boxes(0)[0].id;
    SetDlgItemTextW(w, ids::name, L"renamed_item");
    SetDlgItemInt(w, ids::x, 25, FALSE);
    click(w, ids::apply);
    click(w, ids::generateEnum);
    click(w, ids::exportCrops);
    awaitExport(w);
    check(fs::exists(root / "assets/templates/renamed_item_200x100_25_10.png") &&
              fs::exists(root / "FeatureList.py"),
          "export placement");
    check(source.open(root, error) && source.boxes(0)[0].id == id, "stable annotation ID on rename");
    check(png.write(folder / L"1.png", pixels.data(), width, height, width), "save second manual screenshot");
    click(w, ids::refresh);
    check(SendDlgItemMessageW(w, ids::images, CB_GETCOUNT, 0, 0) == 2, "show newly captured sources");
    SendDlgItemMessageW(w, ids::boxes, LB_SETCURSEL, 0, 0);
    SendMessageW(w, WM_COMMAND, MAKEWPARAM(ids::boxes, LBN_SELCHANGE),
                 reinterpret_cast<LPARAM>(GetDlgItem(w, ids::boxes)));
    check(text(w, ids::name) == L"renamed_item", "load selected box");
    auto timer = SetTimer(nullptr, 0, 20, reply);
    check(timer != 0, "confirmation timer");
    click(w, ids::erase);
    KillTimer(nullptr, timer);
    check(SendDlgItemMessageW(w, ids::boxes, LB_GETCOUNT, 0, 0) == 0, "erase box");
    response = IDCANCEL;
    timer = SetTimer(nullptr, 0, 20, reply);
    SendMessageW(w, WM_CLOSE, 0, 0);
    KillTimer(nullptr, timer);
    check(IsWindow(w), "unsaved close cancel");
    click(w, ids::save);
    SendMessageW(w, WM_CLOSE, 0, 0);
    check(!templateEditorWindow() && source.open(root, error) && source.boxes(0).empty() &&
              fs::exists(folder / L"0.png"),
          "delete saved without removing screenshot");
    DestroyWindow(owner);
}
DWORD WINAPI thread(void* desktop) {
    if (!SetThreadDesktop(static_cast<HDESK>(desktop)))
        return 1;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto root = fs::temp_directory_path() / ("okap-author-ui-" + files::uniqueId());
    DWORD result = 0;
    try {
        test(root);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Template editor: %s\n", e.what());
        result = 1;
    }
    std::error_code ec;
    fs::remove_all(root, ec);
    return result;
}
} // namespace
int main() {
    auto name = L"OkApPrivateTemplateEditor-" + std::to_wstring(GetCurrentProcessId());
    auto desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop)
        return 1;
    auto worker = CreateThread(nullptr, 0, thread, desktop, 0, nullptr);
    DWORD result = 1;
    if (worker) {
        WaitForSingleObject(worker, INFINITE);
        GetExitCodeThread(worker, &result);
        CloseHandle(worker);
    }
    CloseDesktop(desktop);
    if (!result)
        std::puts("Private template editor draw, rename, refresh, export, delete and cancel passed.");
    return int(result);
}
