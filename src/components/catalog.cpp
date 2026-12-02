#include "catalog_internal.h"
#include "../local_files.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <limits>

namespace lite::components {
namespace {
namespace fs=std::filesystem;
constexpr const wchar_t* ids[]{L"runtime",L"vision",L"ocr-core",L"ocr-main",L"ocr-ko",L"ocr-regex",L"ui-locales",L"maps"};
std::array<std::atomic_uint,std::size(ids)> heldLeases{};
struct Index { std::wstring tag; std::vector<Description> packages; };
struct Invalid {};
class Bytes {
public:
    Bytes(const void* data,std::size_t size): next_(static_cast<const unsigned char*>(data)), remaining_(size) {}
    const unsigned char* take(std::size_t n) {
        if(n>remaining_) throw Invalid{};
        auto p=next_; next_+=n; remaining_-=n; return p;
    }
    template<class T> T integer() {
        T result{}; std::memcpy(&result,take(sizeof(result)),sizeof(result)); return result;
    }
    std::wstring string() {
        const auto n=integer<std::uint16_t>();
        if(!n) return {};
        auto s=files::fromUtf8(std::string_view(reinterpret_cast<const char*>(take(n)),n));
        if(s.empty() || s.find(L'\0')!=s.npos) throw Invalid{};
        return s;
    }
    std::string hash() {
        constexpr char hex[]="0123456789abcdef";
        const auto* p=take(32);
        std::string result(64,'0');
        for(int i=0;i<32;++i){ result[2*i]=hex[p[i]>>4]; result[2*i+1]=hex[p[i]&15]; }
        return result;
    }
    bool empty() const {return !remaining_;}
private:
    const unsigned char* next_; std::size_t remaining_;
};
bool safeLeaf(std::wstring_view text,bool spaces=false) {
    if(text.empty() || text==L"." || text==L".." || text.back()==L'.' || text.back()==L' ')return false;
    for(auto c:text) if(!((c>=L'a'&&c<=L'z') || (c>=L'A'&&c<=L'Z') || (c>=L'0'&&c<=L'9') ||
                          c==L'_' || c==L'-' || c==L'.' || (spaces && c==L' ')))return false;
    return true;
}
bool safeRelative(const fs::path& p) {
    if(p.empty() || p.has_root_path()) return false;
    for(const auto& part:p) if(!safeLeaf(part.native(),true))return false;
    return true;
}
Index loadIndex() {
    HMODULE module=GetModuleHandleW(nullptr);
    HRSRC resource=FindResourceW(module,MAKEINTRESOURCEW(1150),MAKEINTRESOURCEW(10));
    if(!resource) return {};
    const auto size=SizeofResource(module,resource);
    const void* data=LockResource(LoadResource(module,resource));
    if(!data || size<11 || size>1024*1024) return {};
    try {
        Bytes bytes(data,size);
        if(std::memcmp(bytes.take(8),"OKACAT1",8)!=0) return {};
        Index idx;
        idx.tag=bytes.string();
        if(!idx.tag.empty() && !safeLeaf(idx.tag)) return {};
        unsigned count=bytes.integer<std::uint8_t>();
        if(!count || count>std::size(ids))return {};
        std::array<bool,std::size(ids)> seen{};
        for(unsigned i=0;i<count;++i) {
            const auto key=bytes.integer<std::uint8_t>();
            if(key>=std::size(ids) || seen[key])return {};
            seen[key]=true;
            Description d;
            d.info.id=static_cast<PackId>(key); d.info.name=bytes.string(); d.info.asset=bytes.string();
            if(!safeLeaf(d.info.asset))return {};
            d.info.sha256=bytes.hash(); d.info.downloadBytes=bytes.integer<std::uint64_t>();
            d.info.installedBytes=bytes.integer<std::uint64_t>();
            const auto n=bytes.integer<std::uint16_t>();
            if(!n || n>512 || d.info.downloadBytes>2ull*1024*1024*1024)return {};
            std::uint64_t total=0;
            for(unsigned j=0;j<n;++j) {
                Member member;
                member.path=bytes.string(); member.bytes=bytes.integer<std::uint64_t>(); member.sha256=bytes.hash();
                if(!safeRelative(member.path) || member.bytes>d.info.installedBytes-total)return {};
                total+=member.bytes; d.members.push_back(std::move(member));
            }
            if(total!=d.info.installedBytes)return {};
            idx.packages.push_back(std::move(d));
        }
        if(!bytes.empty())return {};
        return idx;
    } catch(const Invalid&) { return {}; }
}
const Index& index() { static const Index result=loadIndex(); return result; }
fs::path markerRoot(const Package& pack) {
    const auto store=storePath();
    if(store.empty() || !plainDirectory(store))return {};
    auto group=store/fs::path(idName(pack.id));
    if(!plainDirectory(group))return {};
    auto dest=group/fs::path(pack.sha256);
    if(!plainDirectory(dest))return {};
    const auto marker=dest/L".installed";
    DWORD attr=GetFileAttributesW(marker.c_str());
    if(attr==INVALID_FILE_ATTRIBUTES || (attr&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))return {};
    HANDLE f=CreateFileW(marker.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if(f==INVALID_HANDLE_VALUE)return {};
    std::array<char,65> content{};DWORD got{};
    const bool ok=ReadFile(f,content.data(),static_cast<DWORD>(content.size()),&got,nullptr) &&
                  got==64 && std::equal(pack.sha256.begin(),pack.sha256.end(),content.begin());
    CloseHandle(f);
    return ok ? dest : fs::path{};
}
} // namespace

std::wstring_view idName(PackId id) {
    const auto ix=static_cast<unsigned>(id);
    return ix<std::size(ids) ? ids[ix] : L"";
}
const Description* description(PackId id) {
    for(const auto& d:index().packages)if(d.info.id==id)return &d;
    return nullptr;
}
const Package* package(PackId id) { const auto* d=description(id);return d ? &d->info : nullptr; }
const Package* byName(std::wstring_view name) {
    for(const auto& d:index().packages)if(idName(d.info.id)==name)return &d.info;
    return nullptr;
}
const std::vector<Package>& catalog() {
    static const auto entries=[] { std::vector<Package> result; for(const auto& d:index().packages)result.push_back(d.info);return result; }();
    return entries;
}
bool plainDirectory(const std::filesystem::path& dir) {
    const DWORD a=GetFileAttributesW(dir.c_str());
    return a!=INVALID_FILE_ATTRIBUTES && (a&FILE_ATTRIBUTE_DIRECTORY) && !(a&FILE_ATTRIBUTE_REPARSE_POINT);
}
const std::filesystem::path& adjacentComponents() {
    static const auto folder=[]() -> fs::path {
        std::wstring path(MAX_PATH,L'\0');
        for(;;) {
            const DWORD size=static_cast<DWORD>(path.size());
            const auto used=GetModuleFileNameW(nullptr,path.data(),size);
            if(!used)return {};
            if(used<size) {
                path.resize(used);
                return fs::path(path).parent_path()/L"components";
            }
            if(size>=32768)return {};
            path.resize(std::min<DWORD>(size*2,32768));
        }
    }();
    return folder;
}
std::filesystem::path storePath() {
    wchar_t custom[32768]{};
    const DWORD used=GetEnvironmentVariableW(L"OKAP_COMPONENT_HOME",custom,static_cast<DWORD>(std::size(custom)));
    if(used) { if(used>=std::size(custom) || !fs::path(custom).is_absolute())return {}; return fs::path(custom); }
    static const bool portable=[] {
        const auto& adjacent=adjacentComponents();
        if(adjacent.empty() || !plainDirectory(adjacent))return false;
        const auto flags=GetFileAttributesW((adjacent/L".ok-ap-portable").c_str());
        return flags!=INVALID_FILE_ATTRIBUTES && !(flags&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT));
    }();
    if(portable)return adjacentComponents();
    const auto base=files::dataRoot();
    return base.empty() ? fs::path{} : base/L"components";
}
std::filesystem::path installedRoot(PackId id) {
    const auto* p=package(id); return p ? markerRoot(*p) : fs::path{};
}
std::filesystem::path installedFile(PackId id,const fs::path& relative) {
    const auto* d=description(id);
    if(!d || !safeRelative(relative))return {};
    const auto it=std::find_if(d->members.begin(),d->members.end(),[&](const auto& m){return m.path==relative;});
    if(it==d->members.end())return {};
    const auto root=markerRoot(d->info);
    if(root.empty())return {};
    auto path=root;
    for(const auto& part:relative.parent_path()){path/=part;if(!plainDirectory(path))return {};}
    path/=relative.filename();
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if(!GetFileAttributesExW(path.c_str(),GetFileExInfoStandard,&info) ||
       (info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))return {};
    const auto bytes=(std::uint64_t(info.nFileSizeHigh)<<32)|info.nFileSizeLow;
    return bytes==it->bytes ? path : fs::path{};
}
bool installed(PackId id) {return !installedRoot(id).empty();}
bool onlineAvailable() {return !index().tag.empty();}
bool holdsLease(PackId id) {
    const auto index=static_cast<std::size_t>(id);
    return index<heldLeases.size() && heldLeases[index].load(std::memory_order_relaxed)!=0;
}
Lease::~Lease(){reset();}
Lease::Lease(Lease&& other) noexcept : handle_(other.handle_),id_(other.id_) {other.handle_=nullptr;}
Lease& Lease::operator=(Lease&& other) noexcept {
    if(this!=&other){reset();handle_=other.handle_;id_=other.id_;other.handle_=nullptr;}
    return *this;
}
void Lease::reset() {
    if(!handle_)return;
    CloseHandle(handle_);handle_=nullptr;
    heldLeases[static_cast<std::size_t>(id_)].fetch_sub(1,std::memory_order_relaxed);
}
bool Lease::acquire(PackId id) {
    reset();
    const auto* p=package(id);
    if(!p || installedRoot(id).empty())return false;
    const auto path=storePath()/std::filesystem::path(idName(id))/(L".use-"+files::fromUtf8(p->sha256));
    const auto attr=GetFileAttributesW(path.c_str());
    if(attr==INVALID_FILE_ATTRIBUTES || (attr&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))return false;
    HANDLE h=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if(h==INVALID_HANDLE_VALUE)return false;
    if(installedRoot(id).empty()){CloseHandle(h);return false;}
    id_=id;handle_=h;
    heldLeases[static_cast<std::size_t>(id_)].fetch_add(1,std::memory_order_relaxed);
    return true;
}
std::wstring releaseTag() {return index().tag;}
bool cancelled(const std::atomic<bool>* flag){return flag && flag->load();}
bool fail(std::wstring* err,std::wstring message) { if(err)*err=std::move(message);return false; }
} // namespace lite::components
