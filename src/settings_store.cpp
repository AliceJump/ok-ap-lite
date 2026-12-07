#include "settings_store.h"
#include "import/settings_merge.h"
#include "unit_interval.h"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cwchar>
#include <string>
#include <algorithm>
#include <cmath>
#include <cerrno>
#include <limits>
#include <type_traits>
#include <vector>

namespace lite {

namespace {
template <class Options, class Visitor> bool visitStar(Options& o, OptionId id, Visitor visit) {
    switch (id) {
    case OptionId::Green:
        visit(o.green);
        return true;
    case OptionId::Yellow:
        visit(o.yellow);
        return true;
    case OptionId::Red:
        visit(o.red);
        return true;
    case OptionId::RequireArc:
        visit(o.requireArc);
        return true;
    case OptionId::MinArea:
        visit(o.minArea);
        return true;
    case OptionId::HitFrames:
        visit(o.hitFrames);
        return true;
    case OptionId::CooldownMs:
        visit(o.cooldownMs);
        return true;
    case OptionId::HoldMs:
        visit(o.holdMs);
        return true;
    case OptionId::AfterMs:
        visit(o.afterMs);
        return true;
    case OptionId::ClickLog:
        visit(o.clickLog);
        return true;
    case OptionId::StarDebug:
        visit(o.drawDebug);
        return true;
    default:
        return false;
    }
}
template <class Options, class Visitor> bool visitOption(Options& o, OptionId id, Visitor visit) {
    switch (id) {
    case OptionId::SprintCharacters:
        visit(o.sprint.characterCount);
        return true;
    case OptionId::SprintInterval:
        visit(o.sprint.sprintIntervalMs);
        return true;
    case OptionId::SwitchInterval:
        visit(o.sprint.switchIntervalMs);
        return true;
    case OptionId::SprintAfterSwitch:
        visit(o.sprint.afterSwitchDelayMs);
        return true;
    case OptionId::Rhythm:
        visit(o.minigames.rhythm);
        return true;
    case OptionId::InputDelay:
        visit(o.minigames.inputDelayMs);
        return true;
    case OptionId::Treasure:
        visit(o.minigames.treasure);
        return true;
    case OptionId::TreasureDebug:
        visit(o.minigames.treasureOptions.drawDebug);
        return true;
    case OptionId::Jenga:
        visit(o.minigames.jenga);
        return true;
    case OptionId::JengaLead:
        visit(o.minigames.jengaOptions.inputLeadMs);
        return true;
    case OptionId::JengaFall:
        visit(o.minigames.jengaFallMs);
        return true;
    case OptionId::JengaDrift:
        visit(o.minigames.jengaDriftMs);
        return true;
    case OptionId::TreasureStable:
        visit(o.minigames.treasureOptions.stableFrames);
        return true;
    case OptionId::TreasureTolerance:
        visit(o.minigames.treasureOptions.positionTolerance);
        return true;
    case OptionId::TreasureCalibration:
        visit(o.minigames.treasureOptions.calibrationTimeoutMs);
        return true;
    case OptionId::TreasureDisappear:
        visit(o.minigames.treasureOptions.disappearanceMs);
        return true;
    case OptionId::TreasureDisappearTimeout:
        visit(o.minigames.treasureOptions.disappearanceTimeoutMs);
        return true;
    case OptionId::TreasurePresence:
        visit(o.minigames.treasureOptions.presenceThreshold);
        return true;
    case OptionId::TreasureCompletion:
        visit(o.minigames.treasureOptions.completionMs);
        return true;
    case OptionId::TreasureRetries:
        visit(o.minigames.treasureOptions.retryLimit);
        return true;
    case OptionId::TreasureKeyTimeout:
        visit(o.minigames.treasureOptions.keyTimeoutMs);
        return true;
    case OptionId::TreasureRunTimeout:
        visit(o.minigames.treasureOptions.runTimeoutMs);
        return true;
    case OptionId::TreasureInterval:
        visit(o.minigames.treasureOptions.intervalMs);
        return true;
    case OptionId::CollectMining:
        visit(o.collection.mining);
        return true;
    case OptionId::CollectLogging:
        visit(o.collection.logging);
        return true;
    case OptionId::CollectPickup:
        visit(o.collection.pickup);
        return true;
    case OptionId::CollectNameFilter:visit(o.collection.filterNames);return true;
    case OptionId::Language:
        visit(o.language);
        return true;
    case OptionId::UiLanguage:visit(o.uiLanguage);return true;
    case OptionId::ThemePack:visit(o.themePack);return true;
    case OptionId::UidBlur:
        visit(o.uidBlur);
        return true;
    case OptionId::UidAlgorithm:
        visit(o.uidAlgorithm);
        return true;
    case OptionId::UidInterval:
        visit(o.uidIntervalMs);
        return true;
    case OptionId::CaptureMode:
        visit(o.captureMode);
        return true;
    case OptionId::LaunchDX11:
        visit(o.launchDX11);
        return true;
    case OptionId::AutoStartGame:visit(o.autoStartGame);return true;
    case OptionId::AutoRecordGamePath:visit(o.autoRecordGamePath);return true;
    case OptionId::SystemNotifications:visit(o.systemNotifications);return true;
    case OptionId::ExitWhenGameExits:visit(o.exitWhenGameExits);return true;
    case OptionId::MuteWhenBackground:visit(o.muteWhenBackground);return true;
    case OptionId::StartStopKey:visit(o.startStopKey);return true;
    case OptionId::TriggerInterval:visit(o.triggerIntervalMs);return true;
    case OptionId::DailyHome:
        visit(o.daily.home);
        return true;
    case OptionId::DailyCommission:
        visit(o.daily.commission);
        return true;
    case OptionId::DailyClaim:
        visit(o.daily.claim);
        return true;
    case OptionId::DailyReport:
        visit(o.daily.report);
        return true;
    case OptionId::DailyOpenReport:
        visit(o.daily.openReport);
        return true;
    case OptionId::DailyMulti:
        visit(o.daily.multi);
        return true;
    case OptionId::DailyIndependent:
        visit(o.daily.independent);
        return true;
    case OptionId::CommissionAuto:
        visit(o.commission.gameAuto);
        return true;
    case OptionId::ClaimDeleteMail:
        visit(o.claim.deleteReadMail);
        return true;
    case OptionId::HomeOrderNormal:
        visit(o.submitNormalOrders);
        return true;
    case OptionId::RouteRepeat:
        visit(o.route.repeat);
        return true;
    case OptionId::DebugShotDelay:
        visit(o.debug.screenshotDelayMs);
        return true;
    case OptionId::DebugMethod:
        visit(o.debug.method);
        return true;
    case OptionId::DebugV:
        visit(o.debug.bandThresholds.minValue);
        return true;
    case OptionId::DebugS:
        visit(o.debug.bandThresholds.maxSaturation);
        return true;
    case OptionId::DebugHeight:
        visit(o.debug.bandThresholds.minHeight);
        return true;
    case OptionId::DebugWidth:
        visit(o.debug.bandThresholds.maxWidth);
        return true;
    case OptionId::DebugAspect:
        visit(o.debug.bandThresholds.minAspect);
        return true;
    case OptionId::DebugRejected:
        visit(o.debug.showRejected);
        return true;
    case OptionId::DebugOverlay:
        visit(o.debug.autoOverlay);
        return true;
    case OptionId::DebugSaveBands:
        visit(o.debug.saveBands);
        return true;
    case OptionId::DebugBandDuration:
        visit(o.debug.bandDurationMs);
        return true;
    case OptionId::DebugBandInterval:
        visit(o.debug.bandIntervalMs);
        return true;
    case OptionId::DebugPage:
        visit(o.debug.target);
        return true;
    case OptionId::DebugTimeout:
        visit(o.debug.timeoutMs);
        return true;
    case OptionId::DebugSettle:
        visit(o.debug.settleMs);
        return true;
    default:
        return visitStar(o.star, id, visit);
    }
}
int units(OptionId id) {
    if (id == OptionId::TreasurePresence)
        return 1000000;
    if (id == OptionId::DebugAspect)
        return 1000;
    return 1;
}
bool inRange(OptionId id, int value) {
    const auto* spec = optionSpec(id);
    return spec && value >= spec->min && value <= spec->max;
}
template <class O> auto textSlot(O& o, OptionId id) -> decltype(&o.collection.pickupBlacklist) {
    switch (id) {
    case OptionId::GameExecutable:
        return &o.gameExecutable;
    case OptionId::PickupRules:
        return &o.collection.pickupBlacklist;
    case OptionId::MiningRules:
        return &o.collection.miningBlacklist;
    case OptionId::LoggingRules:
        return &o.collection.loggingBlacklist;
    case OptionId::RouteQueue:
        return &o.route.queue;
    default:
        return nullptr;
    }
}
} // namespace

int StarOptions::get(OptionId id) const {
    int value = 0;
    visitStar(*this, id, [&](auto v) { value = static_cast<int>(v); });
    return value;
}
bool StarOptions::set(OptionId id, int value) {
    return inRange(id, value) &&
           visitStar(*this, id, [&](auto& v) { v = static_cast<std::decay_t<decltype(v)>>(value); });
}
int TaskOptions::get(OptionId id) const {
    if (id == OptionId::TeleportPoint) return waypoints::indexOf(debug.teleportPoint);
    if (id == OptionId::CommissionStage) {
        for (auto c : commissionChoices)
            if (commission.stage == c.label)
                return c.value;
        return 0;
    }
    int value = 0;
    visitOption(*this, id, [&](auto v) {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_floating_point_v<T>)
            value = static_cast<int>(std::lround(v * units(id)));
        else
            value = static_cast<int>(v);
    });
    return value;
}
bool TaskOptions::set(OptionId id, int value) {
    if (!inRange(id, value))
        return false;
    if (id == OptionId::TeleportPoint) {
        debug.teleportPoint = waypoints::destinations[value].key;
        return true;
    }
    if (id == OptionId::CommissionStage) {
        commission.stage = optionChoiceLabel(id, value);
        return true;
    }
    return visitOption(*this, id, [&](auto& v) {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_floating_point_v<T>)
            v = static_cast<T>(value) / units(id);
        else
            v = static_cast<T>(value);
    });
}
const std::wstring* TaskOptions::text(OptionId id) const {
    return textSlot(*this, id);
}
bool TaskOptions::setText(OptionId id, const std::wstring& value) {
    auto* field = textSlot(*this, id);
    if (!field)
        return false;
    *field = value;
    return true;
}

