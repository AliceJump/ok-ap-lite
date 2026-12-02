#include "account_flyout.h"
#include "../components/features.h"
#include "../i18n/text.h"
#include "../job_numbers.h"
#include "../option_access.h"
#include <algorithm>
#include <set>

namespace lite::daily {
namespace {
enum Row : int {
    accountRow = 4000,
    taskRow,
    createRow,
    moreRow,
    renameRow,
    listRow,
    addListRow,
    removeListRow,
    earlierRow,
    laterRow,
    bulkListRow,
    inheritTaskRow,
    snapshotRow,
    clearAccountRow,
    previousPageRow,
    nextPageRow,
    stageRow,
    inheritStageRow,
    materialRow,
    bossRow,
    equipmentRow,
    fieldFirst = 4050,
    taskFirst = 4070,
    flagChoiceFirst = 4100,
    stageFirst = 4150,
    accountFirst = 4500
};
constexpr int lastId = 9999;
constexpr std::size_t pageSize = 16;
constexpr int taskCount = 4;
constexpr const wchar_t* groupNames[]{L"一键日常", L"委托每日", L"每日收菜", L"家园每日"};
constexpr int jobsForSection[]{jobs::daily, jobs::commission, jobs::claim, jobs::home};
constexpr TaskGroup taskGroups[]{TaskGroup::daily, TaskGroup::commission, TaskGroup::claim, TaskGroup::none};
constexpr const wchar_t* flagNames[]{L"继承", L"开启", L"关闭"};
struct Field {
    OptionId option;
    std::optional<bool> AccountOverrides::*value;
    AccountSection section, dependency;
};
constexpr Field fields[]{
    {OptionId::DailyHome, &AccountOverrides::home, AccountSection::daily, AccountSection::home},
    {OptionId::DailyCommission, &AccountOverrides::commission, AccountSection::daily,
     AccountSection::commission},
    {OptionId::DailyClaim, &AccountOverrides::claim, AccountSection::daily, AccountSection::claim},
    {OptionId::CommissionAuto, &AccountOverrides::gameAuto, AccountSection::commission,
     AccountSection::commission},
    {OptionId::ClaimDeleteMail, &AccountOverrides::deleteReadMail, AccountSection::claim,
     AccountSection::claim}};
constexpr int fieldCount = static_cast<int>(std::size(fields));
constexpr int idx(AccountSection g) {
    return static_cast<int>(g);
}
constexpr int state(std::optional<bool> v) {
    return !v ? 0 : *v ? 1 : 2;
}
const wchar_t* tr(const wchar_t* s) {
    return i18n::tr(s);
}
TrayDetailRow row(int id, TrayRowKind kind, const wchar_t* label, std::wstring value, std::wstring help,
                  bool checked = false, bool disabled = false) {
    return {id, kind, tr(label), std::move(value), std::move(help), checked, disabled};
}
std::wstring reason(unsigned missing, bool locked, const wchar_t* normal) {
    if (missing)
        return components::missingReason(missing);
    return tr(locked ? L"任务正在运行，设置只读。" : normal);
}
Page stageGroup(int id) {
    if (id == materialRow)
        return Page::material;
    if (id == bossRow)
        return Page::boss;
    return Page::equipment;
}
std::uint32_t hashId(std::wstring_view id) {
    std::uint32_t n = 2166136261u;
    for (wchar_t c : id) {
        n ^= static_cast<std::uint32_t>(c);
        n *= 16777619u;
    }
    return n;
}
struct Position {
    std::size_t index{}, size{};
    bool listed{};
};
struct TrackEdit {
    const AccountStore& store;
    bool& changed;
    const std::uint64_t previous = store.editRevision();
    ~TrackEdit() {
        if (store.editRevision() != previous)
            changed = true;
    }
};
Position position(const AccountStore& s, std::wstring_view id) {
    const auto list = s.ordered();
    const auto found = std::find_if(list.begin(), list.end(), [&](const auto& a) { return a.id == id; });
    return {static_cast<std::size_t>(found - list.begin()), list.size(), found != list.end()};
}
} // namespace

void AccountFlyout::update(const TaskOptions& options, const PanelCommands& commands) {
    defaults_ = {options.daily.home, options.daily.commission, options.daily.claim,
                 options.commission.gameAuto, options.claim.deleteReadMail};
    defaultStage_ = options.commission.stage;
    missingRuntime_ = components::bit(components::PackId::runtime) & ~commands.installedComponents;
    listLocked_ = commands.runningOneTime == jobs::daily;
    for (int i = 0; i < taskCount; ++i) {
        missing_[i] = components::forJob(jobsForSection[i], options, commands.componentLanguage) &
                      ~commands.installedComponents;
        locked_[i] = listLocked_ || optionsLocked(taskGroups[i], {}, commands) ||
                     commands.runningOneTime == jobsForSection[i];
    }
}
const Account* AccountFlyout::selected() const {
    const auto& all = store_.accounts();
    auto it = std::find_if(all.begin(), all.end(), [&](const Account& a) { return a.id == selected_; });
    return it == all.end() ? nullptr : &*it;
}
void AccountFlyout::reconcile() {
    // A removed account may still own an inline editor. Require an explicit new
    // selection rather than committing that editor's text to the first other account.
    if (!selected_.empty())
        return;
    const auto ordered = store_.ordered();
    if (!ordered.empty())
        selected_ = ordered.front().id;
    else if (!store_.accounts().empty())
        selected_ = store_.accounts().front().id;
    centerPage_ = true;
}
bool AccountFlyout::groupWritable() const {
    const int group = idx(section_);
    return selected() && !missing_[group] && !locked_[group];
}
bool AccountFlyout::fieldWritable(int f) const {
    return f >= 0 && f < fieldCount && fields[f].section == section_ && groupWritable() &&
           !missing_[idx(fields[f].dependency)];
}
bool AccountFlyout::saved(bool success) {
    error_ = success ? std::wstring{} : i18n::display(store_.error());
    return success;
}
void AccountFlyout::accountChoices(std::vector<TrayDetailRow>& out) {
    std::vector<std::pair<const Account*, bool>> rows;
    std::set<std::wstring> seen;
    const auto ordered = store_.ordered();
    for (const auto& a : ordered)
        if (seen.insert(a.id).second)
            rows.emplace_back(&a, true);
    for (const auto& a : store_.accounts())
        if (seen.insert(a.id).second)
            rows.emplace_back(&a, false);
    if (rows.empty())
        return;
    pages_ = (rows.size() + pageSize - 1) / pageSize;
    if (centerPage_) {
        const auto selectedRow =
            std::find_if(rows.begin(), rows.end(), [&](const auto& a) { return a.first->id == selected_; });
        if (selectedRow != rows.end())
            page_ = static_cast<std::size_t>(selectedRow - rows.begin()) / pageSize;
        centerPage_ = false;
    }
    page_ = std::min(page_, pages_ - 1);
    const auto start = page_ * pageSize, end = std::min(start + pageSize, rows.size());
    std::vector<std::pair<int, std::wstring>> next;
    // Preserve existing control IDs when the list is renamed or reordered.
    for (std::size_t i = start; i < end; ++i) {
        const auto& key = rows[i].first->id;
        const auto known =
            std::find_if(shown_.begin(), shown_.end(), [&](const auto& v) { return v.second == key; });
        if (known != shown_.end())
            next.push_back(*known);
    }
    if (page_)
        out.push_back(row(previousPageRow, TrayRowKind::action, L"上一页", {}, tr(L"查看上一组账号。")));
    for (std::size_t i = start; i < end; ++i) {
        const auto& a = *rows[i].first;
        auto known = std::find_if(next.begin(), next.end(), [&](const auto& b) { return b.second == a.id; });
        int id{};
        if (known != next.end())
            id = known->first;
        else {
            id = accountFirst + static_cast<int>(hashId(a.id) % (lastId - accountFirst + 1));
            while (std::any_of(next.begin(), next.end(), [&](const auto& b) { return b.first == id; }))
                id = id == lastId ? accountFirst : id + 1;
            next.emplace_back(id, a.id);
        }
        // User-entered names go verbatim to the row, even if they also occur in a translation catalog.
        out.push_back({id, TrayRowKind::choice, a.username, rows[i].second ? L"" : tr(L"未列入"),
                       tr(L"选择要编辑的账号。"), a.id == selected_, false});
    }
    shown_ = std::move(next);
    if (page_ + 1 < pages_)
        out.push_back(row(nextPageRow, TrayRowKind::action, L"下一页", {}, tr(L"查看下一组账号。")));
}
bool AccountFlyout::children(int parent, std::vector<TrayDetailRow>& out) {
    if (parent != kAccountsRow && (parent < accountRow || parent > lastId))
        return false;
    reconcile();
    const auto* a = selected();
    const auto group = idx(section_);
    const bool noAccount = !a;
    const bool frozen = locked_[group];
    const auto hint = [](bool on) { return tr(on ? L"开启" : L"关闭"); };
    if (parent == kAccountsRow) {
        out.push_back(row(accountRow, TrayRowKind::branch, L"账号", a ? a->username : tr(L"请选择"),
                          tr(L"按执行顺序选择账号，也可查看移出名单的账号。"), false,
                          store_.accounts().empty() || missingRuntime_));
        out.push_back(row(taskRow, TrayRowKind::branch, L"任务", tr(groupNames[group]),
                          tr(L"选择本账号要调整的任务。"), false, missingRuntime_ != 0));
        if (section_ == AccountSection::commission) {
            out.push_back(
                row(stageRow, TrayRowKind::branch, L"选择委托",
                    a && a->overrides.stage ? tr(a->overrides.stage->c_str()) : tr(L"继承"),
                    reason(missing_[group], frozen, optionSpec(OptionId::CommissionStage)->description),
                    false, !groupWritable()));
        }
        for (int f = 0; f < fieldCount; ++f)
            if (fields[f].section == section_) {
                const auto value = a ? a->overrides.*(fields[f].value) : std::optional<bool>{};
                const auto need = missing_[group] | missing_[idx(fields[f].dependency)];
                const auto& spec = *optionSpec(fields[f].option);
                out.push_back(row(fieldFirst + f, TrayRowKind::branch, spec.label,
                                  tr(flagNames[state(value)]), reason(need, frozen, spec.description), false,
                                  !fieldWritable(f)));
            }
        out.push_back(row(createRow, TrayRowKind::text, L"新增账号", {},
                          tr(L"输入一个用户名，保存后加入执行名单。"), false,
                          listLocked_ || missingRuntime_));
        out.push_back(row(moreRow, TrayRowKind::branch, L"更多操作", {},
                          tr(L"编辑账号、执行顺序和任务快照。"), false, missingRuntime_ != 0));
    } else if (parent == accountRow) {
        if (!missingRuntime_)
            accountChoices(out);
    } else if (parent == taskRow) {
        if (!missingRuntime_)
            for (int i = 0; i < taskCount; ++i)
                out.push_back(row(taskFirst + i, TrayRowKind::choice, groupNames[i], {},
                                  reason(missing_[i], false, L"查看本任务的账号设置。"), i == group,
                                  missing_[i] != 0));
    } else if (parent >= fieldFirst && parent < fieldFirst + fieldCount) {
        const int f = parent - fieldFirst;
        if (fieldWritable(f))
            for (int i = 0; i < 3; ++i) {
                const int current = state(a->overrides.*(fields[f].value));
                out.push_back(
                    row(flagChoiceFirst + f * 3 + i, TrayRowKind::choice, flagNames[i],
                        i == 0 ? hint(defaults_[f]) : L"",
                        tr(i == 0 ? L"使用当前全局值，并跟随后续全局更改。" : L"仅为这个账号保存此值。"),
                        i == current));
            }
    } else if (parent == stageRow) {
        if (section_ == AccountSection::commission && groupWritable()) {
            out.push_back(row(inheritStageRow, TrayRowKind::choice, L"继承", tr(defaultStage_.c_str()),
                              tr(L"随全局选择委托。"), !a->overrides.stage));
            for (const auto& pair : {std::pair{materialRow, L"基础材料"}, std::pair{bossRow, L"首领挑战"},
                                     std::pair{equipmentRow, L"武备获取"}})
                out.push_back(
                    row(pair.first, TrayRowKind::branch, pair.second, {}, tr(L"查看这一类委托关卡。")));
        }
    } else if (parent == materialRow || parent == bossRow || parent == equipmentRow) {
        if (section_ == AccountSection::commission && groupWritable())
            for (std::size_t i = 0; i < commissionStages.size(); ++i)
                if (commissionStages[i].group == stageGroup(parent))
                    out.push_back(row(stageFirst + static_cast<int>(i), TrayRowKind::choice,
                                      commissionStages[i].name, {}, tr(L"仅为这个账号选用此关卡。"),
                                      a->overrides.stage && *a->overrides.stage == commissionStages[i].name));
    } else if (parent == moreRow) {
        if (missingRuntime_)
            return true;
        out.push_back(row(renameRow, TrayRowKind::text, L"编辑账号", a ? a->username : L"",
                          tr(L"更改用户名并保留执行位置和账号覆盖。"), false, noAccount || listLocked_));
        out.push_back(row(listRow, TrayRowKind::branch, L"执行名单", {},
                          tr(L"调整执行顺序，或将账号移出、加入名单。")));
        out.push_back(row(inheritTaskRow, TrayRowKind::action, L"本任务继承", {},
                          tr(L"清空本账号所选任务的覆盖。"), false,
                          noAccount || frozen || !store_.hasTaskOverrides(selected_, section_)));
        bool canSnapshot = groupWritable() && section_ != AccountSection::home;
        for (int f = 0; f < fieldCount; ++f)
            if (fields[f].section == section_ && !fieldWritable(f))
                canSnapshot = false;
        out.push_back(row(snapshotRow, TrayRowKind::action, L"保存本任务快照", {},
                          tr(L"把本任务当前实际使用的值固定为账号覆盖。"), false, !canSnapshot));
        out.push_back(row(clearAccountRow, TrayRowKind::action, L"清空账号覆盖", {},
                          tr(L"让此账号的全部任务恢复继承。"), false,
                          noAccount || listLocked_ || !store_.hasOverrides(selected_)));
    } else if (parent == listRow) {
        if (missingRuntime_)
            return true;
        const auto pos = position(store_, selected_);
        out.push_back(
            row(pos.listed ? removeListRow : addListRow, TrayRowKind::action,
                pos.listed ? L"移出名单" : L"加入名单", {},
                tr(pos.listed ? L"停止为此账号执行日常，并保留其设置。" : L"将此账号加入执行名单末尾。"),
                false, noAccount || listLocked_));
        out.push_back(row(earlierRow, TrayRowKind::action, L"上移", {},
                          tr(L"将此账号的首次执行位置上移一位。"), false,
                          listLocked_ || !pos.listed || pos.index == 0));
        out.push_back(row(laterRow, TrayRowKind::action, L"下移", {}, tr(L"将此账号的首次执行位置下移一位。"),
                          false, listLocked_ || !pos.listed || pos.index + 1 >= pos.size));
        out.push_back(row(bulkListRow, TrayRowKind::text, L"编辑执行名单", store_.listText(),
                          tr(L"每行一个用户名，按行顺序执行。"), false, listLocked_));
        out.back().multiline = true;
    } else
        return false;
    return true;
}

bool AccountFlyout::activate(int id) {
    const TrackEdit track{store_, changed_};
    error_.clear();
    if (id < accountRow || id > lastId || missingRuntime_)
        return false;
    if (id >= accountFirst) {
        const auto choice =
            std::find_if(shown_.begin(), shown_.end(), [&](const auto& entry) { return entry.first == id; });
        if (choice == shown_.end())
            return false;
        const auto key = choice->second;
        if (!saved(store_.load()))
            return false;
        const auto& accounts = store_.accounts();
        if (std::none_of(accounts.begin(), accounts.end(), [&](const auto& a) { return a.id == key; })) {
            error_ = tr(L"名单已更新，请重新选择账号");
            return false;
        }
        selected_ = key;
        return true;
    }
    if (id == previousPageRow || id == nextPageRow) {
        if (id == previousPageRow && page_ > 0)
            --page_;
        else if (id == nextPageRow && page_ + 1 < pages_)
            ++page_;
        else
            return false;
        centerPage_ = false;
        return true;
    }
    if (id >= taskFirst && id < taskFirst + taskCount) {
        const auto group = id - taskFirst;
        if (missing_[group])
            return false;
        section_ = static_cast<AccountSection>(group);
        return true;
    }
    if (!selected())
        return false;
    if (id >= flagChoiceFirst && id < flagChoiceFirst + fieldCount * 3) {
        const int f = (id - flagChoiceFirst) / 3, choice = (id - flagChoiceFirst) % 3;
        if (!fieldWritable(f))
            return false;
        return saved(store_.changeOverrides(selected_, [&](AccountOverrides& current) {
            auto& value = current.*(fields[f].value);
            if (choice == 0)
                value.reset();
            else
                value = choice == 1;
        }));
    }
    if (id == inheritStageRow ||
        (id >= stageFirst && id < stageFirst + static_cast<int>(commissionStages.size()))) {
        if (section_ != AccountSection::commission || !groupWritable())
            return false;
        return saved(store_.changeOverrides(selected_, [&](AccountOverrides& current) {
            if (id == inheritStageRow)
                current.stage.reset();
            else
                current.stage = commissionStages[id - stageFirst].name;
        }));
    }
    if (id == inheritTaskRow) {
        if (locked_[idx(section_)] || !store_.hasTaskOverrides(selected_, section_))
            return false;
        return saved(store_.inheritTask(selected_, section_));
    }
    if (id == snapshotRow) {
        if (!groupWritable() || section_ == AccountSection::home)
            return false;
        for (int f = 0; f < fieldCount; ++f)
            if (fields[f].section == section_ && !fieldWritable(f))
                return false;
        return saved(store_.changeOverrides(selected_, [&](AccountOverrides& current) {
            for (int f = 0; f < fieldCount; ++f)
                if (fields[f].section == section_) {
                    auto& value = current.*(fields[f].value);
                    if (!value)
                        value = defaults_[f];
                }
            if (section_ == AccountSection::commission && !current.stage)
                current.stage = defaultStage_;
        }));
    }
    if (listLocked_)
        return false;
    if (id == clearAccountRow)
        return store_.hasOverrides(selected_) && saved(store_.clearOverrides(selected_));
    ListEdit action;
    switch (id) {
    case addListRow:
        action = ListEdit::include;
        break;
    case removeListRow:
        action = ListEdit::exclude;
        break;
    case earlierRow:
        action = ListEdit::earlier;
        break;
    case laterRow:
        action = ListEdit::later;
        break;
    default:
        return false;
    }
    centerPage_ = true;
    return saved(store_.changeListing(selected_, action));
}
bool AccountFlyout::commit(int id, const std::wstring& value, std::wstring& error) {
    const TrackEdit track{store_, changed_};
    error.clear();
    error_.clear();
    if (id != createRow && id != renameRow && id != bulkListRow)
        return false;
    if (missingRuntime_ || listLocked_) {
        error = reason(missingRuntime_, listLocked_, L"设置不可用");
        return false;
    }
    bool ok = false;
    if (id == createRow)
        ok = store_.addListed(value, selected_);
    else if (id == bulkListRow)
        ok = store_.editList(value);
    else if (selected())
        ok = store_.rename(selected_, value);
    else {
        error = tr(L"请选择账号");
        return false;
    }
    if (!saved(ok)) {
        error = error_;
        return false;
    }
    centerPage_ = true;
    reconcile();
    return true;
}
TrayMenuProvider AccountFlyout::provider() {
    return {this,
            [](void* context, int parent, std::vector<TrayDetailRow>& out) {
                return static_cast<AccountFlyout*>(context)->children(parent, out);
            },
            [](void* context, int id) { return static_cast<AccountFlyout*>(context)->activate(id); },
            [](void* context, int id, const std::wstring& value, std::wstring& error) {
                return static_cast<AccountFlyout*>(context)->commit(id, value, error);
            }};
}
} // namespace lite::daily
