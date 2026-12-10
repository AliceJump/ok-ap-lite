#pragma once
#include "progress.h"
#include "store.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace lite::patrol {

struct PatrolWindowCallbacks {
    std::function<std::vector<std::wstring>()> loadQueue;
    std::function<void(const std::vector<std::wstring>&)> saveQueue;
    std::function<bool()> isRunning;
    std::function<bool(const std::vector<std::wstring>& queue, const std::wstring& singleKey)> startPatrol;
    std::function<bool(int areaId, std::function<void(std::optional<PatrolPoint>, std::wstring)> onCaptured)> capturePoint;
    std::function<void()> stopPatrol;
};

HWND showPatrolWindow(HWND owner, PatrolWindowCallbacks callbacks);
HWND patrolWindow();
void closePatrolWindow();
void notifyPatrolWindowProgress(const PatrolProgress& progress);
void notifyPatrolWindowJobState(bool running, const std::wstring& status = L"");

} // namespace lite::patrol
