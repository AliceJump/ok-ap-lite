#pragma once
#include <filesystem>
namespace lite::diagnostics {
// Writes only this process's thread IDs and image-relative stack frames.
bool writeThreadDump(const std::filesystem::path& dataRoot);
} // namespace lite::diagnostics
