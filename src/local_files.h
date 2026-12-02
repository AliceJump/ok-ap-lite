#pragma once
#include <filesystem>
#include <string>
#include <string_view>
namespace lite::files {
std::filesystem::path dataRoot();
std::wstring fromUtf8(std::string_view s);
std::string utf8(std::wstring_view s);
std::string uniqueId(); // canonical UUID
bool write(const std::filesystem::path& path, std::string_view content, bool replace = true);
} // namespace lite::files
