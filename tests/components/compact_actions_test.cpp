#include "components/features.h"
#include "components/manager.h"
#include "i18n/locale.h"
#include "job_numbers.h"
#include "local_files.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace {
using namespace lite;
using namespace lite::components;
namespace fs=std::filesystem;
void check(bool value,const char* why){if(!value)throw std::runtime_error(why);}

void gates() {
    PanelCommands state;
    TaskOptions opts;
    auto row=[&](int id){return missingRow(id,opts,state);};
    auto field=[&](OptionId option,int proposed){return missingField(option,proposed,opts,state);};
    const Mask r=bit(PackId::runtime),v=bit(PackId::vision);
    const Mask text=bit(PackId::ocrCore)|bit(PackId::ocrMain)|bit(PackId::ocrRegex);
    for(int id:{kDialogId,kStarId,kPickupId,kSprintId,kComponentsRow,kGeneralRow,kExportLogsRow,kPanelPauseId,kPanelOverlayId})
        check(!row(id),"built-in action has an optional dependency");
    for(int id:{kCombatId,kMinigameId,kCharactersRow,kAccountsRow,kScheduleRow,kRoutesRow,kImportRow,kTemplateShotRow,kTemplateEditorRow})
        check(row(id)==r,"advanced action is not disabled in an empty installation");
    check(row(firstDailyId)==(r|v) && row(firstDailyId+jobs::commission-1)==(r|v|text),"one-time task dependencies");
    check(row(firstDailyId+jobs::runRoute-1)==(r|v|text|bit(PackId::maps)),"runRoute map dependency");
    check(row(firstDailyId+jobs::teleport-1)==(r|v|text|bit(PackId::maps)),"teleport map dependency");
    state.runningOneTime=jobs::commission;
    check(!row(firstDailyId+jobs::commission-1),"active one-time task cannot be stopped");
    state.runningOneTime=0;
    check(!field(OptionId::Green,1) && !field(OptionId::CollectMining,1) && field(OptionId::MiningRules,1)==(r|text),
          "base collection and optional text rules must be separate");
    check(field(OptionId::CollectNameFilter,1)==(r|text) && !field(OptionId::CollectNameFilter,0),"enable/disable OCR dependency");
    check(field(OptionId::CharacterLibrary,1)==r && field(OptionId::AccountList,1)==r && field(OptionId::RouteManager,1)==r,"nested management commands");
    check(!field(OptionId::UiLanguage,0) && field(OptionId::UiLanguage,3)==bit(PackId::uiLocales) &&
          field(OptionId::UiLanguage,1)==(i18n::needsCatalog(1)?bit(PackId::uiLocales):0),"per-language choices");
    opts.collection.filterNames=true;
    check(row(kPickupId)==(r|text),"old saved advanced collection should not start missing OCR");
    state.installedComponents=r|v|bit(PackId::ocrCore)|bit(PackId::ocrMain)|bit(PackId::ocrRegex);
    check(!row(kAccountsRow) && !row(kPickupId) && row(firstDailyId+jobs::teleport-1)==bit(PackId::maps),"installed subset");
    state.componentLanguage=CollectionLanguage::koKR;
    check(row(kPickupId)==bit(PackId::ocrKo) && field(OptionId::Language,0)==0,"auto and Korean use independent models");
    check(missingReason(bit(PackId::ocrKo)).find(package(PackId::ocrKo)->name)!=std::wstring::npos,"missing reason omits component name");
}

