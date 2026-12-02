#pragma once
#include "catalog.h"
#include "../tray_panel.h"
#include <optional>

namespace lite::components {
using Mask=unsigned;
constexpr Mask bit(PackId id) { return 1u<<static_cast<unsigned>(id); }
Mask installedMask();
Mask forTask(int taskId,const TaskOptions& options,CollectionLanguage language);
// With independent accounts, a known value describes the effective commissions
// across the remaining configured rounds. An unopened account store can omit it.
Mask forJob(int index,const TaskOptions& options,CollectionLanguage language,std::optional<bool> plannedCommission={});
Mask forExecution(int job,const TaskSwitches& triggers,const TaskOptions& options,CollectionLanguage language,
                  std::optional<bool> plannedCommission={});
Mask forField(OptionId id,int value,const TaskOptions& options,CollectionLanguage language);

inline int componentRowId(PackId id) {return kFirstComponentRow+static_cast<int>(id);}
Mask forManagement(int id,CollectionLanguage language);
Mask missingRow(int id,const TaskOptions& options,const PanelCommands& commands);
Mask missingField(OptionId id,int proposed,const TaskOptions& options,const PanelCommands& commands);
std::wstring missingReason(Mask missing);
std::vector<PackId> asList(Mask mask);
} // namespace lite::components
