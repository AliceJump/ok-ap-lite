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
    View className;
    std::array<View, 7> names;
};

// Keep the numeric one-time order from the upstream onetime_tasks registry.
constexpr TaskName oneTimeTasks[]{
    {1, L"DailyTask", {panel::dailyItems[0].name, L"One-Click Daily", L"Daily Run"}},
    {2, L"HomeDailyTask", {panel::dailyItems[1].name, L"Home Daily", L"家園每日", L"ホームデイリー", L"홈 데일리", L"Diario del hogar"}},
    {3, L"CommissionDailyTask", {panel::dailyItems[2].name, L"Commission Daily", L"委託每日", L"依頼デイリー", L"의뢰 데일리", L"Encargo diario"}},
    {4, L"ClaimDailyTask", {panel::dailyItems[3].name, L"Daily Claim", L"デイリー報酬受け取り", L"일일 보상 수령", L"Recompensa diaria"}},
    {5, L"HomeOrderTask", {panel::dailyItems[4].name, L"Homestead orders", L"一鍵家園訂單", L"農園の注文を一括納品", L"홈 주문 일괄 납품", L"Pedidos del hogar", L"Home Orders"}},
    {6, L"RunRouteTask", {panel::dailyItems[5].name, L"Run Route", L"運行路線", L"ルート実行", L"경로 실행", L"Ejecutar ruta"}},
    {7, L"TestScreenshotTask", {panel::dailyItems[6].name, L"Screenshot Test", L"截圖測試", L"スクリーンショットテスト", L"스크린샷 테스트", L"Prueba de captura"}},
    {8, L"TestInteractionTask", {panel::dailyItems[7].name, L"输入方式测试", L"Interaction Test", L"Input Test"}},
    {9, L"TestTreasureBandTask", {panel::dailyItems[8].name, L"颜色带检测", L"Treasure Band Test", L"Lock Band Test"}},
    {10, L"TestUINavigateTask", {panel::dailyItems[9].name, L"UI导航测试", L"UI Navigation Test"}},
    {11, L"TestTeleportTask", {panel::dailyItems[10].name, L"Teleport Test", L"傳送測試", L"ワープテスト", L"순간이동 테스트", L"Prueba de teletransporte"}},
};
static_assert(std::size(oneTimeTasks) == std::size(panel::dailyItems));

constexpr TaskName triggerTasks[]{
    {kCombatId, L"AutoCombatTask", {L"自动战斗", L"Auto Combat", L"自動戰鬥", L"自動戦闘", L"자동 전투", L"Combate automático"}},
    {kDialogId, L"SkipDialogTask", {L"跳剧情", L"Skip Dialog", L"跳過劇情", L"ダイアログをスキップ", L"대화 건너뛰기", L"Saltar diálogo"}},
    {kStarId, L"StarLinkAssistTask", {L"辅助星结", L"Star Link Assist", L"輔助星結", L"星結アシスト", L"성결 보조", L"Asistencia de Vínculo Estelar"}},
    {kSprintId, L"AutoSprintTask", {L"自动冲刺", L"Auto Sprint", L"自動衝刺", L"自動ダッシュ", L"자동 대시", L"Esprint automático"}},
    {kPickupId, L"AutoPickupTask", {L"自动收集", L"Auto Collection", L"自動收集", L"自動収集", L"자동 수집", L"Recolección automática"}},
    {kMinigameId, L"AutoMinigameTask", {L"自动小游戏", L"Auto Minigames", L"自動小遊戲", L"ミニゲーム自動プレイ", L"미니게임 자동 진행", L"Minijuegos automáticos"}},
};
static_assert(std::size(triggerTasks) == std::size(trayTasks));

bool sameName(View name, View query) {
    return name.size() == query.size() && !query.empty() &&
           CompareStringOrdinal(name.data(), static_cast<int>(name.size()), query.data(),
                                static_cast<int>(query.size()), TRUE) == CSTR_EQUAL;
}
bool containsName(View name, View query) {
    return !name.empty() && !query.empty() &&
           FindStringOrdinal(FIND_FROMSTART, name.data(), static_cast<int>(name.size()),
                             query.data(), static_cast<int>(query.size()), TRUE) >= 0;
}

template <size_t N> int namedTarget(const TaskName (&tasks)[N], View query) {
    // The framework accepts the final class name even when a saved module path changed.
    const auto dot = query.rfind(L'.');
    const View className = dot == View::npos ? query : query.substr(dot + 1);
    int partial = 0;
    for (const auto& task : tasks) {
        if (sameName(task.className, className))
            return task.target;
        bool match = containsName(task.className, query);
        for (View name : task.names) {
            if (sameName(name, query))
                return task.target;
            match |= containsName(name, query);
        }
        if (match)
            partial = partial == 0 ? task.target : -1;
    }
    return partial;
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
            else if (arg == L"--debug") options.debug = true;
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
        L"ok-ap-tray.exe [-t <TASK>] [-e] [-h] [--debug] [--timeout-hours N]\r\n"
        L"ok-ap-tray.exe [--paused]\r\n"
        L"ok-ap-tray.exe --list-components\r\n"
        L"ok-ap-tray.exe --install-component <ID> [--package-dir <DIR>]\r\n\r\n";
    auto line=[&](const wchar_t* flag,const wchar_t* label){
        message+=flag;message+=L"  ";message+=i18n::tr(label);message+=L"\r\n";
    };
    line(L"-t, --task",L"使用 1–10 的编号、任务名、类名或完整模块路径选择任务");
    line(L"-e, --exit",L"一次性任务完成后退出");
    line(L"-h, --headless",L"无界面运行，可按名称单独启动常驻任务");
    line(L"--debug",L"在任务列表显示诊断工具");
    line(L"--timeout-hours N",L"执行时限（0–12 小时，0 表示不限）");
    line(L"--help",L"显示帮助");
    message+=L"\r\n";
    for(std::size_t i=0;i<std::size(oneTimeTasks);++i) {
        message+=std::to_wstring(i+1)+L" "+i18n::tr(panel::dailyItems[i].name);
        message+=i%4==3?L"\r\n":L"  ";
    }
    message+=L"\r\nruntime, vision, ocr-core, ocr-main, ocr-ko, ocr-regex, ui-locales, maps, all\r\n\r\n"
             L"ok-ap-tray.exe --headless --task AutoCombatTask\r\n"
             L"ok-ap-tray.exe --task src.tasks.onetime.daily_task.DailyTask --exit\r\n";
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
