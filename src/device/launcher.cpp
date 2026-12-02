#include "launcher.h"
#include <commdlg.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <cwchar>
#include <cstring>
#include <filesystem>
#include <tuple>
#include <vector>

namespace lite::device {
namespace {
template <class F> F proc(HMODULE module, const char* name) {
    const auto raw = module ? GetProcAddress(module, name) : nullptr;
    F fn{};
    static_assert(sizeof(fn) == sizeof(raw));
    std::memcpy(&fn, &raw, sizeof(fn));
    return fn;
}
bool equal(std::wstring_view a, std::wstring_view b) {
    return a.size() == b.size() && CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(),
                                                        static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}
bool valid(GameWindow target) {
    DWORD pid{};
    return target && GetWindowThreadProcessId(target.hwnd, &pid) == target.thread && pid == target.pid;
}
struct Selection {
    HWND preferred{}, foreground{};
    const std::wstring& path;
    GameWindow best{};
    std::tuple<bool, bool, std::int64_t, std::uintptr_t> rank{};
};
BOOL CALLBACK consider(HWND hwnd, LPARAM value) {
    auto& selection = *reinterpret_cast<Selection*>(value);
    if (!IsWindowVisible(hwnd)) return TRUE;
    wchar_t cls[64]{};
    if (!GetClassNameW(hwnd, cls, 64) || std::wcscmp(cls, L"UnityWndClass")) return TRUE;
    const auto path = processPath(hwnd);
    if (!supportedExecutable(path) || (!selection.path.empty() && !equal(path, selection.path))) return TRUE;
    RECT outer{}, client{};
    if (!GetWindowRect(hwnd, &outer) || !GetClientRect(hwnd, &client)) return TRUE;
    DWORD pid{};
    const DWORD thread = GetWindowThreadProcessId(hwnd, &pid);
    if (!pid || !thread) return TRUE;
    const auto area =
        std::int64_t(std::max<LONG>(0, outer.right - outer.left)) * std::max<LONG>(0, outer.bottom - outer.top);
    const auto rank = std::tuple{hwnd == selection.preferred, hwnd == selection.foreground, area,
                                 reinterpret_cast<std::uintptr_t>(hwnd)};
    if (!selection.best || rank > selection.rank) {
        selection.rank = rank;
        selection.best = {hwnd,
                          pid,
                          thread,
                          static_cast<int>(client.right),
                          static_cast<int>(client.bottom),
                          IsIconic(hwnd) != FALSE};
    }
    return TRUE;
}
} // namespace

bool supportedExecutable(const std::wstring& path) {
    const auto at = path.find_last_of(L"\\/");
    const auto leaf = std::wstring_view(path).substr(at == std::wstring::npos ? 0 : at + 1);
    return equal(leaf, L"AzurPromilia.exe") || equal(leaf, L"AzurPromiliaJP.exe");
}

std::wstring processPath(HWND hwnd) {
    DWORD pid{};
    if (!GetWindowThreadProcessId(hwnd, &pid)) return {};
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    std::wstring path(512, L'\0');
    for (;;) {
        DWORD size = static_cast<DWORD>(path.size());
        if (QueryFullProcessImageNameW(process, 0, path.data(), &size)) {
            path.resize(size);
            break;
        }
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || path.size() >= 32768) {
            path.clear();
            break;
        }
        path.resize(path.size() * 2);
    }
    CloseHandle(process);
    return path;
}

GameWindow findGameWindow(HWND preferred, const std::wstring& executablePath) {
    Selection selected{preferred, GetForegroundWindow(), executablePath, {}, {}};
    EnumWindows(consider, reinterpret_cast<LPARAM>(&selected));
    return selected.best;
}

bool requestGameForeground(GameWindow target) {
    if (!valid(target)) return false;
    if (IsIconic(target.hwnd)) ShowWindowAsync(target.hwnd, SW_RESTORE);
    return (GetForegroundWindow() == target.hwnd || SetForegroundWindow(target.hwnd)) && valid(target);
}

