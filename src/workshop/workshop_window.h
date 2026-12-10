#pragma once
#include "client.h"
#include "store.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <functional>
#include <string>

namespace lite::workshop {

struct WorkshopWindowCallbacks {
    std::function<void(int presetIndex, const std::wstring& workName)> applyCombatPreset;
    std::function<void(const std::wstring& type)> onInstalledChanged;
};

HWND showWorkshopWindow(HWND owner, WorkshopWindowCallbacks callbacks = {});
HWND workshopWindow();
void closeWorkshopWindow();

} // namespace lite::workshop
