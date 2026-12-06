#pragma once

#include "task_options.h"
#include "overlay_preferences.h"

namespace lite {
struct AppSettings {
    TaskOptions options{};
    TaskSwitches tasks{};
    bool pinned{};
};

AppSettings loadAppSettings();
TaskOptions loadTaskOptions();
bool saveAppSettings(const AppSettings& settings);
StarOptions loadStarOptions();
TaskSwitches loadTaskSwitches();
bool loadTrayPinned();
int loadMenuPage();
bool saveMenuPage(int page);
OverlayPreferences loadOverlayPreferences();
bool saveOverlayPreferences(const OverlayPreferences& prefs);
bool saveStarOptions(const StarOptions& options);
bool saveTaskSwitches(const TaskSwitches& tasks);
bool saveTrayPinned(bool pinned);
bool hasSavedSettingsFile();
void ensureSettingsGuide();
} // namespace lite
