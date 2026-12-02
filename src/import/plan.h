#pragma once

#include "../daily/json.h"
#include "../settings_store.h"
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace lite::upstream {
namespace fs = std::filesystem;
using daily::json::Value;
using Type = Value::Type;
using Bytes = std::optional<std::string>;

struct Change {
    fs::path relative;
    Bytes before;
    std::string after;
    std::vector<std::uint32_t> portrait;
};
struct Plan {
    fs::path destination;
    std::vector<Change> changes;
    unsigned settings{}, bindings{}, pictures{}, accounts{}, overrides{}, kept{}, skipped{};
    bool recognized{};
    std::wstring error;
};

// Preview never creates directories or writes files, including thumbnails.
bool preview(const fs::path& source, const fs::path& destination, Plan& plan);
bool apply(Plan& plan);
// Only invoked on explicit import. An interrupted publication is rolled back.
bool recover(const fs::path& destination, std::wstring& error);
} // namespace lite::upstream
