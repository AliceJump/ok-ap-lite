#include "command_line.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "panel_catalog.h"
#include "i18n/text.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <cwchar>
#include <optional>
#include <string_view>

namespace lite {
namespace {
using View = std::wstring_view;
struct TaskName {
    int target;
    View name;
};

constexpr TaskName oneTimeTasks[]{
    {1, L"daily"},
    {2, L"home"},
    {3, L"commission"},
    {4, L"claim"},
    {5, L"home-orders"},
    {6, L"route"},
    {7, L"home-mill"},
    {8, L"patrol"},
};
static_assert(std::size(oneTimeTasks) == std::size(panel::dailyItems));

constexpr TaskName triggerTasks[]{
    {kCombatId, L"combat"},
    {kDialogId, L"dialog"},
    {kStarId, L"star-link"},
    {kSprintId, L"sprint"},
    {kPickupId, L"pickup"},
    {kMinigameId, L"minigame"},
};
static_assert(std::size(triggerTasks) == std::size(trayTasks));

bool sameName(View name, View query) {
    return name.size() == query.size() && !query.empty() &&
           CompareStringOrdinal(name.data(), static_cast<int>(name.size()), query.data(),
                                static_cast<int>(query.size()), TRUE) == CSTR_EQUAL;
}

template <size_t N> int namedTarget(const TaskName (&tasks)[N], View query) {
    for (const auto& task : tasks) {
        if (sameName(task.name, query))
            return task.target;
    }
    return 0;
}

int resolveTarget(View value, bool headless) {
    const auto first = value.find_first_not_of(L" \t\r\n");
    if (first == View::npos)
        return 0;
    value = value.substr(first, value.find_last_not_of(L" \t\r\n") - first + 1);
    if (std::all_of(value.begin(), value.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; })) {
        int index = 0;
        for (wchar_t c : value) {
            index = index * 10 + (c - L'0');
            if (index > static_cast<int>(std::size(oneTimeTasks))) return 0;
        }
        return index;
    }
    const int oneTime = namedTarget(oneTimeTasks, value);
    return oneTime != 0 || !headless ? oneTime : namedTarget(triggerTasks, value);
}

bool timeoutValue(View digits, unsigned& hours) {
    if (digits.empty() || digits.size() > 2)
        return false;
    unsigned value = 0;
    for (wchar_t c : digits) {
        if (c < L'0' || c > L'9')
            return false;
        value = value * 10 + static_cast<unsigned>(c - L'0');
    }
    if (value > 12)
        return false;
    hours = value;
    return true;
}
} // namespace

