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
inline constexpr int kDialogId = 101, kStarId = 102, kPickupId = 103, kSprintId = 106;
inline constexpr int kPanelOverlayId = 107, kPanelPauseId = 108;

struct PanelCommands {
    bool overlayEnabled{}, paused{}, overlayEditing{}, lockKeyAvailable{true}, pauseKeyAvailable{true};
};

struct TaskSwitches {
    bool dialogs{}, star{}, pickup{}, sprint{};
    constexpr bool visual() const { return dialogs || star || pickup; }
    constexpr bool any() const { return visual() || sprint; }
};

struct TaskEntry {
    int id;
    const wchar_t* name;
    bool TaskSwitches::* enabled;
    const wchar_t* description;
};

inline constexpr TaskEntry trayTasks[]{
    {kDialogId, L"跳剧情", &TaskSwitches::dialogs, L"跳过剧情触发式任务：自动点击跳过对话框和确认按钮。"},
    {kStarId, L"辅助星结", &TaskSwitches::star, L"星结辅助触发式任务：缔结星结时，光标指向目标出现可射击光圈，自动点击屏幕准心完成射击。"},
    {kPickupId, L"自动拾取", &TaskSwitches::pickup, L"检测到可拾取提示时自动连按 F，直到提示消失。"},
    {kSprintId, L"连续冲刺", &TaskSwitches::sprint, L"按住 Shift 半秒后自动冲刺，松开即停止。"},
};

bool showTrayPanel(HWND owner, POINT anchor, const TaskSwitches& tasks, const wchar_t* title,
                   bool pinned, const StarOptions& options, bool contextMenu, const RECT* iconBounds,
                   PanelCommands commands = {});
void hideTrayPanel();
bool trayPanelVisible();
void trayForegroundChanged(HWND foreground, DWORD eventTime);
void updateTrayPanel(const TaskSwitches& tasks, const wchar_t* title, bool pinned, const StarOptions& options,
                     PanelCommands commands = {});
HWND trayPanelWindow();

} // namespace lite
