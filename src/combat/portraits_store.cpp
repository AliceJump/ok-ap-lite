#include "characters.h"
#include "image_util.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>

namespace lite::combat {
namespace {
namespace fs = std::filesystem;
std::mutex libraryMutex;
template <class T> T function(HMODULE m, const char* name) {
    FARPROC address = m ? GetProcAddress(m, name) : nullptr;
    T fn{};
    static_assert(sizeof(fn) == sizeof(address));
    std::memcpy(&fn, &address, sizeof(fn));
    return fn;
}
std::string uuid() {
    HMODULE lib = LoadLibraryExW(L"ole32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto create = function<HRESULT(WINAPI*)(GUID*)>(lib, "CoCreateGuid");
    GUID id{};
    const bool good = create && SUCCEEDED(create(&id));
    if (lib)
        FreeLibrary(lib);
    if (!good)
        return {};
    char out[37];
    std::snprintf(out, sizeof(out), "%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x", id.Data1, id.Data2,
                  id.Data3, id.Data4[0], id.Data4[1], id.Data4[2], id.Data4[3], id.Data4[4], id.Data4[5],
                  id.Data4[6], id.Data4[7]);
    return out;
}
bool validId(const std::string& id) {
    if (id.size() != 36)
        return false;
    for (size_t i = 0; i < id.size(); ++i) {
        const char ch = id[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (ch != '-')
                return false;
        } else if (!(ch >= '0' && ch <= '9') && !(ch >= 'a' && ch <= 'f'))
            return false;
    }
    return true;
}
using namespace Gdiplus;
using namespace Gdiplus::DllExports;
class Png {
    HMODULE mod_ = LoadLibraryExW(L"gdiplus.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    ULONG_PTR token_{};
    decltype(&GdiplusStartup) start_ = function<decltype(start_)>(mod_, "GdiplusStartup");
    decltype(&GdiplusShutdown) stop_ = function<decltype(stop_)>(mod_, "GdiplusShutdown");
    decltype(&GdipCreateBitmapFromFile) load_ = function<decltype(load_)>(mod_, "GdipCreateBitmapFromFile");
    decltype(&GdipGetImageWidth) width_ = function<decltype(width_)>(mod_, "GdipGetImageWidth");
    decltype(&GdipGetImageHeight) height_ = function<decltype(height_)>(mod_, "GdipGetImageHeight");
    decltype(&GdipBitmapLockBits) lock_ = function<decltype(lock_)>(mod_, "GdipBitmapLockBits");
    decltype(&GdipBitmapUnlockBits) unlock_ = function<decltype(unlock_)>(mod_, "GdipBitmapUnlockBits");
    decltype(&GdipCreateBitmapFromScan0) make_ = function<decltype(make_)>(mod_, "GdipCreateBitmapFromScan0");
    decltype(&GdipSaveImageToFile) write_ = function<decltype(write_)>(mod_, "GdipSaveImageToFile");
    decltype(&GdipDisposeImage) free_ = function<decltype(free_)>(mod_, "GdipDisposeImage");

  public:
    Png() {
        GdiplusStartupInput options;
        if (start_ && stop_ && load_ && width_ && height_ && lock_ && unlock_ && make_ && write_ && free_)
            start_(&token_, &options, nullptr);
    }
    ~Png() {
        if (token_)
            stop_(token_);
        if (mod_)
            FreeLibrary(mod_);
    }
    std::optional<Portrait> load(const fs::path& path) const {
        GpBitmap* bmp = nullptr;
        if (!token_ || load_(path.c_str(), &bmp) != Ok)
            return {};
        UINT width = 0, height = 0;
        BitmapData data{};
        std::optional<Portrait> result;
        if (width_(bmp, &width) == Ok && height_(bmp, &height) == Ok && width && height &&
            lock_(bmp, nullptr, ImageLockModeRead, PixelFormat32bppARGB, &data) == Ok) {
            auto& out = result.emplace();
            for (int y = 0; y < 56; ++y)
                for (int x = 0; x < 56; ++x) {
                    // Upstream normally writes exactly 56x56. Area-resample imports.
                    const double x0 = double(x) * width / 56, x1 = double(x + 1) * width / 56,
                                 y0 = double(y) * height / 56, y1 = double(y + 1) * height / 56;
                    double R = 0, G = 0, B = 0;
                    for (unsigned j = static_cast<unsigned>(y0); j < static_cast<unsigned>(std::ceil(y1)); ++j) {
                        const auto row = reinterpret_cast<const unsigned*>(
                            static_cast<const BYTE*>(data.Scan0) + j * static_cast<std::ptrdiff_t>(data.Stride));
                        for (unsigned i = static_cast<unsigned>(x0); i < static_cast<unsigned>(std::ceil(x1));
                             ++i) {
                            const double weight = (std::min(x1, i + 1.) - std::max(x0, double(i))) *
                                                  (std::min(y1, j + 1.) - std::max(y0, double(j)));
                            R += weight * image::r(row[i]);
                            G += weight * image::g(row[i]);
                            B += weight * image::b(row[i]);
                        }
                    }
                    const double area = (x1 - x0) * (y1 - y0);
                    out.pixels[y * 56 + x] = 0xff000000u | (image::nearest(R / area) << 16) |
                                             (image::nearest(G / area) << 8) | image::nearest(B / area);
                }
            unlock_(bmp, &data);
        }
        free_(bmp);
        return result;
    }
    bool write(const fs::path& path, Portrait& value) const {
        GpBitmap* bmp = nullptr;
        if (!token_ ||
            make_(56, 56, 56 * 4, PixelFormat32bppARGB, reinterpret_cast<BYTE*>(value.pixels.data()), &bmp) != Ok)
            return false;
        constexpr CLSID encoder = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0, 0, 0xf8, 0x1e, 0xf3, 0x2e}};
        const bool good = write_(bmp, path.c_str(), &encoder, nullptr) == Ok;
        free_(bmp);
        return good;
    }
};
// The upstream index is a single JSON object mapping canonical UUIDs to
// stable class names. Preserve unrecognized names when other entries change.
struct IndexReader {
    const std::string& buf;
    size_t at = 0;
    void space() {
        while (at < buf.size() && (buf[at] == ' ' || buf[at] == '\t' || buf[at] == '\r' || buf[at] == '\n'))
            ++at;
    }
    bool take(char ch) {
        space();
        if (at >= buf.size() || buf[at] != ch)
            return false;
        ++at;
        return true;
    }
    bool hex(unsigned& code) {
        code = 0;
        for (int i = 0; i < 4; ++i) {
            if (at >= buf.size())
                return false;
            const char ch = buf[at++];
            const int n = ch >= '0' && ch <= '9'   ? ch - '0'
                          : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10
                          : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10
                                                   : -1;
            if (n < 0)
                return false;
            code = (code << 4) | n;
        }
        return true;
    }
    bool string(std::string& out) {
        if (!take('"'))
            return false;
        while (at < buf.size()) {
            const auto ch = static_cast<unsigned char>(buf[at++]);
            if (ch == '"')
                return true;
            if (ch < 32)
                return false;
            if (ch != '\\') {
                out += static_cast<char>(ch);
                continue;
            }
            if (at >= buf.size())
                return false;
            const char esc = buf[at++];
            if (esc == '"' || esc == '\\' || esc == '/') {
                out += esc;
                continue;
            }
            const char* keys = "bfnrt";
            const char* k = std::strchr(keys, esc);
            if (k) {
                out += "\b\f\n\r\t"[k - keys];
                continue;
            }
            unsigned u = 0;
            if (esc != 'u' || !hex(u))
                return false;
            if (u >= 0xd800 && u <= 0xdbff) {
                unsigned low = 0;
                if (buf.compare(at, 2, "\\u") != 0)
                    return false;
                at += 2;
                if (!hex(low) || low < 0xdc00 || low > 0xdfff)
                    return false;
                u = 0x10000 + ((u - 0xd800) << 10) + (low - 0xdc00);
            }
            if (u >= 0xdc00 && u <= 0xdfff)
                return false;
            if (u <= 0x7f)
                out += static_cast<char>(u);
            else {
                int count = u <= 0x7ff ? 2 : u <= 0xffff ? 3 : 4;
                out += static_cast<char>((count == 2   ? 0xc0
                                          : count == 3 ? 0xe0
                                                       : 0xf0) |
                                         (u >> (6 * (count - 1))));
                while (--count)
                    out += static_cast<char>(0x80 | ((u >> (6 * (count - 1))) & 63));
            }
        }
        return false;
    }
    bool parse(std::vector<Template>& values) {
        if (!take('{'))
            return false;
        if (!take('}'))
            for (;;) {
                std::string id, name;
                if (!string(id) || !validId(id) || !take(':'))
                    return false;
                space();
                if (buf.compare(at, 4, "null") == 0)
                    at += 4;
                else if (!string(name) || name.empty())
                    return false;
                if (name.empty() || name == "unknown" || name == "BaseChara")
                    name = "BaseChar";
                auto existing = std::find_if(values.begin(), values.end(), [&](auto& t) { return t.id == id; });
                if (existing == values.end())
                    values.push_back({id, name, {}});
                else
                    existing->binding = name;
                if (take('}'))
                    break;
                if (!take(','))
                    return false;
            }
        space();
        return at == buf.size();
    }
};
std::string quote(const std::string& s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
        } else if (c < 32) {
            char hex[7];
            std::snprintf(hex, sizeof(hex), "\\u%04x", static_cast<unsigned>(c));
            out += hex;
        } else
            out += static_cast<char>(c);
    }
    return out + '"';
}
std::optional<Portrait> readPortrait(Reader& reader, int i) {
    const auto tile = image::crop(reader, {1768, 215 + 85 * i, 56, 56});
    if (!tile)
        return {};
    Portrait p;
    for (int y = 0; y < 56; ++y)
        for (int x = 0; x < 56; ++x)
            p.pixels[y * 56 + x] = tile(x, y) | 0xff000000u;
    return p;
}
} // namespace
std::filesystem::path defaultCharacterDirectory() {
    const DWORD size = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
    if (!size)
        return {};
    std::wstring path(size, L'\0');
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", path.data(), size);
    if (!n || n >= size)
        return {};
    path.resize(n);
    return fs::path(path) / L"ok-ap-lite" / L"char";
}
CharacterLibrary::CharacterLibrary(std::filesystem::path folder) : directory_(std::move(folder)) {}
void CharacterLibrary::unload() {
    std::vector<Template>().swap(entries_);
    recent_.reset();
    loaded_ = false;
}
bool CharacterLibrary::reload() {
    if (directory_.empty())
        return false;
    const auto file = directory_ / L"bindings.json";
    std::error_code ec;
    if (!fs::exists(file, ec)) {
        if (ec)
            return false;
        entries_.clear();
        loaded_ = true;
        return true;
    }
    std::ifstream f(file, std::ios::binary);
    if (!f)
        return false;
    const std::string json{std::istreambuf_iterator<char>(f), {}};
    std::vector<Template> items;
    if (!IndexReader{json}.parse(items))
        return false;
    if (!items.empty()) {
        Png png;
        for (auto& t : items)
            t.image = png.load(directory_ / (t.id + ".png"));
    }
    entries_ = std::move(items);
    loaded_ = true;
    return true;
}
bool CharacterLibrary::saveIndex(const std::vector<Template>& items) {
    std::error_code ec;
    fs::create_directories(directory_, ec);
    if (ec)
        return false;
    const auto key = uuid();
    if (key.empty())
        return false;
    const auto tmp = directory_ / (key + ".tmp");
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out << "{\n";
    for (size_t i = 0; i < items.size(); ++i) {
        const auto& t = items[i];
        out << "  " << quote(t.id) << ": " << quote(t.binding) << (i + 1 == items.size() ? "\n" : ",\n");
    }
    out << "}\n";
    out.close();
    if (out && MoveFileExW(tmp.c_str(), (directory_ / L"bindings.json").c_str(),
                           MOVEFILE_WRITE_THROUGH | MOVEFILE_REPLACE_EXISTING))
        return true;
    fs::remove(tmp, ec);
    return false;
}
Team CharacterLibrary::observe(Reader& reader) {
    Team team{};
    if (!loaded_ && !reload())
        return team;
    const auto badges = badgeContrasts(reader);
    auto recent = std::make_unique<RecentTeam>();
    for (int i = 0; i < 3; ++i)
        if (auto p = readPortrait(reader, i)) {
            team[i] = match(*p);
            if (badges[i] || team[i].index >= 0)
                (*recent)[i].image = std::move(p);
            if (team[i].index >= 0) {
                (*recent)[i].id = entries_[team[i].index].id;
                (*recent)[i].similarity = team[i].similarity;
            }
        }
    recent_ = std::move(recent);
    return team;
}
bool CharacterLibrary::capture(Reader& reader, Team& team) {
    std::lock_guard<std::mutex> lock(libraryMutex);
    if (!reload())
        return false;
    std::error_code ec;
    fs::create_directories(directory_, ec);
    if (ec)
        return false;
    const auto badges = badgeContrasts(reader);
    Team observed{};
    std::vector<Template> pending;
    auto recent = std::make_unique<RecentTeam>();
    for (int i = 0; i < 3; ++i) {
        auto p = readPortrait(reader, i);
        if (!p)
            continue;
        observed[i] = match(*p);
        if (badges[i] || observed[i].index >= 0)
            (*recent)[i].image = *p;
        if ((badges[i] || observed[i].index >= 0) && observed[i].similarity < .98) {
            const auto key = uuid();
            if (key.empty())
                return false;
            const char* name = characters[static_cast<size_t>(observed[i].character)].name;
            pending.push_back({key, name, std::move(p)});
            observed[i].index = static_cast<int>(entries_.size() + pending.size() - 1);
            if (!observed[i].similarity)
                observed[i].similarity = 1.;
        }
    }
    if (!pending.empty()) {
        const auto original = entries_.size();
        Png png;
        bool ok = true;
        for (auto& t : pending) {
            const auto path = directory_ / (t.id + ".png");
            if (fs::exists(path, ec) || ec || !png.write(path, *t.image)) {
                ok = false;
                break;
            }
            entries_.push_back(std::move(t));
        }
        if (!ok || !saveIndex(entries_)) {
            for (size_t i = original; i < entries_.size(); ++i)
                fs::remove(directory_ / (entries_[i].id + ".png"), ec);
            entries_.resize(original);
            return false;
        }
    }
    for (int i = 0; i < 3; ++i)
        if (observed[i].index >= 0) {
            (*recent)[i].id = entries_[observed[i].index].id;
            (*recent)[i].similarity = observed[i].similarity;
        }
    recent_ = std::move(recent);
    team = observed;
    return true;
}
bool CharacterLibrary::bind(const std::string& id, Character c) {
    const auto key = id;
    std::lock_guard<std::mutex> lock(libraryMutex);
    if (static_cast<size_t>(c) >= characters.size() || !reload())
        return false;
    for (auto& e : entries_)
        if (e.id == key) {
            const auto prev = e.binding;
            e.binding = characters[static_cast<size_t>(c)].name;
            if (saveIndex(entries_))
                return true;
            e.binding = prev;
            return false;
        }
    return false;
}
bool CharacterLibrary::erase(const std::string& id) {
    const auto key = id;
    std::lock_guard<std::mutex> lock(libraryMutex);
    if (!reload())
        return false;
    auto pos = std::find_if(entries_.begin(), entries_.end(), [&](const auto& t) { return t.id == key; });
    if (pos == entries_.end())
        return false;
    const auto path = directory_ / (key + ".png"), tmp = directory_ / (key + ".retired");
    std::error_code ec;
    const bool exists = fs::exists(path, ec);
    if (ec)
        return false;
    if (exists && !MoveFileExW(path.c_str(), tmp.c_str(), MOVEFILE_WRITE_THROUGH | MOVEFILE_REPLACE_EXISTING))
        return false;
    auto items = entries_;
    items.erase(items.begin() + (pos - entries_.begin()));
    if (!saveIndex(items)) {
        if (exists)
            MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH);
        return false;
    }
    entries_ = std::move(items);
    if (exists)
        fs::remove(tmp, ec);
    if (recent_)
        for (auto& s : *recent_)
            if (s.id == key) {
                s.id.clear();
                s.similarity = 0;
            }
    return true;
}
} // namespace lite::combat
