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
inline constexpr int kDialogId = 101, kStarId = 102, kPickupId = 103, kSprintId = 106;

struct TaskSwitches {
    bool dialogs{}, star{}, pickup{}, sprint{};
    constexpr bool visual() const { return dialogs || star || pickup; }
    constexpr bool any() const { return visual() || sprint; }
};

struct TaskEntry {
    int id;
    const wchar_t* name;
    bool TaskSwitches::* enabled;
};

inline constexpr TaskEntry trayTasks[]{
    {kDialogId, L"跳剧情", &TaskSwitches::dialogs},
    {kStarId, L"辅助星结", &TaskSwitches::star},
    {kPickupId, L"自动拾取", &TaskSwitches::pickup},
    {kSprintId, L"连续冲刺", &TaskSwitches::sprint},
};

bool showTrayPanel(HWND owner, POINT anchor, const TaskSwitches& tasks, const wchar_t* title,
                   bool pinned, const StarOptions& options, bool contextMenu, const RECT* iconBounds);
void hideTrayPanel();
bool trayPanelVisible();
void trayForegroundChanged(HWND foreground, DWORD eventTime);
void updateTrayPanel(const TaskSwitches& tasks, const wchar_t* title, bool pinned, const StarOptions& options);
HWND trayPanelWindow();

} // namespace lite
