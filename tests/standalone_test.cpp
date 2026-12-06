#ifndef UNICODE
#define UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#include <shellapi.h>
#include <oleacc.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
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
    HWND currentWindow(const wchar_t* cls) const {
        for(HWND w=FindWindowExW(nullptr,nullptr,cls,nullptr);w;w=FindWindowExW(nullptr,w,cls,nullptr)){
            DWORD pid{};
            if(GetWindowThreadProcessId(w,&pid) && pid==pi.dwProcessId)return w;
        }
        return nullptr;
    }
    HWND window(const wchar_t* cls) const {
        auto end=GetTickCount64()+6000;
        do {
            if(auto w=currentWindow(cls))return w;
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
LRESULT sendFrom(int line,HWND w,UINT msg,WPARAM a=0,LPARAM b=0) {
    DWORD_PTR result{};
    DWORD pid{};const auto tid=w?GetWindowThreadProcessId(w,&pid):0;
    wchar_t cls[64]{};if(tid)GetClassNameW(w,cls,static_cast<int>(std::size(cls)));
    const int id=tid?GetDlgCtrlID(w):-1;
    SetLastError(ERROR_SUCCESS);
    if(!w || !SendMessageTimeoutW(w,msg,a,b,SMTO_ABORTIFHUNG|SMTO_BLOCK,3000,&result)) {
        const auto error=w?GetLastError():ERROR_INVALID_WINDOW_HANDLE;
        std::fprintf(stderr,"standalone_test.cpp:%d: message 0x%X, wParam %llu, HWND %p, PID %lu, TID %lu, class %ls, control %d, Win32 %lu\n",
                     line,msg,static_cast<unsigned long long>(a),static_cast<void*>(w),pid,tid,cls,id,error);
        SetLastError(error);throw std::runtime_error("window message was not delivered");
    }
    return static_cast<LRESULT>(result);
}
#define send(...) sendFrom(__LINE__,__VA_ARGS__)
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
void closeMenu(const Child& app, HWND expectedRoot, HWND expectedSide=nullptr) {
    // A sidepane can close on focus/leave before the caller begins cleanup. The
    // root owns that pane; only close the verified, still-live root and wait for both.
    if(auto root=app.currentWindow(L"OkApTaskFlyout")) {
        check(root==expectedRoot && PostMessageW(root,WM_CLOSE,0,0),"could not close the expected tray menu");
    }
    check(until([&]{
        return !IsWindow(expectedRoot) && (!expectedSide || !IsWindow(expectedSide)) &&
               !app.currentWindow(L"OkApTaskFlyout") && !app.currentWindow(L"OkApTaskOptions");
    },3000),"tray menu or owned options survived close");
}
HWND activeJobWindow(const Child& app,WPARAM serial,HWND retiring=nullptr) {
    HWND result{};
    check(until([&]{
        if(WaitForSingleObject(app.pi.hProcess,0)!=WAIT_TIMEOUT)return true;
        auto window=app.currentWindow(L"OkApLiteOverlay");
        if(!window || window==retiring || !GetPropW(window,L"OkAp.NativeJobs") ||
           reinterpret_cast<INT_PTR>(GetPropW(window,L"OkAp.JobProtocol"))!=3)return false;
        constexpr UINT status=WM_APP+91,prepare=WM_APP+123;
        constexpr UINT flags=SMTO_ABORTIFHUNG|SMTO_ERRORONEXIT;
        DWORD_PTR state{},exclusive{};
        const auto basic=static_cast<WPARAM>(-static_cast<INT_PTR>(kStarId));
        if(!SendMessageTimeoutW(window,status,serial,0,flags,350,&state) || state!=0 ||
           !SendMessageTimeoutW(window,prepare,basic,0,flags,350,&exclusive) || exclusive!=3 ||
           window!=app.currentWindow(L"OkApLiteOverlay"))return false;
        result=window;return true;
    },10000) && result,"live job serial never reached its current protocol owner");
    return result;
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
        closeMenu(app,root,side);until([]{return false;},80);
        const auto previouslyShown=watch.shows;
        ordinaryLaunch(c,L"--debug");
        watch.quiet(previouslyShown,"secondary debug launch displayed a menu");
        clickTray(owner);root=app.window(L"OkApTaskFlyout");
        for(int i=0;i<3&&!GetDlgItem(root,firstDailyId);++i)send(GetDlgItem(root,firstPageId),BM_CLICK);
        check(GetDlgItem(root,debugRow)!=nullptr,"secondary --debug did not enable diagnostic tasks");
    }
    check(PostMessageW(owner,WM_CLOSE,0,0) && app.finish()==0,"silent tray fixture did not exit");
    check(SetEnvironmentVariableW(L"LOCALAPPDATA",c.data.c_str())!=FALSE,"restore private default profile");
}
HWND visibleDialog(DWORD pid) {
    for (HWND w = FindWindowExW(nullptr, nullptr, L"#32770", nullptr); w;
         w = FindWindowExW(nullptr, w, L"#32770", nullptr)) {
        DWORD candidate{};
        if (GetWindowThreadProcessId(w, &candidate) && candidate == pid && IsWindowVisible(w))
            return w;
    }
    return nullptr;
}

// A receiver on this test's private desktop only. Exercise the real shell32
// exchange, accepting an add and a version request from the fixture owner.
struct TestTaskbar {
    HWND owner{}, window{};
    bool accepting{}, icon{};
    unsigned adds{}, versions{}, deletes{};
    static LRESULT CALLBACK proc(HWND w, UINT message, WPARAM from, LPARAM param) {
        if (message == WM_NCCREATE)
            SetWindowLongPtrW(
                w, GWLP_USERDATA,
                reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(param)->lpCreateParams));
        auto* bar = reinterpret_cast<TestTaskbar*>(GetWindowLongPtrW(w, GWLP_USERDATA));
        if (message != WM_COPYDATA || !bar || reinterpret_cast<HWND>(from) != bar->owner)
            return DefWindowProcW(w, message, from, param);
        const auto* copy = reinterpret_cast<const COPYDATASTRUCT*>(param);
        DWORD header[7]{};
        if (!copy || copy->dwData != 1 || !copy->lpData || copy->cbData < sizeof(header))
            return FALSE;
        std::memcpy(header, copy->lpData, sizeof(header));
        if (header[0] != 0x34753423 || header[4] != 1)
            return FALSE; // shell signature and notification ID
        switch (header[1]) {
        case NIM_ADD:
            if ((header[5] & (NIF_MESSAGE | NIF_ICON)) != (NIF_MESSAGE | NIF_ICON) || header[6] != WM_APP + 2)
                return FALSE;
            ++bar->adds;
            bar->icon = bar->accepting;
            return bar->icon;
        case NIM_MODIFY:
            return bar->icon;
        case NIM_SETVERSION: {
            // COPYDATA uses a 32-bit notification descriptor. uVersion follows
            // six header DWORDs, szTip[128], two state DWORDs and szInfo[256].
            constexpr size_t at = 2 * sizeof(DWORD) + 8 * sizeof(DWORD) + (128 + 256) * sizeof(wchar_t);
            DWORD version{};
            if (!bar->icon || copy->cbData < at + sizeof(version))
                return FALSE;
            std::memcpy(&version, static_cast<const BYTE*>(copy->lpData) + at, sizeof(version));
            if (version != NOTIFYICON_VERSION_4)
                return FALSE;
            ++bar->versions;
            return TRUE;
        }
        case NIM_DELETE:
            if (bar->icon) {
                bar->icon = false;
                ++bar->deletes;
                return TRUE;
            }
            return FALSE;
        default:
            return FALSE;
        }
    }
    explicit TestTaskbar(HWND controller) : owner(controller) {
        WNDCLASSW cls{};
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpszClassName = L"Shell_TrayWnd";
        cls.lpfnWndProc = proc;
        check(RegisterClassW(&cls) != 0, "register private taskbar receiver");
        window = CreateWindowExW(WS_EX_TOOLWINDOW, cls.lpszClassName, L"Private tray receiver", WS_POPUP, 0, 0,
                                 1, 1, nullptr, nullptr, cls.hInstance, this);
        check(window != nullptr, "create private taskbar receiver");
    }
    ~TestTaskbar() {
        if (window)
            DestroyWindow(window);
        UnregisterClassW(L"Shell_TrayWnd", GetModuleHandleW(nullptr));
    }
};

