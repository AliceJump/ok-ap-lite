#ifndef UNICODE
#define UNICODE
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include "tray_registry.h"

#include <windows.h>

#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>

namespace {

void check(bool ok, const char* msg) {
    if (!ok) throw std::runtime_error(msg);
}

struct ScopedRegistryRoot {
    std::wstring path;

    ScopedRegistryRoot() {
        path = L"Software\\Classes\\OkApTrayRegistryTest_" +
               std::to_wstring(GetCurrentProcessId()) + L"_" +
               std::to_wstring(GetTickCount64());
        HKEY key{};
        check(RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                              KEY_READ | KEY_WRITE, nullptr, &key, nullptr) == ERROR_SUCCESS,
              "failed to create isolated test registry root");
        RegCloseKey(key);
    }

    ~ScopedRegistryRoot() {
        RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
    }

    void writeEntry(const wchar_t* id, const std::wstring& exePath, std::optional<DWORD> promoted = {}) const {
        const std::wstring sub = path + L"\\" + id;
        HKEY key{};
        check(RegCreateKeyExW(HKEY_CURRENT_USER, sub.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                              KEY_WRITE, nullptr, &key, nullptr) == ERROR_SUCCESS,
              "failed to create test NotifyIconSettings subkey");
        const DWORD bytes = static_cast<DWORD>((exePath.size() + 1) * sizeof(wchar_t));
        check(RegSetValueExW(key, L"ExecutablePath", 0, REG_SZ,
                             reinterpret_cast<const BYTE*>(exePath.c_str()), bytes) == ERROR_SUCCESS,
              "failed to write ExecutablePath");
        const DWORD uid = 1;
        RegSetValueExW(key, L"UID", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&uid), sizeof(uid));
        if (promoted) {
            const DWORD val = *promoted;
            check(RegSetValueExW(key, L"IsPromoted", 0, REG_DWORD,
                                 reinterpret_cast<const BYTE*>(&val), sizeof(val)) == ERROR_SUCCESS,
                  "failed to write IsPromoted");
        }
        RegCloseKey(key);
    }

    bool exists(const wchar_t* id) const {
        const std::wstring sub = path + L"\\" + id;
        HKEY key{};
        if (RegOpenKeyExW(HKEY_CURRENT_USER, sub.c_str(), 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
            return false;
        RegCloseKey(key);
        return true;
    }

    std::optional<DWORD> readPromoted(const wchar_t* id) const {
        const std::wstring sub = path + L"\\" + id;
        HKEY key{};
        if (RegOpenKeyExW(HKEY_CURRENT_USER, sub.c_str(), 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
            return {};
        DWORD type = 0, val = 0, bytes = sizeof(val);
        const LSTATUS st = RegQueryValueExW(key, L"IsPromoted", nullptr, &type,
                                            reinterpret_cast<LPBYTE>(&val), &bytes);
        RegCloseKey(key);
        if (st != ERROR_SUCCESS || type != REG_DWORD || bytes != sizeof(DWORD)) return {};
        return val;
    }
};

void testPruneStaleAndMigratePromotion() {
    ScopedRegistryRoot reg;
    reg.writeEntry(L"1001", L"D:\\preview\\8c1d1a5f\\ok-ap-tray.exe", 1);
    reg.writeEntry(L"1002", L"D:\\preview\\017d5a44\\OK-AP-TRAY.EXE", 0);
    reg.writeEntry(L"1003", L"D:\\apps\\ok-ap-lite\\ok-ap-tray.exe");
    reg.writeEntry(L"1004", L"D:\\apps\\CodexPool\\CodexPool.Floating.exe", 1);
    reg.writeEntry(L"1005", L"{00000000-0000-0000-0000-000000000001}\\unknown\\ok-ap-tray.exe", 1);

    const auto res = lite::pruneTrayNotifyIconSettings(
        L"d:/apps/ok-ap-lite/sub/../ok-ap-tray.exe", reg.path.c_str());

    check(res.removed == 2, "expected exactly two stale ok-ap-tray entries removed");
    check(res.promotedMigrated, "expected IsPromoted=1 migrated to active entry");
    check(!reg.exists(L"1001") && !reg.exists(L"1002"), "stale entries still present");
    check(reg.exists(L"1003"), "active ok-ap-tray entry was wrongly deleted");
    check(reg.readPromoted(L"1003") == 1u, "active entry did not inherit IsPromoted=1");
    check(reg.exists(L"1004"), "unrelated app entry was touched");
    check(reg.exists(L"1005"), "unknown KnownFolder GUID entry should be left untouched");
}

void testRespectsExplicitDisableAndKnownFolderGuid() {
    ScopedRegistryRoot reg;
    wchar_t pf[MAX_PATH]{};
    DWORD len = GetEnvironmentVariableW(L"ProgramW6432", pf, MAX_PATH);
    if (!len) len = GetEnvironmentVariableW(L"ProgramFiles", pf, MAX_PATH);
    check(len > 0 && len < MAX_PATH, "ProgramFiles env missing");

    const std::wstring activeReal = std::wstring(pf) + L"\\ok-ap-lite\\ok-ap-tray.exe";
    reg.writeEntry(L"2001", L"{6D809377-6AF0-444B-8957-A3773F02200E}\\ok-ap-lite\\ok-ap-tray.exe", 0);
    reg.writeEntry(L"2002", L"D:\\old-release\\v0.5.4\\ok-ap-tray.exe", 1);

    const auto res = lite::pruneTrayNotifyIconSettings(activeReal, reg.path.c_str());
    check(res.removed == 1, "expected old release entry removed");
    check(!res.promotedMigrated, "explicit IsPromoted=0 on active entry must not be overwritten");
    check(reg.exists(L"2001"), "KnownFolder ProgramFiles active entry was wrongly deleted");
    check(reg.readPromoted(L"2001") == 0u, "explicit IsPromoted=0 changed");
    check(!reg.exists(L"2002"), "old release entry remained");
}

} // namespace

int main() {
    testPruneStaleAndMigratePromotion();
    testRespectsExplicitDisableAndKnownFolderGuid();
    std::puts("tray_registry_test passed.");
    return 0;
}
