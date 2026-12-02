#pragma once
#include "../vision.h"
#include "../jenga/vision_module.h"

namespace lite::device {
// Examine the actual snapshot, including original sizes and stride. If the
// visual module is unavailable, keep the account panel protected.
bool maskLoginPanel(const Image& physical, const VisionModule& module);
} // namespace lite::device