namespace {
TaskGroup debugGroup(OptionId id) {
    if(id==OptionId::DebugShotDelay)return TaskGroup::debugScreenshot;
    if(id==OptionId::DebugMethod)return TaskGroup::debugInteraction;
    if(id==OptionId::TeleportPoint)return TaskGroup::debugTeleport;
    if(id>=OptionId::DebugV && id<=OptionId::DebugBandInterval)return TaskGroup::debugBands;
    if(id>=OptionId::DebugPage && id<=OptionId::DebugSettle)return TaskGroup::debugNavigation;
    return TaskGroup::none;
}
template<class Visit> void groupFields(TaskGroup group,Visit visit) {
    auto scan=[&](const auto& specs){for(const auto& spec:specs)if(*spec.key)visit(spec);};
    switch(group) {
    case TaskGroup::starLink: scan(starOptionSpecs);break;
    case TaskGroup::sprint: scan(sprintOptionSpecs);break;
    case TaskGroup::minigame: scan(minigameOptionSpecs);break;
    case TaskGroup::collection: scan(collectionOptionSpecs);break;
    case TaskGroup::general:
        for (const auto& spec : generalOptionSpecs)
            if (*spec.key && spec.id != OptionId::GameExecutable && spec.id != OptionId::UiLanguage)
                visit(spec);
        break;
    case TaskGroup::daily: scan(dailyOptionSpecs);break;
    case TaskGroup::commission: scan(commissionOptionSpecs);break;
    case TaskGroup::claim: scan(claimOptionSpecs);break;
    case TaskGroup::homeOrders: scan(orderOptionSpecs);break;
    case TaskGroup::runRoute: scan(routeOptionSpecs);break;
    case TaskGroup::debugTeleport:case TaskGroup::debugScreenshot:case TaskGroup::debugInteraction:case TaskGroup::debugBands:case TaskGroup::debugNavigation:
        for(const auto& spec:diagnosticSpecs)if(debugGroup(spec.id)==group)visit(spec);
        break;
    default:break;
    }
}
} // namespace
TaskGroup optionGroup(OptionId id) {
    if(id==OptionId::CharacterLibrary)return TaskGroup::combat;
    if(id==OptionId::AccountList || id==OptionId::AccountOverrides)return TaskGroup::daily;
    if(id==OptionId::RouteManager)return TaskGroup::runRoute;
    if(id==OptionId::LaunchGame || id==OptionId::ThemePack)return TaskGroup::general;
    if(const auto g=debugGroup(id);g!=TaskGroup::none)return g;
    for(auto group:{TaskGroup::starLink,TaskGroup::sprint,TaskGroup::minigame,TaskGroup::collection,
                     TaskGroup::general,TaskGroup::daily,TaskGroup::commission,TaskGroup::claim,TaskGroup::homeOrders,TaskGroup::runRoute}) {
        bool found=false;groupFields(group,[&](const OptionSpec& s){found|=s.id==id;});
        if(found)return group;
    }
    return TaskGroup::none;
}
bool groupModified(const TaskOptions& options,TaskGroup group) {
    const TaskOptions defaults;
    if(group==TaskGroup::commission && options.commission.stage!=defaults.commission.stage)return true;
    if(group==TaskGroup::minigame && options.minigames.treasureOptions.presenceThreshold!=defaults.minigames.treasureOptions.presenceThreshold)return true;
    if(group==TaskGroup::debugBands && (options.debug.bandThresholds.minAspect!=defaults.debug.bandThresholds.minAspect ||
       options.debug.bandThresholds.minArea!=defaults.debug.bandThresholds.minArea ||
       options.debug.bandThresholds.edgeMargin!=defaults.debug.bandThresholds.edgeMargin))return true;
    bool changed=false;
    groupFields(group,[&](const OptionSpec& spec){
        if(auto* s=options.text(spec.id))changed|=*s!=*defaults.text(spec.id);
        else changed|=options.get(spec.id)!=defaults.get(spec.id);
    });
    return changed;
}
bool resetGroup(TaskOptions& options,TaskGroup group) {
    if(!groupModified(options,group))return false;
    const TaskOptions defaults;
    // AccountStore and the character library have separate ownership. A task
    // reset applies only to its declared values, including hidden tuning.
    groupFields(group,[&](const OptionSpec& spec){
        if(auto* s=defaults.text(spec.id))options.setText(spec.id,*s);
        else options.set(spec.id,defaults.get(spec.id));
    });
    if(group==TaskGroup::minigame)options.minigames.treasureOptions=defaults.minigames.treasureOptions;
    if(group==TaskGroup::debugBands)options.debug.bandThresholds=defaults.debug.bandThresholds;
    return true;
}

