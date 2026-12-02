#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace lite::ocrfix {
// The upstream patch extends translated targets. The recognition result,
// confidence and rectangle are always returned to the caller unchanged.
bool literal(std::wstring_view expected, std::wstring_view recognized);
std::wstring regex(std::wstring_view pattern);
bool search(std::wstring_view expectedRegex,std::wstring_view recognized);
// Reload the effective correction data. An explicit directory replaces the
// bundled source, matching the upstream executor's reload operation.
void reload(const std::filesystem::path& directory = {});
} // namespace lite::ocrfix
