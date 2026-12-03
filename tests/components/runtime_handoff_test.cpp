#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include "tray_panel.h"
#include "device/runtime_settings.h"
#include "job_numbers.h"
#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace {
namespace fs = std::filesystem;
void check(bool value, const char* why) { if (!value) throw std::runtime_error(why); }

struct Child {
    PROCESS_INFORMATION pi{};
    Child(const fs::path& file, const std::wstring& args, const std::wstring& desktop) {
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.lpDesktop = const_cast<wchar_t*>(desktop.c_str());
        auto line = L"\"" + file.wstring() + L"\" " + args;
        check(CreateProcessW(file.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr,
                             file.parent_path().c_str(), &startup, &pi) != FALSE, "start isolated child");
    }
    Child(const Child&) = delete;
    ~Child() {
        if (WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT) {
            TerminateProcess(pi.hProcess, 254);
            WaitForSingleObject(pi.hProcess, 3000);
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    DWORD finish() const {
        check(WaitForSingleObject(pi.hProcess, 15000) == WAIT_OBJECT_0, "child did not finish");
        DWORD code = 255;
        check(GetExitCodeProcess(pi.hProcess, &code) != FALSE, "read isolated exit code");
        return code;
    }
    HWND find(const wchar_t* name, bool wait = true) const {
        const auto end = GetTickCount64() + 15000;
        do {
            DWORD pid{};
            const HWND w = FindWindowW(name, nullptr);
            if (w && GetWindowThreadProcessId(w, &pid) && pid == pi.dwProcessId) return w;
            if (!wait || WaitForSingleObject(pi.hProcess, 30) != WAIT_TIMEOUT) break;
        } while (GetTickCount64() < end);
        return nullptr;
    }
    static bool moduleLoaded(DWORD pid,const wchar_t* name) {
        HANDLE snap=INVALID_HANDLE_VALUE;
        for(unsigned i=0;i<50;++i) {
            snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
            if(snap!=INVALID_HANDLE_VALUE || GetLastError()!=ERROR_BAD_LENGTH)break;
            Sleep(10);
        }
        check(snap != INVALID_HANDLE_VALUE, "inspect isolated module list");
        MODULEENTRY32W module{};
        module.dwSize = sizeof(module);
        bool found = false;
        if (Module32FirstW(snap, &module)) do {
                found = !_wcsicmp(module.szModule, name);
        } while (!found && Module32NextW(snap, &module));
        CloseHandle(snap);
        return found;
    }
    static bool runtimeLoaded(DWORD pid) { return moduleLoaded(pid,L"okap-runtime.dll"); }
    bool runtimeLoaded() const { return runtimeLoaded(pi.dwProcessId); }
};
void post(HWND w, UINT msg, WPARAM arg = 0, LPARAM data = 0) {
    DWORD_PTR result{};
    if(!w || !SendMessageTimeoutW(w,msg,arg,data,SMTO_ABORTIFHUNG,4000,&result)) {
        std::fprintf(stderr,"missing control or message failure: message=%u target=%p\n",unsigned(msg),static_cast<void*>(w));
        check(false,"message to isolated owner");
    }
}
// Simulate Explorer's context click. The host accepts the callback format for its negotiated tray version.
void openTrayMenu(HWND owner) {
    post(owner,WM_APP+2,1,MAKELPARAM(WM_CONTEXTMENU,1));
    post(owner,WM_APP+2,1,WM_RBUTTONUP);
}
struct Scenario { fs::path exe, packs, profile, store; std::wstring name; HDESK desktop; };
std::wstring caption(HWND w) {
    wchar_t text[512]{};
    post(w,WM_GETTEXT,std::size(text),reinterpret_cast<LPARAM>(text));
    return text;
}
void fits(HWND w, int allowance) {
    const auto text=caption(w);
    RECT rc{}, winRc{}; GetClientRect(w,&rc); GetWindowRect(GetParent(w),&winRc);
    HDC dc=GetDC(w);
    check(dc && !text.empty(),"translated control missing");
    // GDI handles belong to their creating process. Measure the actual compact
    // menu font at the private window's DPI.
    const int dpi = GetDpiForWindow(w);
    const auto description = lite::trayMenuFont(dpi);
    const HFONT localFont = CreateFontIndirectW(&description);
    const auto old = localFont ? SelectObject(dc, localFont) : nullptr;
    SIZE size{};
    const bool ok = old && old != HGDI_ERROR &&
                    GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size);
    if (old && old != HGDI_ERROR) SelectObject(dc, old);
    if (localFont) DeleteObject(localFont);
    ReleaseDC(w, dc);
    const bool cappedAtMax = (winRc.right - winRc.left) >= MulDiv(178, dpi, 96) &&
                             rc.right >= MulDiv(168, dpi, 96);
    if(!ok || (size.cx+MulDiv(allowance,dpi,96)>rc.right && !cappedAtMax)) {
        std::fprintf(stderr,"control %d: glyph %ld px, width %ld px, popup %ld px, allowance %d DIP\n",
                     GetDlgCtrlID(w),size.cx,rc.right,winRc.right-winRc.left,allowance);
        check(false,"translated control clipped");
    }
}
constexpr int partyCaptureRow = 20000, newAccountRow = 4002, firstScheduleRow = 10000, embeddedEdit = 2198;
HWND details(const Child& tray, HWND menu, int firstRow) {
    const auto side = tray.find(L"OkApTaskOptions", false);
    check(side && IsWindowVisible(side) && GetWindow(side, GW_OWNER) == menu && GetDlgItem(side, firstRow),
          "management action did not reach the existing compact submenu");
    return side;
}
void languages(Scenario& c,const Child& tray,HWND owner,HWND menu) {
    Child install(c.exe,
                  L"--headless --install-component ui-locales --package-dir \"" + c.packs.wstring() + L"\"",
                  c.name);
    check(install.finish()==0,"could not install the real interface catalogs");
    post(owner,lite::kComponentsChanged);
    auto select=[&](int lang){post(owner,lite::kPanelOption,static_cast<WPARAM>(lite::OptionId::UiLanguage),lang);};
    select(3);
    // The management branch can be the saved page after an explicit shortcut.
    for (int i = 0; i < 3 && !GetDlgItem(menu, 201); ++i)
        post(GetDlgItem(menu, lite::firstPageId), BM_CLICK);
    check(caption(GetDlgItem(menu,201))==L"Skip Dialog","live English tray label");
    post(GetDlgItem(menu,lite::firstPageId),BM_CLICK);
    check(caption(GetDlgItem(menu,lite::firstDailyId))==L"Daily Run","English daily menu");
    post(GetDlgItem(menu,lite::firstPageId),BM_CLICK);
    check(caption(GetDlgItem(menu,lite::kCharactersRow))==L"Character Management","English management menu");
    fits(GetDlgItem(menu, lite::kCharactersRow), 24);
    post(owner, lite::kOpenCharacters);
    auto side = details(tray, menu, partyCaptureRow);
    check(caption(GetDlgItem(side, partyCaptureRow)) == L"Capture party portraits",
          "English character actions");
    fits(GetDlgItem(side, partyCaptureRow), 12);

    post(owner,lite::kManageSettings,lite::kAccountsRow);
    side = details(tray, menu, newAccountRow);
    post(GetDlgItem(side, newAccountRow), BM_CLICK);
    const auto edit = GetDlgItem(side, embeddedEdit);
    check(edit && IsWindowVisible(edit), "account name editor did not open inside its own row");
    post(edit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"Capture party portraits"));
    select(4);
    check(caption(GetDlgItem(menu, lite::kCharactersRow)) == L"キャラクター管理", "live Japanese root label");
    check(GetDlgItem(side, embeddedEdit) == edit && caption(edit) == L"Capture party portraits",
          "changing the interface language replaced user-entered text");
    post(edit, WM_KEYDOWN, VK_ESCAPE);
    post(owner, lite::kOpenCharacters);
    side = details(tray, menu, partyCaptureRow);
    check(caption(GetDlgItem(side, partyCaptureRow)) == L"パーティーの顔アイコンを撮影",
          "Japanese character actions");
    fits(GetDlgItem(side, partyCaptureRow), 12);
    select(6);
    check(caption(GetDlgItem(menu, lite::kCharactersRow)) == L"Gestión de personajes" &&
              caption(GetDlgItem(side, partyCaptureRow)) == L"Capturar retratos del equipo",
          "live Spanish compact menu and actions");
    fits(GetDlgItem(menu, lite::kCharactersRow), 24);
    fits(GetDlgItem(side, partyCaptureRow), 12);
    select(0);
    check(caption(GetDlgItem(menu, lite::kCharactersRow)) == L"角色管理" &&
              caption(GetDlgItem(side, partyCaptureRow)) == L"截取队伍头像",
          "did not return to the default compact interface");
}