namespace {

std::wstring appFolder(bool create) {
    const DWORD size = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
    if (!size)
        return {};
    std::wstring folder(size, L'\0');
    const DWORD used = GetEnvironmentVariableW(L"LOCALAPPDATA", folder.data(), size);
    if (!used || used >= size)
        return {};
    folder.resize(used);
    folder += L"\\ok-ap-lite";
    if (create && !CreateDirectoryW(folder.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        return {};
    return folder;
}

bool writeAll(HANDLE file, const void* data, DWORD size) {
    DWORD written{};
    return WriteFile(file, data, size, &written, nullptr) && written == size;
}

int readInteger(const std::wstring& path, const wchar_t* section, const wchar_t* key, int fallback) {
    wchar_t text[32]{};
    const auto length = GetPrivateProfileStringW(section, key, L"", text, 32, path.c_str());
    if (!length || length >= 31)
        return fallback;
    wchar_t* end{};
    const long value = wcstol(text, &end, 10);
    return end != text && *end == 0 ? static_cast<int>(value) : fallback;
}

class FileLock {
public:
    explicit FileLock(const wchar_t* file) {
        std::wstring name = L"Local\\OkApLiteWrite-";
        name += file;
        handle = CreateMutexW(nullptr, FALSE, name.c_str());
        if (handle) {
            const auto state = WaitForSingleObject(handle, 5000);
            acquired = state == WAIT_OBJECT_0 || state == WAIT_ABANDONED;
        }
    }
    ~FileLock() {
        if (acquired)
            ReleaseMutex(handle);
        if (handle)
            CloseHandle(handle);
    }
    explicit operator bool() const { return acquired; }
    FileLock(const FileLock&) = delete;

private:
    HANDLE handle{};
    bool acquired{};
};

bool saveIni(const wchar_t* name, const std::wstring& contents) {
    FileLock guard(name);
    if (!guard || contents.size() > std::numeric_limits<DWORD>::max() / sizeof(wchar_t))
        return false;
    const auto folder = appFolder(true);
    if (folder.empty())
        return false;
    const auto path = folder + L"\\" + name;
    const auto temp = path + L".tmp";
    HANDLE file =
        CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    const bool written = writeAll(file, contents.data(), static_cast<DWORD>(contents.size() * sizeof(wchar_t)));
    const bool closed = CloseHandle(file) != FALSE;
    if (written && closed &&
        MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temp.c_str());
    return false;
}

// @text:"..." fits on one INI line and leaves ordinary Unicode visible when
// editing by hand. The closing quote protects trailing spaces from INI readers.
std::wstring encodeText(const std::wstring& value) {
    std::wstring out = L"@text:\"";
    constexpr wchar_t hex[] = L"0123456789abcdef";
    for (wchar_t c : value) {
        switch (c) {
        case L'\\':
            out += L"\\\\";
            break;
        case L'"':
            out += L"\\\"";
            break;
        case L'\n':
            out += L"\\n";
            break;
        case L'\r':
            out += L"\\r";
            break;
        case L'\t':
            out += L"\\t";
            break;
        default:
            if (c < 32 || (c >= 0xd800 && c <= 0xdfff)) {
                out += L"\\u";
                for (int shift : {12, 8, 4, 0})
                    out += hex[(c >> shift) & 15];
            } else
                out += c;
        }
    }
    out += L'"';
    return out;
}
std::wstring decodeText(const std::wstring& raw) {
    if (raw.size() < 8 || raw.compare(0, 7, L"@text:\"") || raw.back() != L'"')
        return raw;
    std::wstring out;
    for (std::size_t i = 7; i + 1 < raw.size(); ++i) {
        wchar_t c = raw[i];
        if (c != L'\\') {
            out += c;
            continue;
        }
        if (++i + 1 >= raw.size())
            return raw;
        c = raw[i];
        if (c == L'r')
            out += L'\r';
        else if (c == L'n')
            out += L'\n';
        else if (c == L't')
            out += L'\t';
        else if (c == L'"' || c == L'\\')
            out += c;
        else if (c == L'u' && i + 5 < raw.size()) {
            unsigned value = 0;
            for (int j = 0; j < 4; ++j) {
                const auto ch = raw[++i];
                int n = (ch >= L'0' && ch <= L'9')   ? ch - L'0'
                        : (ch >= L'a' && ch <= L'f') ? ch - L'a' + 10
                        : (ch >= L'A' && ch <= L'F') ? ch - L'A' + 10
                                                     : -1;
                if (n < 0)
                    return raw;
                value = value * 16 + static_cast<unsigned>(n);
            }
            out += static_cast<wchar_t>(value);
        } else
            return raw;
    }
    return out;
}
std::wstring_view trim(std::wstring_view s) {
    const auto a = s.find_first_not_of(L" \t"), b = s.find_last_not_of(L" \t");
    return a == s.npos ? std::wstring_view{} : s.substr(a, b - a + 1);
}
bool equalName(std::wstring_view a, std::wstring_view b) {
    return a.size() == b.size() &&
           (a.empty() || CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(),
                                              static_cast<int>(b.size()), TRUE) == CSTR_EQUAL);
}

class SettingsDocument {
public:
    explicit SettingsDocument(const std::wstring& path) {
        HANDLE file =
            CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            const DWORD err = GetLastError();
            readable = err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
            return;
        }
        LARGE_INTEGER size{};
        bool ok = GetFileSizeEx(file, &size) && size.QuadPart >= 0 &&
                  size.QuadPart <= std::numeric_limits<int>::max();
        std::vector<unsigned char> bytes(ok ? static_cast<std::size_t>(size.QuadPart) : 0);
        DWORD got{};
        if (ok && !bytes.empty())
            ok = ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &got, nullptr) &&
                 got == bytes.size();
        CloseHandle(file);
        if (!ok) {
            readable = false;
            return;
        }
        parse(bytes);
    }
    explicit SettingsDocument(const std::vector<unsigned char>& bytes) { parse(bytes); }
private:
    void parse(const std::vector<unsigned char>& bytes) {
        std::wstring data;
        if (bytes.size() >= 2 &&
            ((bytes[0] == 0xff && bytes[1] == 0xfe) || (bytes[0] == 0xfe && bytes[1] == 0xff))) {
            if (bytes.size() % 2) {
                readable = false;
                return;
            }
            const bool little = bytes[0] == 0xff;
            data.reserve(bytes.size() / 2 - 1);
            for (std::size_t i = 2; i < bytes.size(); i += 2)
                data += static_cast<wchar_t>(little ? (bytes[i] | (bytes[i + 1] << 8))
                                                    : (bytes[i + 1] | (bytes[i] << 8)));
        } else if (!bytes.empty()) {
            const int bom =
                bytes.size() >= 3 && bytes[0] == 0xef && bytes[1] == 0xbb && bytes[2] == 0xbf ? 3 : 0;
            const int count = static_cast<int>(bytes.size()) - bom;
            const auto* src = reinterpret_cast<const char*>(bytes.data()) + bom;
            UINT cp = CP_UTF8;
            DWORD flags = MB_ERR_INVALID_CHARS;
            int n = count ? MultiByteToWideChar(cp, flags, src, count, nullptr, 0) : 0;
            if (count && !n) {
                cp = CP_ACP;
                flags = 0;
                n = MultiByteToWideChar(cp, flags, src, count, nullptr, 0);
            }
            if (count && !n) {
                readable = false;
                return;
            }
            data.resize(n);
            if (n)
                MultiByteToWideChar(cp, flags, src, count, data.data(), n);
        }
        std::size_t i = 0;
        while (i < data.size()) {
            const auto end = data.find_first_of(L"\r\n", i);
            if (end == data.npos) {
                lines.push_back(data.substr(i));
                break;
            }
            lines.push_back(data.substr(i, end - i));
            i = end + 1;
            if (data[end] == L'\r' && i < data.size() && data[i] == L'\n')
                ++i;
        }
    }
public:
    std::optional<std::wstring> get(std::wstring_view section, std::wstring_view key) const {
        auto result = locate(section, key);
        if (result.entry == lines.size())
            return {};
        const auto& line = lines[result.entry];
        return line.substr(line.find(L'=') + 1);
    }
    void set(std::wstring_view section, const wchar_t* key, const std::wstring& value) {
        const auto found = locate(section, key);
        auto replacement = std::wstring(key) + L"=" + value;
        if (found.entry != lines.size())
            lines[found.entry] = std::move(replacement);
        else {
            if (!found.hasSection) {
                if (!lines.empty() && !lines.back().empty())
                    lines.emplace_back();
                lines.push_back(L"[" + std::wstring(section) + L"]");
                lines.push_back(std::move(replacement));
            } else
                lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(found.end), std::move(replacement));
        }
    }
    bool empty() const { return lines.empty(); }
    bool hasTopGuide() const {
        for (std::size_t i = 0; i < lines.size() && i < 6; ++i) {
            if (lines[i].find(L"高级参数") != std::wstring::npos) return true;
        }
        return false;
    }
    void ensureTopGuide() {
        if (hasTopGuide()) return;
        static constexpr wchar_t kGuide[] = L"; ok-ap-lite 配置文件 — 取消行首分号 (;) 即可启用并修改未在极简界面中显示的高级参数";
        lines.insert(lines.begin(), kGuide);
        if (lines.size() > 1 && !lines[1].empty())
            lines.insert(lines.begin() + 1, std::wstring{});
    }
    bool ensureCommentedGuide(std::wstring_view section, const wchar_t* key, const std::wstring& defaultValue,
                              const wchar_t* label, const wchar_t* description) {
        const auto found = locate(section, key);
        if (found.entry != lines.size()) return false;
        const std::size_t keyLen = std::wcslen(key);
        if (found.hasSection) {
            bool inSec = false;
            for (std::size_t i = 0; i < found.end && i < lines.size(); ++i) {
                auto line = trim(lines[i]);
                if (!inSec) {
                    if (!line.empty() && line.front() == L'[' && line.back() == L']' &&
                        equalName(trim(line.substr(1, line.size() - 2)), section))
                        inSec = true;
                    continue;
                }
                if (line.empty()) continue;
                if (line.front() == L';' || line.front() == L'#') {
                    auto inner = trim(line.substr(1));
                    while (!inner.empty() && (inner.front() == L';' || inner.front() == L'#'))
                        inner = trim(inner.substr(1));
                    if (inner.size() > keyLen && equalName(inner.substr(0, keyLen), key)) {
                        auto rest = trim(inner.substr(keyLen));
                        if (!rest.empty() && rest.front() == L'=') return false;
                    }
                }
            }
        }
        std::wstring entry = L"; ";
        entry += key;
        entry += L"=";
        entry += defaultValue;
        if (label && *label) {
            entry += L" ; ";
            entry += label;
            if (description && *description) {
                entry += L"：";
                entry += description;
            }
        }
        if (!found.hasSection) {
            if (!lines.empty() && !lines.back().empty()) lines.emplace_back();
            lines.push_back(L"[" + std::wstring(section) + L"]");
            lines.push_back(std::move(entry));
        } else {
            std::size_t insertPos = found.end;
            while (insertPos > 0 && trim(lines[insertPos - 1]).empty()) --insertPos;
            lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(insertPos), std::move(entry));
        }
        return true;
    }
    std::wstring serialize() const {
        std::wstring out = L"\uFEFF";
        for (const auto& line : lines) {
            out += line;
            out += L"\r\n";
        }
        return out;
    }
    bool readable = true;

