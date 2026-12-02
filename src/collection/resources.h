#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "../components/catalog.h"
#include <array>
#include <filesystem>
#include <vector>

namespace lite::collection {
// Only explicitly installed package roots are used. Hold verified read locks
// on the DLLs, dictionary and selected model until the engine releases them.
class Library {
public:
    explicit Library(const wchar_t* name, bool korean = false);
    ~Library();
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
    const std::filesystem::path& directory() const { return directory_; }
    const std::filesystem::path& modelDirectory() const { return modelDirectory_; }
    template <class F> F function(const char* name) const {
        return handle_ ? reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(handle_, name))) : nullptr;
    }

private:
    void releasePins();
    std::filesystem::path directory_,modelDirectory_;
    std::array<components::Lease,2> leases_;
    std::vector<HANDLE> files_;
    HMODULE handle_{};
};
} // namespace lite::collection
