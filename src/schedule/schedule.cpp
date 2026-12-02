#include "schedule.h"
#include "local_files.h"
#include <objbase.h>
#include <oleauto.h>
#include <sddl.h>
#include <taskschd.h>
#include <algorithm>
#include <cstring>
#include <cwchar>
#include <limits>

namespace lite::schedule {
namespace {
const wchar_t* prefix = L"ok-ap-lite.daily/1 ";
std::wstring escape(const std::wstring& text) {
    std::wstring res;
    for (wchar_t c : text)
        switch (c) {
        case L'&':
            res += L"&amp;";
            break;
        case L'<':
            res += L"&lt;";
            break;
        case L'>':
            res += L"&gt;";
            break;
        case L'"':
            res += L"&quot;";
            break;
        case L'\'':
            res += L"&apos;";
            break;
        default:
            if (c < 32)
                return {};
            res += c;
            break;
        }
    return res;
}
std::wstring timestamp(const SYSTEMTIME& t, bool seconds = true) {
    wchar_t s[40]{};
    std::swprintf(s, 40, seconds ? L"%04u-%02u-%02uT%02u:%02u:%02u" : L"%04u-%02u-%02u %02u:%02u", t.wYear,
                  t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return s;
}
bool decode(const std::wstring& xml, Timing& t) {
    const auto start = xml.find(L"<Description>" + std::wstring(prefix));
    if (start == xml.npos)
        return false;
    const auto at = start + std::wcslen(L"<Description>") + std::wcslen(prefix);
    int f = 0, e = 0, h = 0, pos = 0;
    const int n = std::swscanf(xml.c_str() + at, L"%d %d %d %d %d %d %d %d%n", &f, &t.hour, &t.minute, &t.days,
                               &t.hours, &t.timeoutHours, &e, &h, &pos);
    if (n != 8 || xml.compare(at + pos, 14, L"</Description>") != 0 || f < 0 || f > 4 || (e != 0 && e != 1) ||
        (h != 0 && h != 1))
        return false;
    t.frequency = static_cast<Frequency>(f);
    t.exitAfter = e != 0;
    t.headless = h != 0;
    return valid(t);
}
bool safeKey(const std::wstring& key) {
    if (key.size() != 42 || key.rfind(L"Daily-", 0) != 0)
        return false;
    for (size_t i = 6; i < key.size(); ++i) {
        size_t p = i - 6;
        wchar_t c = key[i];
        if (p == 8 || p == 13 || p == 18 || p == 23) {
            if (c != L'-')
                return false;
        } else if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f')))
            return false;
    }
    return true;
}
template <class T> T proc(HMODULE m, const char* name) {
    auto address = m ? GetProcAddress(m, name) : nullptr;
    T fn{};
    static_assert(sizeof(fn) == sizeof(address));
    std::memcpy(&fn, &address, sizeof(fn));
    return fn;
}
template <class T> struct Ptr {
    T* p{};
    ~Ptr() {
        if (p)
            p->Release();
    }
    T* operator->() const { return p; }
    Ptr() = default;
    Ptr(const Ptr&) = delete;
    T** put() {
        if (p) {
            p->Release();
            p = nullptr;
        }
        return &p;
    }
};
struct Api {
    HMODULE ole = LoadLibraryExW(L"ole32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE automation = LoadLibraryExW(L"oleaut32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE adv = LoadLibraryExW(L"advapi32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    decltype(&CoInitializeEx) init = proc<decltype(init)>(ole, "CoInitializeEx");
    decltype(&CoUninitialize) uninit = proc<decltype(uninit)>(ole, "CoUninitialize");
    decltype(&CoCreateInstance) create = proc<decltype(create)>(ole, "CoCreateInstance");
    decltype(&SysAllocString) alloc = proc<decltype(alloc)>(automation, "SysAllocString");
    decltype(&SysFreeString) release = proc<decltype(release)>(automation, "SysFreeString");
    decltype(&VariantTimeToSystemTime) time = proc<decltype(time)>(automation, "VariantTimeToSystemTime");
    decltype(&OpenProcessToken) open = proc<decltype(open)>(adv, "OpenProcessToken");
    decltype(&GetTokenInformation) get = proc<decltype(get)>(adv, "GetTokenInformation");
    decltype(&ConvertSidToStringSidW) sid = proc<decltype(sid)>(adv, "ConvertSidToStringSidW");
    bool initialized = false;
    ~Api() {
        if (initialized)
            uninit();
        if (adv)
            FreeLibrary(adv);
        if (automation)
            FreeLibrary(automation);
        if (ole)
            FreeLibrary(ole);
    }
    std::wstring date(DATE d) const {
        SYSTEMTIME t{};
        return d > 0 && time(d, &t) ? timestamp(t, false) : L"";
    }
    std::wstring user() const {
        HANDLE token{};
        if (!open(GetCurrentProcess(), TOKEN_QUERY, &token))
            return {};
        DWORD count = 0;
        get(token, TokenUser, nullptr, 0, &count);
        std::vector<BYTE> bytes(count);
        LPWSTR id = nullptr;
        if (count && get(token, TokenUser, bytes.data(), count, &count))
            sid(reinterpret_cast<TOKEN_USER*>(bytes.data())->User.Sid, &id);
        CloseHandle(token);
        std::wstring result = id ? id : L"";
        if (id)
            LocalFree(id);
        return result;
    }
};
struct String {
    Api& api;
    BSTR value{};
    explicit String(Api& a, const wchar_t* s = nullptr) : api(a), value(s ? a.alloc(s) : nullptr) {}
    ~String() {
        if (value)
            api.release(value);
    }
    operator BSTR() const { return value; }
    std::wstring text() const { return value ? value : L""; }
};
std::filesystem::path executable() {
    std::wstring name(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size()));
    if (!n || n >= name.size())
        return {};
    name.resize(n);
    return name;
}
class SystemBackend final : public Backend {
    Api api_;
    Ptr<ITaskService> service_;
    std::wstring error_;
    bool fail(HRESULT hr, const wchar_t* detail) {
        wchar_t number[16]{};
        std::swprintf(number, 16, L"%08lx", static_cast<unsigned long>(hr));
        error_ = std::wstring(detail) + L" (0x" + number + L")";
        return false;
    }
    bool connect() {
        if (service_.p)
            return true;
        if (!api_.init || !api_.uninit || !api_.create || !api_.alloc || !api_.release || !api_.time ||
            !api_.open || !api_.get || !api_.sid)
            return fail(E_FAIL, L"系统计划服务不可用");
        if (!api_.initialized) {
            HRESULT init = api_.init(nullptr, COINIT_APARTMENTTHREADED);
            if (SUCCEEDED(init))
                api_.initialized = true;
            else if (init != RPC_E_CHANGED_MODE)
                return fail(init, L"初始化 Windows 计划服务失败");
        }
        constexpr GUID cls = {0x0f87369f, 0xa4e5, 0x4cfc, {0xbd, 0x3e, 0x73, 0xe6, 0x15, 0x45, 0x72, 0xdd}};
        constexpr GUID iid = {0x2faba4c7, 0x4da9, 0x4013, {0x96, 0x97, 0x20, 0xcc, 0x3f, 0xd4, 0x0f, 0x85}};
        HRESULT hr =
            api_.create(cls, nullptr, CLSCTX_INPROC_SERVER, iid, reinterpret_cast<void**>(service_.put()));
        VARIANT empty{};
        if (SUCCEEDED(hr))
            hr = service_->Connect(empty, empty, empty, empty);
        if (FAILED(hr)) {
            service_.put();
            return fail(hr, L"连接 Windows 任务计划程序失败");
        }
        return true;
    }
    HRESULT folder(Ptr<ITaskFolder>& dest, bool create = false) {
        if (!connect())
            return E_FAIL;
        String path(api_, L"\\ok-ap-lite");
        HRESULT hr = service_->GetFolder(path, dest.put());
        if (!create || SUCCEEDED(hr))
            return hr;
        Ptr<ITaskFolder> root;
        String slash(api_, L"\\");
        hr = service_->GetFolder(slash, root.put());
        if (FAILED(hr))
            return hr;
        String name(api_, L"ok-ap-lite");
        VARIANT empty{};
        hr = root->CreateFolder(name, empty, dest.put());
        if (FAILED(hr))
            hr = service_->GetFolder(path, dest.put());
        return hr;
    }
    bool owned(ITaskFolder* f, const std::wstring& key, Ptr<IRegisteredTask>& t, Timing* timing = nullptr) {
        if (!safeKey(key))
            return fail(E_INVALIDARG, L"无效的日常计划标识");
        String k(api_, key.c_str());
        HRESULT hr = f->GetTask(k, t.put());
        if (FAILED(hr))
            return fail(hr, L"读取日常计划失败");
        String xml(api_);
        Timing parsed;
        if (FAILED(t->get_Xml(&xml.value)) || !decode(xml.text(), parsed))
            return fail(E_ACCESSDENIED, L"该计划不属于本程序");
        if (timing)
            *timing = parsed;
        return true;
    }
    bool readFolder(ITaskFolder* f, const std::wstring& group, bool local, std::vector<Entry>& out) {
        Ptr<IRegisteredTaskCollection> tasks;
        HRESULT hr = f->GetTasks(TASK_ENUM_HIDDEN, tasks.put());
        if (FAILED(hr))
            return !local || fail(hr, L"读取计划列表失败");
        LONG count = 0;
        if (FAILED(tasks->get_Count(&count)))
            return false;
        for (LONG i = 1; i <= count; ++i) {
            VARIANT index{};
            index.vt = VT_I4;
            index.lVal = i;
            Ptr<IRegisteredTask> task;
            if (FAILED(tasks->get_Item(index, task.put())))
                continue;
            String name(api_), xml(api_);
            if (FAILED(task->get_Name(&name.value)))
                continue;
            Entry entry;
            entry.key = name.text();
            entry.group = group;
            entry.name = entry.key;
            entry.editable = false;
            if (local && safeKey(entry.key) && SUCCEEDED(task->get_Xml(&xml.value)) &&
                decode(xml.text(), entry.timing)) {
                entry.editable = true;
                entry.name = L"一键日常";
            }
            VARIANT_BOOL enabled{};
            task->get_Enabled(&enabled);
            entry.enabled = enabled == VARIANT_TRUE;
            TASK_STATE state = TASK_STATE_UNKNOWN;
            task->get_State(&state);
            entry.state = state == TASK_STATE_RUNNING    ? L"运行中"
                          : state == TASK_STATE_DISABLED ? L"已禁用"
                          : state == TASK_STATE_READY    ? L"就绪"
                          : state == TASK_STATE_QUEUED   ? L"等待中"
                                                         : L"未知";
            DATE when = 0;
            if (SUCCEEDED(task->get_NextRunTime(&when)))
                entry.nextRun = api_.date(when);
            when = 0;
            if (SUCCEEDED(task->get_LastRunTime(&when)))
                entry.lastRun = api_.date(when);
            task->get_LastTaskResult(&entry.lastResult);
            out.push_back(std::move(entry));
        }
        return true;
    }

  public:
    std::wstring message() const override { return error_; }
    bool list(std::vector<Entry>& out) override {
        if (!connect())
            return false;
        std::vector<Entry> found;
        Ptr<ITaskFolder> root;
        String slash(api_, L"\\");
        auto hr = service_->GetFolder(slash, root.put());
        if (FAILED(hr))
            return fail(hr, L"打开计划目录失败");
        Ptr<ITaskFolderCollection> folders;
        hr = root->GetFolders(0, folders.put());
        if (FAILED(hr))
            return fail(hr, L"读取计划目录失败");
        LONG n = 0;
        if (FAILED(folders->get_Count(&n)))
            return false;
        for (LONG i = 1; i <= n; ++i) {
            VARIANT idx{};
            idx.vt = VT_I4;
            idx.lVal = i;
            Ptr<ITaskFolder> f;
            if (FAILED(folders->get_Item(idx, f.put())))
                continue;
            String name(api_);
            if (FAILED(f->get_Name(&name.value)))
                continue;
            const auto group = name.text();
            if (_wcsnicmp(group.c_str(), L"ok-", 3) != 0)
                continue;
            const bool local = _wcsicmp(group.c_str(), L"ok-ap-lite") == 0;
            if (!readFolder(f.p, group, local, found))
                return false;
        }
        std::stable_sort(found.begin(), found.end(), [](const Entry& a, const Entry& b) {
            if (a.editable != b.editable)
                return a.editable > b.editable;
            return std::tie(a.group, a.key) < std::tie(b.group, b.key);
        });
        out = std::move(found);
        error_.clear();
        return true;
    }
    bool save(std::wstring& key, const Timing& timing) override {
        if (!valid(timing))
            return fail(E_INVALIDARG, L"计划时间或间隔无效");
        Ptr<ITaskFolder> f;
        HRESULT hr = folder(f, key.empty());
        if (FAILED(hr))
            return fail(hr, L"无法打开日常计划目录");
        const bool create = key.empty();
        VARIANT_BOOL enabled = VARIANT_TRUE;
        if (!create) {
            Ptr<IRegisteredTask> old;
            if (!owned(f.p, key, old))
                return false;
            old->get_Enabled(&enabled);
        }
        const auto unique = create ? files::uniqueId() : std::string{};
        if (create && unique.empty())
            return fail(E_FAIL, L"生成计划标识失败");
        const auto name = create ? L"Daily-" + files::fromUtf8(unique) : key;
        String k(api_, name.c_str());
        const auto user = api_.user();
        const auto exe = executable();
        SYSTEMTIME now{};
        GetLocalTime(&now);
        const auto doc = taskXml(timing, exe, user, now, enabled == VARIANT_TRUE, true);
        if (doc.empty())
            return fail(E_FAIL, L"生成日常计划失败");
        String xml(api_, doc.c_str());
        VARIANT empty{};
        Ptr<IRegisteredTask> registered;
        hr = f->RegisterTask(k, xml, create ? TASK_CREATE : TASK_UPDATE, empty, empty,
                             TASK_LOGON_INTERACTIVE_TOKEN, empty, registered.put());
        if (hr == E_ACCESSDENIED) {
            // A non-elevated Windows user can still schedule their own interactive process.
            const auto basic = taskXml(timing, exe, user, now, enabled == VARIANT_TRUE, false);
            String data(api_, basic.c_str());
            hr = f->RegisterTask(k, data, create ? TASK_CREATE : TASK_UPDATE, empty, empty,
                                 TASK_LOGON_INTERACTIVE_TOKEN, empty, registered.put());
        }
        if (FAILED(hr))
            return fail(hr, L"保存日常计划失败");
        key = name;
        error_.clear();
        return true;
    }
    bool enable(const std::wstring& key, bool value) override {
        Ptr<ITaskFolder> f;
        auto hr = folder(f);
        if (FAILED(hr))
            return fail(hr, L"无法打开日常计划目录");
        Ptr<IRegisteredTask> t;
        if (!owned(f.p, key, t))
            return false;
        hr = t->put_Enabled(value ? VARIANT_TRUE : VARIANT_FALSE);
        if (FAILED(hr))
            return fail(hr, L"修改日常计划状态失败");
        error_.clear();
        return true;
    }
    bool erase(const std::wstring& key) override {
        Ptr<ITaskFolder> f;
        auto hr = folder(f);
        if (FAILED(hr))
            return fail(hr, L"无法打开日常计划目录");
        Ptr<IRegisteredTask> t;
        if (!owned(f.p, key, t))
            return false;
        String k(api_, key.c_str());
        hr = f->DeleteTask(k, 0);
        if (FAILED(hr))
            return fail(hr, L"删除日常计划失败");
        error_.clear();
        return true;
    }
};
} // namespace
bool readTiming(const std::wstring& xml, Timing& timing) { return decode(xml, timing); }
bool valid(const Timing& t) {
    const int type = static_cast<int>(t.frequency);
    return type >= 0 && type <= 4 && t.hour >= 0 && t.hour < 24 && t.minute >= 0 && t.minute < 60 && t.days >= 0 &&
           t.days <= 365 && t.hours >= 0 && t.hours <= 23 && t.timeoutHours >= 0 && t.timeoutHours <= 12;
}
std::wstring taskXml(const Timing& t, const std::filesystem::path& exe, const std::wstring& user,
                     const SYSTEMTIME& now, bool enabled, bool highest) {
    if (!valid(t) || !exe.is_absolute() || user.empty())
        return {};
    const auto cmd = escape(exe.wstring()), working = escape(exe.parent_path().wstring()), sid = escape(user);
    if (cmd.empty() || working.empty() || sid.empty())
        return {};
    auto date = now;
    date.wHour = static_cast<WORD>(t.hour);
    date.wMinute = static_cast<WORD>(t.minute);
    date.wSecond = 0;
    date.wMilliseconds = 0;
    FILETIME at{}, current{};
    if (!SystemTimeToFileTime(&date, &at) || !SystemTimeToFileTime(&now, &current))
        return {};
    if (t.frequency == Frequency::once && CompareFileTime(&at, &current) <= 0) {
        ULARGE_INTEGER ticks{};
        ticks.LowPart = at.dwLowDateTime;
        ticks.HighPart = at.dwHighDateTime;
        ticks.QuadPart += 864000000000ULL;
        at.dwLowDateTime = ticks.LowPart;
        at.dwHighDateTime = ticks.HighPart;
        if (!FileTimeToSystemTime(&at, &date))
            return {};
    }
    const bool hourly = t.frequency == Frequency::custom && !t.days && t.hours > 0;
    const bool clock = t.frequency == Frequency::once || hourly;
    std::wstring trigger = clock ? L"<TimeTrigger>" : L"<CalendarTrigger>";
    trigger += L"<StartBoundary>" + timestamp(date) + L"</StartBoundary>";
    if (hourly)
        trigger +=
            L"<Repetition><Interval>PT" + std::to_wstring(t.hours) +
            L"H</Interval><Duration>P999Y</Duration><StopAtDurationEnd>false</StopAtDurationEnd></Repetition>";
    else if (t.frequency == Frequency::weekly)
        trigger +=
            L"<ScheduleByWeek><WeeksInterval>1</WeeksInterval><DaysOfWeek><Monday/></DaysOfWeek></ScheduleByWeek>";
    else if (t.frequency == Frequency::monthly)
        trigger += L"<ScheduleByMonth><DaysOfMonth><Day>1</Day></DaysOfMonth><Months><January/><February/><March/"
                   L"><April/><May/><June/><July/><August/><September/><October/><November/><December/></Months></"
                   L"ScheduleByMonth>";
    else if (!clock)
        trigger += L"<ScheduleByDay><DaysInterval>" +
                   std::to_wstring(t.frequency == Frequency::custom ? std::max(1, t.days) : 1) +
                   L"</DaysInterval></ScheduleByDay>";
    trigger += clock ? L"</TimeTrigger>" : L"</CalendarTrigger>";
    const auto meta = std::wstring(prefix) + std::to_wstring(static_cast<int>(t.frequency)) + L" " +
                      std::to_wstring(t.hour) + L" " + std::to_wstring(t.minute) + L" " + std::to_wstring(t.days) +
                      L" " + std::to_wstring(t.hours) + L" " + std::to_wstring(t.timeoutHours) + L" " +
                      std::to_wstring(int(t.exitAfter)) + L" " + std::to_wstring(int(t.headless));
    const auto duration = t.timeoutHours ? L"PT" + std::to_wstring(t.timeoutHours) + L"H" : L"PT0S";
    return L"<?xml version=\"1.0\" encoding=\"UTF-16\"?><Task version=\"1.3\" "
           L"xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">"
           L"<RegistrationInfo><Author>ok-ap-lite</Author><Description>" +
           meta + L"</Description></RegistrationInfo><Triggers>" + trigger +
           L"</Triggers><Principals><Principal id=\"Author\"><UserId>" + sid +
           L"</UserId><LogonType>InteractiveToken</LogonType><RunLevel>" +
           (highest ? L"HighestAvailable" : L"LeastPrivilege") +
           L"</RunLevel></Principal></Principals><Settings><MultipleInstancesPolicy>IgnoreNew</"
           L"MultipleInstancesPolicy>"
           L"<DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries><StopIfGoingOnBatteries>true</"
           L"StopIfGoingOnBatteries><AllowHardTerminate>true</AllowHardTerminate>"
           L"<StartWhenAvailable>true</StartWhenAvailable><RunOnlyIfNetworkAvailable>false</"
           L"RunOnlyIfNetworkAvailable><AllowStartOnDemand>true</AllowStartOnDemand><Enabled>" +
           (enabled ? L"true" : L"false") + L"</Enabled><Hidden>false</Hidden><ExecutionTimeLimit>" + duration +
           L"</ExecutionTimeLimit><Priority>7</Priority></Settings>"
           L"<Actions Context=\"Author\"><Exec><Command>" +
           cmd + L"</Command><Arguments>-t 1" + (t.exitAfter ? L" -e" : L"") + (t.headless ? L" -h" : L"") +
           (t.timeoutHours>0 ? L" --timeout-hours "+std::to_wstring(t.timeoutHours) : L"") +
           L"</Arguments><WorkingDirectory>" + working + L"</WorkingDirectory></Exec></Actions></Task>";
}
std::unique_ptr<Backend> windowsBackend() { return std::make_unique<SystemBackend>(); }
} // namespace lite::schedule
