#pragma once

#include "panel_catalog.h"
#include "option_access.h"
#include <vector>

namespace lite::overlay {

inline constexpr int categoryId = firstPageId;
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
        const std::size_t count = panel::dailyItemCount(debug);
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
} // namespace lite::overlay
