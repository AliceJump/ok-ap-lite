#pragma once

#include "panel_catalog.h"
#include "option_access.h"
#include <vector>

namespace lite::overlay {

inline constexpr int categoryId = firstPageId;
inline constexpr int backId = 704, choiceFirst = 1400, groupFirst = 1500;
inline constexpr const wchar_t* categories[]{L"常驻", L"日常", L"管理"};
enum class Kind { trigger, daily, management };
struct Entry {
    int id;
    const wchar_t* name;
    const wchar_t* shortName;
    const wchar_t* help;
    TaskGroup group;
    Kind kind;
};
inline std::vector<Entry> pageEntries(PanelPage page, bool debug) {
    std::vector<Entry> result;
    if (page == PanelPage::triggers) {
        for (const auto& task : trayTasks)
            result.push_back({task.id, task.name, task.shortName, task.description, task.group, Kind::trigger});
    } else if (page == PanelPage::daily) {
        const std::size_t count = debug ? std::size(panel::dailyItems) : 4;
        for (std::size_t i = 0; i < count; ++i) {
            const auto& t = panel::dailyItems[i];
            result.push_back({t.id, t.name, t.name, t.help, t.group, Kind::daily});
        }
    } else {
        for (const auto& t : panel::management)
            result.push_back({t.id, t.name, t.name, t.help, t.group, Kind::management});
        if (debug)
            for (const auto& t : panel::debugManagement)
                result.push_back({t.id, t.name, t.name, t.help, t.group, Kind::management});
    }
    return result;
}
inline int expanderId(const Entry& e) {
    return e.id == kStarId ? 404 : (e.kind == Kind::trigger ? 500 : 2100) + e.id;
}
inline const OptionChoice* choice(int id, OptionId field) {
    const auto list = optionChoices(field);
    const auto index = id >= (groupFirst) ? id - groupFirst : id - choiceFirst;
    return index >= 0 && static_cast<std::size_t>(index) < list.size() ? &list[index] : nullptr;
}
enum class Fields { normal, groups, values };
inline std::vector<int> subRows(const Entry& e, const TaskOptions& options, Fields mode, OptionId field,
                                const std::wstring& group) {
    std::vector<int> rows;
    if (mode == Fields::normal) {
        for (auto f : optionsFor(e.group, options))
            rows.push_back(static_cast<int>(f));
        if (groupModified(options, e.group))
            rows.push_back(kResetOptionsRow);
    } else {
        rows.push_back(backId);
        const auto choices = optionChoices(field);
        for (std::size_t i = 0; i < choices.size(); ++i) {
            const auto* g = choices[i].group;
            if (mode == Fields::groups) {
                if (g && (i == 0 || !choices[i - 1].group || std::wcscmp(g, choices[i - 1].group) != 0))
                    rows.push_back(groupFirst + static_cast<int>(i));
            } else if (group.empty() || (g && group == g))
                rows.push_back(choiceFirst + static_cast<int>(i));
        }
    }
    return rows;
}
} // namespace lite::overlay
