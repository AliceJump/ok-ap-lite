#include "manager.h"
#include "../i18n/text.h"
#include "../local_files.h"
#include "../tray_panel.h"
#include <commdlg.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <cwchar>
#include <future>
#include <memory>
#include <optional>

namespace lite::components {
namespace {
namespace fs=std::filesystem;
constexpr wchar_t clsName[]=L"OkApComponents";
constexpr int first=100, installId=10, localId=11, closeId=12, statusId=13, removeId=14;
constexpr UINT_PTR timerId=1;
struct Result { bool ok; std::wstring message; };
struct State {
    HWND window{},owner{};
    HFONT font{};
    std::vector<PackId> required;
    std::wstring name;
    AfterInstall after;
    std::atomic<bool> cancel{};
    std::future<Result> work;
    bool closeWhenDone{};
    ~State(){cancel=true;if(work.valid())work.wait();if(font)DeleteObject(font);}
};
std::unique_ptr<State> state;
bool running(const State& s){return s.work.valid();}
int px(HWND w,int dip){return MulDiv(dip,GetDpiForWindow(w),96);}
std::wstring formatSize(std::uint64_t size) {
    wchar_t buf[40]{};
    if(size<1024*1024) std::swprintf(buf,std::size(buf),L"%.0f KiB",size/1024.);
    else std::swprintf(buf,std::size(buf),L"%.2f MiB",size/1048576.);
    return buf;
}
void status(State& s,const std::wstring& text){SetDlgItemTextW(s.window,statusId,i18n::Label(text.c_str()).get());}
fs::path executableFolder() {
    std::vector<wchar_t> path(32768);
    const auto n=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
    return n && n<path.size() ? fs::path(path.data()).parent_path() : fs::path{};
}
bool selected(const State& s,std::size_t i){return SendDlgItemMessageW(s.window,first+static_cast<int>(i),BM_GETCHECK,0,0)==BST_CHECKED;}
void describe(State& s) {
    std::uint64_t bytes=0; unsigned count=0,alreadyInstalled=0;
    for(std::size_t i=0;i<catalog().size();++i) if(selected(s,i)){
        bytes+=catalog()[i].downloadBytes;++count;
        if(installed(catalog()[i].id))++alreadyInstalled;
    }
    std::wstring text;
    if(!s.name.empty())text=i18n::format(L"安装所需组件后继续使用「{0}」。",{i18n::tr(s.name.c_str())});
    if(count)text+=(text.empty()?L"":L"  ")+i18n::format(L"已选 {0} 项，共 {1}。",{std::to_wstring(count),formatSize(bytes)});
    if(text.empty())text=L"选择要安装的功能组件。";
    status(s,text);
    EnableWindow(GetDlgItem(s.window,installId),count!=0);
    EnableWindow(GetDlgItem(s.window,localId),TRUE);
    EnableWindow(GetDlgItem(s.window,removeId),s.required.empty() && count && count==alreadyInstalled);
}
void refresh(State& s) {
    for(std::size_t i=0;i<catalog().size();++i) {
        const auto& p=catalog()[i];
        const bool available=installed(p.id);
        const bool needed=std::find(s.required.begin(),s.required.end(),p.id)!=s.required.end();
        auto text=std::wstring(i18n::tr(p.name.c_str()))+L"   "+formatSize(p.downloadBytes);
        if(available)text+=std::wstring(L"   ")+i18n::tr(L"已安装");
        HWND button=GetDlgItem(s.window,first+static_cast<int>(i));
        SetWindowTextW(button,text.c_str());
        SendMessageW(button,BM_SETCHECK,needed&&!available ? BST_CHECKED : BST_UNCHECKED,0);
        // Required rows cannot be deselected while completing the pending action.
        EnableWindow(button,!needed);
    }
    describe(s);
}
bool allPresent(const std::vector<PackId>& ids){
    return std::all_of(ids.begin(),ids.end(),[](PackId id){return installed(id);});
}
std::optional<fs::path> chooseLocal(HWND owner) {
    HMODULE dll=LoadLibraryExW(L"comdlg32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!dll)return {};
    using Open=BOOL(WINAPI*)(LPOPENFILENAMEW);
    Open open{};auto symbol=GetProcAddress(dll,"GetOpenFileNameW");std::memcpy(&open,&symbol,sizeof(open));
    std::vector<wchar_t> buf(32768);
    OPENFILENAMEW f{};f.lStructSize=sizeof(f);f.hwndOwner=owner;f.lpstrFile=buf.data();f.nMaxFile=static_cast<DWORD>(buf.size());
    f.lpstrFilter=L"ok-ap 组件包 (*.okpkg)\0*.okpkg\0";
    f.lpstrTitle=i18n::tr(L"选择组件包（其他所需组件可放在同一目录）");
    f.Flags=OFN_EXPLORER|OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
    const bool picked=open && open(&f);FreeLibrary(dll);
    return picked ? std::optional<fs::path>{buf.data()} : std::nullopt;
}
void begin(State& s,bool browse) {
    if(running(s)) return;
    std::vector<PackId> ids;
    for(std::size_t i=0;i<catalog().size();++i)if(selected(s,i))ids.push_back(catalog()[i].id);
    fs::path dir=executableFolder()/L"components";
    std::optional<fs::path> picked;
    std::error_code ec;
    if(!browse && !onlineAvailable()) for(auto id:ids) if(!fs::is_regular_file(dir/package(id)->asset,ec)){browse=true;break;}
    if(browse) {
        picked=chooseLocal(s.window);
        if(!picked) return;
        const auto match=std::find_if(catalog().begin(),catalog().end(),[&](const Package& p){return picked->filename()==p.asset;});
        if(match==catalog().end()){status(s,L"这个组件包不属于当前主程序版本。");return;}
        if(ids.empty())ids.push_back(match->id);
        else if(std::find(ids.begin(),ids.end(),match->id)==ids.end()){status(s,L"请在所选组件中选择一个对应文件。");return;}
        dir=picked->parent_path();
    }
    if(ids.empty())return;
    s.cancel=false;
    try {
        s.work=std::async(std::launch::async,[ids,dir,browse,&s] {
            for(auto id:ids) {
                const auto& p=*package(id);
                std::wstring error;
                std::error_code ec;
                const auto path=dir/p.asset;
                const bool local=fs::is_regular_file(path,ec);
                const bool ok=local ? installLocal(id,path,&error,&s.cancel) :
                                (!browse && onlineAvailable() && installOnline(id,&error,&s.cancel));
                if(!ok)return Result{false,p.name+L"："+(error.empty()?L"未找到对应的组件包":error)};
            }
            return Result{true,L"所选组件已安装。"};
        });
    } catch(const std::exception&) {status(s,L"无法开始组件安装。");return;}
    for(std::size_t i=0;i<catalog().size();++i)EnableWindow(GetDlgItem(s.window,first+static_cast<int>(i)),FALSE);
    EnableWindow(GetDlgItem(s.window,installId),FALSE);EnableWindow(GetDlgItem(s.window,localId),FALSE);
    EnableWindow(GetDlgItem(s.window,removeId),FALSE);
    SetDlgItemTextW(s.window,closeId,i18n::tr(L"取消安装"));status(s,L"正在安装并核对文件…");SetTimer(s.window,timerId,120,nullptr);
}
HWND add(State& s,const wchar_t* type,const wchar_t* txt,DWORD style,int id) {
    auto w=CreateWindowExW(0,type,i18n::tr(txt),WS_CHILD|WS_VISIBLE|style,0,0,0,0,s.window,
                           reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
    if(w)SendMessageW(w,WM_SETFONT,reinterpret_cast<WPARAM>(s.font),FALSE);
    return w;
}
void layout(State& s) {
    RECT r{};GetClientRect(s.window,&r);const int gap=px(s.window,8),line=px(s.window,26),pad=px(s.window,12);
    const int width=r.right-2*pad,footer=r.bottom-line-pad;
    MoveWindow(GetDlgItem(s.window,statusId),pad,pad,width,px(s.window,37),TRUE);
    for(std::size_t i=0;i<catalog().size();++i)
        MoveWindow(GetDlgItem(s.window,first+static_cast<int>(i)),pad,px(s.window,52)+static_cast<int>(i)*line,width,line,TRUE);
    const int each=(width-3*gap)/4;
    MoveWindow(GetDlgItem(s.window,localId),pad,footer,each,line,TRUE);
    MoveWindow(GetDlgItem(s.window,removeId),pad+each+gap,footer,each,line,TRUE);
    MoveWindow(GetDlgItem(s.window,installId),pad+2*(each+gap),footer,each,line,TRUE);
    MoveWindow(GetDlgItem(s.window,closeId),pad+3*(each+gap),footer,each,line,TRUE);
}
LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    auto* s=state.get();if(!s)return DefWindowProcW(w,msg,wp,lp);
    switch(msg) {
    case WM_CREATE: {
        s->window=w;
        LOGFONTW lf{};lf.lfHeight=-px(w,12);lstrcpynW(lf.lfFaceName,L"Microsoft YaHei UI",LF_FACESIZE);s->font=CreateFontIndirectW(&lf);
        if(!add(*s,L"STATIC",L"",0,statusId))return -1;
        for(std::size_t i=0;i<catalog().size();++i)
            if(!add(*s,L"BUTTON",L"",BS_AUTOCHECKBOX|WS_TABSTOP,first+static_cast<int>(i)))return -1;
        if(!add(*s,L"BUTTON",L"本地安装",WS_TABSTOP,localId) || !add(*s,L"BUTTON",L"移除",WS_TABSTOP,removeId) ||
           !add(*s,L"BUTTON",L"安装所选",BS_DEFPUSHBUTTON|WS_TABSTOP,installId) ||
           !add(*s,L"BUTTON",L"关闭",WS_TABSTOP,closeId))return -1;
        refresh(*s);return 0;
    }
    case WM_SIZE:layout(*s);return 0;
    case WM_COMMAND: {
        const auto id=LOWORD(wp);
        if(id==closeId || id==IDCANCEL)SendMessageW(w,WM_CLOSE,0,0);
        else if(id==localId || id==installId)begin(*s,id==localId);
        else if(id==removeId && !running(*s) && s->required.empty()) {
            std::wstring prompt=i18n::tr(L"移除以下组件并释放本机空间？");
            std::vector<PackId> ids;
            for(std::size_t i=0;i<catalog().size();++i) if(selected(*s,i) && installed(catalog()[i].id)) {
                ids.push_back(catalog()[i].id);prompt+=L"\n"+std::wstring(i18n::tr(catalog()[i].name.c_str()));
            }
            if(!ids.empty() && MessageBoxW(w,prompt.c_str(),i18n::tr(L"移除组件"),MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)==IDYES) {
                std::wstring error; for(auto id:ids)if(!removeLocal(id,&error))break;
                if(IsWindow(s->owner))SendMessageW(s->owner,kComponentsChanged,0,0);
                refresh(*s);status(*s,error.empty() ? L"所选组件已移除。" : error);
            }
        }
        else if(id>=first && id<first+catalog().size() && !running(*s))describe(*s);
        return 0;
    }
    case WM_TIMER: if(wp==timerId && running(*s) && s->work.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        KillTimer(w,timerId);
        Result result{false,L"组件安装失败。"};
        try{result=s->work.get();}catch(const std::exception&){}
        const bool resume=result.ok && !s->required.empty() && allPresent(s->required);
        const auto callback=s->after; const HWND owner=s->owner;
        const bool close=s->closeWhenDone || resume;
        if(result.ok && IsWindow(owner))SendMessageW(owner,kComponentsChanged,callback.message ? 1 : 0,0);
        if(close)DestroyWindow(w);
        else {refresh(*s);SetDlgItemTextW(w,closeId,i18n::tr(L"关闭"));status(*s,result.message);}
        if(resume && callback.message && IsWindow(owner))PostMessageW(owner,callback.message,callback.w,callback.l);
        return 0;
    }break;
    case WM_CLOSE:
        if(running(*s)){s->cancel=true;s->closeWhenDone=true;status(*s,L"正在取消安装…");}
        else DestroyWindow(w);
        return 0;
    case WM_NCDESTROY: { const auto v=DefWindowProcW(w,msg,wp,lp);state.reset();return v; }
    }
    return DefWindowProcW(w,msg,wp,lp);
}
HWND open(HWND owner,std::vector<PackId> required,const wchar_t* name,AfterInstall after) {
    if(state) {
        if(!running(*state)){state->required=std::move(required);state->name=name;state->after=after;refresh(*state);}
        ShowWindow(state->window,SW_RESTORE);SetForegroundWindow(state->window);return state->window;
    }
    WNDCLASSW cls{}; cls.hInstance=GetModuleHandleW(nullptr);cls.lpfnWndProc=proc;cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    cls.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_BTNFACE+1);cls.lpszClassName=clsName;
    if(!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)return nullptr;
    state=std::make_unique<State>();state->owner=owner;state->required=std::move(required);state->name=name;state->after=after;
    const UINT dpi=GetDpiForWindow(owner);
    RECT r{0,0,MulDiv(i18n::lookup?460:310,dpi,96),MulDiv(100+26*static_cast<int>(catalog().size()),dpi,96)};
    constexpr DWORD style=WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX;
    AdjustWindowRectExForDpi(&r,style,FALSE,WS_EX_CONTROLPARENT,dpi);
    HWND w=CreateWindowExW(WS_EX_CONTROLPARENT,clsName,i18n::tr(L"功能组件"),style,CW_USEDEFAULT,CW_USEDEFAULT,
                          r.right-r.left,r.bottom-r.top,owner,nullptr,cls.hInstance,nullptr);
    if(!w){state.reset();return nullptr;} ShowWindow(w,SW_SHOWNORMAL);SetForegroundWindow(w);return w;
}
}
HWND showManager(HWND owner){return open(owner,{},L"",{});}
HWND managerWindow(){return state ? state->window : nullptr;}
void closeManager(){if(state){state->cancel=true;DestroyWindow(state->window);}}
bool ensure(HWND owner,const std::vector<PackId>& required,const wchar_t* capability,AfterInstall after) {
    if(allPresent(required))return true;
    open(owner,required,capability,after);return false;
}
} // namespace lite::components
