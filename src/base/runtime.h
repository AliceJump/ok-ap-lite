#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>
#if defined(OKAP_STARTER)
#include "../components/catalog.h"
#endif

namespace lite::base {
// The two modules have independent static CRTs. Only fixed-width values cross this boundary.
struct Resume {
    std::uint32_t bytes = sizeof(Resume);
    UINT message{};
    WPARAM w{};
    LPARAM l{};
    BOOL paused{}, debug{}, headless{}, exitAfter{};
    HANDLE singleton{}; // same-process handoff; runtime assumes ownership
    BOOL editing{};
    wchar_t feedback[256]{};
};
using RuntimeMain = int (WINAPI*)(HINSTANCE, PWSTR, const Resume*);
constexpr char runtimeEntry[] = "okap_runtime_main_v1";

#if defined(OKAP_STARTER)
class Runtime {
public:
    bool load();
    bool ready() const { return entry_ != nullptr; }
    FARPROC symbol(const char* name) const { return library_ ? GetProcAddress(library_,name) : nullptr; }
    int run(HINSTANCE exe, PWSTR tail, const Resume* state) const;
    // The module stays mapped until the process exits, including its WNDPROCs.
private:
    RuntimeMain entry_{};
    HMODULE library_{};
    components::Lease lease_;
};
Runtime& runtime();
bool requestTransfer(HWND owner, const Resume& state);
const Resume* pendingTransfer();
bool carrySingleton(HANDLE handle);
bool releaseWindowClasses(HINSTANCE instance);
#endif
} // namespace lite::base