constexpr UINT hideGame=WM_APP+181;
LRESULT CALLBACK fakeProc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    if(msg==hideGame) {ShowWindow(w,SW_HIDE);return 0;}
    if(msg==WM_DESTROY){PostQuitMessage(0);return 0;}
    return DefWindowProcW(w,msg,wp,lp);
}
int fixtureGame(const fs::path& exe) {
    wchar_t desktop[256]{};DWORD bytes{};
    if(!GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_NAME,desktop,sizeof(desktop),&bytes) ||
       std::wstring_view(desktop).rfind(L"OkApRuntimeTest-",0)!=0 ||
       !fs::is_regular_file(exe.parent_path()/"allow-test-fixture"))return 83;
    {
        std::ofstream mark(exe.parent_path()/"launch-count",std::ios::binary|std::ios::app);
        mark.put(std::wcsstr(GetCommandLineW(),L"-start=azurpromilia_launcher")?'Y':'N');
    }
    WNDCLASSW wc{};wc.lpfnWndProc=fakeProc;wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=L"UnityWndClass";
    if(!RegisterClassW(&wc))return 84;
    HWND w=CreateWindowExW(0,wc.lpszClassName,L"Isolated game preferences fixture",WS_OVERLAPPEDWINDOW,
                            20,20,840,520,nullptr,nullptr,wc.hInstance,nullptr);
    if(!w)return 85;
    ShowWindow(w,SW_SHOWNOACTIVATE);
    MSG msg{};
    while(GetMessageW(&msg,nullptr,0,0)>0){TranslateMessage(&msg);DispatchMessageW(&msg);}
    return 0;
}
struct LaunchedGame {
    HWND w{};
    HANDLE process{};
    ~LaunchedGame(){
        if(process && WaitForSingleObject(process,0)==WAIT_TIMEOUT){
            if(w)PostMessageW(w,WM_CLOSE,0,0);
            if(WaitForSingleObject(process,2000)==WAIT_TIMEOUT)TerminateProcess(process,97);
        }
        if(process)CloseHandle(process);
    }
    void wait(const fs::path& expected) {
        const auto end=GetTickCount64()+12000;
        while(GetTickCount64()<end) {
            HWND found=FindWindowW(L"UnityWndClass",L"Isolated game preferences fixture");
            DWORD pid{};
            if(found && GetWindowThreadProcessId(found,&pid)) {
                HANDLE h=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE|PROCESS_TERMINATE,FALSE,pid);
                wchar_t path[32768]{};DWORD n=std::size(path);
                if(h && QueryFullProcessImageNameW(h,0,path,&n) && !_wcsicmp(path,expected.c_str())) {
                    w=found;process=h;return;
                }
                if(h)CloseHandle(h);
            }
            Sleep(25);
        }
        check(false,"auto-start did not launch the selected fixture on the private desktop");
    }
};
void startupAndExit(Scenario& c) {
    wchar_t self[32768]{};
    check(GetModuleFileNameW(nullptr,self,std::size(self))!=0,"locate fixture executable");
    const auto sandbox=c.profile/"general-controls";
    const auto data=sandbox/"ok-ap-lite",ini=data/"settings.ini",game=sandbox/"AzurPromilia.exe";
    check(fs::create_directories(data) && fs::copy_file(self,game),"stage private game executable");
    std::ofstream(sandbox/"allow-test-fixture").put('1');
    check(SetEnvironmentVariableW(L"LOCALAPPDATA",sandbox.c_str())!=FALSE,"select preferences profile");
    auto set=[&](const wchar_t* key,const wchar_t* value){
        check(WritePrivateProfileStringW(L"General",key,value,ini.c_str())!=FALSE,"set fixture preferences");
    };
    // A UTF-16 INI keeps the temporary path valid even when the profile name is non-ASCII.
    { std::ofstream f(ini,std::ios::binary);f.put(char(0xff));f.put(char(0xfe)); }
    set(L"GameExecutable",game.c_str());set(L"AutoStartGame",L"1");set(L"ExitWhenGameExits",L"1");
    set(L"MuteWhenBackground",L"0");set(L"StartStopKey",L"None");
    {
        Child tray(c.exe,L"",c.name);
        const auto owner=tray.find(L"OkApLiteOverlay");
        LaunchedGame fixture;fixture.wait(game);
        Sleep(1100);
        post(owner,WM_TIMER,lite::device::kSettingsTimer);
        post(fixture.w,hideGame);
        post(owner,WM_TIMER,lite::device::kSettingsTimer);
        check(WaitForSingleObject(tray.pi.hProcess,100)==WAIT_TIMEOUT,"hidden game window triggered exit");
        post(fixture.w,WM_CLOSE);
        check(WaitForSingleObject(fixture.process,4000)==WAIT_OBJECT_0,"fixture game did not exit");
        check(tray.finish()==0,"helper did not follow verified game-process exit");
    }
    std::ifstream file(sandbox/"launch-count",std::ios::binary);
    check(std::string(std::istreambuf_iterator<char>(file),{})=="Y","wrong or duplicate automatic launch");
    set(L"AutoStartGame",L"0");set(L"GameExecutable",L"");
    {
        Child tray(c.exe,L"",c.name);
        const auto owner=tray.find(L"OkApLiteOverlay");
        post(owner,WM_TIMER,lite::device::kSettingsTimer);
        check(!FindWindowW(L"UnityWndClass",nullptr) && WaitForSingleObject(tray.pi.hProcess,150)==WAIT_TIMEOUT,
              "startup absence or disabled auto-start affected the helper");
        post(owner,lite::kPanelPin);
        openTrayMenu(owner);
        const auto menu=tray.find(L"OkApTaskFlyout"),pause=GetDlgItem(menu,lite::kPanelPauseId);
        const auto running=caption(pause);
        bool registered=false;
        for(int choice=1;choice<=4 && !registered;++choice) {
            post(owner,lite::kPanelOption,static_cast<WPARAM>(lite::OptionId::StartStopKey),choice);
            post(owner,WM_HOTKEY,lite::device::kStartStopHotkey,MAKELPARAM(0,VK_F9+choice-1));
            registered=caption(pause)!=running;
        }
        const auto beforeDisable=caption(pause);
        post(owner,lite::kPanelOption,static_cast<WPARAM>(lite::OptionId::StartStopKey),0);
        post(owner,WM_HOTKEY,lite::device::kStartStopHotkey);
        check(caption(pause)==beforeDisable,"None still responded to the optional hotkey");
        post(owner,lite::kPanelPause);
        check(caption(pause)!=beforeDisable,"fixed tray pause unavailable after hotkey rebind");
        if(!registered)std::puts("F9–F12 unavailable on this test desktop; independent hotkey conflict checks apply.");
        post(owner,WM_CLOSE);check(tray.finish()==0,"close private preferences host");
    }
    check(SetEnvironmentVariableW(L"LOCALAPPDATA",c.profile.c_str())!=FALSE,"restore private profile");
}

