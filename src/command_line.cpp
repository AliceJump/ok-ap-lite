#include "command_line.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cstring>
#include <cwchar>
#include <string_view>

namespace lite {
StartOptions parseArgs(int count,const wchar_t* const* args) {
    StartOptions options;
    for (int i=1;i<count;++i) {
        const std::wstring_view arg=args[i];
        if (arg==L"-h") options.headless=true;
        else if (arg==L"-e") options.exitAfter=true;
        else if (arg==L"--debug") options.debug=true;
        else if (arg==L"--help") options.help=true;
        else if (arg==L"--timeout-hours" && i+1<count) {
            const std::wstring_view number=args[++i];
            unsigned n=0;
            if(number.empty() || number.size()>2) options.valid=false;
            else {
                for(wchar_t c:number) {
                    if(c<L'0' || c>L'9') { options.valid=false; break; }
                    n=n*10+static_cast<unsigned>(c-L'0');
                }
                if(n>12) options.valid=false; else options.timeoutHours=n;
            }
        }
        else if (arg==L"-t" && i+1<count && !options.job) {
            const std::wstring_view index=args[++i];
            if(index.size()==1 && index[0]>=L'1' && index[0]<=L'8') options.job=index[0]-L'0';
            else options.valid=false;
        } else options.valid=false;
    }
    if((options.exitAfter || options.timeoutHours) && !options.job && !options.help) options.valid=false;
    return options;
}
StartOptions readCommandLine(const wchar_t* tail) {
    if(!tail || !*tail) return {};
    HMODULE shell=LoadLibraryExW(L"shell32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    using Split=wchar_t**(WINAPI*)(const wchar_t*,int*);
    Split split{}; FARPROC symbol=shell ? GetProcAddress(shell,"CommandLineToArgvW") : nullptr;
    static_assert(sizeof(split)==sizeof(symbol)); std::memcpy(&split,&symbol,sizeof(split));
    int n{}; wchar_t** argv=split ? split(GetCommandLineW(),&n) : nullptr;
    StartOptions result;
    if(argv) { result=parseArgs(n,argv); LocalFree(argv); }
    else result.valid=false;
    if(shell) FreeLibrary(shell);
    return result;
}
void showUsage(bool error,bool headless) {
    const std::wstring message=(error ? std::wstring(L"参数无效。\r\n\r\n") : std::wstring{})+
        L"ok-ap-tray.exe [-t 1..8] [-e] [-h] [--debug] [--timeout-hours N]\r\n\r\n"
        L"-t N  执行第 N 个一次性任务\r\n-e     任务完成后退出\r\n-h     无界面运行\r\n"
        L"--debug  在任务列表显示诊断工具\r\n--timeout-hours N  执行时限（0–12 小时，0 表示不限）\r\n--help   显示帮助\r\n\r\n"
        L"1 一键日常  2 家园每日  3 委托每日  4 每日收菜\r\n"
        L"5 截图测试  6 交互测试  7 宝箱条带测试  8 界面导航测试\r\n";
    HANDLE out=GetStdHandle(error ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE);
    if(!out || out==INVALID_HANDLE_VALUE) {
        if(AttachConsole(ATTACH_PARENT_PROCESS)) out=GetStdHandle(error ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE);
    }
    if(out && out!=INVALID_HANDLE_VALUE) {
        DWORD mode{},written{};
        if(GetConsoleMode(out,&mode)) WriteConsoleW(out,message.data(),static_cast<DWORD>(message.size()),&written,nullptr);
        else {
            const int n=WideCharToMultiByte(CP_UTF8,0,message.data(),static_cast<int>(message.size()),nullptr,0,nullptr,nullptr);
            std::string bytes(n,'\0');
            WideCharToMultiByte(CP_UTF8,0,message.data(),static_cast<int>(message.size()),bytes.data(),n,nullptr,nullptr);
            WriteFile(out,bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr);
        }
    } else if(!headless) MessageBoxW(nullptr,message.c_str(),L"ok-ap-lite",error ? MB_ICONWARNING : MB_ICONINFORMATION);
}
std::wstring desktopMutexName() {
    std::wstring name=L"Local\\OkApNativeLiteOverlay";
    wchar_t desktop[256]{};
    if(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_NAME,desktop,sizeof(desktop),nullptr) &&
       _wcsicmp(desktop,L"Default")!=0) name+=std::wstring(L".")+desktop;
    return name;
}
} // namespace lite
