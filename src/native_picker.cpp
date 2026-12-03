#include "native_picker.h"
#include "local_files.h"
#include "owned_process.h"
#include <commdlg.h>
#include <shobjidl.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <limits>
#include <vector>

namespace lite::picker {
namespace {
constexpr wchar_t prefix[] = L"--okap-owned-picker ";
constexpr DWORD magic = 0x31504b4f;
struct Packet {
    DWORD signature, bytes, parent, child;
    Kind kind;
    HWND owner;
    HRESULT result;
    LONG complete;
    wchar_t title[192], path[32768];
};
using owned::Handle;
using owned::imagePath;
struct View {
    Packet* value;
    explicit View(HANDLE mapping)
        : value(static_cast<Packet*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(Packet)))) {}
    ~View() {
        if (value)
            UnmapViewOfFile(value);
    }
};
template <class F> F entry(HMODULE dll, const char* name) {
    auto address = dll ? GetProcAddress(dll, name) : nullptr;
    F fn{};
    static_assert(sizeof(address) == sizeof(fn));
    std::memcpy(&fn, &address, sizeof(fn));
    return fn;
}
HRESULT lastError() {
    const auto error = GetLastError();
    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}
bool owned(HWND owner, DWORD pid) {
    DWORD actual{};
    return owner && GetWindowThreadProcessId(owner, &actual) && actual == pid;
}
std::atomic<DWORD> active{};
bool absolutePath(const wchar_t* p) {
    return ((p[0] >= L'A' && p[0] <= L'Z') || (p[0] >= L'a' && p[0] <= L'z'))
               ? p[1] == L':' && (p[2] == L'\\' || p[2] == L'/')
               : p[0] == L'\\' && p[1] == L'\\' && p[2];
}
#if !defined(OKAP_RUNTIME_LIBRARY)
using owned::readHandle;
using owned::creator;
HRESULT folder(Packet& p) {
    const auto dll = LoadLibraryExW(L"ole32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll)
        return lastError();
    const auto init = entry<decltype(&CoInitializeEx)>(dll, "CoInitializeEx");
    const auto uninit = entry<decltype(&CoUninitialize)>(dll, "CoUninitialize");
    const auto create = entry<decltype(&CoCreateInstance)>(dll, "CoCreateInstance");
    const auto release = entry<decltype(&CoTaskMemFree)>(dll, "CoTaskMemFree");
    HRESULT hr = E_FAIL;
    if (init && uninit && create && release) {
        hr = init(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(hr)) {
            constexpr CLSID cls{0xdc1c5a9c, 0xe88a, 0x4dde, {0xa5, 0xa1, 0x60, 0xf8, 0x2a, 0x20, 0xae, 0xf7}};
            constexpr IID openIid{0xd57c7288, 0xd4ad, 0x4768, {0xbe, 0x02, 0x9d, 0x96, 0x95, 0x32, 0xd9, 0x60}};
            IFileOpenDialog* dialog{};
            hr = create(cls, nullptr, CLSCTX_INPROC_SERVER, openIid, reinterpret_cast<void**>(&dialog));
            if (SUCCEEDED(hr)) {
                DWORD flags{};
                hr = dialog->GetOptions(&flags);
                if (SUCCEEDED(hr))
                    hr = dialog->SetOptions(flags | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST |
                                            FOS_NOCHANGEDIR | FOS_DONTADDTORECENT);
                if (SUCCEEDED(hr))
                    hr = dialog->SetTitle(p.title);
                if (SUCCEEDED(hr))
                    hr = dialog->Show(p.owner);
                IShellItem* item{};
                if (SUCCEEDED(hr))
                    hr = dialog->GetResult(&item);
                if (item) {
                    PWSTR name{};
                    hr = item->GetDisplayName(SIGDN_FILESYSPATH, &name);
                    if (SUCCEEDED(hr)) {
                        if (!name || wcslen(name) >= std::size(p.path))
                            hr = HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
                        else
                            std::wcscpy(p.path, name);
                    }
                    release(name);
                    item->Release();
                }
                dialog->Release();
            }
            uninit();
        }
    }
    FreeLibrary(dll);
    return hr;
}
std::wstring defaultArchive() {
    constexpr GUID downloads = {0x374de290, 0x123f, 0x4565, {0x91, 0x64, 0x39, 0xc4, 0x92, 0x5e, 0x46, 0x7b}};
    HMODULE shell = LoadLibraryExW(L"shell32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE ole = LoadLibraryExW(L"ole32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto known = entry<HRESULT(WINAPI*)(REFGUID, DWORD, HANDLE, PWSTR*)>(shell, "SHGetKnownFolderPath");
    auto release = entry<void(WINAPI*)(LPVOID)>(ole, "CoTaskMemFree");
    PWSTR value = nullptr;
    std::filesystem::path folder;
    if (known && release && SUCCEEDED(known(downloads, 0, nullptr, &value)) && value)
        folder = value;
    if (value && release)
        release(value);
    if (ole)
        FreeLibrary(ole);
    if (shell)
        FreeLibrary(shell);
    if (folder.empty()) {
        folder = files::dataRoot();
        if (folder.empty())
            return {};
        folder /= L"exports";
    }
    return (folder / L"ok-ap-lite-log.zip").wstring();
}
HRESULT show(Packet& p) {
    if (p.kind == Kind::folder)
        return folder(p);
    if (p.kind == Kind::archive && !*p.path) {
        const auto suggestion = defaultArchive();
        if (suggestion.size() >= std::size(p.path))
            return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
        std::copy(suggestion.begin(), suggestion.end(), p.path);
        p.path[suggestion.size()] = 0;
    }
    const auto dll = LoadLibraryExW(L"comdlg32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll)
        return lastError();
    using Pick = BOOL(WINAPI*)(LPOPENFILENAMEW);
    const bool save = p.kind == Kind::archive;
    const auto select = entry<Pick>(dll, save ? "GetSaveFileNameW" : "GetOpenFileNameW");
    const auto extended = entry<decltype(&CommDlgExtendedError)>(dll, "CommDlgExtendedError");
    HRESULT hr = E_FAIL;
    if (select && extended) {
        OPENFILENAMEW f{};
        f.lStructSize = sizeof(f);
        f.hwndOwner = p.owner;
        f.lpstrTitle = p.title;
        f.lpstrFile = p.path;
        f.nMaxFile = static_cast<DWORD>(std::size(p.path));
        f.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (save) {
            f.lpstrFilter = L"ZIP 压缩包 (*.zip)\0*.zip\0";
            f.lpstrDefExt = L"zip";
            f.Flags |= OFN_OVERWRITEPROMPT;
        } else {
            f.Flags |= OFN_FILEMUSTEXIST;
            if (p.kind == Kind::executable) {
                f.lpstrFilter = L"蓝色星原游戏程序\0AzurPromilia.exe;AzurPromiliaJP.exe\0";
                f.Flags |= OFN_HIDEREADONLY;
            } else
                f.lpstrFilter = L"ok-ap 组件包 (*.okpkg)\0*.okpkg\0";
        }
        if (select(&f))
            hr = S_OK;
        else {
            const DWORD error = extended();
            hr = error ? HRESULT_FROM_WIN32(error) : cancelled;
        }
    }
    FreeLibrary(dll);
    return hr;
}
VOID CALLBACK parentExited(PVOID, BOOLEAN) { ExitProcess(ERROR_CANCELLED); }
#endif

} // namespace
DWORD activeProcess() { return active.load(std::memory_order_relaxed); }
bool dispatch(const wchar_t* tail, int& code) {
#if defined(OKAP_RUNTIME_LIBRARY)
    return false;
#else
    if (!tail || wcsncmp(tail, prefix, std::size(prefix) - 1))
        return false;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    code = 2;
    tail += std::size(prefix) - 1;
    HANDLE mapping{}, parent{};
    if (!readHandle(tail, mapping) || *tail++ != L' ' || !readHandle(tail, parent) || *tail ||
        mapping == parent)
        return true;
    View view(mapping);
    auto* p = view.value;
    if (!p || p->signature != magic || p->bytes != sizeof(Packet) || p->child != GetCurrentProcessId() ||
        !p->parent || GetProcessId(parent) != p->parent || !creator(p->parent) || !owned(p->owner, p->parent) ||
        p->kind > Kind::folder || p->complete || p->result != E_PENDING ||
        !std::wmemchr(p->title, 0, std::size(p->title)) || !std::wmemchr(p->path, 0, std::size(p->path)))
        return true;
    const auto self = imagePath(GetCurrentProcess()), other = imagePath(parent);
    if (self.empty() || other.empty() ||
        CompareStringOrdinal(self.c_str(), -1, other.c_str(), -1, TRUE) != CSTR_EQUAL)
        return true;
    HANDLE watch{};
    if (!RegisterWaitForSingleObject(&watch, parent, parentExited, nullptr, INFINITE, WT_EXECUTEONLYONCE))
        return true;
    p->result = show(*p);
    InterlockedExchange(&p->complete, 1);
    UnregisterWaitEx(watch, INVALID_HANDLE_VALUE);
    code = 0;
    return true;
#endif
}
HRESULT choose(HWND owner, Kind kind, const wchar_t* title, std::wstring& path) {
    const DWORD pid = GetCurrentProcessId();
    if (!owned(owner, pid) || GetWindowThreadProcessId(owner, nullptr) != GetCurrentThreadId() ||
        kind > Kind::folder || !title)
        return E_INVALIDARG;
    if (activeProcess())
        return HRESULT_FROM_WIN32(ERROR_BUSY);
    const auto self = imagePath(GetCurrentProcess());
    if (self.empty())
        return lastError();
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    Handle mapping{CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(Packet), nullptr)};
    Handle parent{OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, TRUE, pid)};
    if (!mapping.value || !parent.value)
        return lastError();
    View view(mapping.value);
    if (!view.value)
        return lastError();
    auto& p = *view.value;
    if (std::wcslen(title) >= std::size(p.title) || path.size() >= std::size(p.path))
        return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    p.signature = magic;
    p.bytes = sizeof(p);
    p.parent = pid;
    p.kind = kind;
    p.owner = owner;
    p.result = E_PENDING;
    std::wcscpy(p.title, title);
    std::copy(path.begin(), path.end(), p.path);
    p.path[path.size()] = 0;
    HANDLE handles[]{mapping.value, parent.value};
    auto args = L"\"" + self + L"\" " + prefix + std::to_wstring(reinterpret_cast<uintptr_t>(mapping.value)) +
                L" " + std::to_wstring(reinterpret_cast<uintptr_t>(parent.value));
    DWORD idle = 0;
    if (!active.compare_exchange_strong(idle, MAXDWORD))
        return HRESULT_FROM_WIN32(ERROR_BUSY);
    struct Reset {
        ~Reset() { active.store(0, std::memory_order_relaxed); }
    } reset;
    PROCESS_INFORMATION pi{};
    if (!::lite::owned::start(self,args,handles,pi))
        return lastError();
    AllowSetForegroundWindow(pi.dwProcessId);
    mapping.close();
    parent.close();
    Handle process{pi.hProcess}, thread{pi.hThread};
    active = p.child = pi.dwProcessId;
    const bool enable = IsWindowEnabled(owner) != FALSE;
    if (enable)
        EnableWindow(owner, FALSE);
    HRESULT hr = E_FAIL;
    bool quit = false;
    int quitCode = 0;
    if (ResumeThread(thread.value) == DWORD(-1))
        hr = lastError();
    else
        for (;;) {
            const DWORD wake =
                MsgWaitForMultipleObjectsEx(1, &process.value, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            if (wake == WAIT_OBJECT_0) {
                DWORD exit{};
                if (GetExitCodeProcess(process.value, &exit) && !exit && p.complete == 1 &&
                    p.signature == magic && p.parent == pid && p.child == pi.dwProcessId && p.kind == kind &&
                    p.owner == owner) {
                    hr = p.result;
                    if (hr == S_OK) {
                        if (!std::wmemchr(p.path, 0, std::size(p.path)) || !absolutePath(p.path))
                            hr = E_UNEXPECTED;
                    }
                }
                break;
            }
            if (wake != WAIT_OBJECT_0 + 1) {
                hr = lastError();
                break;
            }
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    quit = true;
                    quitCode = static_cast<int>(msg.wParam);
                    break;
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                if (!owned(owner, pid))
                    break;
            }
            if (quit || !owned(owner, pid)) {
                hr = cancelled;
                break;
            }
        }
    if (WaitForSingleObject(process.value, 0) == WAIT_TIMEOUT) {
        if (!TerminateProcess(process.value, ERROR_CANCELLED))
            hr = lastError();
        else if (WaitForSingleObject(process.value, 5000) != WAIT_OBJECT_0)
            hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    }
    if (enable && owned(owner, pid))
        EnableWindow(owner, TRUE);
    if (quit)
        PostQuitMessage(quitCode);
    if (hr == S_OK)
        path = p.path;
    return hr;
}
} // namespace lite::picker
