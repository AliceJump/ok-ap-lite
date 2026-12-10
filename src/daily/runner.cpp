#include "runner.h"
#include "account_login.h"
#include "claim.h"
#include "commission.h"
#include "../local_files.h"
#include "../game_screenshot.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <cwchar>

namespace lite::daily {
namespace {
namespace fs = std::filesystem;
constexpr const wchar_t* names[]{L"家园每日", L"委托每日", L"每日收菜"};
std::wstring stamp(bool file) {
    SYSTEMTIME time{};
    GetLocalTime(&time);
    wchar_t result[48]{};
    std::swprintf(result, 48, file ? L"%04u%02u%02u_%02u%02u%02u" : L"%04u-%02u-%02u %02u:%02u:%02u", time.wYear,
                  time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond);
    return result;
}
bool openFile(const fs::path& path) {
    HMODULE m = LoadLibraryExW(L"shell32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!m)
        return false;
    FARPROC proc = GetProcAddress(m, "ShellExecuteW");
    HINSTANCE(WINAPI * open)(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, INT) = nullptr;
    static_assert(sizeof(proc) == sizeof(open));
    std::memcpy(&open, &proc, sizeof(open));
    auto result = open ? open(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL) : nullptr;
    FreeLibrary(m);
    return reinterpret_cast<INT_PTR>(result) > 32;
}
void expireOwnedReports(const fs::path& folder) {
    std::error_code ec;
    const auto cutoff = fs::file_time_type::clock::now() - std::chrono::hours(7 * 24);
    for (fs::directory_iterator i(folder, ec), e; !ec && i != e; i.increment(ec)) {
        const auto name = i->path().filename().wstring();
        if (name.rfind(L"日常汇总_", 0) != 0 || i->path().extension() != L".txt")
            continue;
        std::error_code item;
        const auto status = i->symlink_status(item);
        if (item || !fs::is_regular_file(status))
            continue;
        const auto wrote = i->last_write_time(item);
        if (!item && wrote < cutoff)
            fs::remove(i->path(), item);
    }
}
} // namespace
struct DailyRunner::State {
    fs::path root, report;
    std::wstring reportIssue, problem, display = L"未开始";
    DailyOptions globals;
    std::vector<Account> accounts;
    std::vector<RoundResult> rounds;
    std::vector<fs::path> screenshots;
    unsigned index = 0, task = 0;
    enum class Phase { start, account, login, next, main, run, finish, ended, failed };
    Phase phase = Phase::start;
    Navigation nav;
    AccountLogin switcher;
    Home home;
    Commission commission;
    Claim claim;
    bool started = false, finalized = false, entered = false, loginAction = false, claimAction = false;
    bool verifiedMain = false;
    explicit State(fs::path p) : root(std::move(p)) {}
    const AccountOverrides* overrides(const DailyOptions& opt, const AccountStore& store) const {
        if (!globals.multi || !opt.independent || index >= accounts.size())
            return nullptr;
        const auto& key = accounts[index].id;
        for (const auto& a : store.accounts())
            if (a.id == key)
                return &a.overrides;
        return nullptr;
    }
    const wchar_t* taskName() const { return entered && task < 3 ? names[task] : L""; }
    void shot(Frame& frame, bool login) {
        if (root.empty())
            return;
        try {
            auto key = files::uniqueId();
            if (key.empty())
                return;
            auto p = root / L"screenshots" /
                     (L"DailyTask_" + stamp(true) + L"_" + files::fromUtf8(key.substr(0, 8)) + L"_original.png");
            if (frame.pixels().snapshotPhysical([&](const Image& img) {
                    return saveGamePng(p,img,login || globals.multi || frame.maskSnapshotLogin(img));
                }))
                screenshots.push_back(std::move(p));
        } catch (const std::exception&) { /* A failed diagnostic cannot hide the task result. */
        }
    }
    void summarize() {
        if (finalized)
            return;
        finalized = true;
        if (!globals.report || (rounds.empty() && problem.empty()))
            return;
        try {
            writeReport();
        } catch (const std::exception&) {
            reportIssue = L"写入日常汇总失败";
        }
    }
    void writeReport() {
        if (root.empty()) {
            reportIssue = L"无法定位日常报告目录";
            return;
        }
        static constexpr const wchar_t* label[]{L"未处理", L"成功", L"失败", L"跳过", L"已中止"};
        std::wstring text = L"一键日常执行情况汇总  " + stamp(false) + L"\r\n执行状态  " + display + L"\r\n";
        if (!problem.empty())
            text += L"异常信息  " + problem + L"\r\n";
        if (*taskName()) {
            const wchar_t* taskLabel = (display == L"异常结束" || display == L"已中止") ? L"中断时的任务  " : L"当前任务  ";
            text += std::wstring(taskLabel) + taskName() + L"\r\n";
        }
        for (const auto& round : rounds) {
            text += L"\r\n第 " + std::to_wstring(round.round) + L" 轮";
            if (round.accountId.size() == 16 && round.accountId.rfind(L"acc_", 0) == 0 &&
                std::all_of(round.accountId.begin() + 4, round.accountId.end(),
                            [](wchar_t c) { return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'); }))
                text += L"  " + round.accountId;
            text += L"\r\n";
            std::array<unsigned, 5> counts{};
            for (size_t i = 0; i < 3; ++i) {
                const auto state = static_cast<size_t>(round.marks[i]);
                ++counts[state];
                text += std::wstring(label[state]) + L"  " + names[i];
                if (!round.errors[i].empty())
                    text += L"  " + round.errors[i];
                text += L"\r\n";
            }
            text += L"成功 " + std::to_wstring(counts[1]) + L"  失败 " + std::to_wstring(counts[2]) + L"  已中止 " +
                    std::to_wstring(counts[4]) + L"  跳过 " + std::to_wstring(counts[3]) + L"  未处理 " +
                    std::to_wstring(counts[0]) + L"\r\n";
        }
        if (!screenshots.empty()) {
            text += L"\r\n失败截图\r\n";
            for (const auto& p : screenshots)
                text += p.filename().wstring() + L"\r\n";
        }
        const auto folder = root / L"reports" / L"ok-ap-lite" / L"一键日常";
        std::error_code ec;
        fs::create_directories(folder, ec);
        if (ec) {
            reportIssue = L"创建日常报告目录失败";
            return;
        }
        expireOwnedReports(folder);
        const auto prefix = L"日常汇总_" + stamp(true);
        const auto bytes = files::utf8(text);
        for (unsigned i = 0; i < 10000; ++i) {
            auto p = folder / (prefix + (i ? L"_" + std::to_wstring(i) : L"") + L".txt");
            if (files::write(p, bytes, false)) {
                report = p;
                if (globals.openReport && !openFile(report))
                    reportIssue = L"报告已保存，未能打开";
                return;
            }
            if (!fs::exists(p, ec) || ec)
                break;
        }
        reportIssue = L"写入日常汇总失败";
    }
    void abort(const wchar_t* message) {
        problem = message && *message ? message : L"任务已停止";
        display = L"已中止";
        if (entered && task < 3 && rounds.back().marks[task] == RunMark::pending)
            rounds.back().marks[task] = RunMark::aborted;
        phase = Phase::failed;
        summarize();
    }
    Tick fail(const wchar_t* message, Frame* frame) {
        problem = message && *message ? message : L"任务中断";
        for (const auto& account : accounts)
            if (!account.username.empty()) {
                size_t pos = 0;
                while ((pos = problem.find(account.username, pos)) != problem.npos) {
                    problem.replace(pos, account.username.size(), L"［账号］");
                    pos += 4;
                }
            }
        display = L"异常结束";
        if (entered && task < 3) {
            rounds.back().marks[task] = RunMark::failed;
            rounds.back().errors[task] = problem;
        }
        if (frame)
            shot(*frame, !entered);
        phase = Phase::failed;
        summarize();
        return {Status::failed, {}, 0, problem.c_str()};
    }
    Tick progress(Frame& f, const DailyOptions& opt, const HomeOptions& homeOpt,
                  const CommissionOptions& defaultCommission, const ClaimOptions& defaultClaim,
                  AccountStore& store, std::uint64_t now) {
        loginAction = claimAction = false;
        for (;;)
            switch (phase) {
            case Phase::start:
                started = true;
                globals = opt;
                if (opt.multi) {
                    if (!store.load())
                        return fail(store.error().c_str(), nullptr);
                    accounts = store.ordered();
                    if (accounts.empty()) {
                        phase = Phase::ended;
                        display = L"未开始：账号列表为空";
                        return {Status::done, {}, 0, display.c_str()};
                    }
                } else
                    accounts.emplace_back();
                display = L"运行中";
                phase = Phase::account;
                break;
            case Phase::account:
                verifiedMain = false;
                if (index >= accounts.size()) {
                    phase = Phase::finish;
                    break;
                }
                task = 0;
                entered = false;
                nav.reset();
                if (globals.multi) {
                    switcher.start(accounts[index].username, now);
                    phase = Phase::login;
                    break;
                }
                rounds.push_back({index + 1, L"", {}, {}});
                entered = true;
                phase = Phase::next;
                break;
            case Phase::login: {
                const auto t = switcher.step(f, now);
                if (t.status == Status::failed)
                    return fail(t.detail, &f);
                if (t.status != Status::done) {
                    loginAction = true;
                    return t;
                }
                rounds.push_back({index + 1, accounts[index].id, {}, {}});
                entered = true;
                phase = Phase::next;
                break;
            }
            case Phase::next: {
                if (task >= 3) {
                    ++index;
                    entered = false;
                    phase = Phase::account;
                    break;
                }
                bool enabled[] = {opt.home, opt.commission, opt.claim};
                if (const auto* v = overrides(opt, store)) {
                    enabled[0] = v->home.value_or(opt.home);
                    enabled[1] = v->commission.value_or(opt.commission);
                    enabled[2] = v->claim.value_or(opt.claim);
                }
                if (!enabled[task]) {
                    rounds.back().marks[task] = RunMark::skipped;
                    ++task;
                    break;
                }
                home.reset();
                commission.reset();
                claim.reset();
                nav.reset();
                phase = Phase::main;
                break;
            }
            case Phase::main: {
                auto t = nav.ensureMain(f,now,verifiedMain);
                if (t.status == Status::failed)
                    return fail(t.detail, &f);
                if (t.status != Status::done)
                    return t;
                verifiedMain = true;
                nav.reset();
                phase = Phase::run;
                break;
            }
            case Phase::run: {
                Tick tick;
                if (task == 0)
                    tick = home.step(f, nav, now, homeOpt.hatch);
                else if (task == 1) {
                    auto conf = defaultCommission;
                    if (const auto* v = overrides(opt, store)) {
                        conf.stage = v->stage.value_or(conf.stage);
                        conf.gameAuto = v->gameAuto.value_or(conf.gameAuto);
                    }
                    tick = commission.step(f, nav, conf, now);
                } else {
                    auto conf = defaultClaim;
                    if (const auto* v = overrides(opt, store))
                        conf.deleteReadMail = v->deleteReadMail.value_or(conf.deleteReadMail);
                    tick = claim.step(f, nav, conf, now);
                }
                if (tick.status == Status::failed)
                    return fail(tick.detail, &f);
                if (tick.status != Status::done) {
                    claimAction = task == 2;
                    return tick;
                }
                rounds.back().marks[task] = RunMark::success;
                ++task;
                phase = Phase::next;
                break;
            }
            case Phase::finish:
                display = L"完成";
                phase = Phase::ended;
                summarize();
                return {Status::done, {}, 0, display.c_str()};
            case Phase::ended:
                return {Status::done, {}, 0, display.c_str()};
            case Phase::failed:
                return {Status::failed, {}, 0, problem.c_str()};
            }
    }
};
DailyRunner::DailyRunner(fs::path root)
    : state_(std::make_unique<State>(root.empty() ? dataDirectory() : std::move(root))) {}
DailyRunner::~DailyRunner() { cancel(); }
Tick DailyRunner::step(Frame& f, const DailyOptions& opt, const CommissionOptions& co, const ClaimOptions& cl,
                       AccountStore& store, std::uint64_t now, const HomeOptions& homeOpt) {
    try {
        return state_->progress(f, opt, homeOpt, co, cl, store, now);
    } catch (const std::exception&) {
        return state_->fail(L"日常执行异常", &f);
    }
}
int DailyRunner::runningSubtask() const {
    return state_->phase==State::Phase::run && state_->task<3 ? static_cast<int>(state_->task)+2 : 0;
}
void DailyRunner::missingFrame() { state_->home.missingFrame(); }
void DailyRunner::acknowledge(bool sent) {
    if (runningSubtask()==2) state_->home.acknowledge(sent);
    if (state_->loginAction)
        state_->switcher.acknowledge(sent);
    if (state_->claimAction)
        state_->claim.acknowledge(sent);
    state_->loginAction = state_->claimAction = false;
}
void DailyRunner::cancel(const wchar_t* reason) {
    if (state_->started && state_->phase != State::Phase::ended && state_->phase != State::Phase::failed)
        state_->abort(reason);
}
void DailyRunner::reset() {
    cancel();
    state_ = std::make_unique<State>(state_->root);
}
const std::vector<RoundResult>& DailyRunner::rounds() const { return state_->rounds; }
const fs::path& DailyRunner::reportFile() const { return state_->report; }
const std::wstring& DailyRunner::reportError() const { return state_->reportIssue; }
std::optional<notices::Round> DailyRunner::completedRound(unsigned number) const {
    if (!number || number > state_->rounds.size()) return {};
    const auto& round = state_->rounds[number - 1];
    notices::Round result{round.round, static_cast<unsigned>(state_->accounts.size())};
    for (auto status : round.marks) {
        if (status == RunMark::pending || status == RunMark::aborted) return {};
        if (status == RunMark::success) ++result.success;
        else if (status == RunMark::failed) ++result.failed;
        else ++result.skipped;
    }
    return result;
}
} // namespace lite::daily
