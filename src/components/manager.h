#pragma once
#include "catalog.h"
#include <windows.h>

namespace lite::components {
struct AfterInstall { UINT message{}; WPARAM w{}; LPARAM l{}; };
// A user request opens the manager with its missing components selected.
// True means the capability is already installed and may run immediately.
bool ensure(HWND owner,const std::vector<PackId>& required,const wchar_t* capability,AfterInstall after={});
HWND showManager(HWND owner);
HWND managerWindow();
void closeManager();
} // namespace lite::components
