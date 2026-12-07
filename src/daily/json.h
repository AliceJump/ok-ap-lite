#pragma once
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace lite::daily::json {
// Preserve the JSON types of unrecognized account override keys on round trips.
struct Value {
    enum class Type { null, boolean, number, string, array, object };
    Type type = Type::null;
    std::wstring scalar;
    std::map<std::wstring, Value> members;
    std::vector<Value> values;
    static Value object();
    static Value array();
    static Value text(std::wstring s);
    static Value boolean(bool b);
    static Value number(std::wstring s);
    const Value* at(std::wstring_view key) const;
    bool operator==(const Value& other) const;
    bool operator!=(const Value& other) const { return !(*this == other); }
};
bool parse(std::wstring_view text, Value& value);
// Preserve a single root member's child-key order when a migration depends on
// the order of overlapping legacy IDs. Ordinary Value objects stay compact.
bool parse(std::wstring_view text, Value& value, std::wstring_view orderedMember,
           std::vector<std::wstring>* keys);
std::wstring quote(std::wstring_view value);
std::wstring stringify(const Value& value);
std::wstring stringifyCompact(const Value& value);
} // namespace lite::daily::json