void executionDependencies() {
    using P=PackId;
    using M=diagnostics::Method;
    TaskOptions o;
    const auto common=CollectionLanguage::zhCN, korean=CollectionLanguage::koKR;
    const Mask r=bit(P::runtime),v=bit(P::vision),regex=bit(P::ocrRegex),maps=bit(P::maps);
    const Mask cn=bit(P::ocrCore)|bit(P::ocrMain),ko=bit(P::ocrCore)|bit(P::ocrKo);
    // An active screenshot/band test preempts these configured triggers.
    TaskSwitches armed;armed.pickup=armed.minigame=true;
    o.collection.pickup=o.collection.filterNames=o.minigames.jenga=true;
    check(forExecution(0,armed,o,common)==(r|v|cn|regex),"active trigger requirements");
    check(!forJob(0,o,common) && !forJob(jobs::teleport+1,o,common),"invalid job claimed package ownership");
    for(int id:{jobs::screenshot,jobs::bands})
        check(forExecution(id,armed,o,common)==r,"background trigger would cancel an unrelated diagnostic");
    for(int id:{jobs::home,jobs::claim,jobs::navigation})
        check(forExecution(id,armed,o,korean)==(r|v),"regular navigation requires a text/map/locale package");
    check(forJob(jobs::homeOrders,o,common)==(r|v|cn) &&
          forJob(jobs::runRoute,o,korean)==(r|v|ko|regex|maps) &&
          forJob(jobs::teleport,o,korean)==(r|v|ko|regex|maps),
          "orders, route and map workflows use different text, map and regex resources");
    for(auto method:{M::post,M::foregroundPost,M::pynput,M::pydirect,M::altClick}) {
        o.debug.method=method;
        const bool reads=method!=M::post && method!=M::foregroundPost;
        const Mask wanted=r|(reads?ko:0u);
        check(forJob(jobs::interaction,o,korean)==wanted && forField(OptionId::DebugMethod,int(method),o,korean)==wanted,
              "literal account-switch test should use only the requested OCR model");
    }
    o.daily.multi=true;o.daily.independent=o.daily.commission=false;
    check(forJob(jobs::daily,o,korean)==(r|v|ko) && forField(OptionId::DailyMulti,1,o,korean)==(r|v|ko),
          "plain multi-account login incorrectly required regex");
    o.daily.independent=true;
    check(forJob(jobs::daily,o,korean)==(r|v|ko|regex) &&
          forExecution(jobs::daily,armed,o,korean,false)==(r|v|ko) &&
          forExecution(jobs::daily,armed,o,korean,true)==(r|v|ko|regex),
          "remaining per-account commissions were lost or invented");
    o.daily.multi=false;o.daily.commission=true;
    check(forJob(jobs::daily,o,common)==(r|v|cn|regex) && forJob(jobs::commission,o,korean)==(r|v|ko|regex),
          "commission page/settlement fallback lost PCRE and language model");
}
struct Inbox {UINT serial{};bool success{};std::wstring message;};
LRESULT CALLBACK windowProc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    if(msg==WM_NCCREATE) {
        auto* c=reinterpret_cast<const CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(c->lpCreateParams));
    }
    if(msg==kPanelComponentDone) {
        auto* box=reinterpret_cast<Inbox*>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if(completeComponentAction(w,static_cast<UINT>(wp),box->success,box->message))++box->serial;
        return 0;
    }
    return DefWindowProcW(w,msg,wp,lp);
}
void finished(Inbox& box,UINT start) {
    const auto end=GetTickCount64()+30000;
    while(box.serial==start && GetTickCount64()<end) {
        MSG m{};while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)){TranslateMessage(&m);DispatchMessageW(&m);}
        if(box.serial==start)MsgWaitForMultipleObjects(0,nullptr,FALSE,100,QS_ALLINPUT);
    }
    check(box.serial==start+1 && busyComponent()==-1,"explicit component action did not complete");
}
struct Event {
    HANDLE handle{};
    ~Event(){if(handle)CloseHandle(handle);}
};
int holdInChild(const std::wstring& token,bool member) {
    const wchar_t* root=_wgetenv(L"OKAP_COMPONENT_HOME");
    if(!root || fs::path(root).parent_path().filename().wstring().rfind(L"OkApCompactComponents-",0)!=0 ||
       token.empty() || token.size()>64)return 2;
    const auto stem=L"Local\\OkApCompactReader-"+token;
    Event ready{OpenEventW(EVENT_MODIFY_STATE,FALSE,(stem+L"-ready").c_str())};
    Event stop{OpenEventW(SYNCHRONIZE,FALSE,(stem+L"-stop").c_str())};
    if(!ready.handle || !stop.handle)return 3;
    const auto id=PackId::ocrRegex;
    Lease lease;
    Event file;
    if(member) {
        auto path=installedFile(id,L"libpcre2-16-0.dll");
        file.handle=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
        if(file.handle==INVALID_HANDLE_VALUE){file.handle=nullptr;return 4;}
    }else if(!lease.acquire(id) || !holdsLease(id))return 5;
    return SetEvent(ready.handle) && WaitForSingleObject(stop.handle,15000)==WAIT_OBJECT_0 ? 0 : 6;
}
void verifyLocalLeaseCounts(PackId id) {
    check(!holdsLease(id) && !holdsLease(static_cast<PackId>(-1)),"unowned lease counted");
    Lease first,second;
    check(first.acquire(id) && first.acquire(id) && second.acquire(id) && holdsLease(id),"lease acquire/reacquire");
    Lease moved(std::move(first));
    first.reset();check(holdsLease(id),"move construction dropped a reader");
    second=std::move(moved);
    moved.reset();check(holdsLease(id),"move assignment lost the surviving reader");
    second.reset();second.reset();check(!holdsLease(id),"released or duplicate reader remained");
    check(first.acquire(id) && !first.acquire(PackId::vision) && !holdsLease(id) && !holdsLease(PackId::vision),
          "failed change of pack left a phantom reader");
    check(first.acquire(id),"self reader setup");
    std::wstring error;
    check(!removeLocal(id,&error) && error==L"当前助手仍在使用此组件。" && installed(id),"local reader reported as another process");
}
void deferredMaintenance(HWND owner,Inbox& inbox,PackId id) {
    Lease closing;check(closing.acquire(id),"delayed release setup");
    std::wstring message;
    auto before=inbox.serial;
    check(beginComponentAction(owner,id,PanelComponentAction::remove,message,true),"asynchronous maintenance did not queue");
    Sleep(75);
    check(holdsLease(id) && installed(id) && canBeginComponentAction(id,PanelComponentAction::cancel) &&
          beginComponentAction(owner,id,PanelComponentAction::cancel,message) && !canBeginComponentAction(id,PanelComponentAction::cancel),
          "waiting uninstall cannot be canceled exactly once");
    finished(inbox,before);
    check(!inbox.success && inbox.message==L"已取消组件操作" && installed(id),"canceled maintenance removed the published package");
    before=inbox.serial;
    check(beginComponentAction(owner,id,PanelComponentAction::repair,message,true),"waiting repair did not queue");
    Sleep(75);check(busyComponent()==int(id) && holdsLease(id),"repair completed before the suspended reader released its lease");
    closing.reset();
    finished(inbox,before);
    check(inbox.success && inbox.message==L"组件已修复。" && installed(id),"repair did not resume after the old async reader released");
}
void foreignReader(const fs::path& exe,HWND owner,Inbox& inbox,PackId id,bool member) {
    const auto token=files::fromUtf8(files::uniqueId()),stem=L"Local\\OkApCompactReader-"+token;
    Event ready{CreateEventW(nullptr,TRUE,FALSE,(stem+L"-ready").c_str())};
    Event stop{CreateEventW(nullptr,TRUE,FALSE,(stem+L"-stop").c_str())};
    check(ready.handle && stop.handle,"foreign reader events");
    auto args=L"\""+exe.wstring()+L"\" "+(member?L"--hold-file ":L"--hold-lease ")+token;
    STARTUPINFOW startup{};startup.cb=sizeof(startup);
    PROCESS_INFORMATION pi{};
    check(CreateProcessW(exe.c_str(),args.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&pi)!=FALSE,
          "foreign reader launch");
    Event process{pi.hProcess},thread{pi.hThread};
    struct Release {
        HANDLE stop,process;~Release(){SetEvent(stop);WaitForSingleObject(process,5000);}
    } release{stop.handle,process.handle};
    HANDLE events[]{ready.handle,pi.hProcess};
    check(WaitForMultipleObjects(2,events,FALSE,5000)==WAIT_OBJECT_0 && !holdsLease(id),"foreign process counted as our own reader");
    for(auto action:{PanelComponentAction::remove,PanelComponentAction::repair}) {
        const auto serial=inbox.serial;
        std::wstring note;
        check(canBeginComponentAction(id,action) && beginComponentAction(owner,id,action,note,true),"maintenance should check foreign owner in its worker");
        check(!canBeginComponentAction(id,action) && !beginComponentAction(owner,id,action,note),"rapid duplicate maintenance operation started");
        finished(inbox,serial);
        check(!inbox.success && inbox.message==L"组件文件被其他进程占用，请关闭使用它的程序后重试。" && installed(id),
              "a foreign lock was mistaken for a local task, access failure or successful change");
    }
}
void operations(HWND w,Inbox& inbox) {
    wchar_t exe[32768]{};check(GetModuleFileNameW(nullptr,exe,std::size(exe))!=0,"test executable");
    const auto* target=package(PackId::ocrRegex);check(target,"missing component catalog");
    check(fs::is_regular_file(fs::path(exe).parent_path()/"components"/target->asset),"test uses adjacent offline package");
    std::wstring note;
    check(componentMaintenanceAction(PanelComponentAction::remove) && componentMaintenanceAction(PanelComponentAction::repair) &&
          !componentMaintenanceAction(PanelComponentAction::local) && !componentMaintenanceAction(PanelComponentAction::cancel) &&
          !canBeginComponentAction(target->id,PanelComponentAction::remove) &&
          canBeginComponentAction(target->id,PanelComponentAction::local),"maintenance preflight changed first local installation");
    check(!beginComponentAction(w,target->id,PanelComponentAction::remove,note) && busyComponent()==-1,"missing component started removal");
    check(beginComponentAction(w,target->id,PanelComponentAction::install,note) && busyComponent()==int(target->id),"explicit installation refused");
    check(!beginComponentAction(w,PackId::vision,PanelComponentAction::install,note),"concurrent component action accepted");
    finished(inbox,0);
    check(inbox.success && installedMask()==bit(target->id) && !componentMessage(target->id).empty(),"explicit install touched unrelated components");
    check(!beginComponentAction(w,target->id,PanelComponentAction::install,note),"installed row duplicated installation");
    verifyLocalLeaseCounts(target->id);
    deferredMaintenance(w,inbox,target->id);
    const auto module=installedFile(target->id,L"libpcre2-16-0.dll");check(!module.empty(),"test member missing");
    {
        std::fstream changed(module,std::ios::in|std::ios::out|std::ios::binary);changed.put('X');
        check(bool(changed),"could not stage a same-length damaged member");
    }
    foreignReader(exe,w,inbox,target->id,false);
    foreignReader(exe,w,inbox,target->id,true);
    const auto afterLocks=inbox.serial;
    check(beginComponentAction(w,target->id,PanelComponentAction::repair,note),"explicit repair refused");
    finished(inbox,afterLocks);
    std::ifstream restored(module,std::ios::binary);
    check(inbox.success && restored.get()=='M' && inbox.message==L"组件已修复。" && installed(target->id),
          "repair after the other reader exited did not restore the verified DLL");
    restored.close();
    const DWORD original=GetFileAttributesW(module.c_str());
    check(original!=INVALID_FILE_ATTRIBUTES && SetFileAttributesW(module.c_str(),original|FILE_ATTRIBUTE_READONLY),"read-only fixture");
    std::wstring protectedMessage;
    const bool removed=removeLocal(target->id,&protectedMessage);
    SetFileAttributesW(module.c_str(),original);
    check(!removed && installed(target->id) && protectedMessage.find(L"无法修改组件文件")==0,"access failure was blamed on a foreign process");
    const auto beforeRemoval=inbox.serial;
    check(beginComponentAction(w,target->id,PanelComponentAction::remove,note),"explicit remove refused");
    finished(inbox,beforeRemoval);check(inbox.success && !installed(target->id),"explicit remove failed");
    const auto* large=package(PackId::ocrMain);
    check(large && fs::is_regular_file(fs::path(exe).parent_path()/"components"/large->asset),"offline cancellation fixture");
    check(beginComponentAction(w,large->id,PanelComponentAction::install,note),"explicit cancellation setup");
    check(beginComponentAction(w,large->id,PanelComponentAction::cancel,note),"explicit cancellation rejected");
    finished(inbox,beforeRemoval+1);
    check(!inbox.success && !installed(large->id),"cancelled package became visible");
}
}