private:
    struct Location {
        std::size_t entry, end;
        bool hasSection;
    };
    std::vector<std::wstring> lines;
    Location locate(std::wstring_view section, std::wstring_view key) const {
        bool in = false;
        for (std::size_t i = 0; i < lines.size(); ++i) {
            auto line = trim(lines[i]);
            if (line.empty() || line.front() == L';' || line.front() == L'#')
                continue;
            if (line.front() == L'[' && line.back() == L']') {
                if (in)
                    return {lines.size(), i, true};
                in = equalName(trim(line.substr(1, line.size() - 2)), section);
            } else if (in) {
                const auto equal = line.find(L'=');
                if (equal != line.npos && equalName(trim(line.substr(0, equal)), key))
                    return {i, i, true};
            }
        }
        return {lines.size(), lines.size(), in};
    }
};
struct SettingsSection {
    const wchar_t* name;
    const OptionSpec* first;
    const OptionSpec* last;
    template <std::size_t N>
    constexpr SettingsSection(const wchar_t* section, const OptionSpec (&options)[N])
        : name(section), first(options), last(options + N) {}
    const OptionSpec* begin() const { return first; }
    const OptionSpec* end() const { return last; }
};
constexpr SettingsSection sections[]{
    {L"StarLink", starOptionSpecs}, {L"Sprint", sprintOptionSpecs}, {L"Minigame", minigameOptionSpecs},
    {L"Collection", collectionOptionSpecs}, {L"General", generalOptionSpecs}, {L"Daily", dailyOptionSpecs},
    {L"Commission", commissionOptionSpecs}, {L"Claim", claimOptionSpecs}, {L"HomeOrders", orderOptionSpecs},
    {L"Routes", routeOptionSpecs}, {L"Diagnostics", diagnosticSpecs}
};
struct SwitchField {
    const wchar_t* key;
    bool TaskSwitches::* flag;
};
constexpr SwitchField switches[]{{L"Dialogs", &TaskSwitches::dialogs},   {L"StarLink", &TaskSwitches::star},
                                 {L"Pickup", &TaskSwitches::pickup},     {L"Sprint", &TaskSwitches::sprint},
                                 {L"Minigame", &TaskSwitches::minigame}, {L"Combat", &TaskSwitches::combat}};
