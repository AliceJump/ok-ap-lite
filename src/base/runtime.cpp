#include "runtime.h"
#include "../components/catalog_internal.h"
#include "../components/verified_file.h"
#include <algorithm>
#include <cstring>
#include <optional>
#include <utility>

namespace lite::base {
namespace {
std::optional<Resume> transfer;
}
Runtime& runtime() {
    static Runtime module;
    return module;
}
bool Runtime::load() {
    if (entry_) return true;
    constexpr auto relative = L"okap-runtime.dll";
    const auto id = components::PackId::runtime;
    components::Lease pin;
    if (!pin.acquire(id)) return false;
    const auto path = components::installedFile(id, relative);
    const auto* record = components::description(id);
    if (path.empty() || !record) return false;
    const auto member = std::find_if(record->members.begin(), record->members.end(),
                                     [](const auto& item) { return item.path == L"okap-runtime.dll"; });
    if (member == record->members.end()) return false;
    HANDLE file = components::openVerifiedFile(path, member->bytes, member->sha256);
    if (file == INVALID_HANDLE_VALUE) return false;
    HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    CloseHandle(file);
    if (!module) return false;
    const auto address = GetProcAddress(module, runtimeEntry);
    if (!address) { FreeLibrary(module); return false; }
    static_assert(sizeof(address) == sizeof(entry_));
    std::memcpy(&entry_, &address, sizeof(entry_));
    library_=module;
    lease_ = std::move(pin);
    return true;
}
int Runtime::run(HINSTANCE exe, PWSTR tail, const Resume* state) const {
    return entry_ ? entry_(exe, tail, state) : 5;
}
bool requestTransfer(HWND owner, const Resume& state) {
    if (transfer) {
        if (!transfer->message && state.message) transfer = state;
        return true;
    }
    if (!runtime().load()) return false;
    transfer = state;
    if (PostMessageW(owner, WM_CLOSE, 0, 0)) return true;
    transfer.reset();
    return false;
}
const Resume* pendingTransfer() { return transfer ? &*transfer : nullptr; }
bool carrySingleton(HANDLE handle) {
    if(!transfer)return false;
    transfer->singleton=handle;
    return true;
}
bool releaseWindowClasses(HINSTANCE instance) {
    // WM_DESTROY has already closed the starter's windows. A class registered against
    // the EXE would otherwise keep using the starter's WNDPROC after the in-process handoff.
    for (const wchar_t* name : {L"OkApLiteOverlay", L"OkApTaskFlyout", L"OkApTaskOptions", L"OkApTaskChoices", L"OkApTaskChoiceGroup", L"OkApMenuTip",
                                L"OkApTrayGuide", L"OkApGameHud", L"OkApGameEditor", L"OkApComponents", L"OkApDetectionOutlines",
                                L"OkApUidPrivacyPatch", L"OkApRouteManager"}) {
        WNDCLASSW previous{};
        if (GetClassInfoW(instance, name, &previous) && !UnregisterClassW(name, instance)) return false;
    }
    return true;
}
} // namespace lite::base