void shellRecovery(const Context& c) {
    check(!FindWindowW(L"Shell_TrayWnd", nullptr), "private recovery desktop must start without a shell");
    const auto profile = c.data.parent_path() / L"taskbar-recovery";
    fs::create_directories(profile);
    check(SetEnvironmentVariableW(L"LOCALAPPDATA", profile.c_str()) != FALSE, "private taskbar profile");
    Child app(c.exe, L"", c.name);
    const auto owner = app.window(L"OkApLiteOverlay");
    constexpr UINT_PTR retry = 3;
    // Deliver the five real retry-timer messages without waiting ten seconds in CI.
    // The following posted page preference is a FIFO acknowledgement from the GUI loop.
    for (int i = 0; i < 6; ++i)
        check(PostMessageW(owner, WM_TIMER, retry, 0) != FALSE, "post retry");
    check(PostMessageW(owner, kPanelPageChanged, static_cast<WPARAM>(PanelPage::manage), 0) != FALSE,
          "post barrier");
    const auto ini = profile / L"ok-ap-lite" / L"menu.ini";
    check(until(
              [&] {
                  return visibleDialog(app.pi.dwProcessId) ||
                         WaitForSingleObject(app.pi.hProcess, 0) == WAIT_OBJECT_0 ||
                         GetPrivateProfileIntW(L"Menu", L"Page", 0, ini.c_str()) ==
                             static_cast<unsigned>(PanelPage::manage);
              },
              3000),
          "retry burst never returned to its message loop");
    check(!visibleDialog(app.pi.dwProcessId) && WaitForSingleObject(app.pi.hProcess, 0) == WAIT_TIMEOUT,
          "losing the taskbar opened an error dialog or exited the resident");
    TestTaskbar bar(owner);
    check(!until([&] { return bar.adds != 0; }, 2200),
          "fast retry timer kept polling after the no-shell burst");
    const auto taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    check(taskbarCreated && PostMessageW(owner, taskbarCreated, 0, 0), "notify only the isolated owner");
    check(until([&] { return bar.adds > 0; }, 2000),
          "TaskbarCreated did not retry the actual notification icon");
    bar.accepting = true; // Explorer can announce itself before its notification area is ready.
    check(until([&] { return bar.versions > 0; }, 4500) && bar.icon && bar.adds >= 2,
          "new taskbar never acquired a versioned icon");
    const auto adds = bar.adds;
    check(PostMessageW(owner, WM_TIMER, retry, 0) != FALSE, "deliver a stale queued retry");
    check(!until([&] { return bar.adds != adds || visibleDialog(app.pi.dwProcessId); }, 2200),
          "healthy tray kept retrying or prompted");
    // Only a successful NIM_SETVERSION lets this v4-only select through.
    check(PostMessageW(owner, WM_APP + 2, MAKEWPARAM(320, 240), MAKELPARAM(NIN_KEYSELECT, 1)) != FALSE,
          "v4 select");
    HWND recoveredMenu{};
    check(until(
              [&] {
                  auto menu = FindWindowW(L"OkApTaskFlyout", nullptr);
                  DWORD pid{};
                  if (menu && GetWindowThreadProcessId(menu, &pid) && pid == app.pi.dwProcessId &&
                      IsWindowVisible(menu)) {
                      recoveredMenu = menu;
                      return true;
                  }
                  return false;
              },
              2500),
          "recovered icon could not open the tray menu");
    closeMenu(app, recoveredMenu);
    {
        Child wake(c.exe, L"", c.name);
        check(wake.finish() == 0, "repeat launch wakeup caller did not exit cleanly");
    }
    HWND wokenMenu{};
    check(until(
              [&] {
                  auto menu = FindWindowW(L"OkApTaskFlyout", nullptr);
                  DWORD pid{};
                  if (menu && GetWindowThreadProcessId(menu, &pid) && pid == app.pi.dwProcessId &&
                      IsWindowVisible(menu)) {
                      wokenMenu = menu;
                      return true;
                  }
                  return false;
              },
              2500),
          "repeat launch with active tray did not wake the tray menu");
    closeMenu(app, wokenMenu);
    check(PostMessageW(owner, WM_CLOSE, 0, 0) != FALSE, "close private resident");
    check(until([&] { return WaitForSingleObject(app.pi.hProcess, 0) == WAIT_OBJECT_0; }, 4000) &&
              app.finish() == 0 && bar.deletes == 1,
          "recovered icon or resident did not shut down cleanly");
    check(SetEnvironmentVariableW(L"LOCALAPPDATA", c.data.c_str()) != FALSE, "restore private default profile");
    std::printf("No-shell retry exhaustion stayed silent; TaskbarCreated and real shell32 receipts: %u adds, "
                "%u version-4 acknowledgements, %u deletes.\n",
                bar.adds, bar.versions, bar.deletes);
}