std::optional<int> numberValue(const std::wstring& raw) {
    std::wstring text(trim(raw));
    if (text.size() >= 2 && (text.front() == L'"' || text.front() == L'\'') && text.front() == text.back())
        text = text.substr(1, text.size() - 2);
    wchar_t* end{};
    errno = 0;
    const long long value = std::wcstoll(text.c_str(), &end, 10);
    if (end == text.c_str() || *end || errno == ERANGE || value < std::numeric_limits<int>::min() ||
        value > std::numeric_limits<int>::max())
        return {};
    return static_cast<int>(value);
}
bool savedFlag(const SettingsDocument& doc, const wchar_t* section, const wchar_t* key) {
    auto raw = doc.get(section, key);
    return raw && numberValue(*raw).value_or(0) != 0;
}
std::optional<double> readThreshold(const std::wstring& raw) {
    return unit_interval::parse(std::wstring(trim(raw)));
}
bool sameOption(const TaskOptions& a, const TaskOptions& b, const OptionSpec& spec) {
    if (spec.id == OptionId::TreasurePresence)
        return unit_interval::equal(a.minigames.treasureOptions.presenceThreshold,
                                    b.minigames.treasureOptions.presenceThreshold);
    if (spec.id == OptionId::CommissionStage) return a.commission.stage == b.commission.stage;
    if (const auto* text = a.text(spec.id)) return *text == *b.text(spec.id);
    return a.get(spec.id) == b.get(spec.id);
}
std::optional<std::wstring> optionValue(const TaskOptions& options, const OptionSpec& spec) {
    if(spec.id==OptionId::StartStopKey)return options.startStopKey?optionChoiceLabel(spec.id,options.startStopKey):L"None";
    if (spec.id == OptionId::CommissionStage)
        return options.commission.stage;
    if (spec.id == OptionId::TeleportPoint) return options.debug.teleportPoint;
    if (spec.id == OptionId::TreasurePresence) return unit_interval::format(options.minigames.treasureOptions.presenceThreshold);
    if (const auto* text = options.text(spec.id))
        return encodeText(*text);
    return std::to_wstring(options.get(spec.id));
}
bool writeSettingsIni(const TaskOptions& options, const TaskSwitches& tasks, bool pinned) {
    const auto folder = appFolder(true);
    if (folder.empty())
        return false;
    SettingsDocument doc(folder + L"\\settings.ini");
    if (!doc.readable)
        return false;
    // Missing keys mean the native default. Keep a field once the user has
    // saved it, even if they later restore its original value. This preserves
    // explicit choices without turning every untouched default into an override.
    const TaskOptions defaults;
    for (auto field : switches) {
        if (tasks.*field.flag || doc.get(L"Tasks", field.key))
            doc.set(L"Tasks", field.key, tasks.*field.flag ? L"1" : L"0");
    }
    if (pinned || doc.get(L"Tray", L"Pinned"))
        doc.set(L"Tray", L"Pinned", pinned ? L"1" : L"0");
    bool formatted = true;
    for (const auto& specs : sections) {
        const auto* section = specs.name;
        for (const auto& spec : specs) {
            if (!*spec.key)
                continue;
            const auto previous = doc.get(section, spec.key);
            if (!previous && sameOption(options, defaults, spec)) continue;
            if (previous && spec.id == OptionId::TreasurePresence) {
                const auto stored = readThreshold(*previous);
                if (stored && unit_interval::equal(*stored, options.minigames.treasureOptions.presenceThreshold)) continue;
            }
            const auto value = optionValue(options, spec);
            if (!value) { formatted = false; break; }
            doc.set(section, spec.key, *value);
        }
    }
    return formatted && saveIni(L"settings.ini", doc.serialize());
}
} // namespace

