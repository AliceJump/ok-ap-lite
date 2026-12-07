#pragma once

#include "runtime_bridge.h"
#include "store.h"
#include "../map/catalog.h"
#include "../task_options.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace lite::route {

struct RoutesWindowCallbacks {
    std::function<RouteOptions()> readOptions;
    std::function<bool(const RouteOptions&)> saveOptions;
    std::function<bool()> isJobRunning;
    std::function<bool()> isRecording;
    std::function<bool(RouteRequest)> startRequest;
    std::function<void()> stopActive;
    std::function<void(const std::shared_ptr<RecordingControl>&)> saveRecording;
    std::function<void(const std::shared_ptr<RecordingControl>&)> cancelRecording;
};

HWND showRoutesWindow(HWND owner, RoutesWindowCallbacks callbacks, const std::filesystem::path& routesRoot = {},
                      const std::filesystem::path& mapsRoot = {});
HWND routesWindow();
void notifyRoutesWindowJobState(bool running, bool recording, std::wstring_view phase = {},
                                std::wstring_view statusText = {}, const std::optional<Route>& savedRoute = std::nullopt);

} // namespace lite::route
