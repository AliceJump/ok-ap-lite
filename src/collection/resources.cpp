#include "resources.h"
#include <bcrypt.h>
#include <compressapi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cwchar>

namespace lite::collection {
namespace {
namespace fs = std::filesystem;
struct PackFile {
    unsigned id;
    const wchar_t* path;
    const char* hash;
    DWORD bytes;
    unsigned group;
};
#include "ocr_resources.inc"

struct File {
    HANDLE h = INVALID_HANDLE_VALUE;
    ~File() { close(); }
    void close() {
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
            h = INVALID_HANDLE_VALUE;
        }
    }
    File(const File&) = delete;
    explicit File(HANDLE value = INVALID_HANDLE_VALUE) : h(value) {}
};
class SystemLib {
public:
    explicit SystemLib(const wchar_t* name)
        : handle(LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {}
    ~SystemLib() {
        if (handle)
            FreeLibrary(handle);
    }
    template <class F> F get(const char* name) const {
        return handle ? reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(handle, name))) : nullptr;
    }

private:
    HMODULE handle{};
};
struct HashApi {
    SystemLib lib{L"bcrypt.dll"};
    decltype(&BCryptOpenAlgorithmProvider) open = lib.get<decltype(open)>("BCryptOpenAlgorithmProvider");
    decltype(&BCryptCloseAlgorithmProvider) close = lib.get<decltype(close)>("BCryptCloseAlgorithmProvider");
    decltype(&BCryptCreateHash) create = lib.get<decltype(create)>("BCryptCreateHash");
    decltype(&BCryptDestroyHash) destroy = lib.get<decltype(destroy)>("BCryptDestroyHash");
    decltype(&BCryptHashData) update = lib.get<decltype(update)>("BCryptHashData");
    decltype(&BCryptFinishHash) finish = lib.get<decltype(finish)>("BCryptFinishHash");
    BCRYPT_ALG_HANDLE algorithm{};
    HashApi() {
        if (open && close && create && destroy && update && finish)
            open(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    }
    ~HashApi() {
        if (algorithm)
            close(algorithm, 0);
    }
};
bool readAll(HANDLE f, void* out, DWORD len) {
    DWORD got{};
    return ReadFile(f, out, len, &got, nullptr) && got == len;
}
HANDLE verified(const fs::path& path, const PackFile& entry, const HashApi& api) {
    auto name = path.c_str();
    const auto attributes = GetFileAttributesW(name);
    if (!api.algorithm || attributes == INVALID_FILE_ATTRIBUTES ||
        (attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)))
        return INVALID_HANDLE_VALUE;
    File file(CreateFileW(name, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                          FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    LARGE_INTEGER size{};
    if (file.h == INVALID_HANDLE_VALUE || !GetFileSizeEx(file.h, &size) || size.QuadPart != entry.bytes)
        return INVALID_HANDLE_VALUE;
    BCRYPT_HASH_HANDLE hash{};
    if (api.create(api.algorithm, &hash, nullptr, 0, nullptr, 0, 0) < 0)
        return INVALID_HANDLE_VALUE;
    std::array<unsigned char, 32768> block;
    bool ok = true;
    for (DWORD left = entry.bytes; left && ok;) {
        const DWORD n = std::min(left, static_cast<DWORD>(block.size()));
        ok = readAll(file.h, block.data(), n) && api.update(hash, block.data(), n, 0) >= 0;
        left -= n;
    }
    std::array<unsigned char, 32> digest{};
    ok = ok && api.finish(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) >= 0;
    api.destroy(hash);
    constexpr char hex[] = "0123456789abcdef";
    for (std::size_t i = 0; i < digest.size() && ok; ++i)
        ok = hex[digest[i] >> 4] == entry.hash[2 * i] && hex[digest[i] & 15] == entry.hash[2 * i + 1];
    if (!ok)
        return INVALID_HANDLE_VALUE;
    const auto owned = file.h;
    file.h = INVALID_HANDLE_VALUE;
    return owned;
}
fs::path executable() {
    std::vector<wchar_t> name(512);
    for (;;) {
        const auto n = GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size()));
        if (!n)
            return {};
        if (n < name.size())
            return fs::path(name.begin(), name.begin() + n);
        name.resize(name.size() * 2);
    }
}
bool ordinaryDirectory(const fs::path& dir) {
    const auto a = GetFileAttributesW(dir.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) &&
           !(a & FILE_ATTRIBUTE_REPARSE_POINT);
}
bool makeDir(const fs::path& dir) {
    return (CreateDirectoryW(dir.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS) &&
           ordinaryDirectory(dir);
}
fs::path cacheDirectory() {
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
    if (!n)
        return {};
    std::wstring name(n, L'\0');
    const DWORD used = GetEnvironmentVariableW(L"LOCALAPPDATA", name.data(), n);
    if (!used || used >= n)
        return {};
    name.resize(used);
    fs::path dir = name;
    for (auto part : {L"ok-ap-lite", L"ocr", static_cast<const wchar_t*>(packId)}) {
        dir /= part;
        if (!makeDir(dir))
            return {};
    }
    return dir;
}

// LockResource gives the RVA without faulting the large payload into the
// process. Read the corresponding PE file range with a small reusable buffer.
bool openResource(const fs::path& exe, unsigned id, File& source, DWORD& remaining) {
    const auto module = GetModuleHandleW(nullptr);
    const auto res = FindResourceW(module, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
    if (!res)
        return false;
    remaining = SizeofResource(module, res);
    const auto* base = reinterpret_cast<const std::uint8_t*>(module);
    const auto* ptr = static_cast<const std::uint8_t*>(LockResource(LoadResource(module, res)));
    if (!ptr || ptr < base || remaining < 4)
        return false;
    const auto rva = static_cast<std::uint64_t>(ptr - base);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* pe = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const auto* section = IMAGE_FIRST_SECTION(pe);
    for (WORD i = 0; i < pe->FileHeader.NumberOfSections; ++i) {
        if (rva < section[i].VirtualAddress ||
            rva + remaining > std::uint64_t(section[i].VirtualAddress) + section[i].SizeOfRawData)
            continue;
        source.h = CreateFileW(exe.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                               OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (source.h == INVALID_HANDLE_VALUE)
            return false;
        LARGE_INTEGER offset{};
        offset.QuadPart = rva - section[i].VirtualAddress + section[i].PointerToRawData;
        if (!SetFilePointerEx(source.h, offset, nullptr, FILE_BEGIN))
            return false;
        std::array<char, 4> magic{};
        remaining -= 4;
        return readAll(source.h, magic.data(), 4) && magic == std::array<char, 4>{'O', 'A', 'P', '1'};
    }
    return false;
}
bool unpack(const fs::path& exe, const PackFile& entry, HANDLE destination) {
    File stream;
    DWORD remaining{};
    if (!openResource(exe, entry.id, stream, remaining))
        return false;
    SystemLib lib(L"cabinet.dll");
    const auto create = lib.get<decltype(&CreateDecompressor)>("CreateDecompressor");
    const auto unpack = lib.get<decltype(&Decompress)>("Decompress");
    const auto close = lib.get<decltype(&CloseDecompressor)>("CloseDecompressor");
    DECOMPRESSOR_HANDLE decoder{};
    if (!create || !unpack || !close || !create(COMPRESS_ALGORITHM_XPRESS_HUFF, nullptr, &decoder))
        return false;
    std::vector<unsigned char> encoded(256 * 1024), decoded(encoded.size());
    bool ok = true;
    DWORD total = 0;
    while (remaining && ok) {
        DWORD lengths[2]{};
        if (remaining < 8 || !readAll(stream.h, lengths, 8)) {
            ok = false;
            break;
        }
        remaining -= 8;
        const auto n = lengths[0], stored = lengths[1] & 0x7fffffffu;
        const bool raw = lengths[1] >> 31;
        if (!n || n > decoded.size() || total > entry.bytes || n > entry.bytes - total || !stored ||
            stored > remaining || stored > encoded.size() || (raw && stored != n) ||
            !readAll(stream.h, encoded.data(), stored)) {
            ok = false;
            break;
        }
        remaining -= stored;
        SIZE_T actual{};
        const auto* data = encoded.data();
        if (!raw) {
            if (!unpack(decoder, encoded.data(), stored, decoded.data(), n, &actual) || actual != n) {
                ok = false;
                break;
            }
            data = decoded.data();
        }
        DWORD written{};
        ok = WriteFile(destination, data, n, &written, nullptr) && written == n;
        total += n;
    }
    close(decoder);
    return ok && total == entry.bytes;
}
void closeFiles(std::vector<HANDLE>& pins) {
    for (auto h : pins)
        CloseHandle(h);
    pins.clear();
}
bool install(const fs::path& exe, const fs::path& target, const PackFile& file, const HashApi& api) {
    static std::atomic<unsigned> serial{};
    if (!makeDir(target.parent_path()))
        return false;
    const auto temporary = target.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
                           std::to_wstring(GetTickCount64()) + L"." + std::to_wstring(++serial) + L".tmp";
    File output(
        CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (output.h == INVALID_HANDLE_VALUE)
        return false;
    bool ok = unpack(exe, file, output.h);
    output.close();
    if (ok) {
        File check(verified(temporary, file, api));
        ok = check.h != INVALID_HANDLE_VALUE;
    }
    if (ok)
        ok = MoveFileExW(temporary.c_str(), target.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
    if (!ok)
        DeleteFileW(temporary.c_str());
    return ok;
}
bool acquire(std::vector<HANDLE>& pins, const fs::path& root, const fs::path& exe, unsigned group,
             bool allowInstall, const HashApi& hashes) {
    if (!ordinaryDirectory(root))
        return false;
    for (const auto& f : packFiles) {
        if (f.group != group && !(f.group == 0 && group != 1))
            continue;
        const auto path = root / fs::path(f.path);
        auto handle = ordinaryDirectory(path.parent_path()) ? verified(path, f, hashes) : INVALID_HANDLE_VALUE;
        if (handle == INVALID_HANDLE_VALUE && allowInstall) {
            install(exe, path, f, hashes);
            handle = verified(path, f, hashes); // A concurrent process may have installed the same bytes.
        }
        if (handle == INVALID_HANDLE_VALUE) {
            closeFiles(pins);
            return false;
        }
        pins.push_back(handle);
    }
    return !pins.empty();
}
} // namespace

Library::Library(const wchar_t* name, bool korean) {
    const auto exe = executable();
    if (exe.empty())
        return;
    const unsigned group = std::wcscmp(name, L"libpcre2-16-0.dll") == 0 ? 1u : (korean ? 2u : 3u);
    HashApi hashes;
    auto dir = exe.parent_path() / L"ocr";
    if (!acquire(files_, dir, exe, group, false, hashes)) {
        dir = cacheDirectory();
        if (dir.empty() || !acquire(files_, dir, exe, group, true, hashes))
            return;
    }
    directory_ = dir;
    handle_ = LoadLibraryExW((dir / name).c_str(), nullptr,
                             LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
}
Library::~Library() {
    if (handle_)
        FreeLibrary(handle_);
    closeFiles(files_);
}
} // namespace lite::collection
