#pragma once
#include "catalog.h"
#include "../tray_panel.h"

namespace lite::components {
using Mask=unsigned;
constexpr Mask bit(PackId id) { return 1u<<static_cast<unsigned>(id); }
Mask installedMask();
Mask forTask(int taskId,const TaskOptions& options,CollectionLanguage language);
Mask forJob(int index,const TaskOptions& options,CollectionLanguage language);
Mask forField(OptionId id,int value,const TaskOptions& options,CollectionLanguage language);
std::vector<PackId> asList(Mask mask);
} // namespace lite::components
