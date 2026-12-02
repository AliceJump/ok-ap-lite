#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <filesystem>
#include <vector>

namespace lite::collection {
// Pins all verified dependencies while the native loader and the OCR model
// access them. Existing portable files and the versioned cache use the same
// SHA-256 manifest compiled into the EXE.
class Library {
public:
    explicit Library(const wchar_t* name, bool korean = false);
    ~Library();
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
    const std::filesystem::path& directory() const { return directory_; }
    template <class F> F function(const char* name) const {
        return handle_ ? reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(handle_, name))) : nullptr;
    }

private:
    std::filesystem::path directory_;
    std::vector<HANDLE> files_;
    HMODULE handle_{};
};
} // namespace lite::collection