StartOptions parseArgs(int count, const wchar_t* const* args) {
    StartOptions options;
    std::optional<View> selector;
    bool hasTimeout = false;
    auto target = [&](View value) {
        if (selector || value.empty()) options.valid = false;
        selector = value;
    };
    for (int i = 1; i < count && options.valid; ++i) {
        const View arg = args[i];
        auto next = [&]() -> View { return i + 1 < count ? View(args[++i]) : View{}; };
        if (arg.size() > 2 && arg.substr(0, 2) == L"--") {
            const auto equal = arg.find(L'=');
            const View key = arg.substr(0, equal);
            if (key == L"--task" || key == L"--timeout-hours" ||
                key == L"--install-component" || key == L"--package-dir") {
                const View value = equal == View::npos ? next() : arg.substr(equal + 1);
                if (key == L"--task") target(value);
                else if (key == L"--timeout-hours") {
                    hasTimeout = true;
                    options.valid = timeoutValue(value, options.timeoutHours);
                } else if (key == L"--package-dir") {
                    options.valid = options.packageDirectory.empty() && !value.empty() && value.front() != L'-';
                    if (options.valid) options.packageDirectory = value;
                } else {
                    constexpr View components[]{L"runtime", L"vision", L"ocr-core", L"ocr-main",
                                                L"ocr-ko", L"ocr-regex", L"ui-locales", L"maps", L"all"};
                    const auto component = std::find_if(std::begin(components), std::end(components),
                                                        [&](View name) { return sameName(name, value); });
                    options.valid = options.installComponent.empty() && component != std::end(components);
                    if (options.valid) options.installComponent = *component;
                }
            } else if (arg == L"--list-components") {
                options.listComponents = true;
            } else if (arg == L"--headless") options.headless = true;
            else if (arg == L"--exit") options.exitAfter = true;
            else if (arg == L"--paused") options.startPaused = true;
            else if (arg == L"--help") options.help = true;
            else options.valid = false;
            continue;
        }
        if (arg.size() <= 1 || arg.front() != L'-') {
            options.valid = false;
            break;
        }
        for (size_t j = 1; j < arg.size(); ++j) {
            if (arg[j] == L'h') options.headless = true;
            else if (arg[j] == L'e') options.exitAfter = true;
            else if (arg[j] == L't') {
                View value = arg.substr(j + 1);
                if (value.empty()) value = next();
                else if (value.front() == L'=') value.remove_prefix(1);
                target(value);
                break;
            } else {
                options.valid = false;
                break;
            }
        }
    }
    if (selector && options.valid) {
        const int selected = resolveTarget(*selector, options.headless);
        if (selected <= 0) options.valid = false;
        else if (selected <= static_cast<int>(std::size(oneTimeTasks))) options.job = selected;
        else options.triggerId = selected;
    }
    if (!options.help && ((options.exitAfter && !options.job && !options.triggerId) ||
                          (hasTimeout && !options.job)))
        options.valid = false;
    if ((options.startPaused && (options.headless || selector || options.listComponents || !options.installComponent.empty())) ||
        (options.listComponents && !options.installComponent.empty()) ||
        ((options.listComponents || !options.installComponent.empty()) && (selector || options.exitAfter || hasTimeout)) ||
        (!options.packageDirectory.empty() && options.installComponent.empty()))
        options.valid = false;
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
    std::wstring message=(error ? std::wstring(i18n::tr(L"参数无效。"))+L"\r\n\r\n" : std::wstring{})+
        L"ok-ap-tray.exe [-t <TASK>] [-e] [-h] [--timeout-hours N]\r\n"
        L"ok-ap-tray.exe [--paused]\r\n"
        L"ok-ap-tray.exe --list-components\r\n"
        L"ok-ap-tray.exe --install-component <ID> [--package-dir <DIR>]\r\n\r\n";
    auto line=[&](const wchar_t* flag,const wchar_t* label){
        message+=flag;message+=L"  ";message+=i18n::tr(label);message+=L"\r\n";
    };
    line(L"-t, --task",L"使用 1–8 的编号或英文短名选择任务");
    line(L"-e, --exit",L"一次性任务完成后退出");
    line(L"-h, --headless",L"无界面运行，可按名称单独启动常驻任务");
    line(L"--timeout-hours N",L"执行时限（0–12 小时，0 表示不限）");
    line(L"--help",L"显示帮助");
    message+=L"\r\n";
    for(std::size_t i=0;i<std::size(oneTimeTasks);++i) {
        message+=std::to_wstring(i+1)+L" "+oneTimeTasks[i].name.data()+L" ("+i18n::tr(panel::dailyItems[i].name)+L")";
        message+=i%3==2?L"\r\n":L"  ";
    }
    message+=L"\r\nTriggers (-h): combat, dialog, star-link, sprint, pickup, minigame\r\n"
             L"Components: runtime, vision, ocr-core, ocr-main, ocr-ko, ocr-regex, ui-locales, maps, all\r\n\r\n"
             L"ok-ap-tray.exe -t 1 -h\r\n"
             L"ok-ap-tray.exe --headless --task combat\r\n"
             L"ok-ap-tray.exe --task daily --exit\r\n";
    writeCommandResult(message,error,headless);
}
void writeCommandResult(const std::wstring& message,bool error,bool headless) {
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