// Hot removal may relaunch the same test EXE. Only adopt hidden owners on this
// unique desktop whose process image matches the fixture's actual starter.
struct LiveHosts {
    const Scenario& room;
    struct Process {
        DWORD pid;
        HANDLE handle;
    };
    std::vector<Process> owned;
    explicit LiveHosts(const Scenario& value) : room(value) {}
    bool identify(DWORD pid) {
        for (const auto& p : owned)
            if (p.pid == pid && WaitForSingleObject(p.handle, 0) == WAIT_TIMEOUT)
                return true;
        auto h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE, FALSE, pid);
        if (!h)
            return false;
        wchar_t full[32768]{};
        DWORD n = static_cast<DWORD>(std::size(full));
        if (!QueryFullProcessImageNameW(h, 0, full, &n) || _wcsicmp(full, room.exe.c_str())) {
            CloseHandle(h);
            return false;
        }
        owned.push_back({pid, h});
        return true;
    }
    HWND owner() {
        HWND match = nullptr;
        for (HWND w = FindWindowExW(nullptr, nullptr, L"OkApLiteOverlay", nullptr); w;
             w = FindWindowExW(nullptr, w, L"OkApLiteOverlay", nullptr)) {
            DWORD pid{};
            if (GetWindowThreadProcessId(w, &pid) && identify(pid)) {
                match = w;
                break;
            }
        }
        return match;
    }
    template <class Accept> HWND await(Accept accept, const char* reason) {
        const auto end = GetTickCount64() + 20000;
        do {
            if (auto w = owner()) {
                DWORD priorPid{};
                GetWindowThreadProcessId(w, &priorPid);
                try {
                    if (accept(w)) {
                        DWORD stillPid{};
                        if (GetWindowThreadProcessId(w, &stillPid) && stillPid == priorPid)
                            return w;
                    }
                } catch (const std::exception&) {
                    DWORD current{};
                    if (GetWindowThreadProcessId(w, &current) && current == priorPid)
                        throw;
                }
            }
            Sleep(25);
        } while (GetTickCount64() < end);
        if(auto w=owner()){
            DWORD pid{};GetWindowThreadProcessId(w,&pid);
            wchar_t status[256]{};GetWindowTextW(w,status,static_cast<int>(std::size(status)));
            char utf8[1024]{};WideCharToMultiByte(CP_UTF8,0,status,-1,utf8,sizeof(utf8),nullptr,nullptr);
            std::fprintf(stderr,"current private host PID %lu, runtime %d, owner %p, status %s\n",pid,
                         Child::runtimeLoaded(pid),static_cast<void*>(w),utf8);
            for(auto cls:{L"OkApTaskFlyout",L"OkApTaskOptions",L"OkApTaskChoices"}){
                auto pop=FindWindowW(cls,nullptr);
                std::fprintf(stderr,"  popup %p owner %p, first child ID %d\n",static_cast<void*>(pop),
                             static_cast<void*>(pop?GetWindow(pop,GW_OWNER):nullptr),pop?GetDlgCtrlID(GetWindow(pop,GW_CHILD)):-1);
            }
        }
        throw std::runtime_error(reason);
    }
    ~LiveHosts() {
        // Reap a replacement as well as the original child on a failed assertion.
        if (auto w = owner())
            PostMessageW(w, WM_CLOSE, 0, 0);
        for (auto p : owned) {
            if (WaitForSingleObject(p.handle, 1500) == WAIT_TIMEOUT) {
                TerminateProcess(p.handle, 254);
                WaitForSingleObject(p.handle, 1500);
            }
            CloseHandle(p.handle);
        }
    }
};
DWORD windowPid(HWND w) {
    DWORD pid{};
    if (w)
        GetWindowThreadProcessId(w, &pid);
    return pid;
}
HWND ownedPane(HWND owner, const wchar_t* name) {
    if (!owner)
        return nullptr;
    for (auto w = FindWindowExW(nullptr, nullptr, name, nullptr); w;
         w = FindWindowExW(nullptr, w, name, nullptr))
        if (GetWindow(w, GW_OWNER) == owner && windowPid(w) == windowPid(owner) && IsWindowVisible(w))
            return w;
    return nullptr;
}
constexpr int runtimeRow = lite::kFirstComponentRow;
int actionId(lite::PanelComponentAction action,int pack=0) {
    return 2700 + pack*8 + static_cast<int>(action);
}
HWND currentRuntimeActions(HWND owner,int pack=0) {
    auto menu = ownedPane(owner, L"OkApTaskFlyout"), side = ownedPane(menu, L"OkApTaskOptions");
    return side && GetDlgItem(side, runtimeRow+pack) ? ownedPane(side, L"OkApTaskChoices") : nullptr;
}
HWND showRuntimeActions(HWND owner,int pack=0) {
    post(owner, lite::kManageSettings, lite::kComponentsRow);
    auto menu = ownedPane(owner, L"OkApTaskFlyout"), side = ownedPane(menu, L"OkApTaskOptions");
    post(GetDlgItem(side, runtimeRow+pack), WM_KEYDOWN, VK_RIGHT);
    auto actions = currentRuntimeActions(owner,pack);
    check(actions, "runtime action list did not open");
    return actions;
}
void clickAction(HWND actions, lite::PanelComponentAction action,int pack=0) {
    auto button = GetDlgItem(actions, actionId(action,pack));
    check(button && IsWindowEnabled(button) && PostMessageW(button, BM_CLICK, 0, 0),
          "dispatch real component button");
}
bool checked(HWND button) {
    DWORD_PTR v{};
    return button && SendMessageTimeoutW(button, BM_GETCHECK, 0, 0, SMTO_ABORTIFHUNG, 2000, &v) &&
           v == BST_CHECKED;
}
bool onDisk(const fs::path& file) {
    std::error_code ec;
    return fs::is_regular_file(file, ec);
}
void checkNativeState(HWND owner, const std::wstring& paused) {
    auto root = ownedPane(owner, L"OkApTaskFlyout");
    check(root && caption(GetDlgItem(root, lite::kPanelPauseId)) == paused && checked(GetDlgItem(root, 104)),
          "reload lost pause or tray pin");
    for (int n = 0; n < 3 && !GetDlgItem(root, 202); ++n)
        post(GetDlgItem(root, lite::firstPageId), BM_CLICK);
    check(checked(GetDlgItem(root, 202)), "reload lost the basic Star Link switch");
}
DWORD_PTR commandResult(HWND window,UINT msg,WPARAM w) {
    DWORD_PTR result{};
    check(window && SendMessageTimeoutW(window,msg,w,0,SMTO_ABORTIFHUNG,4000,&result),"read job serial/status");
    return result;
}
void independentJob(Scenario& c,LiveHosts& hosts,HWND owner,const fs::path& store) {
    constexpr int vision=1;
    constexpr UINT status=WM_APP+91; // Public job-status protocol used by a waiting CLI client.
    Child installer(c.exe,L"--headless --install-component vision --package-dir \""+c.packs.wstring()+L"\"",c.name);
    check(installer.finish()==0,"install optional image matcher locally");
    post(owner,lite::kComponentsChanged);
    fs::path library;
    for(const auto& entry:fs::recursive_directory_iterator(store/L"vision"))
        if(entry.path().filename()==L"okap-vision.dll")library=entry.path();
    check(!library.empty() && onDisk(library),"vision fixture did not install");
    post(owner,lite::kPanelOption,static_cast<WPARAM>(lite::OptionId::Jenga),1);
    post(owner,lite::kPanelToggle,lite::kMinigameId);
    auto root=ownedPane(owner,L"OkApTaskFlyout");
    for(int i=0;i<3 && !GetDlgItem(root,205);++i)post(GetDlgItem(root,lite::firstPageId),BM_CLICK);
    check(checked(GetDlgItem(root,205)),"dependent minigame trigger was not selected");
    post(owner,lite::kPanelPause); // resume on an isolated desktop with no game to receive input
    check(!FindWindowW(L"UnityWndClass",nullptr),"unexpected game in independent job fixture");
    const auto serial=commandResult(owner,lite::kRunOneTime,lite::jobs::screenshot);
    check(serial && commandResult(owner,status,serial)==0 && !Child::moduleLoaded(windowPid(owner),L"okap-vision.dll"),
          "screenshot job did not start independently of the selected minigame");
    clickAction(showRuntimeActions(owner,vision),lite::PanelComponentAction::remove,vision);
    hosts.await([&](HWND fresh){
        if(onDisk(library))return false;
        check(fresh==owner,"removing an idle dependency restarted the active screenshot job's host");
        auto action=currentRuntimeActions(fresh,vision);
        return action && GetDlgItem(action,actionId(lite::PanelComponentAction::install,vision));
    },"could not remove inactive vision while screenshot job was waiting for the game");
    check(commandResult(owner,status,serial)==0,"removing an unneeded component invalidated the active job serial");
    post(owner,lite::kRunOneTime,lite::jobs::screenshot);
    check(commandResult(owner,status,serial)!=0,"explicit stop did not settle the retained serial");
    std::puts("Removing the selected minigame's idle image matcher preserved the active screenshot job and serial.");
}

