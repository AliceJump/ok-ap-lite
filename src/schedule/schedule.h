#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace lite::schedule {
enum class Frequency { daily, weekly, monthly, once, custom };
struct Timing {
    Frequency frequency = Frequency::daily;
    int hour = 9, minute = 0, days = 0, hours = 0, timeoutHours = 0;
    bool exitAfter = true, headless = false;
};
struct Entry {
    std::wstring key, group, name, nextRun, lastRun, state;
    long lastResult{};
    bool enabled = true, editable = true;
    Timing timing;
};
class Backend {
  public:
    virtual ~Backend() = default;
    virtual bool list(std::vector<Entry>& entries) = 0;
    virtual bool save(std::wstring& key, const Timing& options) = 0; // empty key creates a new first-party entry
    virtual bool enable(const std::wstring& key, bool value) = 0;
    virtual bool erase(const std::wstring& key) = 0;
    virtual std::wstring message() const = 0;
};
bool valid(const Timing& timing);
bool readTiming(const std::wstring& xml, Timing& timing);
std::wstring taskXml(const Timing& timing, const std::filesystem::path& exe, const std::wstring& userSid,
                     const SYSTEMTIME& localNow, bool enabled = true, bool highest = true);
std::unique_ptr<Backend> windowsBackend();
HWND showScheduleWindow(HWND owner);
HWND showScheduleWindow(HWND owner, Backend& backend); // for hosts with an isolated task store
HWND scheduleWindow();
} // namespace lite::schedule