bool upstream::mergeSettings(const std::vector<unsigned char>& current, const MissingSettings& imported,
                             std::string& output, unsigned& added, unsigned& kept) {
    SettingsDocument doc(current);
    if (!doc.readable)
        return false;
    auto merge = [&](const wchar_t* section, const wchar_t* key, const std::wstring& value) {
        if (doc.get(section, key))
            ++kept;
        else {
            doc.set(section, key, value);
            ++added;
        }
    };
    for (const auto& field : switches)
        if (auto it = imported.tasks.find(field.key); it != imported.tasks.end())
            merge(L"Tasks", field.key, it->second ? L"1" : L"0");
    bool formatted = true;
    for (const auto& specs : sections) {
        const auto* name = specs.name;
        for (const auto& spec : specs) {
            if (std::find(imported.options.begin(), imported.options.end(), spec.id) == imported.options.end()) continue;
            if (doc.get(name, spec.key)) { ++kept; continue; }
            const auto value = optionValue(imported.values, spec);
            if (!value) { formatted = false; break; }
            doc.set(name, spec.key, *value);
            ++added;
        }
    }
    if (!formatted) return false;
    if (added) {
        const auto text = doc.serialize();
        output.assign(reinterpret_cast<const char*>(text.data()), text.size() * sizeof(wchar_t));
    }
    return true;
}

