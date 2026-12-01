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
inline constexpr int kDialogId = 101, kStarId = 102;

bool showTrayPanel(HWND owner, POINT anchor, bool dialogs, bool star, const wchar_t* title,
                   bool pinned, const StarOptions& options, bool contextMenu, const RECT* iconBounds);
void hideTrayPanel();
bool trayPanelVisible();
void trayForegroundChanged(HWND foreground, DWORD eventTime);
void updateTrayPanel(bool dialogs, bool star, const wchar_t* title, bool pinned, const StarOptions& options);
HWND trayPanelWindow();

} // namespace lite