std::optional<std::wstring> chooseGameExecutable(HWND owner, const std::wstring& current) {
    HMODULE library = LoadLibraryExW(L"comdlg32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto choose = proc<decltype(&GetOpenFileNameW)>(library, "GetOpenFileNameW");
    if (!choose) {
        if (library) FreeLibrary(library);
        return {};
    }
    std::vector<wchar_t> value(32768);
    if (current.size() < value.size()) std::copy(current.begin(), current.end(), value.begin());
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrTitle = L"选择游戏程序";
    dialog.lpstrFilter = L"蓝色星原游戏程序\0AzurPromilia.exe;AzurPromiliaJP.exe\0\0";
    dialog.lpstrFile = value.data();
    dialog.nMaxFile = static_cast<DWORD>(value.size());
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY | OFN_EXPLORER;
    const bool selected = choose(&dialog) != FALSE;
    FreeLibrary(library);
    if (!selected || !supportedExecutable(value.data())) return {};
    return std::wstring(value.data());
}

bool executeGame(const std::wstring& path, const wchar_t* args) {
    if (!supportedExecutable(path) || !std::filesystem::path(path).is_absolute()) return false;
    const auto attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) return false;
    HMODULE shell = LoadLibraryExW(L"shell32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto launch = proc<decltype(&ShellExecuteExW)>(shell, "ShellExecuteExW");
    if (!launch) {
        if (shell) FreeLibrary(shell);
        return false;
    }
    const auto directory = std::filesystem::path(path).parent_path();
    SHELLEXECUTEINFOW job{};
    job.cbSize = sizeof(job);
    job.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI | SEE_MASK_NOCLOSEPROCESS;
    job.lpVerb = L"open";
    job.lpFile = path.c_str();
    job.lpParameters = args;
    job.lpDirectory = directory.c_str();
    job.nShow = SW_SHOWNORMAL;
    const bool ok = launch(&job) != FALSE;
    if (job.hProcess) CloseHandle(job.hProcess);
    FreeLibrary(shell);
    return ok;
}

bool LaunchController::begin(std::uint64_t now, GameWindow running, const std::wstring& path, bool dx11,
                             Execute execute) {
    if (pending()) return false;
    *this = {};
    selected_ = running;
    deadline_ = now + 60000;
    if (running) {
        stage_ = LaunchStage::deviceReady;
        return true;
    }
    noPath_ = !supportedExecutable(path);
    if (noPath_ || !execute ||
        !execute(path, dx11 ? L"-dx11 -d3d11 -force-d3d11 -start=azurpromilia_launcher"
                            : L"-start=azurpromilia_launcher")) {
        stage_ = LaunchStage::failed;
        return false;
    }
    launched_ = true;
    stage_ = LaunchStage::stabilizing;
    return true;
}

LaunchStage LaunchController::poll(std::uint64_t now, GameWindow current, bool captured, bool loginVisible) {
    if (!pending()) return stage_;
    const bool same =
        selected_.hwnd == current.hwnd && selected_.thread == current.thread && selected_.pid == current.pid;
    if (stage_ == LaunchStage::stabilizing) {
        if (current && !current.minimized && current.width >= 1920 && current.height >= 1080) {
            if (!same || current.width != selected_.width || current.height != selected_.height || !stableSince_)
                stableSince_ = now;
            if (now - *stableSince_ >= 5000) {
                stage_ = LaunchStage::deviceReady;
                deadline_ = now + 60000;
            }
        } else
            stableSince_.reset();
    }
    selected_ = current;
    if (stage_ == LaunchStage::deviceReady && current && captured) {
        stage_ = launched_ ? LaunchStage::login : LaunchStage::ready;
    }
    if (stage_ == LaunchStage::login && current && captured && loginVisible) stage_ = LaunchStage::ready;
    if ((stage_ == LaunchStage::deviceReady || stage_ == LaunchStage::stabilizing) && now >= deadline_)
        stage_ = LaunchStage::failed;
    return stage_;
}

bool LaunchController::pending() const {
    return stage_ == LaunchStage::stabilizing || stage_ == LaunchStage::deviceReady || stage_ == LaunchStage::login;
}
void LaunchController::cancel() {
    if (pending()) stage_ = LaunchStage::cancelled;
}
const wchar_t* LaunchController::status() const {
    switch (stage_) {
    case LaunchStage::stabilizing:
        return L"等待游戏窗口稳定";
    case LaunchStage::deviceReady:
        return L"等待游戏画面";
    case LaunchStage::login:
        return L"等待游戏登录界面";
    case LaunchStage::ready:
        return L"游戏已就绪";
    case LaunchStage::failed:
        return noPath_ ? L"请选择游戏程序或手动打开游戏" : L"游戏启动失败或已超时";
    case LaunchStage::cancelled:
        return L"已取消启动";
    default:
        return L"";
    }
}
} // namespace lite::device
