#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <limits>
#include <string>
#include <vector>

namespace lite::owned {
struct Handle {
    HANDLE value{};
    explicit Handle(HANDLE handle=nullptr):value(handle){}
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
    void close() {
        if (value) {
            CloseHandle(value);
            value = nullptr;
        }
    }
    ~Handle() { close(); }
};
inline std::wstring imagePath(HANDLE process) {
    std::wstring path(MAX_PATH, 0);
    for (;;) {
        DWORD n = static_cast<DWORD>(path.size());
        if (QueryFullProcessImageNameW(process, 0, path.data(), &n)) {
            path.resize(n);
            return path;
        }
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || path.size() >= 32768)
            return {};
        path.resize(std::min<std::size_t>(32768, path.size() * 2));
    }
}
inline std::wstring objectName(HANDLE object) {
    DWORD bytes{};
    GetUserObjectInformationW(object, UOI_NAME, nullptr, 0, &bytes);
    if (bytes < sizeof(wchar_t) || bytes > 32768 * sizeof(wchar_t))
        return {};
    std::wstring name(bytes / sizeof(wchar_t), 0);
    if (!GetUserObjectInformationW(object, UOI_NAME, name.data(), bytes, &bytes))
        return {};
    name.resize(std::wcslen(name.c_str()));
    return name;
}
inline bool readHandle(const wchar_t*& text, HANDLE& result) {
    uintptr_t value{};
    if (*text < L'0' || *text > L'9')
        return false;
    do {
        const unsigned digit = *text++ - L'0';
        if (value > (std::numeric_limits<uintptr_t>::max() - digit) / 10)
            return false;
        value = value * 10 + digit;
    } while (*text >= L'0' && *text <= L'9');
    result = reinterpret_cast<HANDLE>(value);
    DWORD flags{};
    return result && GetHandleInformation(result, &flags) && (flags & HANDLE_FLAG_INHERIT);
}
inline bool creator(DWORD expected) {
    // ProcessBasicInformation contains the native PID and creator PID after its
    // four pointer-sized fields on both Win32 and Win64.
    struct Basic {
        ULONG_PTR prefix[4], pid, parent;
    } info{};
    using Query = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    auto address=GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtQueryInformationProcess");
    Query query{};static_assert(sizeof(query)==sizeof(address));std::memcpy(&query,&address,sizeof(query));
    return query && query(GetCurrentProcess(), 0, &info, sizeof(info), nullptr) >= 0 &&
           info.pid == GetCurrentProcessId() && info.parent == expected;
}
struct Inheritance {
    std::vector<unsigned char> storage;
    LPPROC_THREAD_ATTRIBUTE_LIST list{};
    template<std::size_t N> bool set(HANDLE (&handles)[N]) {
        SIZE_T bytes{};
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        if (!bytes)
            return false;
        storage.resize(bytes);
        auto* p = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(p, 1, 0, &bytes))
            return false;
        list = p;
        return UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof(handles),
                                         nullptr, nullptr) != FALSE;
    }
    ~Inheritance() {
        if (list)
            DeleteProcThreadAttributeList(list);
    }
};
template<std::size_t N>
bool start(const std::wstring& exe,std::wstring& args,HANDLE (&handles)[N],PROCESS_INFORMATION& child) {
    Inheritance inherit;
    if(!inherit.set(handles))return false;
    const auto station=objectName(GetProcessWindowStation());
    const auto desktop=objectName(GetThreadDesktop(GetCurrentThreadId()));
    if(station.empty() || desktop.empty())return false;
    auto surface=station+L"\\"+desktop;
    STARTUPINFOEXW info{};
    info.StartupInfo.cb=sizeof(info);
    info.StartupInfo.lpDesktop=surface.data();
    info.lpAttributeList=inherit.list;
    return CreateProcessW(exe.c_str(),args.data(),nullptr,nullptr,TRUE,
                          EXTENDED_STARTUPINFO_PRESENT|CREATE_SUSPENDED,nullptr,nullptr,&info.StartupInfo,&child)!=FALSE;
}
} // namespace lite::owned
