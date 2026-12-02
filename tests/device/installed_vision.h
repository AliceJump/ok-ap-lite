#pragma once
#include "components/catalog.h"
#include <windows.h>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>

namespace test_component {
inline bool installVision() {
    using namespace lite::components;
    const auto* pkg = package(PackId::vision);
    if (!pkg) return false;
    std::wstring exe(32768, L'\0');
    const auto n = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    if (!n || n >= exe.size()) return false;
    exe.resize(n);
    const auto asset = std::filesystem::path(exe).parent_path() / L"components" / pkg->asset;
    std::wstring error;
    const bool ok = installLocal(PackId::vision, asset, &error);
    if (!ok) std::fwprintf(stderr, L"Vision test package %ls: %ls\n", asset.c_str(), error.c_str());
    return ok;
}

inline void cleanProfile(const std::filesystem::path& path, const wchar_t* prefix) {
    // These unique direct children were created by the calling test. Never
    // recurse through a player profile, arbitrary path or reparse-point root.
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!path.is_absolute() || path.filename().wstring().rfind(prefix, 0) != 0 ||
        fs::weakly_canonical(path.parent_path(), ec) != fs::weakly_canonical(fs::temp_directory_path(), ec))
        return;
    const auto attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_REPARSE_POINT)) return;
    for (int i = 0; i < 200; ++i) {
        ec.clear();
        fs::remove_all(path, ec);
        if (!ec) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}
} // namespace test_component
