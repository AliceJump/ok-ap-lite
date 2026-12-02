#pragma once
#include "tray_panel.h"
#include <optional>

namespace lite {
std::optional<int> editOptionNumber(HWND owner, const OptionSpec& spec, int current);
using TextValidator = std::optional<std::wstring> (*)(const std::wstring&);
std::optional<std::wstring> editOptionText(HWND owner, const OptionSpec& spec, const std::wstring& current,
                                           TextValidator validate = nullptr,bool readOnly=false);
} // namespace lite
