#include "daily/account_flyout.h"
#include "components/features.h"
#include "daily/json.h"
#include "job_numbers.h"
#include "i18n/text.h"
#include "local_files.h"
#include "tray_panel.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <chrono>

namespace {
using namespace lite;
using namespace lite::daily;
namespace fs = std::filesystem;
void check(bool ok, const char* why) {
    if (!ok)
        throw std::runtime_error(why);
}
std::string bytes(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}
struct Fixture {
    AccountStore store;
    AccountFlyout fly;
    TrayMenuProvider menu;
    TaskOptions options;
    PanelCommands commands;
    explicit Fixture(const fs::path& file) : store(file), fly(store), menu(fly.provider()) {
        check(store.load(), "empty store");
        commands.installedComponents = ~0u;
        options.daily.home = false;
        options.commission.stage = L"深巢梦魇";
        options.commission.gameAuto = true;
        options.claim.deleteReadMail = false;
        update();
    }
    void update() { fly.update(options, commands); }
    std::vector<TrayDetailRow> rows(int id) {
        std::vector<TrayDetailRow> all;
        check(menu.children(menu.context, id, all), "missing provider branch");
        for (const auto& x : all)
            check(x.id >= 4000 && x.id <= 9999, "row outside the provider range");
        return all;
    }
    TrayDetailRow row(int parent, std::wstring_view label) {
        const auto v = rows(parent);
        const auto found = std::find_if(v.begin(), v.end(), [&](const auto& r) { return label == r.label; });
        check(found != v.end(), "missing account control");
        return *found;
    }
    bool click(int id) { return menu.activate(menu.context, id); }
    void choose(int parent, std::wstring_view label) {
        const auto r = row(parent, label);
        check(!r.disabled && click(r.id), "could not choose an enabled row");
    }
    bool enter(int id, std::wstring value, std::wstring* feedback = nullptr) {
        std::wstring error;
        const bool ok = menu.commit(menu.context, id, value, error);
        if (feedback)
            *feedback = error;
        return ok;
    }
    TrayDetailRow primary(const wchar_t* name) { return row(kAccountsRow, name); }
    int more(const wchar_t* name) { return row(primary(L"更多操作").id, name).id; }
    std::wstring select(const std::wstring& name) {
        choose(primary(L"账号").id, name);
        check(primary(L"账号").value == name, "selected identifier did not update");
        for (const auto& a : store.accounts())
            if (a.username == name)
                return a.id;
        throw std::runtime_error("selected account disappeared");
    }
    Account value(std::wstring_view key) const {
        for (const auto& v : store.accounts())
            if (v.id == key)
                return v;
        throw std::runtime_error("missing registry member");
    }
};

void exercise(const fs::path& file) {
    Fixture f(file);
    const int create = f.primary(L"新增账号").id;
    check(f.primary(L"账号").disabled && f.primary(L"家园每日").disabled,
          "empty editor enabled mutations without an account");
    check(f.primary(L"新增账号").kind == TrayRowKind::text && f.primary(L"新增账号").value.empty(),
          "new-account inline value");
    std::wstring error;
    check(!f.enter(create, L"  ", &error) && !error.empty() && !f.enter(create, L"user,secret", &error) &&
              !fs::exists(file),
          "blank/credential input was persisted");
    check(!f.fly.takeChanged(), "validation changed the store");
    check(f.enter(create, L"  松露 ") && f.fly.takeChanged() && !f.fly.takeChanged() &&
              f.enter(create, L"小花") && f.enter(create, L"开启"),
          "add three account names");
    check(f.fly.takeChanged() && !f.fly.takeChanged(), "mutation notification is not consumable");
    const auto first = f.select(L"松露"), second = f.select(L"小花");
    f.select(L"松露");
    check(!f.fly.takeChanged() && f.enter(create, L"松露") && !f.fly.takeChanged(),
          "selection or repeated name signalled a write");
    const int accountMenu = f.primary(L"账号").id;
    auto nameRow = f.row(accountMenu, L"松露");
    check(nameRow.checked && nameRow.kind == TrayRowKind::choice, "account selection check");
    const auto home = f.primary(L"家园每日");
    check(home.value == L"继承" && f.row(home.id, L"继承").checked &&
              f.row(home.id, L"继承").value == L"关闭",
          "inherited option did not expose the real global value");
    f.choose(home.id, L"开启");
    check(f.fly.takeChanged(), "changed override not reported");
    f.choose(home.id, L"开启");
    check(!f.fly.takeChanged(), "reselecting the same override signalled a write");
    check(f.value(first).overrides.home == true && !f.value(second).overrides.home, "wrong account edited");
    f.choose(home.id, L"关闭");
    check(f.value(first).overrides.home == false, "explicit false was treated as inheritance");
    f.choose(home.id, L"继承");
    check(!f.value(first).overrides.home, "remove one override");
    f.choose(home.id, L"开启");
    f.choose(f.primary(L"任务").id, L"委托每日");
    auto stage = f.primary(L"选择委托");
    check(f.row(stage.id, L"继承").value == L"深巢梦魇", "wrong inherited commission stage");
    int n = 0;
    for (const auto* group : {L"基础材料", L"首领挑战", L"武备获取"})
        n += static_cast<int>(f.rows(f.row(stage.id, group).id).size());
    check(n == 20, "not all 20 canonical stages are selectable");
    f.choose(f.row(stage.id, L"首领挑战").id, L"焚灼之域");
    check(f.primary(L"选择委托").value == L"焚灼之域", "stage choice not persisted/displayed");
    check(f.click(f.more(L"保存本任务快照")) && f.value(first).overrides.stage == L"焚灼之域" &&
              f.value(first).overrides.gameAuto == true && f.value(first).overrides.home == true,
          "snapshot reset another task or skipped defaults");
    check(f.click(f.more(L"本任务继承")) && !f.value(first).overrides.gameAuto &&
              !f.value(first).overrides.stage && f.value(first).overrides.home == true,
          "inherit reset more than the selected task");
    f.choose(f.primary(L"任务").id, L"每日收菜");
    f.choose(f.primary(L"删除已读邮件").id, L"关闭");
    f.select(L"小花");
    f.choose(f.primary(L"删除已读邮件").id, L"开启");
    f.select(L"松露");
    const int rename = f.more(L"编辑账号");
    check(f.enter(rename, L"小森") && f.primary(L"账号").value == L"小森" &&
              f.value(first).overrides.home == true && f.value(first).overrides.deleteReadMail == false &&
              f.store.listText() == L"小森\n小花\n开启",
          "rename lost UUID, overrides, or execution order");
    check(f.row(accountMenu, L"小森").id == nameRow.id, "rename changed account choice control identity");
    const auto before = bytes(file);
    check(!f.enter(rename, L"小花", &error) && !error.empty() && bytes(file) == before,
          "renaming merged distinct users");
    HANDLE lock =
        CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    check(lock != INVALID_HANDLE_VALUE, "could not protect fixture");
    const bool renamed = f.enter(rename, L"未保存", &error);
    CloseHandle(lock);
    check(!renamed && !error.empty() && f.primary(L"账号").value == L"小森" && bytes(file) == before,
          "failed save changed the displayed or persisted account");
    auto list = f.more(L"执行名单");
    f.choose(list, L"下移");
    check(f.store.listText() == L"小花\n小森\n开启", "move down");
    f.choose(list, L"上移");
    check(f.store.listText() == L"小森\n小花\n开启", "move up");
    f.choose(list, L"移出名单");
    check(f.store.listText() == L"小花\n开启" && f.primary(L"账号").value == L"小森" &&
              f.row(accountMenu, L"小森").value == L"未列入",
          "removal erased the editor's selected identity");
    check(f.enter(create, L"松露") && f.primary(L"账号").value == L"小森" &&
              f.store.ordered().back().id == first && f.value(first).overrides.deleteReadMail == false,
          "re-adding old spelling allocated an ID or restored an obsolete login name");
    check(f.click(f.more(L"清空账号覆盖")) && !f.store.hasOverrides(first) &&
              f.value(second).overrides.deleteReadMail == true,
          "clearing an account changed another account's overrides");
    // Removing an account with no remaining overrides must also retain its identity across restarts and legacy bulk saves.
    f.choose(list, L"移出名单");
    check(f.store.setList(f.store.listText()) && f.store.load() && f.value(first).username == L"小森",
          "empty detached account did not survive a bulk save");
    f.choose(list, L"加入名单");
    check(f.store.ordered().back().id == first, "rejoined account ID changed");
    const auto editList = f.row(list, L"编辑执行名单").id;
    check(f.enter(editList, L"松露\n小花\n松露\n开启") && f.store.listText() == L"小森\n小花\n小森\n开启",
          "bulk list lost repeated rounds or alias identity");
    check(f.enter(rename, L"改名") && f.store.listText() == L"改名\n小花\n改名\n开启" &&
              f.store.ordered()[0].id == f.store.ordered()[2].id,
          "rename did not migrate every configured round");
    ListChanges bulkStats;
    check(f.store.setList(L"松露\n小花\n小森\n开启", &bulkStats) && !bulkStats.created &&
              f.store.ordered()[0].id==first && f.store.ordered()[2].id==first,
          "legacy bulk editor re-created a historical account identity");
    f.choose(f.primary(L"任务").id, L"一键日常");
    const auto commission = f.primary(L"委托每日");
    const auto on = f.row(commission.id, L"开启").id;
    f.commands.installedComponents =
        components::bit(components::PackId::runtime) | components::bit(components::PackId::vision);
    f.update();
    check(!f.primary(L"家园每日").disabled && !f.primary(L"每日收菜").disabled &&
              f.primary(L"委托每日").disabled && !f.primary(L"委托每日").help.empty() &&
              f.rows(commission.id).empty() && !f.click(on) &&
              f.row(f.primary(L"任务").id, L"委托每日").disabled,
          "missing OCR disabled the wrong row or accepted a stale click");
    check(f.row(f.primary(L"更多操作").id, L"保存本任务快照").disabled && !f.click(f.more(L"保存本任务快照")),
          "snapshot bypassed a missing component");
    f.commands.installedComponents = ~0u;
    f.commands.runningOneTime = jobs::daily;
    f.update();
    check(f.primary(L"新增账号").disabled && f.primary(L"家园每日").disabled &&
              !f.enter(create, L"blocked", &error) && !f.click(on),
          "running account workflow accepted edits");
    f.commands.runningOneTime = 0;
    f.update();
    // Stored names that resemble UI translations must remain literal user data.
    auto prev = i18n::lookup;
    i18n::lookup = [](const wchar_t* s) { return std::wstring_view(s) == L"开启" ? L"Enabled" : s; };
    check(f.row(accountMenu, L"开启").label == L"开启", "localized a user-entered account name");
    i18n::lookup = prev;
    // Populate more than one page without rendering the entire registry as buttons.
    std::wstring names;
    for (int i = 0; i < 35; ++i) {
        if (i)
            names += L"\n";
        names += L"batch" + std::to_wstring(i);
    }
    check(f.enter(editList, names), "bulk edit for multi-page registry");
    check(f.select(L"改名") == first, "outside-list selection not retained");
    auto page = f.rows(accountMenu);
    check(page.size() < 25 && f.row(accountMenu, L"上一页").kind == TrayRowKind::action,
          "unbounded account popup");
    while (true) {
        page = f.rows(accountMenu);
        const auto previous =
            std::find_if(page.begin(), page.end(), [](const auto& r) { return r.label == L"上一页"; });
        if (previous == page.end())
            break;
        check(f.click(previous->id), "page back");
    }
    f.choose(accountMenu, L"batch0");
    check(f.primary(L"账号").value == L"batch0", "paged account selection");
}

void mergeAndStale(const fs::path& root) {
    const auto file = root / "identity.json";
    Fixture f(file);
    check(f.enter(f.primary(L"新增账号").id, L"A") && f.enter(f.primary(L"新增账号").id, L"B"),
          "seed merge case");
    const auto first = f.select(L"A");
    const auto second = f.store.ordered()[1].id;
    json::Value doc;
    check(json::parse(files::fromUtf8(bytes(file)), doc), "read raw merge fixture");
    auto& group = doc.members[L"accounts"].members[first];
    group = json::Value::object();
    auto& daily = group.members[L"DailyTask"] = json::Value::object();
    daily.members[L"future_daily_parameter"] = json::Value::text(L"keep until task reset");
    group.members[L"ThirdPartyTask"] = json::Value::object();
    group.members[L"ThirdPartyTask"].members[L"param"] = json::Value::text(L"left alone");
    check(files::write(file, files::utf8(json::stringify(doc))) && f.store.load(),
          "load future schema fixture");
    f.choose(f.primary(L"家园每日").id, L"开启");
    check(bytes(file).find("future_daily_parameter") != std::string::npos &&
              bytes(file).find("ThirdPartyTask") != std::string::npos,
          "editing a single field erased unknown overrides");
    check(f.click(f.more(L"本任务继承")) && bytes(file).find("future_daily_parameter") == std::string::npos &&
              bytes(file).find("ThirdPartyTask") != std::string::npos,
          "inherit must reset exactly the entire selected task");
    check(f.click(f.more(L"清空账号覆盖")) && bytes(file).find("ThirdPartyTask") == std::string::npos,
          "raw unknown account overrides were not reset by full clear");
    const int rename = f.more(L"编辑账号");
    // A concurrently removed active account must never redirect a pending rename to the next account.
    check(f.store.setList(L"B") && !f.store.accounts().empty(), "remove A through old bulk API");
    check(f.primary(L"账号").value == L"请选择" && !f.primary(L"账号").disabled &&
              !f.enter(rename, L"unsafe") && f.value(second).username == L"B",
          "stale editor renamed another account");
}

void waitMarker(const fs::path& file, unsigned timeout = 4000) {
    const auto end = GetTickCount64() + timeout;
    while (!fs::exists(file) && GetTickCount64() < end)
        Sleep(5);
    check(fs::exists(file), "cross-process writer did not reach its barrier");
}
int writer(bool first) {
    const auto root = fs::current_path();
    check(root.filename().wstring().rfind(L"okap-account-menu-", 0) == 0 &&
              fs::is_regular_file(root / "writer-test"),
          "writer may run only in a generated fixture");
    AccountStore s(root / "parallel.json");
    if (!first) {
        waitMarker(root / "locked");
        std::ofstream(root / "trying").put('x');
    }
    check(s.load() && s.ordered().size() == 1, "parallel seed missing");
    const auto key = s.ordered().front().id;
    check(s.changeOverrides(key,
                            [&](AccountOverrides& v) {
                                if (first) {
                                    std::ofstream(root / "locked").put('x');
                                    waitMarker(root / "trying");
                                    Sleep(120);
                                    check(!fs::exists(root / "second-entered"),
                                          "second writer entered the same transaction");
                                    v.home = false;
                                } else {
                                    std::ofstream(root / "second-entered").put('x');
                                    v.deleteReadMail = false;
                                }
                            }),
          "parallel edit not persisted");
    return 0;
}
void parallelWriters(const fs::path& root) {
    std::ofstream(root / "writer-test").put('x');
    AccountStore s(root / "parallel.json");
    check(s.setList(L"synthetic"), "seed shared account");
    wchar_t self[32768]{};
    check(GetModuleFileNameW(nullptr, self, static_cast<DWORD>(std::size(self))) != 0,
          "find test executable");
    HANDLE processes[2]{};
    for (int i = 0; i < 2; ++i) {
        auto cmd = L"\"" + std::wstring(self) + L"\" " + (i == 0 ? L"--first" : L"--second");
        STARTUPINFOW start{};
        start.cb = sizeof(start);
        PROCESS_INFORMATION child{};
        check(CreateProcessW(self, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                             root.c_str(), &start, &child) != FALSE,
              "launch isolated writer");
        CloseHandle(child.hThread);
        processes[i] = child.hProcess;
    }
    const auto waited = WaitForMultipleObjects(2, processes, TRUE, 12000);
    bool passed = waited == WAIT_OBJECT_0;
    for (auto handle : processes) {
        if (WaitForSingleObject(handle, 0) == WAIT_TIMEOUT) {
            TerminateProcess(handle, 90);
            WaitForSingleObject(handle, 2000);
        }
        DWORD result{};
        passed = GetExitCodeProcess(handle, &result) && result == 0 && passed;
        CloseHandle(handle);
    }
    check(passed && s.load() && s.ordered().front().overrides.home == false &&
              s.ordered().front().overrides.deleteReadMail == false,
          "overlapping saves lost an independent field");
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--first")
            return writer(true);
        if (argc == 2 && std::string_view(argv[1]) == "--second")
            return writer(false);
        const auto root = fs::temp_directory_path() / ("okap-account-menu-" + files::uniqueId());
        fs::create_directories(root);
        struct Cleanup {
            fs::path root;
            ~Cleanup() {
                std::error_code ignored;
                fs::remove_all(root, ignored);
            }
        } guard{root};
        exercise(root / "accounts.json");
        mergeAndStale(root);
        parallelWriters(root);
        std::puts("Account hover choices, scoped snapshots, native defaults, identity, list order and "
                  "unavailable fields passed.");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Account flyout: %s\n", e.what());
        return 1;
    }
}
