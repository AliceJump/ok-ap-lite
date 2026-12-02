#include "accounts.h"
#include "json.h"
#include "../local_files.h"
#include <algorithm>
#include <cwctype>
#include <fstream>
#include <mutex>
#include <set>

namespace lite::daily {
using json::Value;
using Type = Value::Type;
namespace fs = std::filesystem;
namespace {
std::mutex accountMutex;
std::wstring trim(std::wstring_view v) {
    const auto a = v.find_first_not_of(L" \r\t\n　"), b = v.find_last_not_of(L" \r\t\n　");
    return a == v.npos ? std::wstring{} : std::wstring(v.substr(a, b - a + 1));
}
std::vector<std::wstring> lines(std::wstring_view src, unsigned* invalid = nullptr) {
    std::vector<std::wstring> out;
    size_t start = 0;
    while (start <= src.size()) {
        const size_t end = src.find(L'\n', start);
        const auto line = trim(src.substr(start, end - start));
        if (!line.empty()) {
            const auto username = trim(line.substr(0, line.find(L',')));
            if (!username.empty())
                out.push_back(username);
            else if (invalid)
                ++*invalid;
        }
        if (end == src.npos)
            break;
        start = end + 1;
    }
    return out;
}
std::wstring join(const std::vector<std::wstring>& v) {
    std::wstring text;
    for (auto& s : v) {
        if (!text.empty())
            text += L'\n';
        text += s;
    }
    return text;
}
std::wstring str(const Value* v) { return v && v->type == Type::string ? v->scalar : std::wstring{}; }
Value& obj(Value& root, const std::wstring& key) {
    auto& v = root.members[key];
    if (v.type != Type::object)
        v = Value::object();
    return v;
}
bool has(const Value& obj, std::wstring_view key) { return obj.at(key) != nullptr; }
std::optional<bool> flag(const Value* v) {
    if (!v)
        return {};
    if (v->type == Type::boolean)
        return v->scalar == L"true";
    if (v->type != Type::string)
        return {};
    std::wstring s = trim(v->scalar);
    std::transform(s.begin(), s.end(), s.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    if (s == L"true" || s == L"1" || s == L"yes" || s == L"on" || s == L"是" || s == L"开启")
        return true;
    if (s == L"false" || s == L"0" || s == L"no" || s == L"off" || s == L"否" || s == L"关闭")
        return false;
    return {};
}
std::wstring findName(const Value& registry, const std::wstring& name, bool aliases = false) {
    for (auto& entry : registry.members)
        if (str(entry.second.at(L"username")) == name)
            return entry.first;
    if (aliases)
        for (auto& entry : registry.members)
            if (auto a = entry.second.at(L"aliases"); a && a->type == Type::array)
                for (auto& alias : a->values)
                    if (str(&alias) == name)
                        return entry.first;
    return {};
}
std::wstring addName(Value& registry, const std::wstring& username) {
    const auto uuid = files::uniqueId();
    if (uuid.empty())
        return {};
    std::string hex;
    for (char c : uuid)
        if (c != '-')
            hex += c;
    std::wstring id = L"acc_" + files::fromUtf8(hex.substr(0, 12));
    if (has(registry, id))
        return addName(registry, username);
    Value e = Value::object();
    e.members[L"username"] = Value::text(username);
    e.members[L"aliases"] = Value::array();
    e.members[L"aliases"].values.push_back(Value::text(username));
    registry.members[id] = std::move(e);
    return id;
}
AccountOverrides decode(const Value* group) {
    AccountOverrides v;
    if (!group || group->type != Type::object)
        return v;
    if (auto daily = group->at(L"DailyTask")) {
        v.home = flag(daily->at(L"家园每日"));
        v.commission = flag(daily->at(L"委托每日"));
        v.claim = flag(daily->at(L"每日收菜"));
    }
    if (auto commission = group->at(L"CommissionDailyTask")) {
        v.gameAuto = flag(commission->at(L"使用游戏内自动战斗"));
        if (const auto* stage = commission->at(L"选择委托"); stage && stage->type == Type::string)
            v.stage = stage->scalar;
    }
    if (auto claim = group->at(L"ClaimDailyTask"))
        v.deleteReadMail = flag(claim->at(L"删除已读邮件"));
    return v;
}
void assign(Value& group, const std::wstring& key, const std::optional<bool>& val) {
    if (val)
        group.members[key] = Value::boolean(*val);
    else
        group.members.erase(key);
}
void encode(Value& group, const AccountOverrides& opts) {
    auto& d = obj(group, L"DailyTask");
    assign(d, L"家园每日", opts.home);
    assign(d, L"委托每日", opts.commission);
    assign(d, L"每日收菜", opts.claim);
    auto& c = obj(group, L"CommissionDailyTask");
    assign(c, L"使用游戏内自动战斗", opts.gameAuto);
    if (opts.stage)
        c.members[L"选择委托"] = Value::text(*opts.stage);
    else
        c.members.erase(L"选择委托");
    auto& r = obj(group, L"ClaimDailyTask");
    assign(r, L"删除已读邮件", opts.deleteReadMail);
    for (const auto key : {L"DailyTask", L"ClaimDailyTask", L"CommissionDailyTask"})
        if (group.members[key].members.empty())
            group.members.erase(key);
}
} // namespace
fs::path dataDirectory() { return files::dataRoot(); }
struct AccountStore::State {
    fs::path file;
    std::wstring error, text;
    std::vector<Account> registry;
    Value raw = Value::object();
    explicit State(fs::path location) : file(std::move(location)) {}
    void rebuild() {
        registry.clear();
        const auto& ids = obj(raw, L"account_registry");
        const auto& conf = obj(raw, L"accounts");
        text = str(raw.at(L"account_list_text"));
        for (const auto& i : ids.members)
            registry.push_back({i.first, str(i.second.at(L"username")), decode(conf.at(i.first))});
    }
    bool publish(Value next) {
        const auto encoded = files::utf8(json::stringify(next));
        if (encoded.empty() || !files::write(file, encoded)) {
            error = L"无法保存账号设置";
            return false;
        }
        raw = std::move(next);
        rebuild();
        error.clear();
        return true;
    }
    bool load() {
        if (file.empty()) {
            error = L"账号数据目录不可用";
            return false;
        }
        Value next = Value::object();
        std::error_code ec;
        if (fs::exists(file, ec)) {
            std::ifstream in(file, std::ios::binary);
            if (!in) {
                error = L"无法读取账号设置";
                return false;
            }
            std::string bytes{std::istreambuf_iterator<char>(in), {}};
            if (bytes.compare(0, 3, "\xef\xbb\xbf") == 0)
                bytes.erase(0, 3);
            if (!json::parse(files::fromUtf8(bytes), next) || next.type != Type::object) {
                auto backup = file;
                backup += L".corrupt";
                fs::copy_file(file, backup, fs::copy_options::skip_existing, ec);
                error = L"账号设置格式异常，请修复原文件。";
                return false;
            }
        } else if (ec) {
            error = L"无法读取账号目录";
            return false;
        }
        auto original = json::stringify(next);
        auto& ids = obj(next, L"account_registry");
        for (auto iter = ids.members.begin(); iter != ids.members.end();) {
            auto& e = iter->second;
            std::wstring name = trim(e.type == Type::string ? e.scalar : str(e.at(L"username")));
            Value aliases = Value::array();
            if (auto arr = e.at(L"aliases"); arr && arr->type == Type::array)
                for (const auto& a : arr->values) {
                    auto s = trim(str(&a));
                    if (!s.empty() && std::none_of(aliases.values.begin(), aliases.values.end(),
                                                   [&](auto& x) { return x.scalar == s; }))
                        aliases.values.push_back(Value::text(s));
                }
            if (name.empty() && !aliases.values.empty())
                name = aliases.values.front().scalar;
            if (name.empty() || iter->first.empty()) {
                iter = ids.members.erase(iter);
                continue;
            }
            if (std::none_of(aliases.values.begin(), aliases.values.end(),
                             [&](const auto& a) { return a.scalar == name; }))
                aliases.values.insert(aliases.values.begin(), Value::text(name));
            if (e.type != Type::object)
                e = Value::object();
            e.members[L"username"] = Value::text(name);
            e.members[L"aliases"] = std::move(aliases);
            ++iter;
        }
        auto& groups = obj(next, L"accounts");
        Value normalized = Value::object();
        for (const auto& item : groups.members) {
            if (item.first.empty() || item.second.type != Type::object)
                continue;
            auto id = has(ids, item.first) ? item.first : findName(ids, item.first, true);
            if (id.empty())
                id = addName(ids, item.first);
            if (id.empty()) {
                error = L"无法生成账号标识";
                return false;
            }
            auto& tasks = obj(normalized, id);
            for (const auto& task : item.second.members)
                if (task.second.type == Type::object) {
                    auto& dest = obj(tasks, task.first);
                    for (const auto& v : task.second.members)
                        dest.members[v.first] = v.second;
                }
        }
        groups = std::move(normalized);
        auto names = lines(str(next.at(L"account_list_text")));
        for (const auto& name : names)
            if (findName(ids, name).empty() && addName(ids, name).empty()) {
                error = L"无法生成账号标识";
                return false;
            }
        next.members[L"account_list_text"] = Value::text(join(names));
        // An existing legacy file is upgraded once so generated IDs survive restart.
        if (fs::exists(file, ec) && original != json::stringify(next))
            return publish(std::move(next));
        raw = std::move(next);
        rebuild();
        error.clear();
        return true;
    }
};
AccountStore::AccountStore(fs::path path) {
    if (path.empty()) {
        auto base = dataDirectory();
        if (!base.empty())
            path = base / L"configs" / L"account_scoped_overrides.json";
    }
    state_ = std::make_unique<State>(std::move(path));
}
AccountStore::~AccountStore() = default;
bool AccountStore::load() {
    std::lock_guard<std::mutex> guard(accountMutex);
    return state_->load();
}
const std::wstring& AccountStore::listText() const { return state_->text; }
const std::vector<Account>& AccountStore::accounts() const { return state_->registry; }
const std::wstring& AccountStore::error() const { return state_->error; }
std::vector<Account> AccountStore::ordered() const {
    std::vector<Account> list;
    for (auto& username : lines(state_->text))
        for (const auto& a : state_->registry)
            if (a.username == username) {
                list.push_back(a);
                break;
            }
    return list;
}
bool AccountStore::setList(std::wstring_view text, ListChanges* result) {
    const std::wstring input(text);
    std::lock_guard<std::mutex> guard(accountMutex);
    if (!state_->load())
        return false;
    auto next = state_->raw;
    ListChanges stats{};
    auto names = lines(input, &stats.invalid);
    std::set<std::wstring> keep;
    auto& reg = obj(next, L"account_registry");
    const auto& existing = obj(next, L"accounts");
    for (const auto& username : names) {
        auto id = findName(reg, username);
        if (id.empty()) {
            id = addName(reg, username);
            if (id.empty())
                return false;
            ++stats.created;
        } else
            ++stats.reused;
        keep.insert(id);
        ++stats.valid;
    }
    for (auto it = reg.members.begin(); it != reg.members.end();) {
        const auto* opts = existing.at(it->first);
        if (!keep.count(it->first) && (!opts || opts->members.empty()))
            it = reg.members.erase(it);
        else
            ++it;
    }
    next.members[L"account_list_text"] = Value::text(join(names));
    if (!state_->publish(std::move(next)))
        return false;
    if (result)
        *result = stats;
    return true;
}
bool AccountStore::setOverrides(std::wstring_view accountId, const AccountOverrides& settings) {
    const std::wstring id(accountId);
    const AccountOverrides copy = settings;
    std::lock_guard<std::mutex> guard(accountMutex);
    if (!state_->load())
        return false;
    auto next = state_->raw;
    if (!has(obj(next, L"account_registry"), id)) {
        state_->error = L"找不到指定账号";
        return false;
    }
    auto& groups = obj(next, L"accounts");
    auto& group = obj(groups, id);
    encode(group, copy);
    if (group.members.empty())
        groups.members.erase(id);
    return state_->publish(std::move(next));
}
bool AccountStore::clearOverrides(std::wstring_view accountId) {
    const std::wstring id(accountId);
    std::lock_guard<std::mutex> guard(accountMutex);
    if (!state_->load())
        return false;
    auto next = state_->raw;
    obj(next, L"accounts").members.erase(id);
    return state_->publish(std::move(next));
}
} // namespace lite::daily
