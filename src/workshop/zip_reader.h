#pragma once
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace lite::workshop {

inline constexpr std::size_t kMaxArchiveBytes = 32 * 1024 * 1024;
inline constexpr std::size_t kMaxUnpackedBytes = 96 * 1024 * 1024;
inline constexpr std::size_t kMaxEntries = 1000;

using ArchiveFiles = std::map<std::string, std::vector<unsigned char>>;

bool validPackagePath(std::string_view path);
bool allowedPackageSuffix(std::string_view path);
std::uint32_t crc32(const unsigned char* data, std::size_t len);

// Inflate raw RFC 1951 DEFLATE stream into out (bounded by maxOutBytes).
bool inflateRaw(const unsigned char* src, std::size_t srcLen, std::vector<unsigned char>& out,
                std::size_t maxOutBytes);

// Parse and validate a Workshop ZIP archive in memory (STORED + DEFLATED, CRC-32 + safety checks).
bool unpackZip(const unsigned char* data, std::size_t len, ArchiveFiles& out, std::wstring& error);

// Create a STORED ZIP archive in memory (useful for unit tests and local export).
std::vector<unsigned char> packZipStored(const ArchiveFiles& files);

} // namespace lite::workshop
