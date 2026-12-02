#include "logs.h"
#include "deflate.h"
#include "daily/json.h"
#include "local_files.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <io.h>
#include <array>
#include <cstring>
#include <map>
#include <memory>
#include <stdexcept>
#include <vector>

namespace lite::diagnostics {
namespace {
namespace fs = std::filesystem;
using u64 = std::uint64_t;
using u32 = std::uint32_t;
constexpr u64 limit32 = 0xffffffffull;
template <class T> T api(HMODULE lib, const char* name) {
    auto ptr = lib ? GetProcAddress(lib, name) : nullptr;
    T fn{};
    static_assert(sizeof(fn) == sizeof(ptr));
    std::memcpy(&fn, &ptr, sizeof(fn));
    return fn;
}
struct Crypto {
    HMODULE lib = LoadLibraryExW(L"bcrypt.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    decltype(&BCryptOpenAlgorithmProvider) open = api<decltype(open)>(lib, "BCryptOpenAlgorithmProvider");
    decltype(&BCryptCloseAlgorithmProvider) close = api<decltype(close)>(lib, "BCryptCloseAlgorithmProvider");
    decltype(&BCryptCreateHash) create = api<decltype(create)>(lib, "BCryptCreateHash");
    decltype(&BCryptHashData) feed = api<decltype(feed)>(lib, "BCryptHashData");
    decltype(&BCryptFinishHash) finish = api<decltype(finish)>(lib, "BCryptFinishHash");
    decltype(&BCryptDestroyHash) destroy = api<decltype(destroy)>(lib, "BCryptDestroyHash");
    BCRYPT_ALG_HANDLE algorithm{};
    Crypto() {
        if (open && close && create && feed && finish && destroy)
            open(&algorithm, BCRYPT_MD5_ALGORITHM, nullptr, 0);
    }
    ~Crypto() {
        if (algorithm)
            close(algorithm, 0);
        if (lib)
            FreeLibrary(lib);
    }
};
struct Md5 {
    Crypto& api;
    BCRYPT_HASH_HANDLE state{};
    Md5(Crypto& a, bool enabled) : api(a) {
        if (enabled && a.algorithm)
            a.create(a.algorithm, &state, nullptr, 0, nullptr, 0, 0);
    }
    ~Md5() {
        if (state)
            api.destroy(state);
    }
    void write(unsigned char* p, DWORD n) {
        if (state && api.feed(state, p, n, 0) < 0) {
            api.destroy(state);
            state = nullptr;
        }
    }
    std::string end() const {
        unsigned char digest[16]{};
        if (!state || api.finish(state, digest, 16, 0) < 0)
            return {};
        constexpr char alphabet[] = "0123456789abcdef";
        std::string out;
        for (auto v : digest) {
            out += alphabet[v >> 4];
            out += alphabet[v & 15];
        }
        return out;
    }
};
void demand(bool value) {
    if (!value)
        throw std::runtime_error("archive I/O failed");
}
constexpr auto crcTable = [] {
    std::array<u32, 256> a{};
    for (unsigned i = 0; i < 256; ++i) {
        u32 c = i;
        for (int k = 0; k < 8; ++k)
            c = (c >> 1) ^ ((c & 1) ? 0xedb88320u : 0u);
        a[i] = c;
    }
    return a;
}();
struct Handle {
    HANDLE h = INVALID_HANDLE_VALUE;
    ~Handle() {
        if (h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
    }
};
struct File {
    FILE* p{};
    explicit File(const fs::path& path) {
        p = _wfopen(path.c_str(), L"w+b");
        demand(p != nullptr);
    }
    ~File() {
        if (p)
            std::fclose(p);
    }
    void write(const void* v, size_t n) { demand(!n || std::fwrite(v, 1, n, p) == n); }
    void read(void* v, size_t n) { demand(!n || std::fread(v, 1, n, p) == n); }
    void num(u64 v, int bytes) {
        unsigned char tmp[8];
        for (int i = 0; i < bytes; ++i) {
            tmp[i] = static_cast<unsigned char>(v);
            v >>= 8;
        }
        write(tmp, bytes);
    }
    u64 tell() const {
        const auto off = _ftelli64(p);
        demand(off >= 0);
        return static_cast<u64>(off);
    }
    void seek(u64 off) { demand(_fseeki64(p, static_cast<__int64>(off), SEEK_SET) == 0); }
    void truncate(u64 off) {
        demand(std::fflush(p) == 0 && _chsize_s(_fileno(p), off) == 0);
        seek(off);
    }
    void close() {
        if (p) {
            const bool flushed = std::fflush(p) == 0 && _commit(_fileno(p)) == 0;
            const int status = std::fclose(p);
            p = nullptr;
            demand(flushed && status == 0);
        }
    }
};
struct Item {
    std::string name;
    u64 offset{}, data{}, raw{}, size{};
    u32 crc{};
    WORD time{}, date{};
    bool large{}, compress{};
};
void local(File& f, const Item& e) {
    const auto zip64 = e.large;
    f.num(0x04034b50, 4);
    f.num(zip64 ? 45 : 20, 2);
    f.num(0x800, 2);
    f.num(e.compress ? 8 : 0, 2);
    f.num(e.time, 2);
    f.num(e.date, 2);
    f.num(e.crc, 4);
    f.num(zip64 ? limit32 : e.size, 4);
    f.num(zip64 ? limit32 : e.raw, 4);
    f.num(e.name.size(), 2);
    f.num(zip64 ? 20 : 0, 2);
    f.write(e.name.data(), e.name.size());
    if (zip64) {
        f.num(1, 2);
        f.num(16, 2);
        f.num(e.raw, 8);
        f.num(e.size, 8);
    }
}
void central(File& f, const Item& e) {
    const bool offsets = e.offset >= limit32;
    const int extra = (e.large ? 16 : 0) + (offsets ? 8 : 0);
    f.num(0x02014b50, 4);
    f.num(extra ? 45 : 20, 2);
    f.num(extra ? 45 : 20, 2);
    f.num(0x800, 2);
    f.num(e.compress ? 8 : 0, 2);
    f.num(e.time, 2);
    f.num(e.date, 2);
    f.num(e.crc, 4);
    f.num(e.large ? limit32 : e.size, 4);
    f.num(e.large ? limit32 : e.raw, 4);
    f.num(e.name.size(), 2);
    f.num(extra ? extra + 4 : 0, 2);
    f.num(0, 2);
    f.num(0, 2);
    f.num(0, 2);
    f.num(0, 4);
    f.num(offsets ? limit32 : e.offset, 4);
    f.write(e.name.data(), e.name.size());
    if (extra) {
        f.num(1, 2);
        f.num(extra, 2);
        if (e.large) {
            f.num(e.raw, 8);
            f.num(e.size, 8);
        }
        if (offsets)
            f.num(e.offset, 8);
    }
}
void closeZip(File& out, const std::vector<Item>& entries) {
    const auto start = out.tell();
    for (const auto& e : entries)
        central(out, e);
    const auto end = out.tell(), size = end - start;
    const u64 n = entries.size();
    const bool large = n >= 65535 || start >= limit32 || size >= limit32 ||
                       std::any_of(entries.begin(), entries.end(), [](auto& e) { return e.large; });
    if (large) {
        out.num(0x06064b50, 4);
        out.num(44, 8);
        out.num(45, 2);
        out.num(45, 2);
        out.num(0, 4);
        out.num(0, 4);
        out.num(n, 8);
        out.num(n, 8);
        out.num(size, 8);
        out.num(start, 8);
        out.num(0x07064b50, 4);
        out.num(0, 4);
        out.num(end, 8);
        out.num(1, 4);
    }
    out.num(0x06054b50, 4);
    out.num(0, 2);
    out.num(0, 2);
    out.num(std::min<u64>(65535, n), 2);
    out.num(std::min<u64>(65535, n), 2);
    out.num(std::min(limit32, size), 4);
    out.num(std::min(limit32, start), 4);
    out.num(0, 2);
}
bool sameBytes(File& out, const Item& a, const Item& b) {
    if (a.raw != b.raw || a.crc != b.crc)
        return false;
    const auto end = out.tell();
    std::array<unsigned char, 16384> one{}, two{};
    bool equal = true;
    for (u64 used = 0; used < a.raw && equal;) {
        const auto n = static_cast<size_t>(std::min<u64>(a.raw - used, one.size()));
        out.seek(a.data + used);
        out.read(one.data(), n);
        out.seek(b.data + used);
        out.read(two.data(), n);
        equal = std::memcmp(one.data(), two.data(), n) == 0;
        used += n;
    }
    out.seek(end);
    return equal;
}
bool picture(const fs::path& p) {
    const auto ext = p.extension().wstring();
    for (auto s : {L".png", L".jpg", L".jpeg", L".webp", L".gif", L".bmp", L".tif", L".tiff"})
        if (_wcsicmp(ext.c_str(), s) == 0)
            return true;
    return false;
}
std::vector<fs::path> inputs(const fs::path& root, const fs::path& dest) {
    std::vector<fs::path> results;
    for (auto child : {L"logs", L"screenshots"}) {
        const auto folder = root / child;
        const DWORD attrs = GetFileAttributesW(folder.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            const auto err = GetLastError();
            if (err == ERROR_PATH_NOT_FOUND || err == ERROR_FILE_NOT_FOUND)
                continue;
            demand(false);
        }
        if (!(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
            continue;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(folder, ec), last; !ec && it != last; it.increment(ec)) {
            const auto& path = it->path();
            const DWORD a = GetFileAttributesW(path.c_str());
            demand(a != INVALID_FILE_ATTRIBUTES);
            if (a & FILE_ATTRIBUTE_REPARSE_POINT) {
                it.disable_recursion_pending();
                continue;
            }
            if (!(a & FILE_ATTRIBUTE_DIRECTORY) && _wcsicmp(path.c_str(), dest.c_str()) != 0)
                results.push_back(path.lexically_relative(root));
        }
        demand(!ec);
    }
    std::sort(results.begin(), results.end());
    return results;
}
struct Archive {
    std::vector<Item> entries;
    File out;
    Crypto crypto;
    std::map<std::string, std::vector<std::size_t>> images;
    daily::json::Value duplicates = daily::json::Value::array();
    explicit Archive(const fs::path& p) : out(p) {}
    template <class Read> std::string store(Item& item, u64 expected, bool image, Read read) {
        demand(item.name.size() <= 65535);
        item.large = expected >= limit32 || (item.compress && expected >= limit32 * 8 / 9 - 64);
        item.offset = out.tell();
        local(out, item);
        item.data = out.tell();
        Md5 hasher(crypto, image);
        std::unique_ptr<Deflate> deflater;
        if (item.compress)
            deflater = std::make_unique<Deflate>(out.p);
        std::array<unsigned char, 65536> buffer;
        u32 crc = 0xffffffff;
        while (item.raw < expected) {
            const auto want = static_cast<DWORD>(std::min<u64>(expected - item.raw, buffer.size()));
            const auto count = read(buffer.data(), want);
            demand(count > 0 && count <= want);
            for (DWORD i = 0; i < count; ++i)
                crc = crcTable[(crc ^ buffer[i]) & 255] ^ (crc >> 8);
            hasher.write(buffer.data(), count);
            if (deflater)
                deflater->block(buffer.data(), static_cast<int>(count));
            else
                out.write(buffer.data(), count);
            item.raw += count;
        }
        if (deflater)
            deflater->finish();
        item.crc = crc ^ 0xffffffff;
        const auto finish = out.tell();
        item.size = finish - item.data;
        demand(item.large || (item.raw < limit32 && item.size < limit32));
        out.seek(item.offset);
        local(out, item);
        out.seek(finish);
        return hasher.end();
    }
    void add(const fs::path& root, const fs::path& relative) {
        const auto path = root / relative;
        Handle src;
        src.h =
            CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        demand(src.h != INVALID_HANDLE_VALUE);
        BY_HANDLE_FILE_INFORMATION info{};
        demand(GetFileInformationByHandle(src.h, &info) &&
               !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT));
        const auto expected = (u64(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
        const bool image = picture(relative);
        Item item;
        item.name = files::utf8(relative.generic_wstring());
        item.compress = !image;
        FILETIME localTime{};
        if (FileTimeToLocalFileTime(&info.ftLastWriteTime, &localTime))
            FileTimeToDosDateTime(&localTime, &item.date, &item.time);
        const auto digest = store(item, expected, image, [&](unsigned char* dest, DWORD size) {
            DWORD n = 0;
            demand(ReadFile(src.h, dest, size, &n, nullptr));
            return n;
        });
        if (image && !digest.empty()) {
            auto& kept = images[digest];
            for (auto index : kept)
                if (sameBytes(out, entries[index], item)) {
                    using daily::json::Value;
                    auto row = Value::object();
                    row.members[L"hash"] = Value::text(files::fromUtf8(digest));
                    row.members[L"kept"] = Value::text(files::fromUtf8(entries[index].name));
                    row.members[L"duplicate"] = Value::text(files::fromUtf8(item.name));
                    duplicates.values.push_back(std::move(row));
                    out.truncate(item.offset);
                    return;
                }
            kept.push_back(entries.size());
        }
        entries.push_back(std::move(item));
    }
    void manifest() {
        using daily::json::Value;
        auto meta = Value::object();
        Value format;
        format.type = Value::Type::number;
        format.scalar = L"1";
        meta.members[L"format"] = format;
        SYSTEMTIME t{};
        GetLocalTime(&t);
        wchar_t date[40]{};
        std::swprintf(date, 40, L"%04u-%02u-%02uT%02u:%02u:%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
                      t.wSecond);
        meta.members[L"generated_at"] = Value::text(date);
        meta.members[L"note"] =
            Value::text(L"使用 scripts/restore_log_screenshots.py 可恢复重复图片并按侧车重绘检测框。");
        meta.members[L"duplicates"] = std::move(duplicates);
        const auto text = files::utf8(daily::json::stringify(meta));
        Item item;
        item.name = "screenshots_dedup_info.json";
        item.compress = true;
        FILETIME utc{}, localTime{};
        GetSystemTimeAsFileTime(&utc);
        if (FileTimeToLocalFileTime(&utc, &localTime))
            FileTimeToDosDateTime(&localTime, &item.date, &item.time);
        size_t pos = 0;
        store(item, text.size(), false, [&](unsigned char* dest, DWORD n) {
            std::memcpy(dest, text.data() + pos, n);
            pos += n;
            return n;
        });
        entries.push_back(std::move(item));
    }
};
} // namespace
std::filesystem::path defaultLogArchive() {
    constexpr GUID downloads = {0x374de290, 0x123f, 0x4565, {0x91, 0x64, 0x39, 0xc4, 0x92, 0x5e, 0x46, 0x7b}};
    HMODULE shell = LoadLibraryExW(L"shell32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE ole = LoadLibraryExW(L"ole32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto known = api<HRESULT(WINAPI*)(REFGUID, DWORD, HANDLE, PWSTR*)>(shell, "SHGetKnownFolderPath");
    auto release = api<void(WINAPI*)(LPVOID)>(ole, "CoTaskMemFree");
    PWSTR value = nullptr;
    std::filesystem::path folder;
    if (known && release && SUCCEEDED(known(downloads, 0, nullptr, &value)) && value)
        folder = value;
    if (value && release)
        release(value);
    if (ole)
        FreeLibrary(ole);
    if (shell)
        FreeLibrary(shell);
    if (folder.empty()) {
        folder = files::dataRoot();
        if (folder.empty())
            return {};
        folder /= L"exports";
    }
    return folder / L"ok-ap-lite-log.zip";
}
ExportResult exportLogs(const fs::path& dataRoot, const fs::path& destination) {
    ExportResult result;
    fs::path temp;
    try {
        demand(!dataRoot.empty() && !destination.empty() && !destination.filename().empty());
        const auto root = fs::absolute(dataRoot).lexically_normal(),
                   dest = fs::absolute(destination).lexically_normal();
        std::error_code ec;
        const auto paths = inputs(root, dest);
        fs::create_directories(dest.parent_path(), ec);
        demand(!ec);
        auto id = files::uniqueId();
        demand(!id.empty());
        temp = dest.parent_path() / (id + ".zip.tmp");
        Archive zip(temp);
        for (auto& path : paths)
            zip.add(root, path);
        result.files = paths.size();
        result.duplicateImages = zip.duplicates.values.size();
        zip.manifest();
        closeZip(zip.out, zip.entries);
        result.bytes = zip.out.tell();
        zip.out.close();
        demand(MoveFileExW(temp.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH));
        result.ok = true;
    } catch (const std::exception&) {
        result.error = L"无法导出诊断日志，请检查来源文件和目标目录。";
    }
    if (!temp.empty()) {
        std::error_code ignored;
        fs::remove(temp, ignored);
    }
    return result;
}
} // namespace lite::diagnostics