DWORD WINAPI work(void* argument) {
    auto& c=*static_cast<Context*>(argument);
    try {
        check(SetThreadDesktop(c.desktop)!=FALSE,"could not attach private desktop");
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        check(!FindWindowW(L"UnityWndClass",nullptr),"the private desktop must have no game");
        shellRecovery(c);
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
            closeMenu(app,root,sub);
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
                closeMenu(app,root);
            }
            for(int i=0;i<100 && send(owner,WM_APP+91,1)==0;++i)Sleep(20);
            check(send(owner,WM_APP+91,1)==1,"caller exit did not release the named trigger");
            check(PostMessageW(owner,WM_CLOSE,0,0) && app.finish()==0,"tray did not close cleanly");
        }
        for(const wchar_t* id:{L"runtime",L"vision"}) {
            Child install(c.exe,L"-h --install-component "+std::wstring(id)+L" --package-dir \""+c.packages.wstring()+L"\"",c.name);
            check(install.finish(25000)==0,"explicit offline component installation failed");
        }
        for(const auto* args:{L"-h -t 2 -e",L"-h -t 2"}) {
            Child job(c.exe,args,c.name);
            HWND owner=activeJobWindow(job,1);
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
            const HWND starter=app.window(L"OkApLiteOverlay");
            check(until([&]{return reinterpret_cast<INT_PTR>(GetPropW(starter,L"OkAp.JobProtocol"))==3;},3000),
                  "starter did not publish its forwarding protocol");
            Child forwarded(c.exe,args,c.name);
            auto owner=activeJobWindow(app,1,starter);
            check(WaitForSingleObject(forwarded.pi.hProcess,0)==WAIT_TIMEOUT,"headless caller did not wait for the actual job");
            check(PostMessageW(owner,WM_CLOSE,0,0) && app.finish()==0,"host did not shut down");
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
