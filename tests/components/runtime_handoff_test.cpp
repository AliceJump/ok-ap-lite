#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include "tray_panel.h"
#include "device/runtime_settings.h"
#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <stdexcept>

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
    bool runtimeLoaded() const {
        HANDLE snap=INVALID_HANDLE_VALUE;
        for(unsigned i=0;i<50;++i) {
            snap=CreateToolhelp32Snapshot(TH32CS_SNAPMODULE,pi.dwProcessId);
            if(snap!=INVALID_HANDLE_VALUE || GetLastError()!=ERROR_BAD_LENGTH)break;
            Sleep(10);
        }
        check(snap != INVALID_HANDLE_VALUE, "inspect isolated module list");
        MODULEENTRY32W module{};
        module.dwSize = sizeof(module);
        bool found = false;
        if (Module32FirstW(snap, &module)) do {
            found = !_wcsicmp(module.szModule, L"okap-runtime.dll");
        } while (!found && Module32NextW(snap, &module));
        CloseHandle(snap);
        return found;
    }
};
void post(HWND w, UINT msg, WPARAM arg = 0, LPARAM data = 0) {
    DWORD_PTR result{};
    if(!w || !SendMessageTimeoutW(w,msg,arg,data,SMTO_ABORTIFHUNG,4000,&result)) {
        std::fprintf(stderr,"missing control or message failure: message=%u target=%p\n",unsigned(msg),static_cast<void*>(w));
        check(false,"message to isolated owner");
    }
}
struct Scenario { fs::path exe, packs, profile, store; std::wstring name; HDESK desktop; };
std::wstring caption(HWND w) {
    wchar_t text[512]{};
    post(w,WM_GETTEXT,std::size(text),reinterpret_cast<LPARAM>(text));
    return text;
}
enum class FitFont { tray, systemMessage };
void fits(HWND w,int allowance,FitFont kind) {
    const auto text=caption(w);
    RECT rc{}; GetClientRect(w,&rc);
    HDC dc=GetDC(w);
    check(dc && !text.empty(),"translated control missing");
    // GDI font handles belong to their creating process. Recreate the displayed
    // font using the same descriptor or Windows message-font settings at this DPI.
    const auto dpi = GetDpiForWindow(w);
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    HFONT localFont{};
    if (kind == FitFont::tray) {
        const auto description = lite::trayMenuFont(dpi);
        localFont = CreateFontIndirectW(&description);
    } else if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi))
        localFont = CreateFontIndirectW(&metrics.lfMessageFont);
    const auto old = localFont ? SelectObject(dc, localFont) : nullptr;
    SIZE size{};
    const bool ok = old && old != HGDI_ERROR &&
                    GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size);
    if (old && old != HGDI_ERROR) SelectObject(dc, old);
    if (localFont) DeleteObject(localFont);
    ReleaseDC(w, dc);
    if(!ok || size.cx+MulDiv(allowance,GetDpiForWindow(w),96)>rc.right) {
        std::fprintf(stderr,"control %d: glyph %ld px, width %ld px, allowance %d DIP\n",
                     GetDlgCtrlID(w),size.cx,rc.right,allowance);
        check(false,"translated control clipped");
    }
}
void languages(Scenario& c,const Child& tray,HWND owner,HWND menu) {
    Child install(c.exe,L"--headless --install-component ui-locales --package-dir \""+c.packs.wstring()+L"\"",c.name);
    check(install.finish()==0,"could not install the real interface catalogs");
    post(owner,lite::kComponentsChanged);
    auto select=[&](int lang){post(owner,lite::kPanelOption,static_cast<WPARAM>(lite::OptionId::UiLanguage),lang);};
    select(3);
    // Tray display rows keep their original 201-based IDs. The task command itself is kDialogId.
    check(caption(GetDlgItem(menu,201))==L"Skip Dialog","live English tray label");
    post(GetDlgItem(menu,lite::firstPageId),BM_CLICK);
    check(caption(GetDlgItem(menu,lite::firstDailyId))==L"Daily Run","English daily menu");
    post(GetDlgItem(menu,lite::firstPageId),BM_CLICK);
    check(caption(GetDlgItem(menu,lite::kCharactersRow))==L"Character Management","English management menu");
    fits(GetDlgItem(menu,lite::kCharactersRow),24,FitFont::tray);
    HWND chars=tray.find(L"OkApCharacterLibrary");
    check(caption(chars)==L"Character Management · ok-ap" && caption(GetDlgItem(chars,802))==L"Capture party portraits",
          "already open character window did not switch to English");
    post(owner,lite::kManageSettings,lite::kAccountsRow);
    HWND accounts=tray.find(L"OkApAccountManager");
    check(caption(accounts)==L"Account Settings · ok-ap","new account window did not use selected language");
    post(GetDlgItem(accounts,902),WM_SETTEXT,0,reinterpret_cast<LPARAM>(L"Capture party portraits"));
    select(4);
    check(caption(GetDlgItem(menu,lite::kCharactersRow))==L"キャラクター管理" &&
          caption(GetDlgItem(chars,802))==L"パーティーの顔アイコンを撮影","live Japanese labels");
    check(caption(GetDlgItem(accounts,902))==L"Capture party portraits","user-entered value was translated");
    fits(GetDlgItem(chars,802),10,FitFont::systemMessage);
    select(6);
    check(caption(GetDlgItem(menu,lite::kCharactersRow))==L"Gestión de personajes","Spanish management label");
    fits(GetDlgItem(menu,lite::kCharactersRow),24,FitFont::tray);
    fits(GetDlgItem(chars,802),10,FitFont::systemMessage);
    select(0);
    check(caption(GetDlgItem(menu,lite::kCharactersRow))==L"角色管理","did not return to default interface");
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
        post(owner,WM_APP+3);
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
            post(starter, WM_APP + 3);
            HWND initialMenu = tray.find(L"OkApTaskFlyout");
            wchar_t running[120]{}, paused[120]{};
            check(initialMenu && GetWindowTextW(GetDlgItem(initialMenu, lite::kPanelPauseId), running, 120),
                  "starter pause row missing");
            post(starter, lite::kPanelPause);
            check(GetWindowTextW(GetDlgItem(initialMenu, lite::kPanelPauseId), paused, 120) &&
                  std::wcscmp(running, paused) != 0, "pause command did not update starter controls");
            post(starter, lite::kOpenCharacters);
            check(tray.find(L"OkApComponents") && !tray.runtimeLoaded(), "missing runtime did not open installer");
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
            if(!tray.find(L"OkApCharacterLibrary") || !tray.runtimeLoaded()) {
                DWORD code{};GetExitCodeProcess(tray.pi.hProcess,&code);
                HWND remaining=tray.find(L"OkApLiteOverlay",false);
                const bool live=code==STILL_ACTIVE;
                std::fprintf(stderr,"handoff state: pid=%lu status=%lu original=%p current=%p installer=%d runtime=%d\n",
                             tray.pi.dwProcessId,code,static_cast<void*>(starter),static_cast<void*>(remaining),
                             tray.find(L"OkApComponents",false)!=nullptr,live && tray.runtimeLoaded());
                if(remaining) std::fwprintf(stderr,L"owner caption: %ls\n",caption(remaining).c_str());
                check(false,"pending character command did not reach full host in the original PID");
            }
            fs::path leaseFile;
            for (const auto& f : fs::directory_iterator(c.store / "runtime"))
                if (f.path().filename().wstring().rfind(L".use-", 0) == 0) leaseFile = f.path();
            check(!leaseFile.empty(), "runtime lease file missing");
            HANDLE exclusive = CreateFileW(leaseFile.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                           OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (exclusive != INVALID_HANDLE_VALUE) CloseHandle(exclusive);
            check(exclusive == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION,
                  "loaded runtime did not keep the package lease");
            HWND full = tray.find(L"OkApLiteOverlay");
            check(full && GetPrivateProfileIntW(L"Tasks", L"StarLink", 0, ini.c_str()) == 1,
                  "basic task selection was lost during handoff");
            post(full, WM_APP + 3);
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
        std::puts("Private desktop starter, offline install, same-PID handoff, languages, tamper rejection and game lifecycle passed.");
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
