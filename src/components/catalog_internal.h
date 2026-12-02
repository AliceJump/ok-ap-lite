#pragma once
#include "catalog.h"
#include <windows.h>

namespace lite::components {
struct Member {
    std::filesystem::path path;
    std::uint64_t bytes{};
    std::string sha256;
};
struct Description { Package info; std::vector<Member> members; };
const Description* description(PackId id);
std::wstring releaseTag();
std::filesystem::path storePath();
bool plainDirectory(const std::filesystem::path& dir);
bool cancelled(const std::atomic<bool>* flag);
bool fail(std::wstring* error,std::wstring text);
} // namespace lite::components
