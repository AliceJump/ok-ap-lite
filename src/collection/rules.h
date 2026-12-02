#pragma once

#include "collection_options.h"

namespace lite::collection {
enum class RuleState { empty, valid, invalid, missing };
RuleState ruleState(const std::wstring& text);
RuleState pickupRuleState(CollectionLanguage language);
void releaseRules();
// A missing engine, malformed expression or failed match is treated as a block.
bool acceptsName(const std::wstring& name, const std::wstring& custom, CollectionLanguage language,
                 bool pickup);
} // namespace lite::collection
