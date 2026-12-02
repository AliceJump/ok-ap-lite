#include "schedule/schedule.h"
#include "local_files.h"
#include <algorithm>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace lite::schedule;
void check(bool ok, const char* msg) {
    if (!ok)
        throw std::runtime_error(msg);
}
bool has(const std::wstring& s, const wchar_t* part) { return s.find(part) != s.npos; }
void xml(const std::filesystem::path& output) {
    SYSTEMTIME now{};
    now.wYear = 2024;
    now.wMonth = 2;
    now.wDay = 29;
    now.wHour = 9;
    now.wMinute = 0;
    const std::filesystem::path exe = L"D:\\A & B\\ok-ap-tray.exe";
    int i = 0;
    for (auto f : {Frequency::daily, Frequency::weekly, Frequency::monthly, Frequency::once, Frequency::custom,
                   Frequency::custom}) {
        Timing t;
        t.frequency = f;
        t.timeoutHours = 3;
        if (i == 4)
            t.days = 5;
        if (i == 5)
            t.hours = 4;
        t.headless = true;
        const auto data = taskXml(t, exe, L"S-1-5-21-000", now);
        Timing parsed;
        check(readTiming(data, parsed) && parsed.frequency == t.frequency && parsed.hour == t.hour &&
                  parsed.headless,
              "restore typed registration metadata");
        check(has(data, L"<Arguments>-t 1 -e -h --timeout-hours 3</Arguments>") && has(data, L"A &amp; B") && has(data, L"InteractiveToken") &&
                  has(data, L"PT3H"),
              "safe own CLI and timing");
        if (f == Frequency::daily)
            check(has(data, L"<DaysInterval>1</DaysInterval>"), "daily");
        if (f == Frequency::weekly)
            check(has(data, L"<Monday/>"), "weekly Monday");
        if (f == Frequency::monthly)
            check(has(data, L"<Day>1</Day>") && has(data, L"<January/>") && has(data, L"<December/>"),
                  "monthly first");
        if (f == Frequency::once)
            check(has(data, L"2024-03-01T09:00:00") && has(data, L"<TimeTrigger>"), "once next date leap day");
        if (i == 4)
            check(has(data, L"<DaysInterval>5</DaysInterval>"), "custom days");
        if (i == 5)
            check(has(data, L"<Repetition><Interval>PT4H</Interval>"), "custom hours");
        if (!output.empty()) {
            std::string raw("\xff\xfe", 2);
            raw.append(reinterpret_cast<const char*>(data.data()), data.size() * sizeof(wchar_t));
            check(lite::files::write(output / (std::to_wstring(i) + L".xml"), raw),
                  "save offline schema test output");
        }
        ++i;
    }
    Timing invalid;
    const auto unlimited=taskXml(invalid,exe,L"S-1-5-21-000",now);
    check(!has(unlimited,L"--timeout-hours")&&has(unlimited,L"<ExecutionTimeLimit>PT0S</ExecutionTimeLimit>"),
          "unlimited jobs omit the forwarded deadline");
    invalid.hour = 24;
    check(!valid(invalid) && taskXml(invalid, exe, L"a", now).empty(), "invalid time rejected");
}
struct Isolated final : Backend {
    std::vector<Entry> jobs;
    int created = 0, modified = 0, enabled = 0, removed = 0, reads = 0;
    Isolated() {
        Entry other;
        other.key = L"Other";
        other.group = L"ok-example";
        other.name = L"只读样本";
        other.editable = false;
        jobs.push_back(other);
    }
    bool list(std::vector<Entry>& list) override {
        ++reads;
        list = jobs;
        return true;
    }
    bool save(std::wstring& key, const Timing& t) override {
        if (!valid(t))
            return false;
        if (key.empty()) {
            ++created;
            key = L"TestDaily";
            Entry e;
            e.key = key;
            e.name = L"一键日常";
            e.group = L"ok-ap-lite";
            e.timing = t;
            jobs.push_back(e);
            return true;
        }
        if (key != L"TestDaily")
            return false;
        ++modified;
        jobs[1].timing = t;
        return true;
    }
    bool enable(const std::wstring& key, bool flag) override {
        if (key != L"TestDaily")
            return false;
        ++enabled;
        jobs[1].enabled = flag;
        return true;
    }
    bool erase(const std::wstring& key) override {
        if (key != L"TestDaily")
            return false;
        ++removed;
        jobs.resize(1);
        return true;
    }
    std::wstring message() const override { return L"isolated"; };
};
DWORD WINAPI privateUi(void* handle) {
    if (!SetThreadDesktop(static_cast<HDESK>(handle)))
        return 1;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        Isolated backend;
        HWND w = showScheduleWindow(nullptr, backend);
        check(w && w == scheduleWindow() && backend.reads == 1, "open isolated list");
        constexpr int list = 1103, freq = 1106, hour = 1108, minute = 1110, days = 1112, limit = 1116, exit = 1117,
                      headless = 1118, create = 1119, save = 1120, toggle = 1121, erase = 1122;
        check(!IsWindowEnabled(GetDlgItem(w, save)) && !IsWindowEnabled(GetDlgItem(w, erase)),
              "other schedules are read-only");
        SendDlgItemMessageW(w, freq, CB_SETCURSEL, 4, 0);
        SendMessageW(w, WM_COMMAND, MAKEWPARAM(freq, CBN_SELCHANGE),
                     reinterpret_cast<LPARAM>(GetDlgItem(w, freq)));
        check(IsWindowVisible(GetDlgItem(w, days)), "custom interval visible");
        SetDlgItemInt(w, hour, 17, FALSE);
        SetDlgItemInt(w, minute, 31, FALSE);
        SetDlgItemInt(w, days, 4, FALSE);
        SetDlgItemInt(w, limit, 2, FALSE);
        CheckDlgButton(w, exit, BST_UNCHECKED);
        CheckDlgButton(w, headless, BST_CHECKED);
        SendDlgItemMessageW(w, create, BM_CLICK, 0, 0);
        check(backend.created == 1 && backend.jobs[1].timing.hour == 17 && backend.jobs[1].timing.minute == 31 &&
                  backend.jobs[1].timing.days == 4 && backend.jobs[1].timing.timeoutHours == 2 &&
                  !backend.jobs[1].timing.exitAfter && backend.jobs[1].timing.headless,
              "create via form");
        check(SendDlgItemMessageW(w, list, LB_GETCURSEL, 0, 0) == 1 && IsWindowEnabled(GetDlgItem(w, save)),
              "new own item selected");
        SetDlgItemInt(w, hour, 18, FALSE);
        SendDlgItemMessageW(w, save, BM_CLICK, 0, 0);
        check(backend.modified == 1 && backend.jobs[1].timing.hour == 18, "edit");
        SendDlgItemMessageW(w, toggle, BM_CLICK, 0, 0);
        check(!backend.jobs[1].enabled && backend.enabled == 1, "disable");
        SendDlgItemMessageW(w, toggle, BM_CLICK, 0, 0);
        check(backend.jobs[1].enabled && backend.enabled == 2, "enable");
        check(backend.erase(L"TestDaily"), "isolated delete");
        SendDlgItemMessageW(w, 1102, BM_CLICK, 0, 0);
        check(SendDlgItemMessageW(w, list, LB_GETCOUNT, 0, 0) == 1, "refresh");
        DestroyWindow(w);
        check(!scheduleWindow(), "close");
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "schedule UI: %s\n", ex.what());
        if (scheduleWindow())
            DestroyWindow(scheduleWindow());
        return 1;
    }
    return 0;
}
} // namespace
int main(int argc, char** argv) {
    try {
        xml(argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::path{});
        const auto name = L"OkApScheduleTest" + std::to_wstring(GetCurrentProcessId());
        auto desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
        check(desktop, "private desktop");
        HANDLE t = CreateThread(nullptr, 0, privateUi, desktop, 0, nullptr);
        DWORD rc = 1;
        if (t) {
            WaitForSingleObject(t, INFINITE);
            GetExitCodeThread(t, &rc);
            CloseHandle(t);
        }
        CloseDesktop(desktop);
        check(!rc, "isolated schedule test");
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "schedule: %s\n", ex.what());
        return 1;
    }
    return 0;
}
