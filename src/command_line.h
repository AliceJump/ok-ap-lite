#pragma once
#include <string>

namespace lite {
struct StartOptions {
    // Only one target is selected. One-time jobs use the upstream registry index.
    int job{};
    int triggerId{}; // An existing tray task ID, valid only in headless mode.
    unsigned timeoutHours{};
    std::wstring installComponent, packageDirectory;
    bool headless{}, exitAfter{}, debug{}, help{}, listComponents{}, valid=true, startPaused{};
};
StartOptions parseArgs(int count, const wchar_t* const* args);
StartOptions readCommandLine(const wchar_t* tail);
void showUsage(bool error, bool headless);
void writeCommandResult(const std::wstring& message,bool error,bool headless);
std::wstring desktopMutexName();
} // namespace lite
