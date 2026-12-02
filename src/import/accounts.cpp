#include "detail.h"
#include "../task_options.h"
#include <algorithm>
#include <cwctype>

namespace lite::upstream {
namespace {
std::wstring name(std::wstring_view input) {
    auto value = input.substr(0, input.find(L','));
    const auto start = value.find_first_not_of(L" \t\r\n　");
    if (start == value.npos)
        return {};
    value = value.substr(start, value.find_last_not_of(L" \t\r\n　") - start + 1);
    if (std::any_of(value.begin(), value.end(), [](wchar_t c) { return c < 32; }))
        return {};
    return std::wstring(value);
}
std::wstring username(const Value* v) {
    return v && v->type == Type::string ? name(v->scalar) : std::wstring{};
}
std::vector<std::wstring> listNames(const Value* list, unsigned& skipped) {
    std::vector<std::wstring> names;
    if (!list || list->type != Type::string)
        return names;
    size_t start = 0;
    while (start <= list->scalar.size()) {
        const auto end = list->scalar.find_first_of(L"\r\n", start);
        const auto line = std::wstring_view(list->scalar).substr(start, end - start);
        auto who = name(line);
        if (!who.empty())
            names.push_back(std::move(who));
        else if (line.find_first_not_of(L" \t　") != line.npos)
            ++skipped;
        if (end == list->scalar.npos)
            break;
        start = end + 1;
    }
    return names;
}
struct Identity {
    std::wstring current;
    std::vector<std::wstring> aliases;
};
Identity identity(const Value& entry) {
    Identity result{username(entry.type == Type::string ? &entry : entry.at(L"username")), {}};
    if (auto a = entry.at(L"aliases"); a && a->type == Type::array)
        for (const auto& v : a->values) {
            auto alias = username(&v);
            if (!alias.empty() &&
                std::find(result.aliases.begin(), result.aliases.end(), alias) == result.aliases.end())
                result.aliases.push_back(std::move(alias));
        }
    if (result.current.empty() && !result.aliases.empty())
        result.current = result.aliases.front();
    if (!result.current.empty() &&
        std::find(result.aliases.begin(), result.aliases.end(), result.current) == result.aliases.end())
        result.aliases.insert(result.aliases.begin(), result.current);
    return result;
}
bool accountId(std::wstring_view id) {
    return id.size() == 16 && id.substr(0, 4) == L"acc_" && std::all_of(id.begin() + 4, id.end(), [](wchar_t c) {
               return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f');
           });
}
std::wstring findIdentity(const Value& registry, const std::wstring& value, bool aliases) {
    std::wstring match;
    for (const auto& [id, entry] : registry.members) {
        const auto known = identity(entry);
        if (known.current == value)
            return id;
        if (match.empty() && aliases &&
            std::find(known.aliases.begin(), known.aliases.end(), value) != known.aliases.end())
            match = id;
    }
    return match;
}
std::wstring ensureIdentity(Value& registry, const Identity& who, const std::wstring& original, Plan& plan,
                            bool matchAliases = true) {
    auto existing = findIdentity(registry, who.current, matchAliases);
    if (existing.empty() && !original.empty() && registry.at(original)) {
        const auto old = identity(*registry.at(original));
        if (std::find(who.aliases.begin(), who.aliases.end(), old.current) != who.aliases.end())
            existing = original;
    }
    if (!existing.empty())
        return existing;
    std::wstring id = original;
    while (!accountId(id) || registry.at(id)) {
        auto uuid = files::uniqueId();
        if (uuid.empty()) {
            plan.error = L"无法生成本机账号标识。";
            return {};
        }
        uuid.erase(std::remove(uuid.begin(), uuid.end(), '-'), uuid.end());
        id = L"acc_" + files::fromUtf8(uuid.substr(0, 12));
    }
    Value entry = Value::object(), aliases = Value::array();
    for (const auto& alias : who.aliases)
        aliases.values.push_back(Value::text(alias));
    entry.members[L"username"] = Value::text(who.current);
    entry.members[L"aliases"] = std::move(aliases);
    registry.members.emplace(id, std::move(entry));
    ++plan.accounts;
    return id;
}
const std::map<std::wstring, std::vector<OptionId>>& overrideKeys() {
    static const std::map<std::wstring, std::vector<OptionId>> allowed{
        {L"DailyTask", {OptionId::DailyHome, OptionId::DailyCommission, OptionId::DailyClaim}},
        {L"ClaimDailyTask", {OptionId::ClaimDeleteMail}},
        {L"CommissionDailyTask", {OptionId::CommissionStage, OptionId::CommissionAuto}}};
    return allowed;
}
std::optional<Value> allowedValue(OptionId id, const Value& value) {
    if (id == OptionId::CommissionStage) {
        if (value.type == Type::string)
            for (const auto& stage : daily::commissionStages)
                if (value.scalar == stage.name)
                    return value;
        return {};
    }
    if (value.type == Type::boolean)
        return value;
    if (value.type == Type::string) {
        auto text = value.scalar;
        const auto first = text.find_first_not_of(L" \t\r\n"), last = text.find_last_not_of(L" \t\r\n");
        if (first == text.npos)
            return {};
        text = text.substr(first, last - first + 1);
        std::transform(text.begin(), text.end(), text.begin(),
                       [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
        for (auto yes : {L"1", L"true", L"yes", L"on", L"是", L"开启"})
            if (text == yes)
                return Value::boolean(true);
        for (auto no : {L"0", L"false", L"no", L"off", L"否", L"关闭"})
            if (text == no)
                return Value::boolean(false);
    }
    return {};
}
Value* objectField(Value& obj, const std::wstring& key) {
    auto [it, inserted] = obj.members.try_emplace(key, Value::object());
    return it->second.type == Type::object ? &it->second : nullptr;
}
bool existingField(const std::vector<const Value*>& sections, const std::wstring& task, const std::wstring& key) {
    return std::any_of(sections.begin(), sections.end(), [&](const Value* group) {
        const auto* values = group->at(task);
        return values && values->at(key);
    });
}
} // namespace

bool collectAccounts(Input& input, const Value& dailyTask) {
    const auto file = fs::path(L"configs") / L"account_scoped_overrides.json";
    Value source;
    bool exists{};
    std::vector<std::wstring> order;
    if (!input.object(fs::path(L"user_data") / file, source, exists, &order) ||
        (!exists && !input.object(file, source, exists, &order)))
        return false;
    auto names = listNames(dailyTask.at(L"账号列表"), input.plan.skipped);
    // The runner reads DailyTask, while the account editor independently saves
    // its list in the scoped store. A stock blank task list must not hide it.
    if (names.empty())
        names = listNames(source.at(L"account_list_text"), input.plan.skipped);
    if (!exists && names.empty())
        return true;
    Change change;
    change.relative = file;
    Value dest;
    if (!readBytes(input.plan.destination / file, change.before) || !jsonObject(change.before, dest))
        return false;
    const auto original = daily::json::stringify(dest);
    auto* ids = objectField(dest, L"account_registry");
    auto* groups = objectField(dest, L"accounts");
    if (!ids || !groups)
        return false;
    std::map<std::wstring, std::wstring> sourceIds;
    const auto* registry = source.at(L"account_registry");
    if (registry && registry->type == Type::object)
        for (const auto& [id, raw] : registry->members) {
            const auto person = identity(raw);
            if (person.current.empty()) {
                ++input.plan.skipped;
                continue;
            }
            const auto preferred = groups->at(id) && !ids->at(id) ? std::wstring{} : id;
            auto local = ensureIdentity(*ids, person, preferred, input.plan);
            if (local.empty())
                return false;
            sourceIds[id] = local;
        }
    Value normalized = Value::object();
    if (const auto* incoming = source.at(L"accounts"); incoming && incoming->type == Type::object)
        for (const auto& rawId : order) {
            const auto& user = *incoming->at(rawId);
            std::wstring id;
            if (auto target = sourceIds.find(rawId); target != sourceIds.end())
                id = target->second;
            else {
                auto clean = name(rawId);
                if (clean.empty())
                    continue;
                const auto alias =
                    registry ? sourceIds.find(findIdentity(*registry, clean, true)) : sourceIds.end();
                id = alias == sourceIds.end() ? findIdentity(*ids, clean, true) : alias->second;
            }
            for (const auto& [task, allowed] : overrideKeys()) {
                auto taskValues = user.at(task);
                if (!taskValues || taskValues->type != Type::object)
                    continue;
                for (auto option : allowed) {
                    const auto label = optionSpec(option)->label;
                    auto raw = taskValues->at(label);
                    if (!raw)
                        continue;
                    auto value = allowedValue(option, *raw);
                    if (!value) {
                        ++input.plan.skipped;
                        continue;
                    }
                    if (id.empty()) {
                        auto clean = name(rawId);
                        id = ensureIdentity(*ids, {clean, {clean}}, {}, input.plan);
                        if (id.empty())
                            return false;
                    }
                    // The Python store updates in source insertion order when a
                    // username and an ID refer to the same legacy account.
                    objectField(*objectField(normalized, id), task)->members[label] = std::move(*value);
                }
            }
        }
    std::map<std::wstring, std::vector<const Value*>> previous;
    for (const auto& [rawId, group] : groups->members) {
        const auto local = ids->at(rawId) ? rawId : findIdentity(*ids, name(rawId), true);
        if (!local.empty())
            previous[local].push_back(&group);
    }
    for (const auto& [id, tasks] : normalized.members) {
        for (const auto& [task, values] : tasks.members)
            for (const auto& [key, value] : values.members) {
                if (existingField(previous[id], task, key)) {
                    ++input.plan.kept;
                    continue;
                }
                auto* group = objectField(*groups, id);
                auto* fields = group ? objectField(*group, task) : nullptr;
                if (!fields)
                    return false;
                fields->members.emplace(key, value);
                ++input.plan.overrides;
            }
    }
    if (!names.empty()) {
        if (dest.at(L"account_list_text")) {
            ++input.plan.kept;
        } else {
            std::wstring order;
            for (const auto& who : names) {
                auto id = ensureIdentity(*ids, {who, {who}}, {}, input.plan, false);
                if (id.empty())
                    return false;
                if (!order.empty())
                    order += L'\n';
                order += who;
            }
            if (!order.empty()) {
                dest.members[L"account_list_text"] = Value::text(order);
                input.plan.accountList = true;
            }
        }
    }
    if (!input.plan.accounts && !input.plan.overrides && !input.plan.accountList)
        return true;
    const auto updated = daily::json::stringify(dest);
    if (updated != original) {
        change.after = files::utf8(updated);
        if (change.after.empty())
            return false;
        input.plan.changes.push_back(std::move(change));
    }
    return true;
}
} // namespace lite::upstream
