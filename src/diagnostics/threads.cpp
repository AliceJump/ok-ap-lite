#include "threads.h"
#include "local_files.h"
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0a00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <processsnapshot.h>
#include <dbghelp.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace lite::diagnostics {
namespace {
template <class T> T proc(HMODULE lib, const char* name) {
    FARPROC p = lib ? GetProcAddress(lib, name) : nullptr;
    T fn{};
    static_assert(sizeof(p) == sizeof(fn));
    std::memcpy(&fn, &p, sizeof(fn));
    return fn;
}
DWORD64 CALLBACK moduleBase(HANDLE, DWORD64 pc) {
    MEMORY_BASIC_INFORMATION mem{};
    return VirtualQuery(reinterpret_cast<LPCVOID>(pc), &mem, sizeof(mem)) && mem.Type == MEM_IMAGE
               ? reinterpret_cast<DWORD64>(mem.AllocationBase)
               : 0;
}
PVOID CALLBACK functionTable(HANDLE, DWORD64 pc) {
    using Lookup = PRUNTIME_FUNCTION(WINAPI*)(DWORD64, PDWORD64, PUNWIND_HISTORY_TABLE);
    static const Lookup lookup = proc<Lookup>(GetModuleHandleW(L"ntdll.dll"), "RtlLookupFunctionEntry");
    DWORD64 base{};
    return lookup ? lookup(pc, &base, nullptr) : nullptr;
}
void frame(std::string& lines, DWORD64 pc) {
    const auto base = moduleBase(nullptr, pc);
    if (!base || pc < base)
        return;
    std::array<wchar_t, 1024> buf{};
    const auto count =
        GetModuleFileNameW(reinterpret_cast<HMODULE>(base), buf.data(), static_cast<DWORD>(buf.size()));
    if (!count || count >= buf.size())
        return;
    const auto name = std::filesystem::path(std::wstring(buf.data(), count)).filename().wstring();
    char offset[32]{};
    std::snprintf(offset, sizeof(offset), "+0x%llx", static_cast<unsigned long long>(pc - base));
    lines += "  " + files::utf8(name) + offset + "\r\n";
}
struct Snapshot {
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    HMODULE dbg = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    using Capture = DWORD(WINAPI*)(HANDLE, PSS_CAPTURE_FLAGS, DWORD, HPSS*);
    using Free = DWORD(WINAPI*)(HANDLE, HPSS);
    using Marker = DWORD(WINAPI*)(const PSS_ALLOCATOR*, HPSSWALK*);
    using FreeMarker = DWORD(WINAPI*)(HPSSWALK);
    using Walk = DWORD(WINAPI*)(HPSS, PSS_WALK_INFORMATION_CLASS, HPSSWALK, void*, DWORD);
    Capture capture = proc<Capture>(kernel, "PssCaptureSnapshot");
    Free free = proc<Free>(kernel, "PssFreeSnapshot");
    Marker marker = proc<Marker>(kernel, "PssWalkMarkerCreate");
    FreeMarker freeMarker = proc<FreeMarker>(kernel, "PssWalkMarkerFree");
    Walk walk = proc<Walk>(kernel, "PssWalkSnapshot");
    decltype(&StackWalk64) stack = proc<decltype(stack)>(dbg, "StackWalk64");
    HPSS snapshot{};
    HPSSWALK cursor{};
    ~Snapshot() {
        if (cursor)
            freeMarker(cursor);
        if (snapshot)
            free(GetCurrentProcess(), snapshot);
        if (dbg)
            FreeLibrary(dbg);
    }
    bool start() {
        return capture && free && marker && freeMarker && walk &&
               capture(GetCurrentProcess(),
                       static_cast<PSS_CAPTURE_FLAGS>(PSS_CAPTURE_THREADS | PSS_CAPTURE_THREAD_CONTEXT),
                       CONTEXT_CONTROL | CONTEXT_INTEGER, &snapshot) == ERROR_SUCCESS &&
               marker(nullptr, &cursor) == ERROR_SUCCESS;
    }
};
} // namespace
bool writeThreadDump(const std::filesystem::path& root) {
    if (root.empty())
        return false;
    Snapshot sample;
    std::string text = "ok-ap-lite: native threads (module-relative frames)\r\n";
    if (sample.start()) {
        PSS_THREAD_ENTRY entry{};
        while (sample.walk(sample.snapshot, PSS_WALK_THREADS, sample.cursor, &entry, sizeof(entry)) ==
               ERROR_SUCCESS) {
            if (entry.ProcessId != GetCurrentProcessId())
                continue;
            text += "\r\nThread " + std::to_string(entry.ThreadId) + "\r\n";
            if (!entry.ContextRecord || entry.SizeOfContextRecord < offsetof(CONTEXT, Rip) + sizeof(DWORD64))
                continue;
            CONTEXT context{};
            std::memcpy(&context, entry.ContextRecord,
                        std::min(sizeof(context), size_t(entry.SizeOfContextRecord)));
            frame(text, context.Rip);
            if (!sample.stack)
                continue;
            HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, entry.ThreadId);
            if (!thread)
                continue;
            if (GetProcessIdOfThread(thread) == GetCurrentProcessId()) {
                STACKFRAME64 f{};
                f.AddrPC = {context.Rip, 0, AddrModeFlat};
                f.AddrFrame = {context.Rbp, 0, AddrModeFlat};
                f.AddrStack = {context.Rsp, 0, AddrModeFlat};
                DWORD64 previous = context.Rip, previousStack = context.Rsp;
                for (int i = 0; i < 64 && sample.stack(IMAGE_FILE_MACHINE_AMD64, GetCurrentProcess(), thread, &f,
                                                       &context, nullptr, functionTable, moduleBase, nullptr);
                     ++i) {
                    if (!f.AddrPC.Offset || f.AddrStack.Offset < previousStack)
                        break;
                    if (previous != f.AddrPC.Offset)
                        frame(text, f.AddrPC.Offset);
                    if (previous == f.AddrPC.Offset && previousStack == f.AddrStack.Offset && i > 0)
                        break;
                    previous = f.AddrPC.Offset;
                    previousStack = f.AddrStack.Offset;
                }
            }
            CloseHandle(thread);
        }
    } else {
        text += "\r\nThread " + std::to_string(GetCurrentThreadId()) + " (current thread only)\r\n";
        std::array<void*, 48> trace{};
        const auto count = CaptureStackBackTrace(0, static_cast<DWORD>(trace.size()), trace.data(), nullptr);
        for (unsigned i = 0; i < count; ++i)
            frame(text, reinterpret_cast<DWORD64>(trace[i]));
    }
    return files::write(root / L"logs" / L"thread_dumps.txt", text);
}
} // namespace lite::diagnostics
