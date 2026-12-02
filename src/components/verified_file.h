#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>
#include <filesystem>
#include <string_view>
namespace lite::components {
// The returned ordinary-file handle denies concurrent writes and deletion.
// The caller owns the handle and must retain it for every path-based consumer.
HANDLE openVerifiedFile(const std::filesystem::path& file, std::uint64_t expectedBytes, std::string_view sha256);
// The supplied handle must be readable. Verification starts at byte zero;
// successful verification rewinds the file pointer to zero.
bool verifyHandle(HANDLE file, std::uint64_t expectedBytes, std::string_view sha256);
} // namespace lite::components
