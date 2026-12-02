#include "catalog_internal.h"
#include "../local_files.h"
#include <array>
#include <cstring>
#include <winhttp.h>

namespace lite::components {
namespace {
class Http {
public:
    Http() {
        lib=LoadLibraryExW(L"winhttp.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        open=symbol<decltype(open)>("WinHttpOpen"); connect=symbol<decltype(connect)>("WinHttpConnect");
        request=symbol<decltype(request)>("WinHttpOpenRequest"); timeouts=symbol<decltype(timeouts)>("WinHttpSetTimeouts");
        send=symbol<decltype(send)>("WinHttpSendRequest"); receive=symbol<decltype(receive)>("WinHttpReceiveResponse");
        headers=symbol<decltype(headers)>("WinHttpQueryHeaders"); read=symbol<decltype(read)>("WinHttpReadData");
        close=symbol<decltype(close)>("WinHttpCloseHandle"); option=symbol<decltype(option)>("WinHttpSetOption");
    }
    ~Http(){
        if(close){ if(r)close(r);if(c)close(c);if(s)close(s); }
        if(lib)FreeLibrary(lib);
    }
    bool get(const std::wstring& path) {
        if(!open||!connect||!request||!timeouts||!send||!receive||!headers||!read||!close||!option)return false;
        s=open(L"ok-ap-lite component installer",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,nullptr,nullptr,0);
        if(!s || !timeouts(s,5000,10000,10000,15000))return false;
        c=connect(s,L"github.com",INTERNET_DEFAULT_HTTPS_PORT,0);
        if(!c)return false;
        r=request(c,L"GET",path.c_str(),nullptr,WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE);
        DWORD redirect=WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
        if(!r || !option(r,WINHTTP_OPTION_REDIRECT_POLICY,&redirect,sizeof(redirect)) ||
           !send(r,WINHTTP_NO_ADDITIONAL_HEADERS,0,WINHTTP_NO_REQUEST_DATA,0,0,0) || !receive(r,nullptr))return false;
        DWORD status{},size=sizeof(status);
        return headers(r,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&status,&size,nullptr) && status==200;
    }
    bool block(void* data,DWORD capacity,DWORD& received){return read(r,data,capacity,&received)!=FALSE;}
private:
    template<class Fn> Fn symbol(const char* name) {
        FARPROC p=lib ? GetProcAddress(lib,name) : nullptr; Fn result{};
        static_assert(sizeof(result)==sizeof(p));std::memcpy(&result,&p,sizeof(result));return result;
    }
    HMODULE lib{};HINTERNET s{},c{},r{};
    decltype(&WinHttpOpen) open{};decltype(&WinHttpConnect) connect{};decltype(&WinHttpOpenRequest) request{};
    decltype(&WinHttpSetTimeouts) timeouts{};decltype(&WinHttpSendRequest) send{};decltype(&WinHttpReceiveResponse) receive{};
    decltype(&WinHttpQueryHeaders) headers{};decltype(&WinHttpReadData) read{};decltype(&WinHttpCloseHandle) close{};
    decltype(&WinHttpSetOption) option{};
};
}
bool installOnline(PackId id,std::wstring* error,const std::atomic<bool>* cancel) {
    const auto* pack=package(id);
    const auto tag=releaseTag();
    if(!pack || tag.empty())return fail(error,L"当前构建使用本地组件包");
    if(cancelled(cancel))return fail(error,L"已取消安装");
    Http http;
    if(!http.get(L"/AliceJump/ok-ap-lite/releases/download/"+tag+L"/"+pack->asset))
        return fail(error,L"无法下载匹配此版本的组件，也可以选择本地组件包");
    std::error_code ec;
    auto directory=std::filesystem::temp_directory_path(ec);
    const auto unique=files::uniqueId();
    if(ec || unique.empty())return fail(error,L"无法创建临时下载文件");
    const auto path=directory/(L"ok-ap-"+files::fromUtf8(unique)+L".part");
    HANDLE file=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_TEMPORARY,nullptr);
    if(file==INVALID_HANDLE_VALUE)return fail(error,L"无法创建临时下载文件");
    struct Cleanup {std::filesystem::path path;~Cleanup(){DeleteFileW(path.c_str());}} cleanup{path};
    std::array<unsigned char,65536> buffer;
    std::uint64_t total=0;
    bool ok=true;
    while(ok && !cancelled(cancel)) {
        DWORD got{},written{};
        if(!http.block(buffer.data(),static_cast<DWORD>(buffer.size()),got)){ok=false;break;}
        if(!got)break;
        if(got>pack->downloadBytes-total){ok=false;break;}
        ok=WriteFile(file,buffer.data(),got,&written,nullptr)!=FALSE && written==got;total+=got;
    }
    CloseHandle(file);
    if(cancelled(cancel))return fail(error,L"已取消安装");
    if(!ok || total!=pack->downloadBytes)return fail(error,L"下载未完成，请重试");
    return installLocal(id,path,error,cancel);
}
} // namespace lite::components
