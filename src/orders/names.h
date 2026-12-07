#pragma once
#include "model.h"
#include <optional>
#include <string_view>

namespace lite::orders::names {
std::wstring clean(std::wstring_view word);
std::wstring simplify(std::wstring_view text);
std::wstring item(std::wstring_view word);
std::optional<Tier> tier(std::wstring_view label);
bool idle(std::wstring_view label);
bool external(std::wstring_view label);
std::wstring building(std::wstring_view label);
std::optional<int> integer(std::wstring_view text);
struct Ratio {
    std::wstring stock;
    int total;
};
std::optional<Ratio> ratio(std::wstring_view text);
std::optional<int> orderedCount(std::wstring_view text);
std::optional<int> trailingStock(std::wstring text);
} // namespace lite::orders::names
