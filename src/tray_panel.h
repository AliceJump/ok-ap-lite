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
inline constexpr int kTemplateShotRow = 831, kFullOcrRow = 832, kImportRow = 833, kTemplateEditorRow = 834;
inline constexpr UINT kComponentsChanged = WM_APP+104, kEnableInstalledTask = WM_APP+105;
inline constexpr UINT kPrepareTextField = WM_APP+106, kResumeTextField = WM_APP+107;
inline constexpr int kDialogId = 101, kStarId = 102, kPickupId = 103, kSprintId = 106;
inline constexpr int kPanelOverlayId = 107, kPanelPauseId = 108;
inline constexpr int kMinigameId = 109, kCombatId = 110;

struct PanelCommands {
    bool overlayEnabled{}, paused{}, overlayEditing{}, lockKeyAvailable{true}, pauseKeyAvailable{true};
    bool settingsSaveFailed{};
    PanelPage page = PanelPage::triggers;
    int runningOneTime{}; // upstream 1-based task number, zero when idle
    bool debug{};
    bool launchingGame{};
    std::uint32_t runningGroups{};
};

struct TaskEntry {
    int id;
    const wchar_t* name;
    const wchar_t* shortName;
    bool TaskSwitches::* enabled;
    const wchar_t* description;
    TaskGroup group = TaskGroup::none;
};

inline constexpr TaskEntry trayTasks[]{
    {kDialogId, L"跳剧情", L"跳剧情", &TaskSwitches::dialogs, L"跳过剧情触发式任务：自动点击跳过对话框和确认按钮。"},
    {kStarId, L"辅助星结", L"星结", &TaskSwitches::star, L"星结辅助触发式任务：缔结星结时，光标指向目标出现可射击光圈，自动点击屏幕准心完成射击。", TaskGroup::starLink},
    {kPickupId, L"自动收集", L"收集", &TaskSwitches::pickup, L"按已启用的类别自动拾取、挖矿或砍树。", TaskGroup::collection},
    {kSprintId, L"自动冲刺", L"冲刺", &TaskSwitches::sprint, L"按住 Shift 半秒后自动冲刺，松开即停止。", TaskGroup::sprint},
    {kMinigameId, L"自动小游戏", L"小游戏", &TaskSwitches::minigame, L"检测到已启用的小游戏时自动操作。", TaskGroup::minigame},
    {kCombatId, L"自动战斗", L"战斗", &TaskSwitches::combat, L"检测到进入战斗时自动战斗。", TaskGroup::combat},
};

enum class MenuDensity { compact, touch };

inline LOGFONTW trayMenuFont(int dpi) {
    LOGFONTW font{};
    font.lfHeight = -MulDiv(12, dpi, 96);
    font.lfQuality = CLEARTYPE_QUALITY;
    font.lfCharSet = DEFAULT_CHARSET;
    lstrcpynW(font.lfFaceName, L"Microsoft YaHei UI", LF_FACESIZE);
    return font;
}

bool showTrayPanel(HWND owner, POINT anchor, const TaskSwitches& tasks, const wchar_t* title,
                   bool pinned, const TaskOptions& options, const RECT* iconBounds,
                   PanelCommands commands = {}, MenuDensity density = MenuDensity::compact);
void hideTrayPanel();
bool trayPanelVisible();
void trayForegroundChanged(HWND foreground, DWORD eventTime);
void updateTrayPanel(const TaskSwitches& tasks, const wchar_t* title, bool pinned, const TaskOptions& options,
                     PanelCommands commands = {});
HWND trayPanelWindow();

} // namespace lite
