#pragma once
#include "../task_options.h"
#include <map>
#include <string>
#include <vector>
namespace lite::upstream {
struct MissingSettings {
    TaskOptions values;
    std::vector<OptionId> options;
    std::map<std::wstring, bool> tasks;
};
// Implemented next to the native INI parser, sharing its escaping, units and sections.
bool mergeSettings(const std::vector<unsigned char>& current, const MissingSettings& imported,
                   std::string& output, unsigned& added, unsigned& kept);
} // namespace lite::upstream
