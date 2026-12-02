#pragma once
#include "tray_panel.h"
#include <optional>

namespace lite {
std::optional<int> editOptionNumber(HWND owner, const OptionSpec& spec, int current);
} // namespace lite
