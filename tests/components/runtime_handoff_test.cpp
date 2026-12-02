#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include "tray_panel.h"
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
void fits(HWND w,int allowance) {
    const auto text=caption(w);
    RECT rc{}; GetClientRect(w,&rc);
    HDC dc=GetDC(w);
    check(dc && !text.empty(),"translated control missing");
    auto font=reinterpret_cast<HFONT>(SendMessageW(w,WM_GETFONT,0,0));
    auto old=SelectObject(dc,font?font:GetStockObject(DEFAULT_GUI_FONT));
    SIZE size{};const bool ok=GetTextExtentPoint32W(dc,text.c_str(),static_cast<int>(text.size()),&size)!=FALSE;
    SelectObject(dc,old);ReleaseDC(w,dc);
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
    fits(GetDlgItem(menu,lite::kCharactersRow),24);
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
    fits(GetDlgItem(chars,802),10);
    select(6);
    check(caption(GetDlgItem(menu,lite::kCharactersRow))==L"Gestión de personajes","Spanish management label");
    fits(GetDlgItem(menu,lite::kCharactersRow),24);
    fits(GetDlgItem(chars,802),10);
    select(0);
    check(caption(GetDlgItem(menu,lite::kCharactersRow))==L"角色管理","did not return to default interface");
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
            Child install(c.exe, L"--headless --install-component runtime --package-dir \"" + c.packs.wstring() + L"\"", c.name);
            check(install.finish() == 0, "offline install failed");
            check(!tray.runtimeLoaded(), "installing an inactive service loaded it");
            post(starter, lite::kOpenCharacters);
            check(tray.find(L"OkApCharacterLibrary") && tray.runtimeLoaded(),
                  "pending character command did not reach full host in the original PID");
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
        std::puts("Private desktop starter, offline install, same-PID handoff, live UI languages and tamper rejection passed.");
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
