#include "accounts.h"
#include "json.h"
#include "../local_files.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cwctype>
#include <fstream>
#include <iterator>
#include <set>

namespace lite::daily {
using json::Value;
using Type = Value::Type;
namespace fs = std::filesystem;
namespace {
// Coordinate the account read/modify/write with the account file published by upstream import.
class AccountLock {
  public:
    explicit AccountLock(const std::wstring& name) : handle_(CreateMutexW(nullptr, FALSE, name.c_str())) {
        const auto result = handle_ ? WaitForSingleObject(handle_, 5000) : WAIT_FAILED;
        held_ = result == WAIT_OBJECT_0 || result == WAIT_ABANDONED;
    }
    ~AccountLock() {
        if (held_)
            ReleaseMutex(handle_);
        if (handle_)
            CloseHandle(handle_);
    }
    explicit operator bool() const { return held_; }
    AccountLock(const AccountLock&) = delete;
    AccountLock& operator=(const AccountLock&) = delete;

  private:
    HANDLE handle_{};
    bool held_{};
};
std::wstring accountLockName(const fs::path& file) {
    const auto base=files::dataRoot();
    std::error_code ec;
    const auto absolute=fs::absolute(file,ec).lexically_normal().wstring();
    if(!base.empty() && CompareStringOrdinal(absolute.c_str(),-1,(base/L"configs"/L"account_scoped_overrides.json").c_str(),-1,TRUE)==CSTR_EQUAL)
        return L"Local\\OkApLiteWrite-settings.ini";
    // Separate profiles and test stores need independent writer locks.
    std::uint64_t hash=14695981039346656037ull;
    for(wchar_t c:(ec?file.wstring():absolute)){
        hash^=static_cast<std::uint64_t>(std::towlower(c));
        hash*=1099511628211ull;
    }
    return L"Local\\OkApLiteAccounts-"+std::to_wstring(hash);
}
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
bool hasAlias(const Value& entry, std::wstring_view name) {
    const auto* aliases = entry.at(L"aliases");
    return aliases && aliases->type == Type::array &&
           std::any_of(aliases->values.begin(), aliases->values.end(),
                       [&](const Value& x) { return str(&x) == name; });
}
std::wstring resolveIdentity(const Value& registry, const std::wstring& name, bool& ambiguous) {
    // Prefer a current spelling. An alias shared by multiple imported records cannot identify an account.
    for (bool aliases : {false, true}) {
        std::wstring key;
        for (const auto& [id, entry] : registry.members) {
            const bool matches = aliases ? hasAlias(entry, name) : str(entry.at(L"username")) == name;
            if (!matches)
                continue;
            if (!key.empty()) {
                ambiguous = true;
                return {};
            }
            key = id;
        }
        if (!key.empty())
            return key;
    }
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
std::wstring ensureListedName(Value& registry, std::wstring& username, bool& created, bool& ambiguous) {
    auto id = findName(registry, username);
    if (!id.empty()) return id;
    id = resolveIdentity(registry, username, ambiguous);
    if (ambiguous) return {};
    if (!id.empty()) {
        username = str(registry.members.at(id).at(L"username"));
        return id;
    }
    created = true;
    return addName(registry, username);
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
    std::atomic<std::uint64_t> editRevision{};
    std::wstring error, text;
    std::vector<Account> registry;
    Value raw = Value::object();
    std::wstring mutexName;
    explicit State(fs::path location) : file(std::move(location)), mutexName(accountLockName(file)) {}
    void rebuild() {
        registry.clear();
        const auto& ids = obj(raw, L"account_registry");
        const auto& conf = obj(raw, L"accounts");
        text = str(raw.at(L"account_list_text"));
        for (const auto& i : ids.members)
            registry.push_back({i.first, str(i.second.at(L"username")), decode(conf.at(i.first))});
    }
    bool fail(const wchar_t* message) {
        error = message;
        return false;
    }
    template <class Edit> bool edit(Edit&& change) {
        AccountLock lock(mutexName);
        if (!lock)
            return fail(L"账号设置正在更新");
        if (!load())
            return false;
        auto next = raw;
        if (!change(next))
            return false;
        if (json::stringify(next) == json::stringify(raw)) {
            std::error_code ec;
            if (fs::exists(file, ec)) return true;
            if (ec) return fail(L"无法访问账号设置");
        }
        if (!publish(std::move(next)))
            return false;
        editRevision.fetch_add(1, std::memory_order_relaxed);
        return true;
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
        for (auto& name : names) {
            bool created=false,ambiguous=false;
            if (ensureListedName(ids,name,created,ambiguous).empty())
                return fail(ambiguous ? L"名单中有歧义的账号别名" : L"无法生成账号标识");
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
    AccountLock lock(state_->mutexName);
    if (!lock)
        return state_->fail(L"账号设置正在更新");
    return state_->load();
}
const std::wstring& AccountStore::listText() const { return state_->text; }
const std::vector<Account>& AccountStore::accounts() const { return state_->registry; }
const std::wstring& AccountStore::error() const { return state_->error; }
std::uint64_t AccountStore::editRevision() const {
    return state_->editRevision.load(std::memory_order_relaxed);
}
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

namespace {
bool validInlineName(const std::wstring& name) {
    return !name.empty() && name.find(L',') == name.npos &&
           std::none_of(name.begin(), name.end(), [](wchar_t c) { return c < 32 || c == 127; });
}
const wchar_t* groupKey(AccountSection group) {
    switch (group) {
    case AccountSection::daily:
        return L"DailyTask";
    case AccountSection::commission:
        return L"CommissionDailyTask";
    case AccountSection::claim:
        return L"ClaimDailyTask";
    case AccountSection::home:
        return L"HomeDailyTask";
    }
    return L"";
}
} // namespace

bool AccountStore::setList(std::wstring_view text, ListChanges* result) {
    const std::wstring input(text);
    ListChanges stats{};
    const bool saved = state_->edit([&](Value& next) {
        auto names = lines(input, &stats.invalid);
        std::set<std::wstring> keep;
        auto& reg = obj(next, L"account_registry");
        const auto& existing = obj(next, L"accounts");
        for (auto& username : names) {
            bool created=false,ambiguous=false;
            auto id=ensureListedName(reg,username,created,ambiguous);
            if(id.empty())return state_->fail(ambiguous?L"名单中有歧义的账号别名":L"无法生成账号标识");
            if(created)++stats.created;
            else ++stats.reused;
            keep.insert(id);
            ++stats.valid;
        }
        for (auto it = reg.members.begin(); it != reg.members.end();) {
            const auto* group = existing.at(it->first);
            if (!keep.count(it->first) && (!group || group->members.empty()) &&
                !flag(it->second.at(L"keep_unlisted")).value_or(false))
                it = reg.members.erase(it);
            else
                ++it;
        }
        next.members[L"account_list_text"] = Value::text(join(names));
        return true;
    });
    if (saved && result)
        *result = stats;
    return saved;
}
bool AccountStore::addListed(std::wstring_view username, std::wstring& selectedId) {
    const auto name = trim(username);
    if (!validInlineName(name))
        return state_->fail(L"请只输入一个用户名");
    std::wstring key;
    const bool saved = state_->edit([&](Value& next) {
        auto& registry = obj(next, L"account_registry");
        bool ambiguous = false;
        key = resolveIdentity(registry, name, ambiguous);
        if (ambiguous)
            return state_->fail(L"此用户名对应多个账号，请在账号菜单中选择");
        if (key.empty())
            key = addName(registry, name);
        if (key.empty())
            return state_->fail(L"无法生成账号标识");
        const auto current = str(registry.members.at(key).at(L"username"));
        auto list = lines(str(next.at(L"account_list_text")));
        if (std::find(list.begin(), list.end(), current) == list.end())
            list.push_back(current);
        next.members[L"account_list_text"] = Value::text(join(list));
        return true;
    });
    if (saved)
        selectedId = std::move(key);
    return saved;
}
bool AccountStore::rename(std::wstring_view accountId, std::wstring_view username) {
    const std::wstring key(accountId);
    const auto name = trim(username);
    if (!validInlineName(name))
        return state_->fail(L"请只输入一个用户名");
    return state_->edit([&](Value& next) {
        auto& registry = obj(next, L"account_registry");
        auto it = registry.members.find(key);
        if (it == registry.members.end())
            return state_->fail(L"找不到指定账号");
        const auto original = str(it->second.at(L"username"));
        if (original == name)
            return true;
        for (const auto& [id, entry] : registry.members)
            if (id != key) {
                const auto other = str(entry.at(L"username"));
                if (other == name || hasAlias(entry, name))
                    return state_->fail(L"该用户名已属于其他账号");
                if (other == original)
                    return state_->fail(L"原用户名对应多个账号，无法自动调整名单");
            }
        auto list = lines(str(next.at(L"account_list_text")));
        std::replace(list.begin(), list.end(), original, name);
        next.members[L"account_list_text"] = Value::text(join(list));
        auto& entry = it->second;
        auto& aliases = entry.members[L"aliases"].values;
        if (!hasAlias(entry, name))
            aliases.push_back(Value::text(name));
        entry.members[L"username"] = Value::text(name);
        return true;
    });
}
bool AccountStore::changeListing(std::wstring_view accountId, ListEdit edit) {
    const std::wstring key(accountId);
    return state_->edit([&](Value& next) {
        auto& reg = obj(next, L"account_registry");
        auto found = reg.members.find(key);
        if (found == reg.members.end())
            return state_->fail(L"找不到指定账号");
        const auto name = str(found->second.at(L"username"));
        auto list = lines(str(next.at(L"account_list_text")));
        auto at = std::find(list.begin(), list.end(), name);
        if (edit == ListEdit::include) {
            if (at == list.end())
                list.push_back(name);
        } else if (edit == ListEdit::exclude) {
            list.erase(std::remove(list.begin(), list.end(), name), list.end());
            found->second.members[L"keep_unlisted"] = Value::boolean(true);
        } else {
            if (at == list.end())
                return state_->fail(L"账号不在执行名单中");
            if (edit == ListEdit::earlier) {
                if (at == list.begin())
                    return state_->fail(L"账号已在名单最前面");
                std::iter_swap(at, std::prev(at));
            } else {
                if (std::next(at) == list.end())
                    return state_->fail(L"账号已在名单最后面");
                std::iter_swap(at, std::next(at));
            }
        }
        next.members[L"account_list_text"] = Value::text(join(list));
        return true;
    });
}
bool AccountStore::editList(std::wstring_view input) {
    const std::wstring text(input);
    if (text.find(L',') != text.npos)
        return state_->fail(L"每行只填一个用户名");
    return state_->edit([&](Value& next) {
        auto& reg = obj(next, L"account_registry");
        auto names = lines(text);
        for (auto& name : names) {
            if (!validInlineName(name))
                return state_->fail(L"每行只填一个用户名");
            bool ambiguous = false;
            auto key = resolveIdentity(reg, name, ambiguous);
            if (ambiguous)
                return state_->fail(L"名单中有歧义的账号别名");
            if (key.empty())
                key = addName(reg, name);
            if (key.empty())
                return state_->fail(L"无法生成账号标识");
            name = str(reg.members.at(key).at(L"username"));
        }
        const std::set<std::wstring> kept(names.begin(), names.end());
        for (const auto& previous : lines(str(next.at(L"account_list_text")))) {
            if (kept.count(previous))
                continue;
            const auto key = findName(reg, previous);
            if (!key.empty())
                reg.members[key].members[L"keep_unlisted"] = Value::boolean(true);
        }
        next.members[L"account_list_text"] = Value::text(join(names));
        return true;
    });
}
bool AccountStore::setOverrides(std::wstring_view id, const AccountOverrides& options) {
    const AccountOverrides saved = options;
    return changeOverrides(id, [&](AccountOverrides& current) { current = saved; });
}
bool AccountStore::changeOverrides(std::wstring_view accountId,
                                   const std::function<void(AccountOverrides&)>& edit) {
    const std::wstring key(accountId);
    return state_->edit([&](Value& next) {
        if (!has(obj(next, L"account_registry"), key))
            return state_->fail(L"找不到指定账号");
        auto& all = obj(next, L"accounts");
        auto& group = obj(all, key);
        auto values = decode(&group);
        edit(values);
        encode(group, values);
        if (group.members.empty())
            all.members.erase(key);
        return true;
    });
}
bool AccountStore::inheritTask(std::wstring_view accountId, AccountSection section) {
    const std::wstring key(accountId);
    return state_->edit([&](Value& next) {
        if (!has(obj(next, L"account_registry"), key))
            return state_->fail(L"找不到指定账号");
        auto& all = obj(next, L"accounts");
        auto it = all.members.find(key);
        if (it != all.members.end()) {
            it->second.members.erase(groupKey(section));
            if (it->second.members.empty())
                all.members.erase(it);
        }
        return true;
    });
}
bool AccountStore::clearOverrides(std::wstring_view accountId) {
    const std::wstring key(accountId);
    return state_->edit([&](Value& next) {
        obj(next, L"accounts").members.erase(key);
        return true;
    });
}
bool AccountStore::hasOverrides(std::wstring_view key) const {
    auto all = state_->raw.at(L"accounts");
    auto group = all ? all->at(key) : nullptr;
    return group && !group->members.empty();
}
bool AccountStore::hasTaskOverrides(std::wstring_view key, AccountSection section) const {
    auto all = state_->raw.at(L"accounts");
    auto group = all ? all->at(key) : nullptr;
    auto task = group ? group->at(groupKey(section)) : nullptr;
    return task && !task->members.empty();
}
} // namespace lite::daily
