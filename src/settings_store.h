#pragma once

#include "task_options.h"
#include "vision.h"

namespace lite {
StarOptions loadStarOptions();
bool saveStarOptions(const StarOptions& options);
bool logStarClick(Point p, int color, bool arc);
} // namespace lite
