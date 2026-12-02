#include "manager.h"
#include "../i18n/text.h"
#include "../native_picker.h"
#include <future>
#include <memory>
#include <optional>

namespace lite::components {
namespace {
namespace fs=std::filesystem;
struct Result {bool ok{};std::wstring message;};
enum class Removal { locked, waiting, cancelled };
struct Flight {
    HWND owner{};PackId id{};PanelComponentAction action{};UINT serial{};
    bool waitForSelf{};
    std::atomic<bool> cancel{};
    std::atomic<Removal> removal{Removal::locked};
    std::future<Result> work;
};
// UI-thread ownership. Closing the owner waits for its own cancellable action.
std::unique_ptr<Flight> flight;
UINT sequence{};
std::optional<PackId> lastId;
std::wstring lastMessage;

fs::path executableFolder() {
    std::vector<wchar_t> path(32768);
    const auto n=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
    if(!n || n>=path.size())return {};
    return fs::path(std::wstring(path.data(),n)).parent_path();
}
Result run(Flight& f,const fs::path& file) {
    std::wstring error;bool ok=false;
    if(f.waitForSelf) {
        // The OCR worker releases its own leases asynchronously after suspend.
        // Foreign leases are checked exactly once by the actual file operation.
        const auto until=GetTickCount64()+10000;
        while(holdsLease(f.id)) {
            if(f.cancel.load())return {false,L"已取消组件操作"};
            if(GetTickCount64()>=until)return {false,L"当前助手仍在使用此组件。"};
            Sleep(25);
        }
        if(f.cancel.load())return {false,L"已取消组件操作"};
    }
    if(f.action==PanelComponentAction::remove) {
        if(f.waitForSelf) {
            auto cancellable=Removal::waiting;
            if(!f.removal.compare_exchange_strong(cancellable,Removal::locked))return {false,L"已取消组件操作"};
        }
        ok=removeLocal(f.id,&error);
    } else {
        std::error_code ec;
        if(!file.empty() && fs::is_regular_file(file,ec))ok=installLocal(f.id,file,&error,&f.cancel);
        else if(f.action!=PanelComponentAction::local && onlineAvailable())ok=installOnline(f.id,&error,&f.cancel);
        else error=L"请从本地选择与主程序匹配的组件包。";
    }
    if(ok) {
        if(f.action==PanelComponentAction::remove)return {true,L"组件已移除。"};
        if(f.action==PanelComponentAction::repair)return {true,L"组件已修复。"};
        return {true,L"组件已安装。"};
    }
    return {false,error.empty()?L"组件操作失败。":std::move(error)};
}
void remember(PackId id,const std::wstring& text){lastId=id;lastMessage=text;}
}

int busyComponent(){return flight?static_cast<int>(flight->id):-1;}
const std::wstring& componentMessage(PackId id){
    static const std::wstring empty;
    return lastId && *lastId==id ? lastMessage : empty;
}
bool canBeginComponentAction(PackId id,PanelComponentAction action) {
    if(!package(id))return false;
    if(flight) {
        // A local picker pumps messages before an operation has a worker.
        return action==PanelComponentAction::cancel && id==flight->id && flight->work.valid() && !flight->cancel.load() &&
               (flight->action!=PanelComponentAction::remove || flight->removal.load()==Removal::waiting);
    }
    if(componentMaintenanceAction(action))return installed(id);
    if(action==PanelComponentAction::local)return true;
    return action==PanelComponentAction::install && !installed(id);
}
bool beginComponentAction(HWND owner,PackId id,PanelComponentAction action,std::wstring& message,bool waitForSelf) {
    message.clear();
    if(!owner || !IsWindow(owner) || !canBeginComponentAction(id,action))return false;
    if(action==PanelComponentAction::cancel) {
        if(flight->owner!=owner)return false;
        if(flight->action==PanelComponentAction::remove) {
            auto cancellable=Removal::waiting;
            if(!flight->removal.compare_exchange_strong(cancellable,Removal::cancelled))return false;
        }
        flight->cancel=true;
        message=flight->waitForSelf?L"正在取消组件操作…":L"正在取消安装…";
        remember(id,message);return true;
    }
    auto next=std::make_unique<Flight>();next->owner=owner;next->id=id;next->action=action;
    next->waitForSelf=waitForSelf && componentMaintenanceAction(action);
    if(next->waitForSelf && action==PanelComponentAction::remove)next->removal=Removal::waiting;
    if(!++sequence)++sequence;
    const UINT serial=next->serial=sequence;
    fs::path pkg;
    if(action==PanelComponentAction::local) {
        flight=std::move(next);
        std::wstring chosen;
        const HRESULT selection = picker::choose(owner, picker::Kind::package, i18n::tr(L"选择组件包"), chosen);
        if(!flight || flight->serial!=serial)return false;
        next=std::move(flight);
        if(!IsWindow(owner))return false;
        if (selection != S_OK) {
            if (selection != picker::cancelled) { message = L"无法打开组件包选择器。"; remember(id, message); }
            return false;
        }
        pkg = chosen;
        if(pkg.filename()!=package(id)->asset) {
            message=L"这个组件包不属于所选组件或当前主程序版本。";remember(id,message);return false;
        }
    } else if(action!=PanelComponentAction::remove){
        const auto folder=executableFolder();
        if(!folder.empty())pkg=folder/L"components"/package(id)->asset;
    }
    try {
        auto* state=next.get();
        next->work=std::async(std::launch::async,[state,pkg] {
            Result result;
            try {result=run(*state,pkg);}
            catch(const std::exception&) {result.message=L"组件操作失败。";}
            PostMessageW(state->owner,kPanelComponentDone,state->serial,0);
            return result;
        });
    } catch(const std::exception&) {
        message=L"无法开始组件操作。";remember(id,message);return false;
    }
    flight=std::move(next);
    message=action==PanelComponentAction::remove ? L"正在移除组件…" : L"正在安装并核对文件…";
    remember(id,message);return true;
}
bool completeComponentAction(HWND owner,UINT serial,bool& success,std::wstring& message) {
    if(!flight || flight->owner!=owner || flight->serial!=serial || !flight->work.valid())return false;
    const auto id=flight->id;
    Result result=flight->work.get();flight.reset();success=result.ok;message=std::move(result.message);
    remember(id,message);return true;
}
void closeManager(){
    if(flight){
        auto cancellable=Removal::waiting;
        flight->removal.compare_exchange_strong(cancellable,Removal::cancelled);
        flight->cancel=true;
        if(flight->work.valid())flight->work.wait();
        flight.reset();
    }
    lastId.reset();lastMessage.clear();
}
}
