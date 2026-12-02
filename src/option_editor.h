#pragma once
#include "task_options.h"
#include <optional>
#include <string>

namespace lite {
std::optional<int> parseOptionNumber(const OptionSpec& spec, const wchar_t* text);
std::wstring optionTextLineEndings(const std::wstring& value, bool windows);
} // namespace lite
