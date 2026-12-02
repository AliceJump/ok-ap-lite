#include "local_files.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <limits>

namespace lite::files {
std::filesystem::path dataRoot() {
    DWORD size = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
    if (!size)
        return {};
    std::wstring value(size, L'\0');
    DWORD used = GetEnvironmentVariableW(L"LOCALAPPDATA", value.data(), size);
    if (!used || used >= size)
        return {};
    value.resize(used);
    return std::filesystem::path(value) / L"ok-ap-lite";
}
std::wstring fromUtf8(std::string_view s) {
    if (s.empty() || s.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
        return {};
    const int n =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (!n)
        return {};
    std::wstring result(n, L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), result.data(),
                             n))
        return {};
    return result;
}
std::string utf8(std::wstring_view s) {
    if (s.empty() || s.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
        return {};
    const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr,
                                      0, nullptr, nullptr);
    if (!n)
        return {};
    std::string result(n, '\0');
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), result.data(), n,
                             nullptr, nullptr))
        return {};
    return result;
}
std::string uniqueId() {
    HMODULE m = LoadLibraryExW(L"ole32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!m)
        return {};
    FARPROC address = GetProcAddress(m, "CoCreateGuid");
    HRESULT(WINAPI * create)(GUID*) = nullptr;
    static_assert(sizeof(create) == sizeof(address));
    std::memcpy(&create, &address, sizeof(create));
    GUID id{};
    bool good = create && SUCCEEDED(create(&id));
    FreeLibrary(m);
    if (!good)
        return {};
    char out[37]{};
    std::snprintf(out, sizeof(out), "%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x", id.Data1, id.Data2,
                  id.Data3, id.Data4[0], id.Data4[1], id.Data4[2], id.Data4[3], id.Data4[4], id.Data4[5],
                  id.Data4[6], id.Data4[7]);
    return out;
}
bool write(const std::filesystem::path& path, std::string_view content, bool replace) {
    std::error_code ec;
    if (path.empty() || path.filename().empty() || content.size() > std::numeric_limits<DWORD>::max())
        return false;
    if (!path.parent_path().empty())
        std::filesystem::create_directories(path.parent_path(), ec);
    if (ec)
        return false;
    const auto id = uniqueId();
    if (id.empty())
        return false;
    const auto tmp = path.parent_path() / (id + ".tmp");
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    DWORD n = 0;
    bool ok = WriteFile(h, content.data(), static_cast<DWORD>(content.size()), &n, nullptr) &&
              n == content.size() && FlushFileBuffers(h);
    if (!CloseHandle(h))
        ok = false;
    if (ok &&
        MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0)))
        return true;
    DeleteFileW(tmp.c_str());
    return false;
}
} // namespace lite::files
