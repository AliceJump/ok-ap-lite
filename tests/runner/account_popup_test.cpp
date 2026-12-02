#include "daily/account_flyout.h"
#include "components/features.h"
#include "local_files.h"
#include "tray_panel.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string_view>

namespace {
using namespace lite;
namespace fs = std::filesystem;
void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
void events(DWORD ms, bool timersOnly = false) {
    const auto end = GetTickCount64() + ms;
    do {
        MSG m{};
        while (PeekMessageW(&m, nullptr, timersOnly ? WM_TIMER : 0, timersOnly ? WM_TIMER : 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        Sleep(4);
    } while (GetTickCount64() < end);
}
HWND pane(const wchar_t* type, HWND owner = nullptr) {
    auto w = FindWindowW(type, nullptr);
    return w && IsWindowVisible(w) && (!owner || GetWindow(w, GW_OWNER) == owner) ? w : nullptr;
}
HWND named(HWND parent, const wchar_t* text) {
    require(parent, "missing parent pane");
    for (auto w = GetWindow(parent, GW_CHILD); w; w = GetWindow(w, GW_HWNDNEXT)) {
        wchar_t name[100]{};
        GetWindowTextW(w, name, static_cast<int>(std::size(name)));
        if (std::wstring_view(name) == text && GetParent(w) == parent)
            return w;
    }
    throw std::runtime_error("missing labeled tray control");
}
void hover(HWND row) {
    SendMessageW(row, WM_MOUSEMOVE, 0, MAKELPARAM(6, 5));
    events(225, true);
}
void click(HWND row) {
    SendMessageW(row, BM_CLICK, 0, 0);
}
LRESULT CALLBACK hostProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == kPanelPageChanged)
        return TRUE;
    return DefWindowProcW(w, msg, wp, lp);
}
struct Context {
    HDESK desk;
    fs::path folder;
};
DWORD WINAPI run(void* arg) {
    const auto& context = *static_cast<Context*>(arg);
    HWND host{};
    int result = 0;
    try {
        require(SetThreadDesktop(context.desk) != FALSE, "select private desktop");
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        daily::AccountStore store(context.folder / "data.json");
        require(store.setList(L"主账号\n小花"), "seed accounts");
        const auto key = store.ordered().front().id;
        TaskOptions options;
        PanelCommands commands;
        commands.page = PanelPage::manage;
        commands.installedComponents =
            components::bit(components::PackId::runtime) | components::bit(components::PackId::vision);
        daily::AccountFlyout actual(store);
        actual.update(options, commands);
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = hostProc;
        wc.lpszClassName = L"OkApAccountFlyoutPrivateHost";
        require(RegisterClassW(&wc) != 0, "register private host");
        host = CreateWindowW(wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, wc.hInstance,
                             nullptr);
        require(host != nullptr, "create private host");
        setTrayMenuProvider(actual.provider());
        struct ResetMenus {
            ~ResetMenus() {
                hideTrayPanel();
                setTrayMenuProvider({});
            }
        } resetMenus;
        require(showTrayPanel(host, {410, 340}, {}, L"ok-ap · 等待游戏", true, options, nullptr, commands) &&
                    showTrayManagementRow(kAccountsRow),
                "open real account settings flyout");
        auto root = pane(L"OkApTaskFlyout"), side = pane(L"OkApTaskOptions", root);
        require(side && !FindWindowW(L"OkApAccountManager", nullptr), "standalone account form appeared");
        hover(named(side, L"家园每日"));
        auto choices = pane(L"OkApTaskChoices", side);
        click(named(choices, L"关闭"));
        require(!IsWindow(choices) && pane(L"OkApTaskOptions") == side &&
                    store.ordered()[0].overrides.home == false,
                "hover option did not save through the actual AccountStore");
        hover(named(side, L"委托每日"));
        require(!pane(L"OkApTaskChoices", side), "missing OCR exposed interactive overrides");
        click(named(side, L"新增账号"));
        auto edit = GetDlgItem(side, 2198);
        require(edit && IsWindowVisible(edit) && GetParent(edit) == side, "expected in-row editor");
        SetWindowTextW(edit, L"临时名字");
        SendMessageW(edit, WM_KEYDOWN, VK_ESCAPE, 0);
        events(35);
        require(!IsWindow(edit) && store.ordered().size() == 2, "Escape committed an account");
        click(named(side, L"新增账号"));
        edit = GetDlgItem(side, 2198);
        SetWindowTextW(edit, L"新しい名");
        SendMessageW(edit, WM_KEYDOWN, VK_RETURN, 0);
        events(35);
        require(!IsWindow(edit) && store.ordered().size() == 3 &&
                    store.ordered().back().username == L"新しい名",
                "Enter did not persist Unicode input in place");
        hover(named(side, L"账号"));
        choices = pane(L"OkApTaskChoices", side);
        click(named(choices, L"主账号"));
        hover(named(side, L"更多操作"));
        choices = pane(L"OkApTaskChoices", side);
        click(named(choices, L"编辑账号"));
        edit = GetDlgItem(choices, 2198);
        require(edit != nullptr, "missing embedded rename control");
        SetWindowTextW(edit, L"新主账号");
        SetFocus(named(choices, L"执行名单"));
        events(80);
        require(!IsWindow(edit) && store.ordered()[0].id == key &&
                    store.ordered()[0].username == L"新主账号" && store.ordered()[0].overrides.home == false,
                "focus-loss rename lost identity or overrides");
        require(root == pane(L"OkApTaskFlyout") && side == pane(L"OkApTaskOptions") &&
                    GetDlgItem(root, kPanelPauseId) && GetDlgItem(root, kPanelOverlayId) &&
                    GetDlgItem(root, 104) && GetDlgItem(root, 105),
                "account actions disturbed original tray rows");
        hideTrayPanel();
        setTrayMenuProvider({});
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Account popup: %s (Win32 %lu)\n", e.what(), GetLastError());
        result = 1;
    }
    hideTrayPanel();
    setTrayMenuProvider({});
    if (host)
        DestroyWindow(host);
    return result;
}
} // namespace
int main() {
    const auto key = files::uniqueId();
    if (key.empty())
        return 1;
    const auto root = fs::temp_directory_path() / ("okap-account-popup-" + key);
    const auto name = L"OkApAccountPopup-" + files::fromUtf8(key);
    Context ctx{CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr), root};
    if (!ctx.desk)
        return 1;
    HANDLE thread = CreateThread(nullptr, 0, run, &ctx, 0, nullptr);
    DWORD code = 1;
    if (thread) {
        WaitForSingleObject(thread, INFINITE);
        GetExitCodeThread(thread, &code);
        CloseHandle(thread);
    }
    CloseDesktop(ctx.desk);
    std::error_code ec;
    fs::remove_all(root, ec);
    if (!code)
        std::puts("Real account submenus, missing dependencies, UTF-16 enter/focus commits, Escape and "
                  "original tray controls passed on a private desktop.");
    return static_cast<int>(code);
}
