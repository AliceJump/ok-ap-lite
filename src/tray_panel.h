#pragma once

#include "task_options.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace lite {
namespace menu { struct Palette; }

inline constexpr UINT kPanelToggle = WM_APP + 10, kPanelDeactivating = WM_APP + 11;
inline constexpr UINT kPanelOption = WM_APP + 12, kPanelPin = WM_APP + 13, kPanelExit = WM_APP + 14;
inline constexpr UINT kPanelTrackingChanged = WM_APP + 15;
inline constexpr UINT kPanelOverlay = WM_APP + 16, kPanelPause = WM_APP + 17;
inline constexpr UINT kOpenCharacters = WM_APP + 18;
inline constexpr UINT kRunOneTime = WM_APP + 19, kPanelPageChanged = WM_APP + 20, kManageSettings = WM_APP + 21;
inline constexpr ULONG_PTR textOptionTag = 0x4f4b0000u;
inline bool sendTextOption(HWND owner, HWND sender, OptionId id, const std::wstring& value) {
    if (value.size() >= static_cast<std::size_t>(MAXDWORD)/sizeof(wchar_t)) return false;
    COPYDATASTRUCT data{textOptionTag | static_cast<unsigned>(id),
                        static_cast<DWORD>((value.size()+1)*sizeof(wchar_t)),const_cast<wchar_t*>(value.c_str())};
    return SendMessageW(owner,WM_COPYDATA,reinterpret_cast<WPARAM>(sender),reinterpret_cast<LPARAM>(&data))!=0;
}
enum class PanelPage : int { triggers, daily, manage };
inline constexpr int firstPageId = 701, firstDailyId = 810;
inline constexpr int kCharactersRow = 825, kAccountsRow = 826, kGeneralRow = 827;
inline constexpr int kScheduleRow = 828, kExportLogsRow = 829;
inline constexpr int kComponentsRow = 830;
inline constexpr int kImportRow = 833;
inline constexpr int kRoutesRow = 835;
inline constexpr int kKeyMappingRow = 836;
inline constexpr int kPatrolRow = 837;
inline constexpr int kWorkshopRow = 838;
inline constexpr UINT kComponentsChanged = WM_APP+104, kEnableInstalledTask = WM_APP+105;
inline constexpr UINT kPrepareTextField = WM_APP+106, kResumeTextField = WM_APP+107;
inline constexpr LPARAM kEditFromTray = 1;
inline constexpr UINT kPanelComponentAction = WM_APP+0x128, kPanelComponentDone = WM_APP+0x129;
inline constexpr int kFirstComponentRow = 2500;
enum class PanelComponentAction : LPARAM { install=1, remove, local, repair, cancel };
inline constexpr int kDialogId = 101, kStarId = 102, kPickupId = 103, kSprintId = 106;
inline constexpr int kPanelOverlayId = 107, kPanelPauseId = 108;
inline constexpr int kMinigameId = 109, kCombatId = 110;

struct PanelCommands {
    bool overlayEnabled{}, paused{}, overlayEditing{}, lockKeyAvailable{true}, pauseKeyAvailable{true};
    bool settingsSaveFailed{};
    PanelPage page = PanelPage::triggers;
    int runningOneTime{}; // upstream 1-based task number, zero when idle
    bool launchingGame{};
    std::uint32_t runningGroups{};
    std::uint32_t installedComponents{};
    CollectionLanguage componentLanguage=CollectionLanguage::zhCN;
    int busyComponent=-1;
    const std::wstring& (*componentFeedback)(int component){};
    bool scheduleActive{};
    bool non169Window{};
};

inline bool is16By9ClientSize(LONG w, LONG h) {
    if (w < 1 || h < 1) return false;
    const std::int64_t diff = static_cast<std::int64_t>(w) * 9 - static_cast<std::int64_t>(h) * 16;
    return (diff < 0 ? -diff : diff) <= 32;
}

inline bool taskRequires16By9(int taskId, const TaskOptions& o) {
    if (taskId == kSprintId) return false;
    if (taskId == kMinigameId) return !o.minigames.rhythm;
    return taskId == kDialogId || taskId == kStarId || taskId == kPickupId || taskId == kCombatId;
}