void hotRemoval(Scenario& c, bool advanced) {
    const auto area = c.profile.parent_path() / (advanced ? "hot-executor" : "hot-management");
    const auto profile = area / L"profile", store = area / L"components",
               ini = profile / L"ok-ap-lite" / L"settings.ini";
    fs::create_directories(profile);
    check(SetEnvironmentVariableW(L"LOCALAPPDATA", profile.c_str()) &&
              SetEnvironmentVariableW(L"OKAP_COMPONENT_HOME", store.c_str()),
          "isolated hot-removal store");
    Child installer(
        c.exe, L"--headless --install-component runtime --package-dir \"" + c.packs.wstring() + L"\"", c.name);
    check(installer.finish() == 0, "offline runtime fixture for hot removal");
    fs::path dll;
    for (const auto& f : fs::recursive_directory_iterator(store / L"runtime"))
        if (f.path().filename() == L"okap-runtime.dll")
            dll = f.path();
    check(!dll.empty() && onDisk(dll), "hot-removal fixture missing the real DLL");
    Child starter(c.exe,advanced?L"--debug":L"", c.name);
    LiveHosts hosts(c);
    auto owner = hosts.await([](HWND) { return true; }, "initial private host");
    check(windowPid(owner) == starter.pi.dwProcessId && !starter.runtimeLoaded(), "unexpected initial runtime");
    post(owner, lite::kPanelToggle, lite::kStarId);
    post(owner, lite::kPanelPin);
    openTrayMenu(owner);
    auto menu = ownedPane(owner, L"OkApTaskFlyout");
    const auto running = caption(GetDlgItem(menu, lite::kPanelPauseId));
    post(owner, lite::kPanelPause);
    const auto paused = caption(GetDlgItem(menu, lite::kPanelPauseId));
    check(paused != running, "prepare paused private host");
    post(owner, lite::kOpenCharacters);
    details(starter, menu, partyCaptureRow);
    check(starter.runtimeLoaded(), "management did not map native component");
    if (advanced) {
        const auto previous = owner;
        post(owner, lite::kPanelToggle, lite::kCombatId);
        owner = hosts.await(
            [&](HWND fresh) {
                return fresh != previous && GetPrivateProfileIntW(L"Tasks", L"Combat", 0, ini.c_str()) == 1;
            },
            "paused combat did not invoke advanced executor");
        check(!FindWindowW(L"UnityWndClass", nullptr), "unexpected game in hot-executor fixture");
    }
    const auto previousPid = windowPid(owner);
    clickAction(showRuntimeActions(owner), lite::PanelComponentAction::remove);
    owner = hosts.await(
        [&](HWND fresh) {
            if (onDisk(dll))
                return false;
            auto actions = currentRuntimeActions(fresh);
            return actions && GetDlgItem(actions, actionId(lite::PanelComponentAction::install)) &&
                   !Child::runtimeLoaded(windowPid(fresh));
        },
        "mapped runtime did not unload, remove its DLL and return to its install action");
    checkNativeState(owner, paused);
    std::printf("Private %s hot removal: previous PID %lu, fresh PID %lu; DLL removed and basic controls preserved.\n",
                advanced?"executor":"management",previousPid,windowPid(owner));
    std::fflush(stdout);
    const HWND beforeInstall=owner;
    const bool resumesExecutor=advanced && GetPrivateProfileIntW(L"Tasks",L"Combat",0,ini.c_str())==1;
    clickAction(showRuntimeActions(owner), lite::PanelComponentAction::install);
    owner = hosts.await(
        [&](HWND fresh) {
            if(!onDisk(dll))return false;
            // Installing a required package for a selected advanced task schedules another
            // starter-to-executor handoff. Its old menu can briefly show Remove before WM_CLOSE.
            auto actions = currentRuntimeActions(fresh);
            if(resumesExecutor)return fresh!=beforeInstall && GetPropW(fresh,L"OkAp.NativeJobs") &&
                    Child::runtimeLoaded(windowPid(fresh)) && actions && GetDlgItem(actions,actionId(lite::PanelComponentAction::remove));
            return actions && GetDlgItem(actions, actionId(lite::PanelComponentAction::remove));
        },
        "offline reinstall did not reach its final live host");
    check(GetDlgItem(showRuntimeActions(owner),actionId(lite::PanelComponentAction::remove)),
          "reinstalled runtime has no accessible removal action");
    checkNativeState(owner,paused);
    post(owner, lite::kOpenCharacters);
    owner = hosts.await(
        [](HWND fresh) {
            auto side = ownedPane(ownedPane(fresh, L"OkApTaskFlyout"), L"OkApTaskOptions");
            return side && GetDlgItem(side, partyCaptureRow) && Child::runtimeLoaded(windowPid(fresh));
        },
        "could not reopen real character management after reinstall");
    if(advanced)independentJob(c,hosts,owner,store);
    else {
        // This handle belongs to the test process, independent of all tray hosts.
        auto held = CreateFileW(dll.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
        check(held != INVALID_HANDLE_VALUE, "hold runtime DLL from independent process");
        try {
            clickAction(showRuntimeActions(owner), lite::PanelComponentAction::remove);
            owner = hosts.await(
                [&](HWND fresh) {
                    auto actions=currentRuntimeActions(fresh);
                    if (!onDisk(dll) || !actions || !GetDlgItem(actions,actionId(lite::PanelComponentAction::remove)))
                        return false;
                    auto notice = caption(fresh);
                    return (notice.find(L"进程")!=notice.npos || notice.find(L"程序")!=notice.npos) &&
                           (notice.find(L"占用")!=notice.npos || notice.find(L"使用")!=notice.npos || notice.find(L"锁定")!=notice.npos);
                },
                "external handle did not preserve the DLL and surface a clear in-use error");
        } catch (...) {
            CloseHandle(held);
            throw;
        }
        CloseHandle(held);
        clickAction(showRuntimeActions(owner), lite::PanelComponentAction::remove);
        hosts.await([&](HWND fresh) { return !onDisk(dll) && currentRuntimeActions(fresh); },
                    "release of external hold did not permit retry");
    }
    check(SetEnvironmentVariableW(L"LOCALAPPDATA", c.profile.c_str()) &&
              SetEnvironmentVariableW(L"OKAP_COMPONENT_HOME", c.store.c_str()),
          "restore isolated test locations");
}

void cancelForwardedJob(Scenario& c) {
    constexpr UINT statusMessage=WM_APP+91, prepareMessage=WM_APP+123;
    const auto area=c.profile.parent_path()/L"hot-headless-client";
    const auto profile=area/L"profile", store=area/L"components";
    fs::create_directories(profile);
    check(SetEnvironmentVariableW(L"LOCALAPPDATA",profile.c_str()) &&
          SetEnvironmentVariableW(L"OKAP_COMPONENT_HOME",store.c_str()),"private CLI cancellation profile");
    Child installer(c.exe,L"--headless --install-component runtime --package-dir \""+c.packs.wstring()+L"\"",c.name);
    check(installer.finish()==0,"install the runtime for a forwarded CLI job");
    fs::path library;
    for(const auto& entry:fs::recursive_directory_iterator(store/L"runtime"))
        if(entry.path().filename()==L"okap-runtime.dll")library=entry.path();
    check(!library.empty() && onDisk(library),"missing forwarded-job runtime");

    Child tray(c.exe,L"",c.name);
    LiveHosts hosts(c);
    auto starter=hosts.await([](HWND w){return GetPropW(w,L"OkAp.JobProtocol")!=nullptr;},"private tray must accept CLI forwarding");
    check(windowPid(starter)==tray.pi.dwProcessId && !FindWindowW(L"UnityWndClass",nullptr),"existing tray or empty game desktop missing");
    post(starter,lite::kPanelToggle,lite::kStarId);
    post(starter,lite::kPanelPin);
    openTrayMenu(starter);
    const auto initialPause=caption(GetDlgItem(ownedPane(starter,L"OkApTaskFlyout"),lite::kPanelPauseId));
    check(!initialPause.empty(),"capture initial pause control");

    // This is the public CLI. Do not issue a Run message from the test: the
    // client must obtain a serial from the existing tray and wait on that host.
    Child cli(c.exe,L"--headless -t 6",c.name);
    DWORD_PTR serial{};
    auto running=hosts.await([&](HWND w) {
        if(windowPid(w)!=tray.pi.dwProcessId || !Child::runtimeLoaded(tray.pi.dwProcessId))return false;
        // This fresh profile has never run a job. Query the real status protocol
        // to identify the serial the client is waiting on, without scheduling work.
        for(DWORD_PTR n=1;n<=4;++n)if(commandResult(w,statusMessage,n)==0){serial=n;return true;}
        return false;
    },"CLI failed to start a waiting task 6 on the original tray PID");
    const auto basic=static_cast<WPARAM>(-static_cast<INT_PTR>(lite::kStarId));
    check(cli.pi.dwProcessId!=tray.pi.dwProcessId && serial &&
          WaitForSingleObject(cli.pi.hProcess,200)==WAIT_TIMEOUT && commandResult(running,statusMessage,serial)==0 &&
          commandResult(running,prepareMessage,basic)==3 && !FindWindowW(L"UnityWndClass",nullptr),
          "CLI returned before the existing host entered its exclusive game wait");

    clickAction(showRuntimeActions(running),lite::PanelComponentAction::remove);
    const DWORD result=cli.finish();
    check(result==3,"the waiting headless CLI did not receive cancellation exit code 3");
    auto fresh=hosts.await([&](HWND w){
        if(windowPid(w)==tray.pi.dwProcessId || onDisk(library))return false;
        auto actions=currentRuntimeActions(w);
        return actions && GetDlgItem(actions,actionId(lite::PanelComponentAction::install)) &&
               !Child::runtimeLoaded(windowPid(w));
    },"hot cancellation did not return to a live compact replacement tray with the runtime removed");
    check(WaitForSingleObject(tray.pi.hProcess,0)==WAIT_OBJECT_0,"old job host is still alive");
    check(commandResult(fresh,statusMessage,serial)!=0 && commandResult(fresh,prepareMessage,basic)==1,
          "the successor still owns the old serial or has started another job");
    checkNativeState(fresh,initialPause);

    // Restore the package so a replay would actually be possible. A successful
    // preparation for Star Link confirms that no one-time task or launcher is busy.
    clickAction(showRuntimeActions(fresh),lite::PanelComponentAction::install);
    fresh=hosts.await([&](HWND w){
        auto actions=currentRuntimeActions(w);
        return onDisk(library) && actions && GetDlgItem(actions,actionId(lite::PanelComponentAction::remove));
    },"replacement tray could not reinstall the removed package");
    check(commandResult(fresh,statusMessage,serial)!=0 && commandResult(fresh,prepareMessage,basic)==1 &&
          !Child::runtimeLoaded(windowPid(fresh)) && !FindWindowW(L"UnityWndClass",nullptr),
          "installing the runtime replayed a cancelled job without an explicit start");
    checkNativeState(fresh,initialPause);
    std::printf("Forwarded --headless -t 6: serial %llu, CLI exit %lu; tray %lu -> %lu; no job replay after reinstall.\n",
                static_cast<unsigned long long>(serial),result,tray.pi.dwProcessId,windowPid(fresh));
    check(SetEnvironmentVariableW(L"LOCALAPPDATA",c.profile.c_str()) &&
          SetEnvironmentVariableW(L"OKAP_COMPONENT_HOME",c.store.c_str()),"restore original isolated profile");
}

DWORD WINAPI run(void* ptr) {
    auto& c = *static_cast<Scenario*>(ptr);
    try {
        check(SetThreadDesktop(c.desktop) != FALSE, "join private desktop");
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        check(!FindWindowW(L"UnityWndClass", nullptr) && !FindWindowW(L"OkApLiteOverlay", nullptr),
              "private desktop must be empty");
        const auto ini = c.profile / L"ok-ap-lite" / L"settings.ini";
        {
            Child tray(c.exe, L"", c.name);
            HWND starter = tray.find(L"OkApLiteOverlay");
            check(starter && !tray.runtimeLoaded(), "starter loaded an uninstalled component");
            post(starter, lite::kPanelToggle, lite::kStarId);
            post(starter, lite::kPanelPin);
            openTrayMenu(starter);
            HWND initialMenu = tray.find(L"OkApTaskFlyout");
            wchar_t running[120]{}, paused[120]{};
            check(initialMenu && GetWindowTextW(GetDlgItem(initialMenu, lite::kPanelPauseId), running, 120),
                  "starter pause row missing");
            post(starter, lite::kPanelPause);
            check(GetWindowTextW(GetDlgItem(initialMenu, lite::kPanelPauseId), paused, 120) &&
                  std::wcscmp(running, paused) != 0, "pause command did not update starter controls");
            post(starter, lite::kOpenCharacters);
            post(starter, lite::kManageSettings, lite::kAccountsRow);
            post(starter, lite::kManageSettings, lite::kScheduleRow);
            check(!tray.find(L"OkApTaskOptions", false) && !tray.find(L"OkApComponents", false) &&
                      !tray.find(L"OkApCharacterLibrary", false) && !tray.find(L"OkApAccountManager", false) &&
                      !tray.find(L"OkApScheduleManager", false) && !tray.runtimeLoaded(),
                  "a disabled management command opened a window or loaded a component");
            // The store is shared by this user. A CLI on another desktop cannot notify this
            // HWND; a click must still see the finished atomic installation immediately.
            const auto installerDesktop=c.name+L"-Installer";
            HDESK separate=CreateDesktopW(installerDesktop.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
            check(separate!=nullptr,"create separate installer desktop");
            Child install(c.exe, L"--headless --install-component runtime --package-dir \"" + c.packs.wstring() + L"\"", installerDesktop);
            const auto installed=install.finish();
            CloseDesktop(separate);
            check(installed == 0, "offline install failed");
            check(!tray.runtimeLoaded(), "installing an inactive service loaded it");
            post(starter, lite::kOpenCharacters);
            details(tray, initialMenu, partyCaptureRow);
            post(starter, lite::kManageSettings, lite::kAccountsRow);
            details(tray, initialMenu, newAccountRow);
            post(starter, lite::kManageSettings, lite::kScheduleRow);
            details(tray, initialMenu, firstScheduleRow);
            check(tray.find(L"OkApLiteOverlay", false) == starter && tray.runtimeLoaded() &&
                      !tray.find(L"OkApCharacterLibrary", false) && !tray.find(L"OkApAccountManager", false) &&
                      !tray.find(L"OkApScheduleManager", false),
                  "viewing management replaced the starter or opened a standalone form");
            fs::path leaseFile;
            for (const auto& f : fs::directory_iterator(c.store / "runtime"))
                if (f.path().filename().wstring().rfind(L".use-", 0) == 0) leaseFile = f.path();
            check(!leaseFile.empty(), "runtime lease file missing");
            HANDLE exclusive = CreateFileW(leaseFile.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                           OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (exclusive != INVALID_HANDLE_VALUE) CloseHandle(exclusive);
            check(exclusive == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION,
                  "loaded runtime did not keep the package lease");
            // Viewing optional settings retains the original owner. Explicitly
            // enabling a real advanced task must still hand over inside this PID.
            post(starter, lite::kPanelToggle, lite::kCombatId);
            HWND full{};
            const auto deadline = GetTickCount64() + 15000;
            do {
                full = tray.find(L"OkApLiteOverlay", false);
                if (full && full != starter && GetPrivateProfileIntW(L"Tasks", L"Combat", 0, ini.c_str()) == 1)
                    break;
                full = nullptr;
            } while (GetTickCount64() < deadline && WaitForSingleObject(tray.pi.hProcess, 30) == WAIT_TIMEOUT);
            check(full && GetPrivateProfileIntW(L"Tasks", L"StarLink", 0, ini.c_str()) == 1,
                  "advanced task did not hand over in the same PID with the basic task preserved");
            openTrayMenu(full);
            HWND menu = tray.find(L"OkApTaskFlyout");
            wchar_t label[120]{};
            check(menu && GetWindowTextW(GetDlgItem(menu, lite::kPanelPauseId), label, 120) &&
                  std::wcscmp(label, paused) == 0, "pause state was lost during handoff");
            languages(c,tray,full,menu);
            post(full, WM_CLOSE);
            check(tray.finish() == 0, "full host did not shut down cleanly");
        }
        fs::path library;
        for (const auto& f : fs::recursive_directory_iterator(c.store))
            if (f.path().filename() == L"okap-runtime.dll") library = f.path();
        check(!library.empty(), "installed native code is missing");
        {
            std::fstream f(library, std::ios::in | std::ios::out | std::ios::binary);
            f.seekg(-1, std::ios::end);
            char value{};
            f.read(&value, 1);
            value ^= 1;
            f.seekp(-1, std::ios::end);
            f.write(&value, 1);
            check(bool(f), "tamper fixture");
        }
        {
            Child tray(c.exe, L"", c.name);
            HWND owner = tray.find(L"OkApLiteOverlay");
            post(owner, lite::kOpenCharacters);
            check(!tray.runtimeLoaded() && !tray.find(L"OkApCharacterLibrary", false),
                  "same-length modified component executed");
            post(owner, WM_CLOSE);
            check(tray.finish() == 0, "starter unavailable after rejecting modified component");
        }
        startupAndExit(c);
        hotRemoval(c, false);
        hotRemoval(c, true);
        cancelForwardedJob(c);
        std::puts("Private desktop starter, compact role/account/schedule actions, offline install, same-PID "
                  "handoff, live languages, tamper rejection and game lifecycle passed.");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "runtime handoff: %s (Win32 %lu)\n", e.what(), GetLastError());
        return 1;
    }
}
}
int main() {
    wchar_t file[32768]{};
    if (!GetModuleFileNameW(nullptr, file, 32768)) return 1;
    if(!_wcsicmp(fs::path(file).filename().c_str(),L"AzurPromilia.exe"))return fixtureGame(file);
    const auto folder = fs::path(file).parent_path();
    const std::wstring name = L"OkApRuntimeTest-" + std::to_wstring(GetCurrentProcessId()) +
                              L"-" + std::to_wstring(GetTickCount64());
    const auto temp = fs::temp_directory_path() / name;
    if (!fs::create_directory(temp)) return 1;
    const auto profile = temp / "profile", store = temp / "components";
    fs::create_directory(profile);
    if (!SetEnvironmentVariableW(L"LOCALAPPDATA", profile.c_str()) ||
        !SetEnvironmentVariableW(L"OKAP_COMPONENT_HOME", store.c_str())) return 1;
    HDESK desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop) return 1;
    Scenario c{folder / "ok-ap-tray.exe", folder / "components", profile, store, name, desktop};
    HANDLE worker = CreateThread(nullptr, 0, run, &c, 0, nullptr);
    DWORD exitCode = 1;
    if (worker) {
        WaitForSingleObject(worker, INFINITE);
        GetExitCodeThread(worker, &exitCode);
        CloseHandle(worker);
    }
    CloseDesktop(desktop);
    std::error_code ignored;
    fs::remove_all(temp, ignored);
    return static_cast<int>(exitCode);
}
