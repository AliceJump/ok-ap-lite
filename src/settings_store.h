#pragma once

#include "task_options.h"
#include "overlay_preferences.h"
#include "vision.h"

namespace lite {
StarOptions loadStarOptions();
OverlayPreferences loadOverlayPreferences();
bool saveOverlayPreferences(const OverlayPreferences& prefs);
bool saveStarOptions(const StarOptions& options);
bool logStarClick(Point p, int color, bool arc);
} // namespace lite
