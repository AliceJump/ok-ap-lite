#include "vision_module.h"
#include "vision_build_id.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <string>

namespace lite {
namespace {

bool makeDir(const std::wstring& dir) {
    return CreateDirectoryW(dir.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
}

std::wstring libraryPath() {
    const DWORD count = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
    if (!count) return {};
    std::wstring dir(count, L'\0');
    const DWORD used = GetEnvironmentVariableW(L"LOCALAPPDATA", dir.data(), count);
    if (!used || used >= count) return {};
    dir.resize(used);
    dir += L"\\ok-ap-lite";
    if (!makeDir(dir)) return {};
    dir += L"\\vision";
    if (!makeDir(dir)) return {};
    return dir + L"\\okap-vision-" OKAP_VISION_BUILD_ID L".dll";
}

bool matches(HANDLE file, const BYTE* embedded, DWORD size) {
    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(file, &fileSize) || fileSize.QuadPart != size) return false;
    std::array<BYTE, 16 * 1024> buffer{};
    for (DWORD offset = 0; offset < size;) {
        const DWORD count = (std::min<DWORD>)(size - offset, static_cast<DWORD>(buffer.size()));
        DWORD read{};
        if (!ReadFile(file, buffer.data(), count, &read, nullptr) || read != count ||
            std::memcmp(buffer.data(), embedded + offset, count))
            return false;
        offset += count;
    }
    return true;
}

HMODULE loadVerified(const std::wstring& path, const BYTE* embedded, DWORD size) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    // Pin the verified file against replacement until the system loader has
    // mapped it. All non-system dependencies are statically linked.
    HMODULE module =
        matches(file, embedded, size) ? LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) : nullptr;
    CloseHandle(file);
    return module;
}

bool stage(const std::wstring& path, const BYTE* embedded, DWORD size) {
    static std::atomic<unsigned long> serial{};
    const auto temp = path + L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
                      std::to_wstring(GetTickCount64()) + L"." + std::to_wstring(++serial) + L".tmp";
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written{};
    const bool complete = WriteFile(file, embedded, size, &written, nullptr) && written == size;
    CloseHandle(file);
    if (complete && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temp.c_str());
    return false;
}

} // namespace

bool VisionModule::load() {
    if (library_) return true;
    const HRSRC resource = FindResourceW(nullptr, MAKEINTRESOURCEW(1100), RT_RCDATA);
    if (!resource) return false;
    const DWORD size = SizeofResource(nullptr, resource);
    const auto* bytes = static_cast<const BYTE*>(LockResource(LoadResource(nullptr, resource)));
    const std::wstring path = libraryPath();
    if (!size || !bytes || path.empty()) return false;
    library_ = loadVerified(path, bytes, size);
    if (!library_) {
        stage(path, bytes, size);
        // Another concurrent app or task can win the atomic installation.
        library_ = loadVerified(path, bytes, size);
    }
    auto version = symbol<int (*)()>("okap_vision_abi");
    if (version && version() == 1) return true;
    reset();
    return false;
}

void VisionModule::reset() {
    if (library_) FreeLibrary(std::exchange(library_, nullptr));
}

} // namespace lite
