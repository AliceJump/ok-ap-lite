#pragma once

#include <string>

namespace lite {

struct TrayRegistryPruneResult {
    unsigned removed{};
    bool promotedMigrated{};
};

// Prunes superseded NotifyIconSettings subkeys belonging to other ok-ap-tray.exe
// locations under HKEY_CURRENT_USER\<registryRoot>, migrating IsPromoted=1 to the
// active executable's subkey when the active subkey has no explicit IsPromoted yet.
TrayRegistryPruneResult pruneTrayNotifyIconSettings(
    const std::wstring& currentExecutable,
    const wchar_t* registryRoot = L"Control Panel\\NotifyIconSettings");

void pruneCurrentProcessTrayRegistry();

} // namespace lite
