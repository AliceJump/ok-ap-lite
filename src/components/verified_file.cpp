#include "verified_file.h"

#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <cstring>

namespace lite::components {
namespace {
struct Sha256 {
    HMODULE library = LoadLibraryExW(L"bcrypt.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    template <class F> F fn(const char* name) const {
        const auto raw = library ? GetProcAddress(library, name) : nullptr;
        F function{};
        static_assert(sizeof(function) == sizeof(raw));
        std::memcpy(&function, &raw, sizeof(function));
        return function;
    }
    decltype(&BCryptOpenAlgorithmProvider) open = fn<decltype(open)>("BCryptOpenAlgorithmProvider");
    decltype(&BCryptCloseAlgorithmProvider) close = fn<decltype(close)>("BCryptCloseAlgorithmProvider");
    decltype(&BCryptCreateHash) create = fn<decltype(create)>("BCryptCreateHash");
    decltype(&BCryptDestroyHash) destroy = fn<decltype(destroy)>("BCryptDestroyHash");
    decltype(&BCryptHashData) update = fn<decltype(update)>("BCryptHashData");
    decltype(&BCryptFinishHash) finish = fn<decltype(finish)>("BCryptFinishHash");
    BCRYPT_ALG_HANDLE algorithm{};
    BCRYPT_HASH_HANDLE hash{};
    bool begin() {
        return open && close && create && destroy && update && finish &&
               open(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
               create(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
    }
    ~Sha256() {
        if (hash) destroy(hash);
        if (algorithm) close(algorithm, 0);
        if (library) FreeLibrary(library);
    }
};
int nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
} // namespace
bool verifyHandle(HANDLE file, std::uint64_t expectedBytes, std::string_view digest) {
    if (!file || file == INVALID_HANDLE_VALUE || GetFileType(file) != FILE_TYPE_DISK || digest.size() != 64)
        return false;
    BY_HANDLE_FILE_INFORMATION info{};
    LARGE_INTEGER size{};
    if (!GetFileInformationByHandle(file, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) ||
        !GetFileSizeEx(file, &size) || size.QuadPart < 0 ||
        static_cast<std::uint64_t>(size.QuadPart) != expectedBytes)
        return false;
    std::array<BYTE, 32> expected{};
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const int a = nibble(digest[i * 2]), b = nibble(digest[i * 2 + 1]);
        if (a < 0 || b < 0) return false;
        expected[i] = static_cast<BYTE>((a << 4) | b);
    }
    LARGE_INTEGER zero{};
    if (!SetFilePointerEx(file, zero, nullptr, FILE_BEGIN)) return false;
    Sha256 sha;
    if (!sha.begin()) return false;
    std::array<BYTE, 32 * 1024> buffer{};
    std::uint64_t readBytes = 0;
    bool ok = true;
    while (readBytes < expectedBytes) {
        const DWORD want = static_cast<DWORD>(std::min<std::uint64_t>(buffer.size(), expectedBytes - readBytes));
        DWORD got{};
        if (!ReadFile(file, buffer.data(), want, &got, nullptr) || !got ||
            sha.update(sha.hash, buffer.data(), got, 0) < 0) {
            ok = false;
            break;
        }
        readBytes += got;
    }
    std::array<BYTE, 32> actual{};
    ok = ok && sha.finish(sha.hash, actual.data(), static_cast<ULONG>(actual.size()), 0) >= 0 && actual == expected;
    return SetFilePointerEx(file, zero, nullptr, FILE_BEGIN) && ok;
}
HANDLE openVerifiedFile(const std::filesystem::path& path, std::uint64_t expectedBytes, std::string_view digest) {
    if (path.empty()) return INVALID_HANDLE_VALUE;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return file;
    if (verifyHandle(file, expectedBytes, digest)) return file;
    CloseHandle(file);
    return INVALID_HANDLE_VALUE;
}
} // namespace lite::components