int main(int argc,char** argv) {
    if(argc==3 && (std::string_view(argv[1])=="--hold-lease" || std::string_view(argv[1])=="--hold-file"))
        return holdInChild(files::fromUtf8(argv[2]),std::string_view(argv[1])=="--hold-file");
    if(argc!=1)return 2;
    fs::path profile;
    HWND w{};
    int result=1;
    try {
        profile=fs::temp_directory_path()/("OkApCompactComponents-"+files::uniqueId());
        check(fs::create_directory(profile),"private directory");
        const auto store=profile/L"store";
        check(SetEnvironmentVariableW(L"LOCALAPPDATA",profile.c_str()) && SetEnvironmentVariableW(L"OKAP_COMPONENT_HOME",store.c_str()),"private environment");
        check(!fs::exists(store) && !installedMask(),"fresh component state");
        gates();executionDependencies();
        check(!fs::exists(store),"passive availability checks created a component directory");
        Inbox box;WNDCLASSW cls{};cls.hInstance=GetModuleHandleW(nullptr);cls.lpszClassName=L"OkApCompactComponentFixture";cls.lpfnWndProc=windowProc;
        check(RegisterClassW(&cls)!=0,"fixture class");
        w=CreateWindowW(cls.lpszClassName,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,cls.hInstance,&box);
        check(w!=nullptr,"message-only owner");
        operations(w,box);result=0;
        std::puts("Empty-store gates, local and Korean language choices, lease ownership, cross-process contention, scoped install/repair/remove, and cancellation passed.");
    }catch(const std::exception& e){std::fprintf(stderr,"Compact component actions: %s\n",e.what());}
    closeManager();
    if(w)DestroyWindow(w);
    std::error_code ec;if(!profile.empty())fs::remove_all(profile,ec);
    return result;
}