AppSettings loadAppSettings() {
    AppSettings result;
    const auto folder = appFolder(false);
    if (folder.empty())
        return result;
    SettingsDocument doc(folder + L"\\settings.ini");
    if (!doc.readable)
        return result;
    for (auto field : switches)
        result.tasks.*field.flag = savedFlag(doc, L"Tasks", field.key);
    result.pinned = savedFlag(doc, L"Tray", L"Pinned");
    auto& options = result.options;
    for (const auto& specs : sections) {
        const auto* section = specs.name;
        for (const auto& spec : specs) {
            if (!*spec.key)
                continue;
            const auto raw = doc.get(section, spec.key);
            if (!raw && spec.id == OptionId::TreasurePresence) {
                if (const auto previous = doc.get(section, L"TreasurePresencePpm"))
                    if (const auto v = numberValue(*previous))
                        options.set(spec.id, *v);
            }
            if (!raw)
                continue;
            if(spec.id==OptionId::StartStopKey) {
                const auto selected=trim(*raw);
                if(selected==L"None" || selected==L"无")options.startStopKey=0;
                else {
                    for(auto c:startStopChoices)if(selected==c.label){options.startStopKey=c.value;break;}
                    if(auto v=numberValue(*raw))options.set(spec.id,*v);
                }
            } else if (options.text(spec.id))
                options.setText(spec.id, decodeText(*raw));
            else if (spec.id == OptionId::TreasurePresence) {
                if (const auto n = readThreshold(*raw)) options.minigames.treasureOptions.presenceThreshold = *n;
            } else if (spec.id == OptionId::TeleportPoint) {
                options.debug.teleportPoint = std::wstring(trim(*raw));
            } else if (spec.id == OptionId::CommissionStage) {
                const auto selected = trim(*raw);
                for (auto c : commissionChoices)
                    if (selected == c.label) {
                        options.set(spec.id, c.value);
                        break;
                    }
            } else if (const auto v = numberValue(*raw))
                options.set(spec.id, *v);
        }
    }
    return result;
}
TaskOptions loadTaskOptions() {
    return loadAppSettings().options;
}
StarOptions loadStarOptions() {
    return loadAppSettings().options.star;
}
TaskSwitches loadTaskSwitches() {
    return loadAppSettings().tasks;
}
bool loadTrayPinned() {
    return loadAppSettings().pinned;
}

