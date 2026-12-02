#ifndef UNICODE
#define UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#include <oleacc.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>
#include "tray_panel.h"
#include "job_numbers.h"

namespace {
namespace fs=std::filesystem;
using namespace lite;
void check(bool value,const char* why) { if(!value) throw std::runtime_error(why); }

struct Child {
    PROCESS_INFORMATION pi{};
    Child(const fs::path& exe,const std::wstring& args,const std::wstring& desk,bool suspended=false) {
        auto line=L"\""+exe.wstring()+L"\" "+args;
        auto dir=exe.parent_path().wstring();
        STARTUPINFOW si{}; si.cb=sizeof(si); si.lpDesktop=const_cast<wchar_t*>(desk.c_str());
        check(CreateProcessW(exe.c_str(),line.data(),nullptr,nullptr,FALSE,suspended?CREATE_SUSPENDED:0,
                             nullptr,dir.c_str(),&si,&pi)!=FALSE,"private launch failed");
    }
    Child(const Child&)=delete;
    ~Child() {
        if (WaitForSingleObject(pi.hProcess,0)==WAIT_TIMEOUT) {
            TerminateProcess(pi.hProcess,254); WaitForSingleObject(pi.hProcess,3000);
        }
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    }
    DWORD finish(DWORD timeout=6000) {
        check(WaitForSingleObject(pi.hProcess,timeout)==WAIT_OBJECT_0,"test child did not exit");
        DWORD code{}; check(GetExitCodeProcess(pi.hProcess,&code)!=FALSE,"exit code missing"); return code;
    }
    HWND window(const wchar_t* cls) const {
        auto end=GetTickCount64()+6000;
        do {
            HWND w=FindWindowW(cls,nullptr);
            DWORD pid{};
            if(w && GetWindowThreadProcessId(w,&pid) && pid==pi.dwProcessId) return w;
            if(WaitForSingleObject(pi.hProcess,20)!=WAIT_TIMEOUT) break;
        } while(GetTickCount64()<end);
        throw std::runtime_error("expected HWND missing on isolated desktop");
    }
    void memory(const char* scenario) const {
        PROCESS_MEMORY_COUNTERS_EX counters{}; counters.cb=sizeof(counters);
        check(GetProcessMemoryInfo(pi.hProcess,reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),sizeof(counters))!=FALSE,
              "memory accounting unavailable");
        std::printf("Standalone %s: private %.2f MiB, working set %.2f MiB\n",scenario,
                    double(counters.PrivateUsage)/1048576.,double(counters.WorkingSetSize)/1048576.);
    }
};
LRESULT send(HWND w,UINT msg,WPARAM a=0,LPARAM b=0) {
    DWORD_PTR result{};
    check(w && SendMessageTimeoutW(w,msg,a,b,SMTO_ABORTIFHUNG|SMTO_BLOCK,3000,&result),"window message timed out");
    return static_cast<LRESULT>(result);
}
struct Context { HDESK desktop; std::wstring name; fs::path exe; fs::path data; fs::path packages; };
// Explorer's right-click notification is idempotent. Each shell protocol accepts
// exactly its matching message. Neither requires a real cursor or taskbar here.
void clickTray(HWND owner) {
    constexpr UINT callback=WM_APP+2, icon=1;
    send(owner,callback,icon,WM_RBUTTONUP); // original NOTIFYICONDATA
    send(owner,callback,MAKEWPARAM(320,240),MAKELPARAM(WM_CONTEXTMENU,icon)); // version 4
}
void drainEvents(){
    MSG message{};
    while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)){
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}
template<class Ready> bool until(Ready ready,DWORD timeout) {
    const auto end=GetTickCount64()+timeout;
    for(;;){
        drainEvents();
        if(ready())return true;
        const auto now=GetTickCount64();if(now>=end)return false;
        MsgWaitForMultipleObjectsEx(0,nullptr,static_cast<DWORD>(std::min<ULONGLONG>(end-now,10)),
                                    QS_ALLINPUT,MWMO_INPUTAVAILABLE);
    }
}
bool menuClass(HWND w){
    wchar_t cls[64]{};if(!w || !GetClassNameW(w,cls,static_cast<int>(std::size(cls))))return false;
    return !wcscmp(cls,L"OkApTaskFlyout") || !wcscmp(cls,L"OkApTaskOptions") ||
           !wcscmp(cls,L"OkApTaskChoices") || !wcscmp(cls,L"OkApTaskChoiceGroup");
}
// Observe the specific process before resuming its first thread. This catches
// a menu that was shown and hidden between two visibility polls.
struct MenuEvents {
    static thread_local MenuEvents* active;
    MenuEvents* previous{};
    const DWORD pid;
    HWINEVENTHOOK objects{},foreground{};
    std::vector<HWND> known;
    unsigned shows{}, hides{}, destroys{}, focusChanges{}, foregroundChanges{};
    HWND expectedFocus{};
    explicit MenuEvents(DWORD id):pid(id){
        objects=SetWinEventHook(EVENT_OBJECT_CREATE,EVENT_OBJECT_FOCUS,nullptr,record,pid,0,WINEVENT_OUTOFCONTEXT);
        foreground=SetWinEventHook(EVENT_SYSTEM_FOREGROUND,EVENT_SYSTEM_FOREGROUND,nullptr,record,pid,0,WINEVENT_OUTOFCONTEXT);
        if(!objects || !foreground){
            if(objects)UnhookWinEvent(objects);if(foreground)UnhookWinEvent(foreground);
            throw std::runtime_error("install private menu event hooks");
        }
        previous=active;active=this;
    }
    ~MenuEvents(){active=previous;UnhookWinEvent(foreground);UnhookWinEvent(objects);}
    MenuEvents(const MenuEvents&)=delete;
    static void CALLBACK record(HWINEVENTHOOK hook,DWORD event,HWND w,LONG object,LONG child,DWORD,DWORD){
        auto* self=active;
        while(self && hook!=self->objects && hook!=self->foreground)self=self->previous;
        if(!self || !w)return;
        if(event==EVENT_OBJECT_FOCUS || event==EVENT_SYSTEM_FOREGROUND){
            if(self->expectedFocus && menuClass(GetAncestor(w,GA_ROOT))){
                if(event==EVENT_SYSTEM_FOREGROUND)++self->foregroundChanges;
                else if(w!=self->expectedFocus)++self->focusChanges;
            }
            return;
        }
        if(object!=OBJID_WINDOW || child!=CHILDID_SELF)return;
        auto found=std::find(self->known.begin(),self->known.end(),w);
        if(found==self->known.end()){
            if(!menuClass(w))return;
            self->known.push_back(w);
        }
        if(event==EVENT_OBJECT_SHOW)++self->shows;
        if(event==EVENT_OBJECT_HIDE)++self->hides;
        if(event==EVENT_OBJECT_DESTROY){
            ++self->destroys;
            self->known.erase(std::remove(self->known.begin(),self->known.end(),w),self->known.end());
        }
    }
    bool visible()const{
        for(auto cls:{L"OkApTaskFlyout",L"OkApTaskOptions",L"OkApTaskChoices",L"OkApTaskChoiceGroup"}){
            for(HWND w=FindWindowExW(nullptr,nullptr,cls,nullptr);w;w=FindWindowExW(nullptr,w,cls,nullptr)){
                DWORD current{};if(GetWindowThreadProcessId(w,&current) && current==pid && IsWindowVisible(w))return true;
            }
        }
        return false;
    }
    void quiet(unsigned before,const char* reason)const{
        const bool shown=until([&]{return shows!=before || visible();},210);
        if(shown)std::fprintf(stderr,"menu activity in PID %lu: %u -> %u show events, currently visible %d\n",pid,before,shows,visible());
        check(!shown,reason);
    }
};
thread_local MenuEvents* MenuEvents::active{};
void ordinaryLaunch(const Context& c,const wchar_t* args){
    Child other(c.exe,args,c.name,true);
    MenuEvents watching(other.pi.dwProcessId);
    check(ResumeThread(other.pi.hThread)!=DWORD(-1),"resume second launch");
    bool visible=false;
    check(until([&]{
        visible|=watching.visible();
        return WaitForSingleObject(other.pi.hProcess,0)==WAIT_OBJECT_0;
    },4000) && other.finish()==0,"secondary launch did not exit normally");
    drainEvents();
    check(!visible && !watching.shows,"secondary process displayed a separate menu");
}
enum class Boot { ordinary, debug, legacyDebug };
void silentLaunch(const Context& c,Boot mode) {
    const bool debugAtStart=mode==Boot::debug;
    const auto profile=c.data.parent_path()/(debugAtStart?L"cold-debug":mode==Boot::legacyDebug?L"legacy-debug":L"silent-launch");
    fs::create_directories(profile);
    check(SetEnvironmentVariableW(L"LOCALAPPDATA",profile.c_str())!=FALSE,"private launch profile");
    Child app(c.exe,debugAtStart?L"--debug":L"",c.name,true);
    MenuEvents watch(app.pi.dwProcessId);
    check(ResumeThread(app.pi.hThread)!=DWORD(-1),"resume cold launch");
    HWND owner{};bool flashed=false;
    check(until([&]{
        flashed|=watch.visible();
        auto w=FindWindowW(L"OkApLiteOverlay",nullptr);DWORD pid{};
        if(w && GetWindowThreadProcessId(w,&pid) && pid==app.pi.dwProcessId && GetPropW(w,L"OkAp.NativeJobs"))owner=w;
        return owner!=nullptr;
    },6000),"initial tray owner missing");
    check(!flashed,"cold startup briefly displayed a menu");
    watch.quiet(0,debugAtStart?"cold debug startup displayed a menu":"cold startup displayed a menu");
    if(mode==Boot::legacyDebug){
        send(owner,WM_APP+3,1);
        watch.quiet(0,"historical debug notice opened or flashed a menu");
    }else if(mode==Boot::ordinary){
        ordinaryLaunch(c,L"");
        watch.quiet(0,"a second ordinary launch opened or flashed the existing menu");
        check(app.window(L"OkApLiteOverlay")==owner,"second launch replaced original tray owner");
        send(owner,WM_APP+3,0); // old launcher notification; never an explicit tray click
        watch.quiet(0,"old ordinary launcher notification opened the menu");
    }
    send(owner,kPanelPin);
    clickTray(owner);
    auto root=app.window(L"OkApTaskFlyout"),category=GetDlgItem(root,firstPageId);
    check(IsWindowVisible(root) && until([&]{return watch.shows!=0;},1000),"explicit tray click or SHOW observer failed");
    send(category,BM_CLICK);
    constexpr int debugRow=firstDailyId+jobs::screenshot-1;
    check(bool(GetDlgItem(root,debugRow))==(mode!=Boot::ordinary),"incorrect initial or historical-notice debug visibility");
    if(mode==Boot::ordinary){
        send(category,BM_CLICK);send(category,BM_CLICK); // back to the trigger page
        send(GetDlgItem(root,202),WM_KEYDOWN,VK_RIGHT);
        auto side=app.window(L"OkApTaskOptions"),green=GetDlgItem(side,static_cast<int>(OptionId::Green)),
             yellow=GetDlgItem(side,static_cast<int>(OptionId::Yellow));
        send(green,WM_KEYDOWN,VK_DOWN);
        GUITHREADINFO initial{};initial.cbSize=sizeof(initial);
        check(until([&]{
            return GetGUIThreadInfo(app.pi.dwThreadId,&initial) && initial.hwndFocus==yellow &&
                   watch.shows>=2;
        },1000),"keyboard focus or observable second-level popup missing");
        // Drain accessibility notifications from the explicit keyboard action.
        until([]{return false;},140);
        const auto shown=watch.shows,hidden=watch.hides,destroyed=watch.destroys;
        watch.expectedFocus=yellow;
        ordinaryLaunch(c,L"");
        send(owner,WM_APP+3,0);
        until([]{return false;},230);
        GUITHREADINFO current{};current.cbSize=sizeof(current);
        check(app.window(L"OkApLiteOverlay")==owner && GetGUIThreadInfo(app.pi.dwThreadId,&current) &&
              current.hwndFocus==yellow && current.hwndActive==initial.hwndActive &&
              app.window(L"OkApTaskFlyout")==root && app.window(L"OkApTaskOptions")==side &&
              IsWindowVisible(root) && IsWindowVisible(side) && watch.shows==shown && watch.hides==hidden &&
              watch.destroys==destroyed && !watch.focusChanges && !watch.foregroundChanges,
              "repeat launch changed the open menu's visibility, identity or focus");
        watch.expectedFocus=nullptr;
        send(root,WM_CLOSE);until([]{return false;},80);
        const auto previouslyShown=watch.shows;
        ordinaryLaunch(c,L"--debug");
        watch.quiet(previouslyShown,"secondary debug launch displayed a menu");
        clickTray(owner);root=app.window(L"OkApTaskFlyout");
        for(int i=0;i<3&&!GetDlgItem(root,firstDailyId);++i)send(GetDlgItem(root,firstPageId),BM_CLICK);
        check(GetDlgItem(root,debugRow)!=nullptr,"secondary --debug did not enable diagnostic tasks");
    }
    send(owner,WM_CLOSE);check(app.finish()==0,"silent tray fixture did not exit");
    check(SetEnvironmentVariableW(L"LOCALAPPDATA",c.data.c_str())!=FALSE,"restore private default profile");
}
DWORD WINAPI work(void* argument) {
    auto& c=*static_cast<Context*>(argument);
    try {
        check(SetThreadDesktop(c.desktop)!=FALSE,"could not attach private desktop");
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        check(!FindWindowW(L"UnityWndClass",nullptr),"the private desktop must have no game");
        silentLaunch(c,Boot::ordinary);
        silentLaunch(c,Boot::debug);
        silentLaunch(c,Boot::legacyDebug);
        std::puts("Cold, repeated and historical debug launches stayed hidden; explicit tray input and the open menu's keyboard focus were preserved.");
        { Child invalid(c.exe,L"-h -t 99",c.name); check(invalid.finish()==2,"invalid CLI succeeded"); }
        { Child help(c.exe,L"-h --help",c.name); check(help.finish()==0,"noninteractive help failed"); }
        for (const auto* selector:{L"HomeOrderTask",L"TestTeleportTask"}) {
            Child missing(c.exe,std::wstring(L"--headless --exit --task ")+selector,c.name);
            check(missing.finish()==5,"new optional job started without its required component");
        }
        { Child missing(c.exe,L"-h -t 2 -e",c.name); check(missing.finish()==5,"missing component in a headless job must not prompt or idle"); }
        {
            Child app(c.exe,L"",c.name);
            HWND owner=app.window(L"OkApLiteOverlay");
            for(int i=0;i<100 && !GetPropW(owner,L"OkAp.NativeJobs");++i) Sleep(20);
            check(GetPropW(owner,L"OkAp.NativeJobs")!=nullptr,"versioned job API missing");
            Sleep(1200);
            app.memory("idle, no selected tasks");
            check(!fs::exists(c.data/L"ok-ap-lite"/L"ocr") && !fs::exists(c.data/L"ok-ap-lite"/L"vision"),
                  "idle tray eagerly extracted recognition resources");
            check(!fs::exists(c.data/L"components"),"starter setup installed unsolicited components");
            send(owner,kPanelPin); // Keep the popup available on a desktop without Explorer.
            clickTray(owner);
            HWND root=app.window(L"OkApTaskFlyout");
            HWND category=GetDlgItem(root,firstPageId);
            HWND high[]{GetDlgItem(root,kPanelPauseId),GetDlgItem(root,kPanelOverlayId),GetDlgItem(root,104),GetDlgItem(root,105)};
            check(category && high[0] && high[1] && high[2] && high[3],"tray entry points missing");
            send(category,BM_CLICK);
            check(GetDlgItem(root,firstDailyId) && !GetDlgItem(root,201),"category click did not replace task list");
            send(category,BM_CLICK);
            check(GetDlgItem(root,kAccountsRow) && high[0]==GetDlgItem(root,kPanelPauseId),"management page lost high-frequency commands");
            send(category,BM_CLICK);
            check(GetDlgItem(root,201) && root==app.window(L"OkApTaskFlyout"),"returning to triggers recreated popup");
            send(GetDlgItem(root,202),WM_KEYDOWN,VK_RIGHT);
            HWND sub=app.window(L"OkApTaskOptions");
            send(GetDlgItem(sub,static_cast<int>(OptionId::Green)),BM_CLICK);
            auto ini=c.data/L"ok-ap-lite"/L"settings.ini";
            check(GetPrivateProfileIntW(L"StarLink",L"Green",1,ini.c_str())==0,"normal menu did not save the color option");
            app.memory("tray and task options open");
            send(sub,WM_CLOSE);
            send(root,WM_CLOSE);
            send(owner,kPanelToggle,kDialogId);
            {
                Child trigger(c.exe,L"-h --task AutoSprintTask",c.name);
                auto until=GetTickCount64()+4000;
                while(GetTickCount64()<until && send(owner,WM_APP+91,1)!=0) Sleep(30);
                check(send(owner,WM_APP+91,1)==0,"named trigger was not leased to the CLI process");
                clickTray(owner);root=app.window(L"OkApTaskFlyout");
                check(send(GetDlgItem(root,204),BM_GETCHECK)==BST_CHECKED && send(GetDlgItem(root,201),BM_GETCHECK)==BST_UNCHECKED,
                      "named trigger did not isolate its temporary task selection");
                check(GetPrivateProfileIntW(L"Tasks",L"Dialogs",0,ini.c_str())==1 &&
                      GetPrivateProfileIntW(L"Tasks",L"Sprint",0,ini.c_str())==0,"CLI overwrote persisted GUI switches");
                send(root,WM_CLOSE);
            }
            for(int i=0;i<100 && send(owner,WM_APP+91,1)==0;++i)Sleep(20);
            check(send(owner,WM_APP+91,1)==1,"caller exit did not release the named trigger");
            send(owner,WM_CLOSE); check(app.finish()==0,"tray did not close cleanly");
        }
        for(const wchar_t* id:{L"runtime",L"vision"}) {
            Child install(c.exe,L"-h --install-component "+std::wstring(id)+L" --package-dir \""+c.packages.wstring()+L"\"",c.name);
            check(install.finish(25000)==0,"explicit offline component installation failed");
        }
        for(const auto* args:{L"-h -t 2 -e",L"-h -t 2"}) {
            Child job(c.exe,args,c.name);
            HWND owner=job.window(L"OkApLiteOverlay");
            Sleep(200);
            check(!GetPropW(owner,L"OkAp.HasTray") && !FindWindowW(L"OkApTaskFlyout",nullptr),"headless job created UI");
            check(send(owner,WM_APP+91,1)==0 && send(owner,WM_APP+90,3)==0,"headless job was not exclusive");
            send(owner,kPanelPause);
            send(owner,WM_TIMER,7);
            check(send(owner,WM_APP+91,1)==0,"a paused initial game wait expired");
            send(owner,kPanelPause);
            send(owner,WM_TIMER,7); // Deliver the re-armed initial game timeout.
            check(job.finish()==1,"failed headless task did not return failure and exit");
        }
        for(const auto* args:{L"--headless --task HomeDailyTask --exit",L"--headless --task HomeDailyTask"}) {
            Child app(c.exe,L"",c.name);
            HWND owner=app.window(L"OkApLiteOverlay");send(owner,WM_NULL);
            Child forwarded(c.exe,args,c.name);
            const auto limit=GetTickCount64()+9000;
            bool active=false;
            while(GetTickCount64()<limit && WaitForSingleObject(forwarded.pi.hProcess,25)==WAIT_TIMEOUT) {
                owner=FindWindowW(L"OkApLiteOverlay",nullptr);DWORD pid{};
                if(!owner || !GetWindowThreadProcessId(owner,&pid) || pid!=app.pi.dwProcessId)continue;
                DWORD_PTR state{};
                active=SendMessageTimeoutW(owner,WM_APP+91,1,0,SMTO_ABORTIFHUNG,250,&state) && state==0;
                if(active)break;
            }
            if(!active) {
                DWORD code{};GetExitCodeProcess(forwarded.pi.hProcess,&code);
                std::fprintf(stderr,"forwarded job exit code %lu, host alive %d\n",code,WaitForSingleObject(app.pi.hProcess,0)==WAIT_TIMEOUT);
                throw std::runtime_error("a forwarded job was not accepted after in-process runtime handoff");
            }
            send(owner,WM_CLOSE);check(app.finish()==0,"host did not shut down");
            check(forwarded.finish()!=0,"waiting headless caller reported success after its host vanished");
        }
        return 0;
    } catch(const std::exception& err) { std::fprintf(stderr,"standalone regression: %s (Win32 %lu)\n",err.what(),GetLastError()); return 1; }
}
}
int main() {
    wchar_t module[32768]{};
    if(!GetModuleFileNameW(nullptr,module,32768)) return 1;
    const std::wstring name=L"OkApStandaloneTest-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64());
    const auto temp=fs::temp_directory_path()/name;
    try {
        check(fs::create_directory(temp),"unique private profile creation failed");
        auto app=temp/L"program"; auto data=temp/L"profile";
        fs::create_directory(app); fs::create_directory(data);
        const auto exe=app/L"ok-ap-tray.exe";
        fs::copy_file(fs::path(module).parent_path()/exe.filename(),exe);
        check(SetEnvironmentVariableW(L"LOCALAPPDATA",data.c_str())!=FALSE,"failed to isolate app preferences");
        check(SetEnvironmentVariableW(L"OKAP_COMPONENT_HOME",(data/L"components").c_str())!=FALSE,"failed to isolate component store");
        HDESK desktop=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
        check(desktop!=nullptr,"private desktop unavailable");
        Context context{desktop,name,exe,data,fs::path(module).parent_path()/L"components"};
        HANDLE worker=CreateThread(nullptr,0,work,&context,0,nullptr);
        check(worker!=nullptr,"private test worker unavailable");
        WaitForSingleObject(worker,INFINITE);
        DWORD rc=1; GetExitCodeThread(worker,&rc); CloseHandle(worker); CloseDesktop(desktop);
        std::printf("Standalone Windows x64 executable: %llu bytes\n",static_cast<unsigned long long>(fs::file_size(exe)));
        fs::remove_all(temp);
        return static_cast<int>(rc);
    } catch (const std::exception& err) { std::fprintf(stderr,"standalone setup: %s\n",err.what()); return 1; }
}
