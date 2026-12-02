#pragma once
#include <string>

namespace lite {
struct StartOptions {
    int job{};
    unsigned timeoutHours{};
    bool headless{}, exitAfter{}, debug{}, help{}, valid=true;
};
StartOptions parseArgs(int count, const wchar_t* const* args);
StartOptions readCommandLine(const wchar_t* tail);
void showUsage(bool error, bool headless);
std::wstring desktopMutexName();
} // namespace lite
