#include "vision_module.h"
#include "vision_build_id.h"
#include "components/catalog.h"
#include "components/verified_file.h"

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace lite {
namespace {

std::wstring finalName(HANDLE file) {
    const DWORD count = GetFinalPathNameByHandleW(file, nullptr, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!count) return {};
    std::wstring result(count, L'\0');
    const DWORD used = GetFinalPathNameByHandleW(file, result.data(), count, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!used || used >= count) return {};
    result.resize(used);
    return result;
}

struct DirectoryPins {
    std::vector<HANDLE> handles;
    ~DirectoryPins() {
        for (HANDLE h : handles)
            CloseHandle(h);
    }
    bool lock(const std::filesystem::path& canonical) {
        namespace fs = std::filesystem;
        std::wstring ordinary = canonical.native();
        if (ordinary.rfind(L"\\\\?\\UNC\\", 0) == 0)
            ordinary = L"\\\\" + ordinary.substr(8);
        else if (ordinary.rfind(L"\\\\?\\", 0) == 0)
            ordinary.erase(0, 4);
        const auto parent = fs::path(ordinary).parent_path();
        auto directory = parent.root_path();
        for (const auto& part : parent.relative_path()) {
            directory /= part;
            auto absolute = directory.native();
            if (absolute.rfind(L"\\\\", 0) == 0)
                absolute = L"\\\\?\\UNC\\" + absolute.substr(2);
            else
                absolute = L"\\\\?\\" + absolute;
            HANDLE h =
                CreateFileW(absolute.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (h == INVALID_HANDLE_VALUE) return false;
            try {
                handles.push_back(h);
            } catch (...) {
                CloseHandle(h);
                throw;
            }
            BY_HANDLE_FILE_INFORMATION info{};
            if (!GetFileInformationByHandle(h, &info) || !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                return false;
        }
        return true;
    }
};

HMODULE loadVerified(const std::filesystem::path& path, HANDLE& pinned) {
    struct Lease {
        HANDLE value;
        ~Lease() {
            if (value != INVALID_HANDLE_VALUE) CloseHandle(value);
        }
    };
    Lease lease{components::openVerifiedFile(path, OKAP_VISION_BYTES, OKAP_VISION_SHA256)};
    HANDLE file = lease.value;
    if (file == INVALID_HANDLE_VALUE) return {};
    const auto name = finalName(file);
    DirectoryPins parents;
    HMODULE module{};
    if (!name.empty() && parents.lock(name)) {
        // Resolve the already-open file, lock its ordinary parent directories,
        // then recheck the name. No parent junction can redirect the mapping
        // after verification, and the file itself stays pinned until unload.
        Lease resolved{CreateFileW(name.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                   FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
        BY_HANDLE_FILE_INFORMATION a{}, b{};
        if (resolved.value != INVALID_HANDLE_VALUE && GetFileInformationByHandle(file, &a) &&
            GetFileInformationByHandle(resolved.value, &b) && a.dwVolumeSerialNumber == b.dwVolumeSerialNumber &&
            a.nFileIndexHigh == b.nFileIndexHigh && a.nFileIndexLow == b.nFileIndexLow && finalName(file) == name)
            module = LoadLibraryExW(name.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    }
    if (module) pinned = std::exchange(lease.value, INVALID_HANDLE_VALUE);
    return module;
}

} // namespace

bool VisionModule::load() {
    if (library_) return true;
    if (!components::installed(components::PackId::vision)) return false;
    if (!lease_.acquire(components::PackId::vision)) return false;
    const auto installed = components::installedFile(components::PackId::vision, L"okap-vision.dll");
    library_ = loadVerified(installed, pinned_);
    const auto version = symbol<int (*)()>("okap_vision_abi");
    if (version && version() == 1) return true;
    reset();
    return false;
}

void VisionModule::reset() {
    if (library_) FreeLibrary(std::exchange(library_, nullptr));
    if (pinned_ != INVALID_HANDLE_VALUE) CloseHandle(std::exchange(pinned_, INVALID_HANDLE_VALUE));
    lease_.reset();
}

} // namespace lite
