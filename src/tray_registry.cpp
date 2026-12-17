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

#include <algorithm>
#include <cstring>
#include <string_view>
#include <vector>

namespace lite {
namespace {

struct Advapi {
    HMODULE dll{};
    bool owned{};
    decltype(&RegOpenKeyExW) openKey{};
    decltype(&RegEnumKeyExW) enumKey{};
    decltype(&RegQueryValueExW) queryValue{};
    decltype(&RegSetValueExW) setValue{};
    decltype(&RegDeleteTreeW) deleteTree{};
    decltype(&RegDeleteKeyW) deleteKey{};
    decltype(&RegCloseKey) closeKey{};

    Advapi() {
        dll = GetModuleHandleW(L"advapi32.dll");
        if (!dll) {
            dll = LoadLibraryExW(L"advapi32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            owned = dll != nullptr;
        }
        openKey = proc<decltype(openKey)>("RegOpenKeyExW");
        enumKey = proc<decltype(enumKey)>("RegEnumKeyExW");
        queryValue = proc<decltype(queryValue)>("RegQueryValueExW");
        setValue = proc<decltype(setValue)>("RegSetValueExW");
        deleteTree = proc<decltype(deleteTree)>("RegDeleteTreeW");
        deleteKey = proc<decltype(deleteKey)>("RegDeleteKeyW");
        closeKey = proc<decltype(closeKey)>("RegCloseKey");
    }

    ~Advapi() {
        if (owned && dll) FreeLibrary(dll);
    }

    template <class Fn> Fn proc(const char* name) const {
        const FARPROC raw = dll ? GetProcAddress(dll, name) : nullptr;
        Fn fn{};
        static_assert(sizeof(fn) == sizeof(raw));
        if (raw) std::memcpy(&fn, &raw, sizeof(fn));
        return fn;
    }

    bool ready() const {
        return openKey && enumKey && queryValue && setValue && (deleteTree || deleteKey) && closeKey;
    }
};

bool equalsIgnoreCase(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    if (a.empty()) return true;
    return CompareStringOrdinal(a.data(), static_cast<int>(a.size()),
                                b.data(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

std::wstring readEnv(const wchar_t* name) {
    DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
    if (!needed || needed > 32768) return {};
    std::wstring value(needed, L'\0');
    const DWORD written = GetEnvironmentVariableW(name, value.data(), needed);
    if (!written || written >= needed) return {};
    value.resize(written);
    return value;
}

std::wstring_view leafName(std::wstring_view path) {
    const auto pos = path.find_last_of(L"\\/");
    return pos == std::wstring_view::npos ? path : path.substr(pos + 1);
}

bool isManagedTrayBinaryName(std::wstring_view leaf) {
    return equalsIgnoreCase(leaf, L"ok-ap-tray.exe");
}

bool expandKnownFolderPrefix(const std::wstring& raw, std::wstring& expanded) {
    if (raw.empty()) return false;
    if (raw.front() != L'{') {
        expanded = raw;
        return true;
    }
    const auto close = raw.find(L'}');
    if (close == std::wstring::npos) return false;
    const std::wstring_view guid(raw.data(), close + 1);
    std::wstring base;
    if (equalsIgnoreCase(guid, L"{6D809377-6AF0-444B-8957-A3773F02200E}")) {
        base = readEnv(L"ProgramW6432");
        if (base.empty()) base = readEnv(L"ProgramFiles");
    } else if (equalsIgnoreCase(guid, L"{7C5A40EF-A0FB-4BFC-874A-C0F2E0B9FA8E}")) {
        base = readEnv(L"ProgramFiles(x86)");
    } else if (equalsIgnoreCase(guid, L"{F38BF404-1D43-42F2-9305-67DE0B28FC23}")) {
        base = readEnv(L"SystemRoot");
    } else if (equalsIgnoreCase(guid, L"{1AC14E77-02E7-4E5D-B744-2EB1AE5198B7}")) {
        base = readEnv(L"SystemRoot");
        if (!base.empty()) base += L"\\System32";
    } else if (equalsIgnoreCase(guid, L"{D65231B0-B2F1-4857-A4CE-A8E7C6EA7D27}")) {
        base = readEnv(L"SystemRoot");
        if (!base.empty()) base += L"\\SysWOW64";
    }
    if (base.empty()) return false;
    while (!base.empty() && (base.back() == L'\\' || base.back() == L'/')) base.pop_back();
    std::wstring_view rest(raw.data() + close + 1, raw.size() - close - 1);
    while (!rest.empty() && (rest.front() == L'\\' || rest.front() == L'/')) rest.remove_prefix(1);
    expanded = base;
    if (!rest.empty()) {
        expanded.push_back(L'\\');
        expanded.append(rest.data(), rest.size());
    }
    return true;
}

bool normalizeComparablePath(const std::wstring& rawInput, std::wstring& normalized) {
    std::wstring path;
    if (!expandKnownFolderPrefix(rawInput, path) || path.empty()) return false;
    std::replace(path.begin(), path.end(), L'/', L'\\');
    if (path.size() >= 8 && equalsIgnoreCase(std::wstring_view(path.data(), 8), L"\\\\?\\UNC\\")) {
        path = L"\\\\" + path.substr(8);
    } else if (path.size() >= 4 && std::wstring_view(path.data(), 4) == L"\\\\?\\") {
        path.erase(0, 4);
    }
    const bool rootedDrive = path.size() >= 3 &&
        ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) &&
        path[1] == L':' && path[2] == L'\\';
    const bool uncPath = path.size() >= 2 && path[0] == L'\\' && path[1] == L'\\';
    if (rootedDrive || uncPath) {
        const DWORD needed = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
        if (needed > 1 && needed <= 32768) {
            std::wstring full(needed, L'\0');
            const DWORD written = GetFullPathNameW(path.c_str(), needed, full.data(), nullptr);
            if (written > 0 && written < needed) {
                full.resize(written);
                path = std::move(full);
            }
        }
    }
    while (path.size() > 3 && path.back() == L'\\') path.pop_back();
    normalized = std::move(path);
    return !normalized.empty();
}

bool readRegistryString(const Advapi& adv, HKEY key, const wchar_t* valueName, std::wstring& out) {
    DWORD type = 0;
    DWORD bytes = 0;
    if (adv.queryValue(key, valueName, nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS) return false;
    if ((type != REG_SZ && type != REG_EXPAND_SZ) || bytes < sizeof(wchar_t) || bytes > 65536) return false;
    std::wstring buf((bytes + sizeof(wchar_t) - 1) / sizeof(wchar_t), L'\0');
    DWORD readBytes = static_cast<DWORD>(buf.size() * sizeof(wchar_t));
    if (adv.queryValue(key, valueName, nullptr, &type, reinterpret_cast<LPBYTE>(buf.data()), &readBytes) != ERROR_SUCCESS)
        return false;
    buf.resize(readBytes / sizeof(wchar_t));
    while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
    out = std::move(buf);
    return !out.empty();
}

std::wstring currentProcessExecutablePath() {
    for (DWORD cap = MAX_PATH; cap <= 32768; cap *= 2) {
        std::wstring buf(cap, L'\0');
        const DWORD len = GetModuleFileNameW(nullptr, buf.data(), cap);
        if (!len) return {};
        if (len < cap) {
            buf.resize(len);
            return buf;
        }
    }
    return {};
}

} // namespace

TrayRegistryPruneResult pruneTrayNotifyIconSettings(const std::wstring& currentExecutable,
                                                    const wchar_t* registryRoot) {
    TrayRegistryPruneResult result{};
    if (currentExecutable.empty() || !registryRoot || !*registryRoot) return result;

    std::wstring currentNorm;
    if (!normalizeComparablePath(currentExecutable, currentNorm)) return result;
    if (!isManagedTrayBinaryName(leafName(currentNorm))) return result;

    Advapi adv;
    if (!adv.ready()) return result;

    HKEY root{};
    if (adv.openKey(HKEY_CURRENT_USER, registryRoot, 0, KEY_READ | KEY_WRITE, &root) != ERROR_SUCCESS || !root)
        return result;

    struct ActiveKey {
        std::wstring name;
        bool hasPromoted{};
    };
    std::vector<std::wstring> subkeys;
    for (DWORD index = 0;; ++index) {
        wchar_t name[256]{};
        DWORD nameChars = static_cast<DWORD>(std::size(name));
        const LSTATUS status = adv.enumKey(root, index, name, &nameChars, nullptr, nullptr, nullptr, nullptr);
        if (status == ERROR_NO_MORE_ITEMS) break;
        if (status != ERROR_SUCCESS) break;
        subkeys.emplace_back(name, nameChars);
    }

    std::vector<ActiveKey> activeKeys;
    std::vector<std::wstring> staleKeys;
    bool anyStalePromoted = false;

    for (const auto& subName : subkeys) {
        HKEY sub{};
        if (adv.openKey(root, subName.c_str(), 0, KEY_QUERY_VALUE, &sub) != ERROR_SUCCESS || !sub) continue;

        std::wstring execRaw;
        std::wstring entryNorm;
        const bool validPath = readRegistryString(adv, sub, L"ExecutablePath", execRaw) &&
                               normalizeComparablePath(execRaw, entryNorm);
        DWORD promotedType = 0;
        DWORD promotedVal = 0;
        DWORD promotedBytes = sizeof(promotedVal);
        const bool hasPromoted = adv.queryValue(sub, L"IsPromoted", nullptr, &promotedType,
                                                reinterpret_cast<LPBYTE>(&promotedVal), &promotedBytes) == ERROR_SUCCESS &&
                                 promotedType == REG_DWORD && promotedBytes == sizeof(DWORD);
        adv.closeKey(sub);

        if (!validPath || !isManagedTrayBinaryName(leafName(entryNorm))) continue;

        if (equalsIgnoreCase(entryNorm, currentNorm)) {
            activeKeys.push_back({subName, hasPromoted});
        } else {
            staleKeys.push_back(subName);
            if (hasPromoted && promotedVal != 0) anyStalePromoted = true;
        }
    }

    for (const auto& stale : staleKeys) {
        const LSTATUS deleted = adv.deleteTree ? adv.deleteTree(root, stale.c_str())
                                               : adv.deleteKey(root, stale.c_str());
        if (deleted == ERROR_SUCCESS) ++result.removed;
    }

    if (anyStalePromoted) {
        for (const auto& active : activeKeys) {
            if (active.hasPromoted) continue;
            HKEY sub{};
            if (adv.openKey(root, active.name.c_str(), 0, KEY_SET_VALUE, &sub) == ERROR_SUCCESS && sub) {
                const DWORD promoted = 1;
                if (adv.setValue(sub, L"IsPromoted", 0, REG_DWORD,
                                 reinterpret_cast<const BYTE*>(&promoted), sizeof(promoted)) == ERROR_SUCCESS) {
                    result.promotedMigrated = true;
                }
                adv.closeKey(sub);
            }
        }
    }

    adv.closeKey(root);
    return result;
}

void pruneCurrentProcessTrayRegistry() {
    wchar_t skip[8]{};
    const DWORD n = GetEnvironmentVariableW(L"OKAP_SKIP_TRAY_PRUNE", skip, static_cast<DWORD>(std::size(skip)));
    if (n > 0 && !(n == 1 && skip[0] == L'0')) return;
    const auto exe = currentProcessExecutablePath();
    if (!exe.empty()) pruneTrayNotifyIconSettings(exe);
}

} // namespace lite
