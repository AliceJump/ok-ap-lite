#include "components/verified_file.h"
#include <array>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string>

namespace {
using namespace lite::components;
namespace fs = std::filesystem;
constexpr std::string_view abc = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
constexpr std::string_view empty = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
void check(bool ok, const char* why) {
    if (!ok) throw std::runtime_error(why);
}
void test() {
    const auto temp = fs::temp_directory_path() / (L"OkApFilePin-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                                   std::to_wstring(GetTickCount64()));
    check(fs::create_directory(temp), "private verification directory");
    const auto file = temp / L"sample.bin", link = temp / L"alias.bin";
    HANDLE writable = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD n{};
    check(writable != INVALID_HANDLE_VALUE && WriteFile(writable, "abc", 3, &n, nullptr) && n == 3, "sample write");
    check(verifyHandle(writable, 3, abc), "verification did not start at byte zero");
    char c{};
    check(ReadFile(writable, &c, 1, &n, nullptr) && n == 1 && c == 'a', "verified file was not rewound");
    check(!verifyHandle(writable, 2, abc) && !verifyHandle(writable, 3, std::string(64, 'x')),
          "invalid size or digest");
    CloseHandle(writable);
    HANDLE locked = openVerifiedFile(file, 3, abc);
    check(locked != INVALID_HANDLE_VALUE, "valid file not pinned");
    HANDLE writer = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    check(writer == INVALID_HANDLE_VALUE && !DeleteFileW(file.c_str()),
          "verified file could be changed while pinned");
    CloseHandle(locked);
    if (CreateSymbolicLinkW(link.c_str(), file.c_str(), 2) || CreateSymbolicLinkW(link.c_str(), file.c_str(), 0)) {
        check(openVerifiedFile(link, 3, abc) == INVALID_HANDLE_VALUE, "reparse-point file accepted");
        DeleteFileW(link.c_str());
    }
    std::ofstream(file, std::ios::binary | std::ios::trunc) << "xyz";
    check(openVerifiedFile(file, 3, abc) == INVALID_HANDLE_VALUE, "same-sized replacement accepted");
    check(openVerifiedFile(temp, 0, empty) == INVALID_HANDLE_VALUE, "directory accepted as bytes");
    std::ofstream(file, std::ios::binary | std::ios::trunc).close();
    locked = openVerifiedFile(file, 0, empty);
    check(locked != INVALID_HANDLE_VALUE, "empty SHA256");
    CloseHandle(locked);
    check(DeleteFileW(file.c_str()) && RemoveDirectoryW(temp.c_str()), "pins leaked after close");
}
} // namespace
int main() {
    try {
        test();
        std::puts("Digest, pinned file identity, seek reset and replacement checks passed.");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Verified file: %s\n", e.what());
        return 1;
    }
    return 0;
}