struct TaskEntry {
    int id;
    const wchar_t* name;
    const wchar_t* shortName;
    bool TaskSwitches::* enabled;
    const wchar_t* description;
    TaskGroup group = TaskGroup::none;
};

inline constexpr TaskEntry trayTasks[]{
    {kDialogId, L"跳剧情", L"跳剧情", &TaskSwitches::dialogs, L"跳过剧情触发式任务：自动点击跳过对话框和确认按钮。", TaskGroup::dialog},
    {kStarId, L"辅助星结", L"星结", &TaskSwitches::star, L"星结辅助触发式任务：缔结星结时，光标指向目标出现可射击光圈，自动点击屏幕准心完成射击。", TaskGroup::starLink},
    {kPickupId, L"自动收集", L"收集", &TaskSwitches::pickup, L"按已启用的类别自动拾取、挖矿或砍树。", TaskGroup::collection},
    {kSprintId, L"自动冲刺", L"冲刺", &TaskSwitches::sprint, L"按住 Shift 半秒后自动冲刺，松开即停止。", TaskGroup::sprint},
    {kMinigameId, L"自动小游戏", L"小游戏", &TaskSwitches::minigame, L"检测到已启用的小游戏时自动操作。", TaskGroup::minigame},
    {kCombatId, L"自动战斗", L"战斗", &TaskSwitches::combat, L"检测到进入战斗时自动战斗。", TaskGroup::combat},
};

enum class MenuDensity { compact, touch };

inline LOGFONTW trayMenuFont(int dpi, int uiLanguage = 0) {
    LOGFONTW font{};
    font.lfHeight = -MulDiv(12, dpi, 96);
    font.lfQuality = CLEARTYPE_QUALITY;
    font.lfCharSet = DEFAULT_CHARSET;
    int lang = uiLanguage;
    if (lang == 1) {
        const LANGID sys = PRIMARYLANGID(GetUserDefaultUILanguage());
        if (sys == LANG_JAPANESE) lang = 4;
        else if (sys == LANG_KOREAN) lang = 5;
        else if (sys == LANG_ENGLISH || sys == LANG_SPANISH) lang = 3;
        else lang = 0;
    }
    const wchar_t* face = L"Microsoft YaHei UI";
    if (lang == 4) face = L"Yu Gothic UI";
    else if (lang == 5) face = L"Malgun Gothic";
    else if (lang == 3 || lang == 6) face = L"Segoe UI";
    lstrcpynW(font.lfFaceName, face, LF_FACESIZE);
    return font;
}

bool showTrayPanel(HWND owner, POINT anchor, const TaskSwitches& tasks, const wchar_t* title,
                   bool pinned, const TaskOptions& options, const RECT* iconBounds,
                   PanelCommands commands = {}, MenuDensity density = MenuDensity::compact);
void hideTrayPanel();
bool trayPanelVisible();
bool resumeTrayTextEdit(OptionId id);
// The HUD keeps its own draggable surface. Its rows can anchor the same
// temporary option panes, native EDIT and live management providers as the tray.
bool openHudOptions(HWND host, HWND editor, HWND row, int taskId, const RECT& gameArea,
                    const TaskSwitches& tasks,const TaskOptions& options,PanelCommands commands,const menu::Palette& colors,bool focus);
void closeHudOptions(HWND editor,bool restoreFocus=false);
bool hudOptionsOpen(HWND editor,int taskId=0);
bool hudOptionsEditing(HWND editor);
bool hudOptionsOwns(HWND editor,HWND target);
inline constexpr UINT kHudOptionsChanged=WM_APP+0x2a3;
inline constexpr UINT kHudManageRow=WM_APP+0x2a4;
void placeHudOptions(HWND editor,const RECT& gameArea);
void updateHudOptions(HWND editor,const TaskSwitches&,const TaskOptions&,PanelCommands);
bool resumeHudTextEdit(HWND editor,OptionId id);
void trayForegroundChanged(HWND foreground, DWORD eventTime);
void updateTrayPanel(const TaskSwitches& tasks, const wchar_t* title, bool pinned, const TaskOptions& options,
                     PanelCommands commands = {});
HWND trayPanelWindow();

} // namespace lite
