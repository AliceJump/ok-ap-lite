#pragma once
#include "plan.h"
#include "../daily/json.h"
#include "../local_files.h"

namespace lite::upstream {
using daily::json::Value;
using Type = Value::Type;
struct Input {
    const fs::path& source;
    Plan& plan;
    Value task(const std::wstring& name);
    bool object(const fs::path& relative, Value& value, bool& present,
                std::vector<std::wstring>* accountOrder = nullptr);
};
bool readBytes(const fs::path& file, Bytes& output);
bool directoryStatus(const fs::path& path, bool& exists);
bool jsonObject(const Bytes& bytes, Value& value, std::vector<std::wstring>* accountOrder = nullptr);
bool canonicalUuid(std::wstring_view id);
bool collectTasks(Input& input, Value& daily);
bool collectAccounts(Input& input, const Value& daily);
bool collectPortraits(Input& input);
bool legitimateChange(const fs::path& path);
} // namespace lite::upstream
