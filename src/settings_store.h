#pragma once

#include "task_options.h"
#include "overlay_preferences.h"
#include "vision.h"

namespace lite {
struct AppSettings {
    StarOptions star{};
    TaskSwitches tasks{};
    bool pinned{};
};

AppSettings loadAppSettings();
bool saveAppSettings(const AppSettings& settings);
StarOptions loadStarOptions();
TaskSwitches loadTaskSwitches();
bool loadTrayPinned();
OverlayPreferences loadOverlayPreferences();
bool saveOverlayPreferences(const OverlayPreferences& prefs);
bool saveStarOptions(const StarOptions& options);
bool saveTaskSwitches(const TaskSwitches& tasks);
bool saveTrayPinned(bool pinned);
bool logStarClick(Point p, int color, bool arc);
} // namespace lite
