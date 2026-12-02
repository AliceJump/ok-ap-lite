#pragma once

#include <string>
#include <optional>

namespace lite {

enum class CollectionLanguage { zhCN, zhTW, enUS, jaJP, koKR, esES };
struct CollectionOptions {
    bool pickup{true};
    bool mining{};
    bool logging{};
    // The starter edition uses the selected F row and icon. This opt-in mode
    // adds the upstream built-in pickup name filter. User rules always apply.
    bool filterNames{};
    std::wstring pickupBlacklist, miningBlacklist, loggingBlacklist;
};
std::optional<std::wstring> collectionRuleError(const std::wstring& rules);
} // namespace lite
