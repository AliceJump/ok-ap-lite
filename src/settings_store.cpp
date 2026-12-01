#include "settings_store.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cwchar>
#include <string>

namespace lite {

int StarOptions::get(OptionId id) const {
    switch (id) {
        case OptionId::Green: return green;
        case OptionId::Yellow: return yellow;
        case OptionId::Red: return red;
        case OptionId::RequireArc: return requireArc;
        case OptionId::MinArea: return minArea;
        case OptionId::HitFrames: return hitFrames;
        case OptionId::CooldownMs: return cooldownMs;
        case OptionId::HoldMs: return holdMs;
        case OptionId::AfterMs: return afterMs;
        case OptionId::ClickLog: return clickLog;
        case OptionId::DebugBoxes: return debugBoxes;
    }
    return 0;
}

bool StarOptions::set(OptionId id, int value) {
    const auto* spec = optionSpec(id);
    if (!spec || value < spec->min || value > spec->max) return false;
    switch (id) {
        case OptionId::Green: green = value != 0; break;
        case OptionId::Yellow: yellow = value != 0; break;
        case OptionId::Red: red = value != 0; break;
        case OptionId::RequireArc: requireArc = value != 0; break;
        case OptionId::MinArea: minArea = value; break;
        case OptionId::HitFrames: hitFrames = value; break;
        case OptionId::CooldownMs: cooldownMs = value; break;
        case OptionId::HoldMs: holdMs = value; break;
        case OptionId::AfterMs: afterMs = value; break;
        case OptionId::ClickLog: clickLog = value != 0; break;
        case OptionId::DebugBoxes: debugBoxes = value != 0; break;
    }
    return true;
}

namespace {

std::wstring appFolder(bool create) {
    const DWORD size = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
    if (!size) return {};
    std::wstring folder(size, L'\0');
    const DWORD used = GetEnvironmentVariableW(L"LOCALAPPDATA", folder.data(), size);
    if (!used || used >= size) return {};
    folder.resize(used);
    folder += L"\\ok-ap-lite";
    if (create && !CreateDirectoryW(folder.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return {};
    return folder;
}

bool writeAll(HANDLE file, const void* data, DWORD size) {
    DWORD written{};
    return WriteFile(file, data, size, &written, nullptr) && written == size;
}

int readInteger(const std::wstring& path, const wchar_t* section, const wchar_t* key, int fallback) {
    wchar_t text[32]{};
    const auto length = GetPrivateProfileStringW(section,key,L"",text,32,path.c_str());
    if (!length || length >= 31) return fallback;
    wchar_t* end{};
    const long value = wcstol(text,&end,10);
    return end != text && *end == 0 ? static_cast<int>(value) : fallback;
}

bool saveIni(const wchar_t* name, const std::wstring& contents) {
    const auto folder = appFolder(true);
    if (folder.empty()) return false;
    const auto path = folder + L"\\" + name;
    const auto temp = path + L".tmp";
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const bool written = writeAll(file, contents.data(), static_cast<DWORD>(contents.size() * sizeof(wchar_t)));
    const bool closed = CloseHandle(file) != FALSE;
    if (written && closed && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temp.c_str());
    return false;
}

bool writeSettingsIni(const StarOptions& options, const TaskSwitches& tasks, bool pinned) {
    std::wstring contents = L"\uFEFF[Tasks]\r\n";
    contents += L"Dialogs=" + std::to_wstring(tasks.dialogs ? 1 : 0) + L"\r\n";
    contents += L"StarLink=" + std::to_wstring(tasks.star ? 1 : 0) + L"\r\n";
    contents += L"Pickup=" + std::to_wstring(tasks.pickup ? 1 : 0) + L"\r\n";
    contents += L"Sprint=" + std::to_wstring(tasks.sprint ? 1 : 0) + L"\r\n";
    contents += L"\r\n[Tray]\r\n";
    contents += L"Pinned=" + std::to_wstring(pinned ? 1 : 0) + L"\r\n";
    contents += L"\r\n[StarLink]\r\n";
    for (const auto& spec : starOptionSpecs) {
        contents += spec.key;
        contents += L'=';
        contents += std::to_wstring(options.get(spec.id));
        contents += L"\r\n";
    }
    return saveIni(L"settings.ini", contents);
}

} // namespace

StarOptions loadStarOptions() {
    StarOptions result;
    const auto folder = appFolder(false);
    if (folder.empty()) return result;
    const auto path = folder + L"\\settings.ini";
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return result;
    for (const auto& spec : starOptionSpecs) {
        result.set(spec.id,readInteger(path,L"StarLink",spec.key,result.get(spec.id)));
    }
    return result;
}

TaskSwitches loadTaskSwitches() {
    TaskSwitches result;
    const auto folder = appFolder(false);
    if (folder.empty()) return result;
    const auto path = folder + L"\\settings.ini";
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return result;
    result.dialogs = readInteger(path, L"Tasks", L"Dialogs", 0) != 0;
    result.star = readInteger(path, L"Tasks", L"StarLink", 0) != 0;
    result.pickup = readInteger(path, L"Tasks", L"Pickup", 0) != 0;
    result.sprint = readInteger(path, L"Tasks", L"Sprint", 0) != 0;
    return result;
}

bool loadTrayPinned() {
    const auto folder = appFolder(false);
    if (folder.empty()) return false;
    const auto path = folder + L"\\settings.ini";
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    return readInteger(path, L"Tray", L"Pinned", 0) != 0;
}

bool saveStarOptions(const StarOptions& options) {
    return writeSettingsIni(options, loadTaskSwitches(), loadTrayPinned());
}

bool saveTaskSwitches(const TaskSwitches& tasks) {
    return writeSettingsIni(loadStarOptions(), tasks, loadTrayPinned());
}

bool saveTrayPinned(bool pinned) {
    return writeSettingsIni(loadStarOptions(), loadTaskSwitches(), pinned);
}

AppSettings loadAppSettings() {
    return {loadStarOptions(), loadTaskSwitches(), loadTrayPinned()};
}

bool saveAppSettings(const AppSettings& settings) {
    return writeSettingsIni(settings.star, settings.tasks, settings.pinned);
}

OverlayPreferences loadOverlayPreferences() {
    OverlayPreferences result;
    const auto folder = appFolder(false);
    if (folder.empty()) return result;
    const auto path = folder + L"\\overlay.ini";
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return result;
    result.enabled = readInteger(path,L"Overlay",L"Enabled",1) != 0;
    OverlayPosition pos{readInteger(path,L"Overlay",L"X",-1),readInteger(path,L"Overlay",L"Y",-1)};
    if (pos.placed()) result.position = pos;
    return result;
}

bool saveOverlayPreferences(const OverlayPreferences& prefs) {
    const auto& p = prefs.position;
    std::wstring contents = L"\uFEFF[Overlay]\r\nEnabled=";
    contents += prefs.enabled ? L"1" : L"0";
    contents += L"\r\nX=" + std::to_wstring(p.x) + L"\r\nY=" + std::to_wstring(p.y) + L"\r\n";
    return saveIni(L"overlay.ini",contents);
}

bool logStarClick(Point p, int color, bool arc) {
    const auto folder = appFolder(true);
    if (folder.empty()) return false;
    const auto path = folder + L"\\star-link.log";
    WIN32_FILE_ATTRIBUTE_DATA attr{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attr) &&
        (attr.nFileSizeHigh || attr.nFileSizeLow >= 1024 * 1024)) {
        if (!MoveFileExW(path.c_str(), (path + L".1").c_str(), MOVEFILE_REPLACE_EXISTING)) return false;
    }
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    SYSTEMTIME t{};
    GetLocalTime(&t);
    const char* label = color == 4 ? "green" : color == 2 ? "yellow" : color == 1 ? "red" : "unknown";
    char line[128]{};
    const int n = std::snprintf(line, sizeof(line), "%04u-%02u-%02u %02u:%02u:%02u.%03u  %s %s  (%d, %d)\r\n",
        t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, label, arc ? "arc" : "blob", p.x, p.y);
    const bool ok = n > 0 && n < static_cast<int>(sizeof(line)) && writeAll(file, line, static_cast<DWORD>(n));
    CloseHandle(file);
    return ok;
}

} // namespace lite
