#pragma once
#include "catalog.h"
#include "../tray_panel.h"

namespace lite::components {
int busyComponent();
const std::wstring& componentMessage(PackId id);
constexpr bool componentMaintenanceAction(PanelComponentAction action) {
    return action==PanelComponentAction::remove || action==PanelComponentAction::repair;
}
// Check on the UI thread before pausing tasks or handing maintenance to another host.
bool canBeginComponentAction(PackId id,PanelComponentAction action);
// Only actions explicitly chosen inside the component submenu may call this.
bool beginComponentAction(HWND owner,PackId id,PanelComponentAction action,std::wstring& message,bool waitForSelf=false);
bool completeComponentAction(HWND owner,UINT serial,bool& success,std::wstring& message);
void closeManager();
}
