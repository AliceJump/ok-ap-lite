#include "game_overlay.h"
#include "settings_store.h"

#include <cstdlib>
#include <cstdio>
#include <cwchar>
#include <string>

namespace {
using namespace lite;

void require(bool ok, const char* why) { if (!ok) throw why; }

// This test executable has its own environment; never read/write a player's
// configuration while testing default state or independent INI round trips.
struct PrivateProfile {
    std::wstring root;
    PrivateProfile() {
        wchar_t temp[MAX_PATH+1]{}, unique[80]{};
        DWORD length=GetTempPathW(MAX_PATH,temp);
        require(length && length<MAX_PATH,"temp path unavailable");
        std::swprintf(unique,80,L"OkApOverlayTest-%lu-%llu",GetCurrentProcessId(),GetTickCount64());
        const auto path=std::wstring(temp)+unique;
        require(CreateDirectoryW(path.c_str(),nullptr)!=FALSE,"private profile directory unavailable");
        root=path;
        if (!SetEnvironmentVariableW(L"LOCALAPPDATA",root.c_str())) {
            RemoveDirectoryW(root.c_str());
            throw "could not isolate profile";
        }
    }
    ~PrivateProfile() {
        auto folder=root+L"\\ok-ap-lite";
        DeleteFileW((folder+L"\\overlay.ini").c_str());
        DeleteFileW((folder+L"\\settings.ini").c_str());
        RemoveDirectoryW(folder.c_str());
        RemoveDirectoryW(root.c_str());
    }
};

void testPreferences() {
    PrivateProfile profile;
    auto prefs=loadOverlayPreferences();
    require(prefs.enabled && !prefs.position.placed(),"first launch should enable the left bar");
    StarOptions options;
    options.cooldownMs=417;
    require(saveStarOptions(options),"could not save the existing task settings");
    prefs.enabled=false;
    prefs.position={1362,4873};
    require(saveOverlayPreferences(prefs),"could not save bar position");
    auto read=loadOverlayPreferences();
    require(!read.enabled && read.position.x==1362 && read.position.y==4873,"bar preference round trip failed");
    require(loadStarOptions().cooldownMs==417,"bar preferences overwrote task settings");
}

struct Host {
    GameOverlay overlay;
    TaskSwitches tasks;
    StarOptions options;
    OverlayPosition position;
    bool paused{};
    unsigned locks{}, closes{}, moves{};
};

LRESULT CALLBACK hostProc(HWND window, UINT msg, WPARAM w, LPARAM l) {
    if (msg==WM_NCCREATE) {
        auto create = reinterpret_cast<CREATESTRUCTW*>(l);
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* state = reinterpret_cast<Host*>(GetWindowLongPtrW(window,GWLP_USERDATA));
    if (state) {
        if (msg==kPanelToggle) {
            for (const auto& task : trayTasks) if (int(w)==task.id) {
                bool& value = state->tasks.*task.enabled;
                value = !value;
            }
        } else if (msg==kPanelOption) {
            if (!state->options.set(static_cast<OptionId>(w),static_cast<int>(l))) return FALSE;
        } else if (msg==kOverlayPause) state->paused = !state->paused;
        else if (msg==kOverlayLock) { ++state->locks; return 0; }
        else if (msg==kOverlayClose) { ++state->closes; return 0; }
        else if (msg==kOverlayMoved) {
            ++state->moves;
            state->position = {static_cast<int>(w), static_cast<int>(l)};
            return 1;
        } else return DefWindowProcW(window,msg,w,l);
        state->overlay.update(state->tasks,state->options,state->paused,true,true);
        return TRUE;
    }
    return DefWindowProcW(window,msg,w,l);
}

void pump() {
    MSG msg{};
    while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

void click(HWND panel, int id) {
    HWND control = GetDlgItem(panel,id);
    require(control!=nullptr,"overlay control is missing");
    SendMessageW(control,BM_CLICK,0,0);
    pump();
}

RECT bounds(HWND window) {
    RECT r{};
    require(window && GetWindowRect(window,&r),"unavailable window bounds");
    return r;
}

RECT gameArea(HWND window) {
    RECT r{};
    require(GetClientRect(window,&r)!=FALSE,"unavailable game client");
    MapWindowPoints(window,nullptr,reinterpret_cast<POINT*>(&r),2);
    return r;
}

void expectCompact(HWND game, HWND window) {
    const RECT area=gameArea(game), panel=bounds(window);
    require(panel.left>=area.left && panel.top>=area.top && panel.right<=area.right && panel.bottom<=area.bottom,
            "status bar escaped the game client");
    require(panel.right-panel.left < (area.right-area.left)/2 && panel.bottom-panel.top < (area.bottom-area.top)/2,
            "collapsed panel occupies too much of the game");
    require(!FindWindowW(L"OkApGameScrim",nullptr),"background scrim covers the game");
}

void exercise(Host& state, HWND owner, HWND game) {
    auto show = [&](bool edit) {
        require(state.overlay.show(owner,game,edit,state.tasks,state.options,state.paused,true,true),
                "could not display status bar");
    };
    state.tasks.pickup=true;
    show(false);
    HWND hud=FindWindowW(L"OkApGameHud",nullptr);
    require(hud && IsWindowVisible(hud) && !state.overlay.editorWindow(),"locked status bar missing");
    expectCompact(game,hud);
    const RECT one=bounds(hud), area=gameArea(game);
    require(one.left-area.left < 60,"default position not at the left");
    constexpr LONG_PTR transparent = WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED;
    require((GetWindowLongPtrW(hud,GWL_EXSTYLE)&transparent)==transparent,"locked status bar intercepts input");
    require(SendMessageW(hud,WM_NCHITTEST,0,0)==HTTRANSPARENT,"locked hit test is not transparent");
    state.tasks.dialogs=state.tasks.star=true;
    state.overlay.update(state.tasks,state.options,false,true,true);
    const auto three=bounds(hud);
    require(three.bottom-three.top>one.bottom-one.top,"status list did not reflect enabled tasks");

    show(true);
    HWND panel=state.overlay.editorWindow();
    require(panel && IsWindowVisible(panel) && !IsWindow(hud),"lock-to-edit transition left an obsolete window");
    expectCompact(game,panel);
    require(state.overlay.owns(panel) && state.overlay.owns(GetDlgItem(panel,kStarId)) &&
            !state.overlay.owns(game),"invalid overlay ownership");
    for (auto id:visibleStarOptions) require(!GetDlgItem(panel,static_cast<int>(id)),"settings open before requested");
    for (const auto& task:trayTasks) {
        bool old=state.tasks.*task.enabled;
        click(panel,task.id);
        require((state.tasks.*task.enabled)!=old,"a task row did not toggle");
    }
    click(panel,404);
    for (auto id:visibleStarOptions) {
        auto before=state.options.get(id);
        click(panel,static_cast<int>(id));
        require(state.options.get(id)!=before,"a public Star Link option did not change");
    }
    for (int id=305;id<=309;++id) require(!GetDlgItem(panel,id),"internal setting exposed");
    click(panel,404);
    for (auto id:visibleStarOptions) require(!GetDlgItem(panel,static_cast<int>(id)),"closed settings retained controls");

    const auto selected=state.tasks;
    click(panel,402);
    require(state.paused && state.tasks.sprint==selected.sprint,"pause lost selection");
    click(panel,402);
    require(!state.paused && state.tasks.sprint==selected.sprint,"resume lost selection");
    state.tasks.sprint=false;
    state.overlay.update(state.tasks,state.options,false,false,true);
    require(SendDlgItemMessageW(panel,kSprintId,BM_GETCHECK,0,0)==BST_UNCHECKED,"external task change was not reflected");

    const RECT initial=bounds(panel);
    SendMessageW(panel,WM_ENTERSIZEMOVE,0,0);
    SetWindowPos(panel,nullptr,initial.left+120,initial.top+42,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
    SendMessageW(panel,WM_EXITSIZEMOVE,0,0);
    pump();
    require(state.moves && state.position.x>=0 && state.position.x<=10000 &&
            state.position.y>=0 && state.position.y<=10000,"drag did not publish a normalized position");
    const RECT dragged=bounds(panel);
    show(false);
    const RECT locked=bounds(FindWindowW(L"OkApGameHud",nullptr));
    require(std::abs(locked.left-dragged.left)<=2 && std::abs(locked.top-dragged.top)<=2,
            "locking lost the dragged position");
    state.overlay.hide();
    state.overlay.setPosition(state.position);
    show(true);
    panel=state.overlay.editorWindow();
    const RECT restored=bounds(panel);
    require(std::abs(restored.left-dragged.left)<=2 && std::abs(restored.top-dragged.top)<=2,"dragged position lost on reopen");
    SetWindowPos(game,nullptr,70,63,800,560,SWP_NOZORDER|SWP_NOACTIVATE);
    show(true);
    require(panel==state.overlay.editorWindow(),"reposition recreated the editor");
    expectCompact(game,panel);

    click(panel,401);
    click(panel,403);
    HWND row=GetDlgItem(panel,kDialogId);
    SendMessageW(row,WM_KEYDOWN,VK_ESCAPE,0);
    pump();
    require(state.locks==2 && state.closes==1,"lock/close/Escape routing failed");
    ShowWindow(game,SW_HIDE);
    require(!state.overlay.show(owner,game,false,state.tasks,state.options,false,true,true) &&
            !state.overlay.editorWindow() && !FindWindowW(L"OkApGameHud",nullptr),"hidden game retained a status bar");
}

DWORD WINAPI run(void* desktop) {
    if (!SetThreadDesktop(static_cast<HDESK>(desktop))) return 1;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Host state;
    WNDCLASSW wc{};
    wc.lpfnWndProc=hostProc; wc.hInstance=GetModuleHandleW(nullptr); wc.lpszClassName=L"OkApOverlayTestHost";
    if (!RegisterClassW(&wc)) return 1;
    HWND host=CreateWindowW(wc.lpszClassName,L"",WS_POPUP,0,0,1,1,nullptr,nullptr,wc.hInstance,&state);
    HWND game=CreateWindowW(L"STATIC",L"Test game",WS_OVERLAPPEDWINDOW,30,30,800,540,nullptr,nullptr,wc.hInstance,nullptr);
    DWORD result=0;
    try {
        require(host && game,"private test windows could not be created");
        ShowWindow(game,SW_SHOWNOACTIVATE);
        exercise(state,host,game);
    } catch (const char* why) {
        std::fprintf(stderr,"Overlay regression: %s (Win32 %lu)\n",why,GetLastError());
        result=1;
    }
    state.overlay.hide();
    if (host) DestroyWindow(host);
    if (game) DestroyWindow(game);
    return result;
}
} // namespace

int main() {
    try { testPreferences(); }
    catch (const char* why) { std::fprintf(stderr,"Overlay preferences: %s\n",why); return 1; }
    wchar_t name[64]{};
    std::swprintf(name,64,L"OkApOverlayTest-%lu",GetCurrentProcessId());
    HDESK desk=CreateDesktopW(name,nullptr,nullptr,0,GENERIC_ALL,nullptr);
    if (!desk) return 1;
    HANDLE worker=CreateThread(nullptr,0,run,desk,0,nullptr);
    DWORD result=1;
    if (worker) { WaitForSingleObject(worker,INFINITE); GetExitCodeThread(worker,&result); CloseHandle(worker); }
    CloseDesktop(desk);
    return static_cast<int>(result);
}
