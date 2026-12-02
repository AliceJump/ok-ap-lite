#include "import/upstream.h"
#include "native_picker.h"
#include "local_files.h"
#include "settings_store.h"
#include <cstdio>
#include <filesystem>
#include <string>

namespace {
using lite::upstream::ImportResult;
namespace fs = std::filesystem;
enum class Action { cancelPicker, cancelPreview, accept, unchanged, closeOwner };
struct Driver {
    fs::path folder;
    Action action{};
    ULONGLONG start{};
    ULONGLONG nextClick{};
    bool chose{}, sawPreview{}, sawUnchanged{}, timedOut{};
    HWND owner{};
};
Driver* active{};
BOOL CALLBACK selectWindow(HWND window, LPARAM context) {
    auto& driver = *reinterpret_cast<Driver*>(context);
    DWORD pid{};
    GetWindowThreadProcessId(window, &pid);
    if ((pid != GetCurrentProcessId() && pid != lite::picker::activeProcess()) || !IsWindowVisible(window))
        return TRUE;
    wchar_t cls[64]{}, title[96]{};
    GetClassNameW(window, cls, static_cast<int>(std::size(cls)));
    GetWindowTextW(window, title, static_cast<int>(std::size(title)));
    if (std::wstring_view(cls) != L"#32770")
        return TRUE;
    if (GetTickCount64() - driver.start > 14000) {
        driver.timedOut = true;
        PostMessageW(window, WM_CLOSE, 0, 0);
    } else if (std::wstring_view(title) == L"选择原版 ok-ap 目录") {
        if (pid != lite::picker::activeProcess() || pid == GetCurrentProcessId()) return TRUE;
        if (driver.action == Action::closeOwner)
            PostMessageW(driver.owner, WM_CLOSE, 0, 0);
        else if (driver.action == Action::cancelPicker)
            PostMessageW(window, WM_COMMAND, IDCANCEL, 0);
        else if (!driver.chose) {
            // FileOpenDialog's file-name combobox has the documented common-dialog
            // cmb13 ID. Address only the native child we launched on this private desktop.
            const HWND combo = GetDlgItem(window, 1148);
            HWND edit = combo ? FindWindowExW(combo, nullptr, L"Edit", nullptr) : nullptr;
            if (!edit)
                edit = GetDlgItem(window, 1152);
            DWORD_PTR set{};
            if (edit && SendMessageTimeoutW(edit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(driver.folder.c_str()),
                                            SMTO_ABORTIFHUNG, 1000, &set) && set) {
                driver.chose = true;
                driver.nextClick = GetTickCount64() + 400;
            }
        } else if (GetTickCount64() >= driver.nextClick) {
            driver.nextClick = GetTickCount64() + 400;
            PostMessageW(GetDlgItem(window, IDOK), BM_CLICK, 0, 0);
        }
    } else if (std::wstring_view(title) == L"确认导入预览") {
        driver.sawPreview = true;
        PostMessageW(window, WM_COMMAND, driver.action == Action::accept ? IDOK : IDCANCEL, 0);
    } else if (std::wstring_view(title) == L"从上游导入") {
        EnumChildWindows(
            window,
            [](HWND child, LPARAM ptr) -> BOOL {
                wchar_t text[768]{};
                GetWindowTextW(child, text, static_cast<int>(std::size(text)));
                if (std::wstring_view(text).find(L"没有需要合并") != std::wstring_view::npos)
                    *reinterpret_cast<bool*>(ptr) = true;
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&driver.sawUnchanged));
        PostMessageW(window, WM_CLOSE, 0, 0);
    }
    return TRUE;
}
VOID CALLBACK drive(HWND, UINT, UINT_PTR, DWORD) {
    if (active)
        EnumDesktopWindows(GetThreadDesktop(GetCurrentThreadId()), selectWindow, reinterpret_cast<LPARAM>(active));
}
bool work() {
    const wchar_t* fixture = _wgetenv(L"OKAP_PRIVATE_IMPORT_FIXTURE");
    if (!fixture)
        return false;
    const fs::path base(fixture), source = base / L"原版_日本語", dest = base / L"local" / L"ok-ap-lite";
    SetEnvironmentVariableW(L"LOCALAPPDATA", dest.parent_path().c_str());
    if (!lite::files::write(source / L"configs" / L"SkipDialogTask.json", R"({"_enabled":true})"))
        return false;
    const HWND owner = CreateWindowExW(0, L"STATIC", L"Private test owner", WS_OVERLAPPED, 0, 0, 100, 100, nullptr,
                                       nullptr, GetModuleHandleW(nullptr), nullptr);
    const auto timer = SetTimer(nullptr, 0, 40, drive);
    if (!owner || !timer)
        return false;
    bool ok = true;
    for (auto action : {Action::cancelPicker, Action::cancelPreview, Action::accept, Action::unchanged, Action::closeOwner}) {
        Driver driver{source, action, GetTickCount64()};
        driver.owner = owner;
        active = &driver;
        const auto result = lite::upstream::importFromUpstream(owner);
        active = nullptr;
        if (driver.timedOut || lite::picker::activeProcess() ||
            (action != Action::closeOwner && !IsWindowEnabled(owner)) ||
            (action == Action::closeOwner && (result != ImportResult::cancelled || IsWindow(owner))) ||
            (action == Action::cancelPicker && (result != ImportResult::cancelled || fs::exists(dest))) ||
            (action == Action::cancelPreview &&
             (result != ImportResult::cancelled || !driver.sawPreview || fs::exists(dest))) ||
            (action == Action::accept &&
             (result != ImportResult::applied || !driver.sawPreview || !lite::loadAppSettings().tasks.dialogs)) ||
            (action == Action::unchanged && (result != ImportResult::unchanged || !driver.sawUnchanged))) {
            std::fprintf(stderr, "Picker action %d result %d selected %d preview %d timed out %d.\n", int(action),
                         int(result), driver.chose, driver.sawPreview, driver.timedOut);
            lite::files::write(base / L"result.txt",
                               std::to_string(int(action)) + " result " + std::to_string(int(result)) + " chose " +
                                   std::to_string(driver.chose) + " preview " + std::to_string(driver.sawPreview) +
                                   " timeout " + std::to_string(driver.timedOut) + " unchanged " +
                                   std::to_string(driver.sawUnchanged));
            ok = false;
            break;
        }
    }
    KillTimer(nullptr, timer);
    DestroyWindow(owner);
    return ok;
}
} // namespace
int main(int argc, char** argv) {
    if (argc == 4) {
        const auto tail = lite::files::fromUtf8(std::string(argv[1]) + " " + argv[2] + " " + argv[3]);
        int code{};
        if (lite::picker::dispatch(tail.c_str(), code)) return code;
    }
    if (argc > 1)
        return work() ? 0 : 1;
    const auto id = lite::files::uniqueId();
    if (id.empty())
        return 1;
    const fs::path base = fs::temp_directory_path() / ("okap-import-picker-" + id);
    const auto desktopName = L"OkApImportPicker-" + lite::files::fromUtf8(id);
    auto desktop = CreateDesktopW(desktopName.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop)
        return 1;
    wchar_t exe[32768]{};
    GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
    std::wstring command = L"\"" + std::wstring(exe) + L"\" --picker";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.lpDesktop = const_cast<wchar_t*>(desktopName.c_str());
    PROCESS_INFORMATION child{};
    SetEnvironmentVariableW(L"OKAP_PRIVATE_IMPORT_FIXTURE", base.c_str());
    const bool created = CreateProcessW(exe, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                                        nullptr, &startup, &child);
    DWORD result = 1;
    if (created) {
        if (WaitForSingleObject(child.hProcess, 45000) == WAIT_OBJECT_0)
            GetExitCodeProcess(child.hProcess, &result);
        else {
            TerminateProcess(child.hProcess, 1);
            WaitForSingleObject(child.hProcess, 5000);
        }
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
    }
    CloseDesktop(desktop);
    if (FILE* diag = _wfopen((base / L"result.txt").c_str(), L"rb")) {
        char line[4096]{};
        if (std::fgets(line, sizeof(line), diag))
            std::fprintf(stderr, "%s\n", line);
        std::fclose(diag);
    }
    std::error_code ec;
    fs::remove_all(base, ec);
    if (!result)
        std::puts("Real folder picker, preview cancel/accept and repeat passed on a private desktop.");
    return static_cast<int>(result);
}
