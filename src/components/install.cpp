#include "catalog_internal.h"
#include "verified_file.h"
#include "../local_files.h"
#include <compressapi.h>
#include <array>
#include <cstring>
#include <system_error>

namespace lite::components {
namespace {
namespace fs=std::filesystem;
constexpr DWORD blockSize=256*1024;
struct Handle {
    HANDLE h=INVALID_HANDLE_VALUE;
    explicit Handle(HANDLE value):h(value){}
    ~Handle(){if(h && h!=INVALID_HANDLE_VALUE)CloseHandle(h);}
    Handle(const Handle&)=delete;
};
bool readExact(HANDLE f,void* dest,DWORD size) {
    DWORD n{}; return ReadFile(f,dest,size,&n,nullptr)!=FALSE && n==size;
}
bool writeExact(HANDLE f,const void* data,DWORD size) {
    DWORD n{}; return WriteFile(f,data,size,&n,nullptr)!=FALSE && n==size;
}
template<class F> F function(HMODULE lib,const char* name) {
    auto address=lib ? GetProcAddress(lib,name) : nullptr; F out{};
    static_assert(sizeof(out)==sizeof(address)); std::memcpy(&out,&address,sizeof(out));return out;
}
class Decoder {
public:
    Decoder() {
        lib_=LoadLibraryExW(L"cabinet.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto create=function<decltype(&CreateDecompressor)>(lib_,"CreateDecompressor");
        unpack_=function<decltype(&Decompress)>(lib_,"Decompress");
        close_=function<decltype(&CloseDecompressor)>(lib_,"CloseDecompressor");
        if(create && unpack_ && close_)create(COMPRESS_ALGORITHM_XPRESS_HUFF,nullptr,&handle_);
    }
    ~Decoder(){if(handle_)close_(handle_);if(lib_)FreeLibrary(lib_);}
    bool file(HANDLE source,HANDLE output,std::uint64_t total,const std::atomic<bool>* cancel) {
        if(!handle_)return false;
        while(total) {
            DWORD lengths[2]{};
            if(cancelled(cancel) || !readExact(source,lengths,sizeof(lengths)))return false;
            const DWORD raw=lengths[0], encoded=lengths[1]&0x7fffffffu;
            const bool stored=(lengths[1]&0x80000000u)!=0;
            if(!raw || raw>blockSize || raw>total || !encoded || encoded>blockSize || (stored && raw!=encoded) ||
               !readExact(source,encoded_.data(),encoded)) return false;
            const void* data=encoded_.data();
            if(!stored) {
                SIZE_T actual{};
                if(!unpack_(handle_,encoded_.data(),encoded,raw_.data(),raw,&actual) || actual!=raw)return false;
                data=raw_.data();
            }
            if(!writeExact(output,data,raw))return false;
            total-=raw;
        }
        return true;
    }
private:
    HMODULE lib_{};
    DECOMPRESSOR_HANDLE handle_{};
    decltype(&Decompress) unpack_{};
    decltype(&CloseDecompressor) close_{};
    std::vector<unsigned char> encoded_=std::vector<unsigned char>(blockSize), raw_=std::vector<unsigned char>(blockSize);
};
bool make(const fs::path& p) { return (CreateDirectoryW(p.c_str(),nullptr) || GetLastError()==ERROR_ALREADY_EXISTS) && plainDirectory(p); }
bool ensureStore(const fs::path& root) {
    std::error_code error;
    if(root.empty() || !root.is_absolute() || root==root.root_path())return false;
    fs::create_directories(root.parent_path(),error);
    return !error && plainDirectory(root.parent_path()) && make(root);
}
bool ensureParents(const fs::path& stage,const fs::path& relative) {
    auto path=stage;
    for(const auto& part:relative.parent_path()) { path/=part; if(!make(path))return false; }
    return true;
}
bool allValid(const Description& d,const fs::path& root) {
    if(root.empty())return false;
    for(const auto& member:d.members) {
        auto path=installedFile(d.info.id,member.path);
        if(path.empty())return false;
        Handle pin(openVerifiedFile(path,member.bytes,member.sha256));
        if(pin.h==INVALID_HANDLE_VALUE)return false;
    }
    return true;
}
// Only a unique staging directory owned by this installation may be cleaned.
// Directory links found inside it are unlinked without following their targets.
void discard(const fs::path& group,const fs::path& tree) {
    if(tree.parent_path()!=group || tree.filename().native().rfind(L".install-",0)!=0)return;
    auto removeTree=[](auto&& self,const fs::path& p)->void {
        const DWORD a=GetFileAttributesW(p.c_str());
        if(a==INVALID_FILE_ATTRIBUTES)return;
        if(!(a&FILE_ATTRIBUTE_DIRECTORY)) { DeleteFileW(p.c_str());return; }
        if(!(a&FILE_ATTRIBUTE_REPARSE_POINT)) {
            std::error_code ec;
            for(fs::directory_iterator it(p,ec),end;!ec && it!=end;it.increment(ec)) self(self,it->path());
        }
        RemoveDirectoryW(p.c_str());
    };
    removeTree(removeTree,tree);
}
struct Staging { fs::path group,stage; ~Staging(){discard(group,stage);} };

bool missingPath(DWORD code) {return code==ERROR_FILE_NOT_FOUND || code==ERROR_PATH_NOT_FOUND;}
bool fileError(PackId id,DWORD code,const wchar_t* operation,std::wstring* error) {
    if(code==ERROR_SHARING_VIOLATION || code==ERROR_LOCK_VIOLATION || code==ERROR_USER_MAPPED_FILE)
        return fail(error,holdsLease(id)?L"当前助手仍在使用此组件。":L"组件文件被其他进程占用，请关闭使用它的程序后重试。");
    return fail(error,std::wstring(operation)+L" · Windows "+std::to_wstring(code));
}
struct DeletePins {
    std::vector<HANDLE> handles;
    void clear() {for(HANDLE h:handles) CloseHandle(h);handles.clear();}
    ~DeletePins(){clear();}
    DWORD take(const fs::path& path) {
        const DWORD attr=GetFileAttributesW(path.c_str());
        if(attr==INVALID_FILE_ATTRIBUTES){const auto code=GetLastError();return missingPath(code)?ERROR_SUCCESS:code;}
        if(attr&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))return ERROR_INVALID_DATA;
        if(attr&FILE_ATTRIBUTE_READONLY)return ERROR_ACCESS_DENIED;
        HANDLE h=CreateFileW(path.c_str(),DELETE,FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if(h==INVALID_HANDLE_VALUE)return GetLastError();
        handles.push_back(h);return ERROR_SUCCESS;
    }
    DWORD acquire(const fs::path& root,const Description& d) {
        if(const DWORD code=take(root/L".installed"))return code;
        for(const auto& f:d.members)if(const DWORD code=take(root/f.path))return code;
        return ERROR_SUCCESS;
    }
    bool acquireTree(const fs::path& root) {
        auto walk=[&](auto&& self,const fs::path& dir)->bool {
            const DWORD da=GetFileAttributesW(dir.c_str());
            if(da==INVALID_FILE_ATTRIBUTES || !(da&FILE_ATTRIBUTE_DIRECTORY) ||
               (da&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_READONLY)))
                return false;
            std::error_code ec;
            for(fs::directory_iterator it(dir,ec),end;!ec && it!=end;it.increment(ec)) {
                const fs::path p=it->path();
                const DWORD a=GetFileAttributesW(p.c_str());
                if(a==INVALID_FILE_ATTRIBUTES || (a&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_READONLY)))
                    return false;
                if(a&FILE_ATTRIBUTE_DIRECTORY) {
                    if(!self(self,p))return false;
                } else {
                    HANDLE h=CreateFileW(p.c_str(),DELETE,FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
                                         FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
                    if(h==INVALID_HANDLE_VALUE)return false;
                    handles.push_back(h);
                }
            }
            return !ec;
        };
        return walk(walk,root);
    }
};
bool isLowerHex64(std::wstring_view s) {
    if(s.size()!=64)return false;
    for(wchar_t c:s)if(!((c>=L'0' && c<=L'9') || (c>=L'a' && c<=L'f')))return false;
    return true;
}
bool sameInsensitive(std::wstring_view a,std::wstring_view b) {
    return a.size()==b.size() &&
           CompareStringOrdinal(a.data(),static_cast<int>(a.size()),b.data(),static_cast<int>(b.size()),TRUE)==CSTR_EQUAL;
}
bool hasExactMarker(const fs::path& dir,std::wstring_view name) {
    const fs::path marker=dir/L".installed";
    const DWORD attr=GetFileAttributesW(marker.c_str());
    if(attr==INVALID_FILE_ATTRIBUTES ||
       (attr&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_READONLY)))
        return false;
    Handle file(CreateFileW(marker.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                            FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(file.h==INVALID_HANDLE_VALUE)return false;
    LARGE_INTEGER sz{};
    if(!GetFileSizeEx(file.h,&sz) || sz.QuadPart!=64)return false;
    std::array<char,64> buf{};
    if(!readExact(file.h,buf.data(),64))return false;
    for(std::size_t i=0;i<64;++i)
        if(static_cast<unsigned char>(buf[i])!=static_cast<unsigned char>(name[i]))return false;
    return true;
}
}

bool installLocal(PackId id,const fs::path& source,std::wstring* error,const std::atomic<bool>* cancel) {
    if(error)error->clear();
    const auto* d=description(id);
    if(!d)return fail(error,L"主程序的组件目录中没有此项");
    if(cancelled(cancel))return fail(error,L"已取消安装");
    // Keep this exact, hash-verified archive pinned while decoding it.
    Handle input(openVerifiedFile(source,d->info.downloadBytes,d->info.sha256));
    if(input.h==INVALID_HANDLE_VALUE)return fail(error,L"文件与此版本不匹配，或下载不完整");
    const auto root=storePath(), group=root/fs::path(idName(id));
    if(!ensureStore(root) || !make(group))return fail(error,L"无法创建组件目录");
    const auto key=std::wstring(L"Local\\OkApComponent-")+files::fromUtf8(d->info.sha256);
    Handle mutex(CreateMutexW(nullptr,FALSE,key.c_str()));
    if(!mutex.h)return fail(error,L"无法打开安装锁");
    DWORD waited;
    do {
        if(cancelled(cancel))return fail(error,L"已取消安装");
        waited=WaitForSingleObject(mutex.h,250);
    } while(waited==WAIT_TIMEOUT);
    if(waited!=WAIT_OBJECT_0 && waited!=WAIT_ABANDONED)return fail(error,L"无法获取组件安装锁");
    struct Unlock {HANDLE h;~Unlock(){ReleaseMutex(h);}} unlock{mutex.h};
    const auto leaseFile=group/(L".use-"+files::fromUtf8(d->info.sha256));
    if(allValid(*d,installedRoot(id))) {
        if(cancelled(cancel))return fail(error,L"已取消安装");
        Handle lease(CreateFileW(leaseFile.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_ALWAYS,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(lease.h==INVALID_HANDLE_VALUE)return fail(error,L"无法打开组件使用标记");
        cleanupOldVersions(id);
        return true;
    }
    Handle exclusive(CreateFileW(leaseFile.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(exclusive.h==INVALID_HANDLE_VALUE)return fileError(id,GetLastError(),L"无法打开组件使用标记",error);
    const auto unique=files::uniqueId();
    if(unique.empty())return fail(error,L"无法建立独立的安装目录");
    const auto stage=group/(L".install-"+files::fromUtf8(unique));
    if(!CreateDirectoryW(stage.c_str(),nullptr))return fail(error,L"无法建立独立的安装目录");
    Staging cleanup{group,stage};
    std::array<char,8> magic{};std::uint32_t count{};
    if(!readExact(input.h,magic.data(),8) || std::memcmp(magic.data(),"OKAPKG1",8) ||
       !readExact(input.h,&count,4) || count!=d->members.size())return fail(error,L"组件格式不匹配");
    Decoder decoder;
    for(const auto& member:d->members) {
        if(!ensureParents(stage,member.path))return fail(error,L"无法创建组件子目录");
        Handle out(CreateFileW((stage/member.path).c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
        if(out.h==INVALID_HANDLE_VALUE || !decoder.file(input.h,out.h,member.bytes,cancel) || !FlushFileBuffers(out.h) ||
           !verifyHandle(out.h,member.bytes,member.sha256))return fail(error,cancelled(cancel) ? L"已取消安装" : L"写入或校验组件文件失败");
    }
    LARGE_INTEGER offset{},zero{};
    if(!SetFilePointerEx(input.h,zero,&offset,FILE_CURRENT) || static_cast<std::uint64_t>(offset.QuadPart)!=d->info.downloadBytes)
        return fail(error,L"组件文件长度不正确");
    {
        Handle marker(CreateFileW((stage/L".installed").c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
        if(marker.h==INVALID_HANDLE_VALUE || !writeExact(marker.h,d->info.sha256.data(),64) || !FlushFileBuffers(marker.h))
            return fail(error,L"无法完成组件校验标记");
    }
    if(cancelled(cancel))return fail(error,L"已取消安装");
    const auto target=group/fs::path(d->info.sha256);
    const auto stale=group/(stage.filename().wstring()+L"-old");
    const DWORD attributes=GetFileAttributesW(target.c_str());
    const bool replace=attributes!=INVALID_FILE_ATTRIBUTES;
    DeletePins pins;
    if(replace) {
        if(!plainDirectory(target))return fail(error,L"组件安装路径无效");
        if(const auto code=pins.acquire(target,*d))return fileError(id,code,L"无法修改组件文件",error);
        pins.clear(); // Windows requires all child handles closed before moving a directory.
        if(!MoveFileExW(target.c_str(),stale.c_str(),MOVEFILE_WRITE_THROUGH))
            return fileError(id,GetLastError(),L"无法暂存旧组件",error);
    }
    if(!MoveFileExW(stage.c_str(),target.c_str(),MOVEFILE_WRITE_THROUGH)) {
        if(replace) MoveFileExW(stale.c_str(),target.c_str(),MOVEFILE_WRITE_THROUGH);
        return fail(error,L"无法启用已校验的组件");
    }
    pins.clear();
    if(replace)discard(group,stale);
    cleanupOldVersions(id);
    return true;
}

void cleanupOldVersions(PackId id) {
    const auto* d=description(id);
    if(!d)return;
    const auto root=storePath();
    if(root.empty())return;
    const DWORD rootAttr=GetFileAttributesW(root.c_str());
    if(rootAttr==INVALID_FILE_ATTRIBUTES || !(rootAttr&FILE_ATTRIBUTE_DIRECTORY) ||
       (rootAttr&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_READONLY)))
        return;
    if(GetFileAttributesW((root/L".ok-ap-portable").c_str())!=INVALID_FILE_ATTRIBUTES)return;
    const auto group=root/fs::path(idName(id));
    const DWORD groupAttr=GetFileAttributesW(group.c_str());
    if(groupAttr==INVALID_FILE_ATTRIBUTES || !(groupAttr&FILE_ATTRIBUTE_DIRECTORY) ||
       (groupAttr&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_READONLY)))
        return;
    const auto currentSha=files::fromUtf8(d->info.sha256);
    std::vector<std::wstring> staleDirs, orphanLeases;
    std::error_code ec;
    for(fs::directory_iterator it(group,ec),end;!ec && it!=end;it.increment(ec)) {
        const fs::path entry=it->path();
        const std::wstring name=entry.filename().native();
        const DWORD attr=GetFileAttributesW(entry.c_str());
        if(attr==INVALID_FILE_ATTRIBUTES || (attr&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_READONLY)))continue;
        if((attr&FILE_ATTRIBUTE_DIRECTORY) && isLowerHex64(name) && !sameInsensitive(name,currentSha) &&
           hasExactMarker(entry,name)) {
            staleDirs.push_back(name);
        } else if(!(attr&FILE_ATTRIBUTE_DIRECTORY) && name.size()==69 && name.rfind(L".use-",0)==0) {
            const std::wstring sha=name.substr(5);
            if(isLowerHex64(sha) && !sameInsensitive(sha,currentSha))orphanLeases.push_back(sha);
        }
    }
    if(ec)return;
    for(const auto& sha:staleDirs) {
        const auto key=std::wstring(L"Local\\OkApComponent-")+sha;
        Handle mutex(CreateMutexW(nullptr,FALSE,key.c_str()));
        if(!mutex.h)continue;
        const auto waited=WaitForSingleObject(mutex.h,0);
        if(waited!=WAIT_OBJECT_0 && waited!=WAIT_ABANDONED)continue;
        struct Unlock { HANDLE h;~Unlock(){ReleaseMutex(h);} } unlock{mutex.h};
        const fs::path candidate=group/sha, leaseFile=group/(L".use-"+sha);
        const DWORD leaseAttr=GetFileAttributesW(leaseFile.c_str());
        Handle lease(INVALID_HANDLE_VALUE);
        if(leaseAttr!=INVALID_FILE_ATTRIBUTES) {
            if(leaseAttr&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_READONLY))continue;
            lease.h=CreateFileW(leaseFile.c_str(),GENERIC_READ|GENERIC_WRITE|DELETE,0,nullptr,OPEN_EXISTING,
                                FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
            if(lease.h==INVALID_HANDLE_VALUE)continue;
        } else if(GetLastError()!=ERROR_FILE_NOT_FOUND) {
            continue;
        }
        DeletePins pins;
        if(!pins.acquireTree(candidate))continue;
        pins.clear();
        const auto token=files::uniqueId();
        if(token.empty())continue;
        const auto stale=group/(L".install-"+files::fromUtf8(token)+L"-stale");
        if(!MoveFileExW(candidate.c_str(),stale.c_str(),MOVEFILE_WRITE_THROUGH))continue;
        if(lease.h!=INVALID_HANDLE_VALUE) {
            CloseHandle(std::exchange(lease.h,INVALID_HANDLE_VALUE));
            DeleteFileW(leaseFile.c_str());
        }
        discard(group,stale);
    }
    for(const auto& sha:orphanLeases) {
        if(GetFileAttributesW((group/sha).c_str())!=INVALID_FILE_ATTRIBUTES)continue;
        const auto key=std::wstring(L"Local\\OkApComponent-")+sha;
        Handle mutex(CreateMutexW(nullptr,FALSE,key.c_str()));
        if(!mutex.h)continue;
        const auto waited=WaitForSingleObject(mutex.h,0);
        if(waited!=WAIT_OBJECT_0 && waited!=WAIT_ABANDONED)continue;
        struct Unlock { HANDLE h;~Unlock(){ReleaseMutex(h);} } unlock{mutex.h};
        if(GetFileAttributesW((group/sha).c_str())!=INVALID_FILE_ATTRIBUTES)continue;
        const fs::path leaseFile=group/(L".use-"+sha);
        Handle lease(CreateFileW(leaseFile.c_str(),GENERIC_READ|GENERIC_WRITE|DELETE,0,nullptr,OPEN_EXISTING,
                                 FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(lease.h==INVALID_HANDLE_VALUE)continue;
        CloseHandle(std::exchange(lease.h,INVALID_HANDLE_VALUE));
        DeleteFileW(leaseFile.c_str());
    }
}

void cleanupOldVersions() {
    for(const auto& p:catalog())cleanupOldVersions(p.id);
}

bool removeLocal(PackId id,std::wstring* error) {
    if(error)error->clear();
    const auto* d=description(id);
    if(!d)return fail(error,L"当前版本的组件目录中没有此项");
    const auto root=storePath(),group=root/fs::path(idName(id)),target=group/fs::path(d->info.sha256);
    if(root.empty())return fail(error,L"组件安装路径无效");
    for(const auto* dir:{&root,&group}) {
        const auto attributes=GetFileAttributesW(dir->c_str());
        if(attributes==INVALID_FILE_ATTRIBUTES) {
            const auto code=GetLastError();
            return missingPath(code) || fileError(id,code,L"无法修改组件文件",error);
        }
        if(!(attributes&FILE_ATTRIBUTE_DIRECTORY) || (attributes&FILE_ATTRIBUTE_REPARSE_POINT))
            return fail(error,L"组件安装路径无效");
    }
    const auto key=std::wstring(L"Local\\OkApComponent-")+files::fromUtf8(d->info.sha256);
    Handle mutex(CreateMutexW(nullptr,FALSE,key.c_str()));
    if(!mutex.h)return fail(error,L"无法获取组件锁");
    const auto wait=WaitForSingleObject(mutex.h,0);
    if(wait!=WAIT_OBJECT_0 && wait!=WAIT_ABANDONED)return fail(error,L"组件正在安装或更新");
    struct Unlock { HANDLE h;~Unlock(){ReleaseMutex(h);} } unlock{mutex.h};
    if(GetFileAttributesW(target.c_str())==INVALID_FILE_ATTRIBUTES) {
        const auto code=GetLastError();
        return missingPath(code) || fileError(id,code,L"无法修改组件文件",error);
    }
    const auto leaseFile=group/(L".use-"+files::fromUtf8(d->info.sha256));
    Handle exclusive(CreateFileW(leaseFile.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(exclusive.h==INVALID_HANDLE_VALUE)return fileError(id,GetLastError(),L"无法打开组件使用标记",error);
    DeletePins pins;
    if(!plainDirectory(target))return fail(error,L"组件安装路径无效");
    if(const auto code=pins.acquire(target,*d))return fileError(id,code,L"无法修改组件文件",error);
    pins.clear();
    const auto token=files::uniqueId();
    if(token.empty())return fail(error,L"无法创建卸载目录");
    const auto removed=group/(L".install-"+files::fromUtf8(token)+L"-removed");
    if(!MoveFileExW(target.c_str(),removed.c_str(),MOVEFILE_WRITE_THROUGH))
        return fileError(id,GetLastError(),L"无法修改组件文件",error);
    pins.clear();
    discard(group,removed);
    if(GetFileAttributesW(removed.c_str())!=INVALID_FILE_ATTRIBUTES)
        return fail(error,L"组件已停用，部分文件未能删除。");
    return true;
}
} // namespace lite::components
