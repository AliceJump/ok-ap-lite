#pragma once

#include <string>
#include <optional>

namespace lite {

enum class CollectionLanguage { zhCN, zhTW, enUS, jaJP, koKR, esES };
struct CollectionOptions {
    bool pickup{true};
    bool mining{};
    bool logging{};
    std::wstring pickupBlacklist, miningBlacklist, loggingBlacklist;
};
std::optional<std::wstring> collectionRuleError(const std::wstring& rules);
} // namespace lite
