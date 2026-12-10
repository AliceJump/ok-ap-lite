#include "characters.h"
#include "image_util.h"
#include "../local_files.h"
#include "../native_png.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>

namespace lite::combat {
namespace {
namespace fs = std::filesystem;
std::mutex libraryMutex;
struct PartyBindings {
    fs::path directory;
    std::array<std::string,3> ids;
    std::array<double,3> confidence{};
};
PartyBindings lastParty;
// The game capture and the flyout open separate handles to the same library.
// Retain the three identities across focus changes, without retaining their pixels.
void rememberParty(const fs::path& directory,const RecentTeam& team) {
    lastParty.directory=directory;
    for(std::size_t i=0;i<team.size();++i) {
        lastParty.ids[i]=team[i].id;
        lastParty.confidence[i]=team[i].similarity;
    }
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
            if (esc && k) {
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
    template<class Entry> bool parse(std::vector<Entry>& values) {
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
                if (existing == values.end()) {
                    Entry entry{};
                    entry.id=std::move(id);
                    entry.binding=std::move(name);
                    values.push_back(std::move(entry));
                } else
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
    const auto base = files::dataRoot();
    return base.empty() ? fs::path{} : base / L"char";
}
CharacterLibrary::CharacterLibrary() : directory_(defaultCharacterDirectory()), useBuiltins_(true) {}
CharacterLibrary::CharacterLibrary(std::filesystem::path folder, bool useBuiltins)
    : directory_(std::move(folder)), useBuiltins_(useBuiltins) {}
bool CharacterLibrary::recentBindings(std::array<std::string,3>& ids,std::array<double,3>& confidence) const {
    std::lock_guard<std::mutex> lock(libraryMutex);
    if(directory_.empty() || directory_!=lastParty.directory)return false;
    ids=lastParty.ids;
    confidence=lastParty.confidence;
    return true;
}
void CharacterLibrary::unload() {
    std::vector<Template>().swap(entries_);
    recent_.reset();
    loaded_ = false;
}
namespace {
template<class Entry> bool readIndex(const fs::path& directory,std::vector<Entry>& out) {
    if(directory.empty())return false;
    const auto file=directory/L"bindings.json";
    std::error_code error;
    if(!fs::exists(file,error)){
        if(error)return false;
        out.clear();return true;
    }
    std::ifstream stream(file,std::ios::binary);
    if(!stream)return false;
    const std::string json{std::istreambuf_iterator<char>(stream),std::istreambuf_iterator<char>()};
    std::vector<Entry> parsed;
    if(!IndexReader{json}.parse(parsed))return false;
    out=std::move(parsed);return true;
}
template<class Entry> bool writeIndex(const fs::path& directory,const std::vector<Entry>& items) {
    std::string json="{\n";
    for(std::size_t i=0;i<items.size();++i)
        json+="  "+quote(items[i].id)+": "+quote(items[i].binding)+(i+1==items.size()?"\n":",\n");
    json+="}\n";
    return files::write(directory/L"bindings.json",json);
}
template<class Entry> bool storeBinding(const fs::path& dir,std::vector<Entry>& entries,const std::string& id,Character c) {
    const auto found=std::find_if(entries.begin(),entries.end(),[&](const auto& e){return e.id==id;});
    if(found==entries.end())return false;
    auto old=found->binding;
    found->binding=characters[static_cast<std::size_t>(c)].name;
    if(writeIndex(dir,entries))return true;
    found->binding=std::move(old);return false;
}
enum class DeleteResult {done, failed, reload};
template<class Entry> DeleteResult eraseBinding(const fs::path& dir,std::vector<Entry>& entries,const std::string& key) {
    const auto pos=std::find_if(entries.begin(),entries.end(),[&](const auto& e){return e.id==key;});
    if(pos==entries.end())return DeleteResult::failed;
    const auto path=dir/(key+".png");
    std::error_code ec;
    const bool exists=fs::exists(path,ec);
    if(ec)return DeleteResult::failed;
    auto next=entries;
    next.erase(next.begin()+(pos-entries.begin()));
    if(!writeIndex(dir,next))return DeleteResult::failed;
    // Keep protected PNGs intact on both the MSVC and MinGW builds.
    if(exists && !DeleteFileW(path.c_str()) && GetLastError()!=ERROR_FILE_NOT_FOUND)
        return writeIndex(dir,entries)?DeleteResult::failed:DeleteResult::reload;
    entries=std::move(next);
    return DeleteResult::done;
}
}
bool CharacterLibrary::listBindings(std::vector<BindingInfo>& out) const {
    std::lock_guard<std::mutex> lock(libraryMutex);
    if(!readIndex(directory_,out))return false;
    for(auto& binding:out) {
        const auto attr=GetFileAttributesW((directory_/(binding.id+".png")).c_str());
        binding.hasPng=attr!=INVALID_FILE_ATTRIBUTES && !(attr&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT));
    }
    return true;
}
bool CharacterLibrary::readStoredPortrait(const std::string& id,Portrait& portrait) const {
    if(directory_.empty() || !validId(id))return false;
    NativePng png;
    return png.read(directory_/(id+".png"),portrait.pixels.data(),56,56);
}
bool CharacterLibrary::reload() {
    std::vector<Template> items;
    if(!readIndex(directory_,items))return false;
    if (!items.empty()) {
        NativePng png;
        for (auto& t : items) {
            auto& image = t.image.emplace();
            if (!png.read(directory_ / (t.id + ".png"), image.pixels.data(), 56, 56))
                t.image.reset();
        }
    }
    entries_ = std::move(items);
    loaded_ = true;
    return true;
}
bool CharacterLibrary::saveIndex(const std::vector<Template>& items) {
    return writeIndex(directory_,items);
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
    {
        std::lock_guard<std::mutex> lock(libraryMutex);
        rememberParty(directory_,*recent);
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
        if ((badges[i] || observed[i].index >= 0) && (observed[i].index < 0 || observed[i].similarity < .98)) {
            const auto key = files::uniqueId();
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
        NativePng png;
        bool ok = true;
        for (auto& t : pending) {
            const auto path = directory_ / (t.id + ".png");
            if (fs::exists(path, ec) || ec) {
                ok = false;
                break;
            }
            const auto temporary = directory_ / (t.id + ".png.tmp");
            if (!png.write(temporary, t.image->pixels.data(), 56, 56, 56) ||
                !MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH)) {
                fs::remove(temporary, ec);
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
    rememberParty(directory_,*recent);
    recent_ = std::move(recent);
    team = observed;
    return true;
}
bool CharacterLibrary::bind(const std::string& id,Character c,bool keepDecoded) {
    const auto key=id; // id may refer to an element replaced by reload().
    if(static_cast<std::size_t>(c)>=characters.size())return false;
    std::lock_guard<std::mutex> lock(libraryMutex);
    if(keepDecoded)return reload() && storeBinding(directory_,entries_,key,c);
    std::vector<BindingInfo> rows;
    if(!readIndex(directory_,rows) || !storeBinding(directory_,rows,key,c))return false;
    std::vector<Template>().swap(entries_);
    loaded_=false;
    return true;
}
bool CharacterLibrary::erase(const std::string& id,bool keepDecoded) {
    const auto key=id;
    std::lock_guard<std::mutex> lock(libraryMutex);
    DeleteResult result=DeleteResult::failed;
    if(keepDecoded) {
        if(!reload())return false;
        result=eraseBinding(directory_,entries_,key);
        if(result==DeleteResult::reload)reload();
    } else {
        std::vector<BindingInfo> rows;
        if(!readIndex(directory_,rows))return false;
        result=eraseBinding(directory_,rows,key);
        if(result!=DeleteResult::failed) {
            std::vector<Template>().swap(entries_);
            loaded_=false;
        }
    }
    if(result!=DeleteResult::done)return false;
    if(lastParty.directory==directory_)for(std::size_t i=0;i<lastParty.ids.size();++i) {
        if(lastParty.ids[i]==key){lastParty.ids[i].clear();lastParty.confidence[i]=0;}
    }
    if(recent_)for(auto& slot:*recent_)if(slot.id==key){slot.id.clear();slot.similarity=0;}
    return true;
}
} // namespace lite::combat
