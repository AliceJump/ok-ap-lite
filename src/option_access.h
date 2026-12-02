#pragma once

#include "panel_catalog.h"
#include <cstdint>

namespace lite {
inline constexpr int kResetOptionsRow = 706;
inline constexpr UINT kResetTaskOptions = WM_APP + 0x126;

constexpr std::uint32_t groupMask(TaskGroup group) {
    return group == TaskGroup::none || group == TaskGroup::general
               ? 0u
               : std::uint32_t{1} << static_cast<unsigned>(group);
}
inline bool optionsLocked(TaskGroup group, const TaskSwitches& tasks, const PanelCommands& commands) {
    if (group == TaskGroup::none || group == TaskGroup::general)
        return false;
    const bool executing = (commands.runningGroups & groupMask(group)) != 0;
    if (group == TaskGroup::collection)
        return !commands.paused && !commands.overlayEditing && (tasks.pickup || executing);
    if (executing)
        return true;
    const auto job = commands.runningOneTime;
    return job > 0 && job <= static_cast<int>(std::size(panel::dailyItems)) &&
           panel::dailyItems[job - 1].group == group;
}
} // namespace lite
