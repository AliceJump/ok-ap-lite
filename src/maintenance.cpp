#include "maintenance.h"
#include "owned_process.h"
#include "command_line.h"
#include "components/manager.h"
#include <iterator>

namespace lite::maintenance {
namespace {
constexpr wchar_t prefix[]=L"--okap-component-reload ";
constexpr DWORD signature=0x314d5041;
struct Packet {
    DWORD signature,bytes,parent,child;
    HWND owner;
    DWORD pack,action,paused,debug,editing;
};
struct View {
    Packet* p;
    explicit View(HANDLE h):p(static_cast<Packet*>(MapViewOfFile(h,FILE_MAP_WRITE,0,0,sizeof(Packet)))){}
    ~View(){if(p)UnmapViewOfFile(p);}
};
}

bool handOver(HWND owner,const Request& request) {
    const auto pid=GetCurrentProcessId();
    DWORD ownerPid{};
    if(!owner || !GetWindowThreadProcessId(owner,&ownerPid) || ownerPid!=pid ||
       !components::componentMaintenanceAction(request.action))return false;
    const auto exe=owned::imagePath(GetCurrentProcess());
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    owned::Handle mapping{CreateFileMappingW(INVALID_HANDLE_VALUE,&sa,PAGE_READWRITE,0,sizeof(Packet),nullptr)};
    owned::Handle parent{OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,TRUE,pid)};
    owned::Handle ready{CreateEventW(&sa,TRUE,FALSE,nullptr)};
    if(exe.empty() || !mapping.value || !parent.value || !ready.value)return false;
    View view(mapping.value);
    if(!view.p)return false;
    auto& p=*view.p;
    p={signature,sizeof(Packet),pid,0,owner,static_cast<DWORD>(request.pack),static_cast<DWORD>(request.action),
       request.paused,request.debug,request.editing};
    HANDLE handles[]{mapping.value,parent.value,ready.value};
    auto args=L"\""+exe+L"\" "+prefix;
    for(const auto h:handles)args+=std::to_wstring(reinterpret_cast<std::uintptr_t>(h))+L" ";
    args.pop_back();
    PROCESS_INFORMATION child{};
    if(!owned::start(exe,args,handles,child))return false;
    owned::Handle process{child.hProcess},thread{child.hThread};
    p.child=child.dwProcessId;
    const HANDLE waits[]{ready.value,process.value};
    if(ResumeThread(thread.value)!=DWORD(-1) &&
       WaitForMultipleObjects(2,waits,FALSE,6000)==WAIT_OBJECT_0) {
        AllowSetForegroundWindow(child.dwProcessId);
        if(PostMessageW(owner,WM_CLOSE,0,0))return true;
    }
    // Only this still-private successor is discarded; the original host remains usable.
    TerminateProcess(process.value,ERROR_CANCELLED);
    return false;
}

Startup receive(const wchar_t* tail,Request& request,HANDLE& singleton) {
    if(!tail || std::wcsncmp(tail,prefix,std::size(prefix)-1))return Startup::ordinary;
    tail+=std::size(prefix)-1;
    HANDLE rawMapping{},rawParent{},rawReady{};
    if(!owned::readHandle(tail,rawMapping) || *tail++!=L' ' ||
       !owned::readHandle(tail,rawParent) || *tail++!=L' ' ||
       !owned::readHandle(tail,rawReady) || *tail || rawMapping==rawParent || rawMapping==rawReady || rawParent==rawReady)
        return Startup::invalid;
    owned::Handle mapping{rawMapping},parent{rawParent},ready{rawReady};
    View view(mapping.value);
    if(!view.p)return Startup::invalid;
    const auto p=*view.p;
    DWORD ownerPid{};
    const auto action=static_cast<PanelComponentAction>(p.action);
    if(p.signature!=signature || p.bytes!=sizeof(Packet) || p.child!=GetCurrentProcessId() ||
       !p.parent || GetProcessId(parent.value)!=p.parent || !owned::creator(p.parent) ||
       !GetWindowThreadProcessId(p.owner,&ownerPid) || ownerPid!=p.parent ||
       p.pack>static_cast<DWORD>(components::PackId::maps) || !components::componentMaintenanceAction(action) ||
       p.paused>1 || p.editing>1 || p.debug>1)return Startup::invalid;
    const auto exe=owned::imagePath(GetCurrentProcess()),previous=owned::imagePath(parent.value);
    if(exe.empty() || previous.empty() || CompareStringOrdinal(exe.c_str(),-1,previous.c_str(),-1,TRUE)!=CSTR_EQUAL)
        return Startup::invalid;
    owned::Handle guard{OpenMutexW(SYNCHRONIZE,FALSE,desktopMutexName().c_str())};
    if(!guard.value || !SetEvent(ready.value) || WaitForSingleObject(parent.value,INFINITE)!=WAIT_OBJECT_0)
        return Startup::invalid;
    request={static_cast<components::PackId>(p.pack),action,p.paused!=0,p.debug!=0,p.editing!=0};
    singleton=guard.value;
    guard.value=nullptr;
    return Startup::ready;
}
} // namespace lite::maintenance
