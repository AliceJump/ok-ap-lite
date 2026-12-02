#pragma once
#include <cstdint>
#include <filesystem>
#include <string>

namespace lite::diagnostics {
struct ExportResult {
    bool ok{};
    std::uint64_t files{}, duplicateImages{}, bytes{};
    std::wstring error;
};
ExportResult exportLogs(const std::filesystem::path& dataRoot, const std::filesystem::path& destination);
std::filesystem::path defaultLogArchive();
} // namespace lite::diagnostics