int loadMenuPage() {
    const auto dir = appFolder(false);
    if (dir.empty())
        return 0;
    const int page = readInteger(dir + L"\\menu.ini", L"Menu", L"Page", 0);
    return page >= 0 && page <= 2 ? page : 0;
}

bool saveMenuPage(int page) {
    return page >= 0 && page <= 2 &&
           saveIni(L"menu.ini", L"\uFEFF[Menu]\r\nPage=" + std::to_wstring(page) + L"\r\n");
}

bool saveStarOptions(const StarOptions& options) {
    FileLock guard(L"settings.ini");
    if (!guard)
        return false;
    auto current = loadAppSettings();
    current.options.star = options;
    return writeSettingsIni(current.options, current.tasks, current.pinned);
}

bool saveTaskSwitches(const TaskSwitches& tasks) {
    FileLock guard(L"settings.ini");
    if (!guard)
        return false;
    const auto current = loadAppSettings();
    return writeSettingsIni(current.options, tasks, current.pinned);
}

bool saveTrayPinned(bool pinned) {
    FileLock guard(L"settings.ini");
    if (!guard)
        return false;
    const auto current = loadAppSettings();
    return writeSettingsIni(current.options, current.tasks, pinned);
}

bool saveAppSettings(const AppSettings& settings) {
    FileLock guard(L"settings.ini");
    if (!guard)
        return false;
    return writeSettingsIni(settings.options, settings.tasks, settings.pinned);
}

bool hasSavedSettingsFile() {
    const auto folder = appFolder(false);
    if (folder.empty()) return false;
    const auto path = folder + L"\\settings.ini";
    const DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

void ensureSettingsGuide() {
    const auto folder = appFolder(true);
    if (folder.empty()) return;
    FileLock guard(L"settings.ini");
    if (!guard) return;
    SettingsDocument doc(folder + L"\\settings.ini");
    if (!doc.readable) return;
    const bool hadGuide = doc.hasTopGuide();
    doc.ensureTopGuide();
    bool changed = !hadGuide;
    const TaskOptions defaults;
    for (const auto& specs : sections) {
        const auto* section = specs.name;
        for (const auto& spec : specs) {
            if (!spec.hidden || !*spec.key || spec.key[0] == L'_') continue;
            const auto value = optionValue(defaults, spec);
            if (!value) continue;
            if (doc.ensureCommentedGuide(section, spec.key, *value, spec.label, spec.description))
                changed = true;
        }
    }
    if (changed) saveIni(L"settings.ini", doc.serialize());
}

OverlayPreferences loadOverlayPreferences() {
    OverlayPreferences result;
    const auto folder = appFolder(false);
    if (folder.empty())
        return result;
    const auto path = folder + L"\\overlay.ini";
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
        return result;
    result.enabled = readInteger(path, L"Overlay", L"Enabled", 1) != 0;
    OverlayPosition pos{readInteger(path, L"Overlay", L"X", -1), readInteger(path, L"Overlay", L"Y", -1)};
    if (pos.placed())
        result.position = pos;
    return result;
}

bool saveOverlayPreferences(const OverlayPreferences& prefs) {
    const auto& p = prefs.position;
    std::wstring contents = L"\uFEFF[Overlay]\r\nEnabled=";
    contents += prefs.enabled ? L"1" : L"0";
    contents += L"\r\nX=" + std::to_wstring(p.x) + L"\r\nY=" + std::to_wstring(p.y) + L"\r\n";
    return saveIni(L"overlay.ini", contents);
}

} // namespace lite
