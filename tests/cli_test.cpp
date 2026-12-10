#include "command_line.h"
#include "job_numbers.h"
#include "tray_panel.h"
#include <cstdio>
#include <initializer_list>
#include <string>

namespace {
lite::StartOptions parse(std::initializer_list<const wchar_t*> args) {
    return lite::parseArgs(static_cast<int>(args.size()), args.begin());
}
int failures = 0;
void check(bool ok, const char* scenario) {
    if (!ok) {
        std::fprintf(stderr, "CLI: %s\n", scenario);
        ++failures;
    }
}
}

int main() {
    using namespace lite;
    const auto paused=parse({L"tool",L"--paused"});
    check(paused.valid && paused.startPaused && !parse({L"tool",L"--paused",L"-ht1"}).valid,
          "start a tray paused without dispatching a command or a game action");
    const auto opts = parse({L"tool", L"-h", L"-e", L"-t", L"4"});
    check(opts.valid && opts.job == 4 && !opts.triggerId && opts.exitAfter && opts.headless && !opts.help,
          "existing short switches");
    check(!parse({L"tool", L"--debug"}).valid && !parse({L"tool", L"-t", L"1", L"--debug"}).valid,
          "--debug flag rejected");
    struct Entry { const wchar_t* name; int target; };
    const Entry jobs[]{
        {L"daily", 1},
        {L"home", 2},
        {L"commission", 3},
        {L"claim", 4},
        {L"home-orders", 5},
        {L"route", 6},
        {L"home-mill", 7},
        {L"patrol", 8},
    };
    for (const auto& entry : jobs) {
        const auto number = std::to_wstring(entry.target);
        for (const auto* value : {number.c_str(), entry.name}) {
            const auto job = parse({L"tool", L"--task", value, L"--exit"});
            check(job.valid && job.job == entry.target && !job.triggerId && job.exitAfter,
                  "one-time index or canonical short name");
        }
    }
    check(parse({L"tool", L"-t", L"00008"}).job == 8 && !parse({L"tool", L"-t", L"9"}).valid &&
          parse({L"tool", L"--task=HOME-ORDERS"}).job == 5 &&
          parse({L"tool", L"--task=HOME-MILL"}).job == 7 &&
          parse({L"tool", L"--task=PATROL"}).job == 8 &&
          parse({L"tool", L"-he", L"--task=002"}).job == 2,
          "zero-padded numbers, case-insensitive canonical names and attached flags");
    const Entry triggers[]{
        {L"combat", kCombatId},
        {L"dialog", kDialogId},
        {L"star-link", kStarId},
        {L"sprint", kSprintId},
        {L"pickup", kPickupId},
        {L"minigame", kMinigameId},
    };
    for (const auto& entry : triggers) {
        const auto job = parse({L"tool", L"-t", entry.name, L"--headless"});
        check(job.valid && !job.job && job.triggerId == entry.target && job.headless,
              "named trigger must select a single temporary target");
        check(!parse({L"tool", L"-t", entry.name}).valid, "GUI startup accepts one-time tasks only");
    }
    check(parse({L"tool", L"-htpickup"}).triggerId == kPickupId &&
          parse({L"tool", L"-t", L"CoMbAt", L"-h"}).triggerId == kCombatId &&
          parse({L"tool", L"-ht", L"Star-Link"}).triggerId == kStarId,
          "case-insensitive trigger short names");
    for (const auto* rejected : {L"0", L"-1", L"9", L"11", L"12", L"111", L"名称", L"", L"  ",
                                 L"DailyTask", L"src.tasks.onetime.daily_task.DailyTask", L"AutoCombatTask",
                                 L"一键日常", L"Home Daily", L"Auto Combat", L"dai", L"Task"})
        check(!parse({L"tool", L"--headless", L"--task", rejected}).valid,
              "removed debug numbers, legacy Python paths, localized aliases or partial names accepted");
    check(parse({L"tool", L"-t1", L"--timeout-hours=12"}).timeoutHours == 12 &&
          !parse({L"tool", L"-t", L"1", L"--timeout-hours", L"13"}).valid &&
          !parse({L"tool", L"--timeout-hours", L"1"}).valid &&
          !parse({L"tool", L"-htsprint", L"--timeout-hours=1"}).valid,
          "one-time timeout boundaries");
    check(!parse({L"tool", L"-t"}).valid && !parse({L"tool", L"--exit"}).valid &&
          !parse({L"tool", L"--task="}).valid && !parse({L"tool", L"--headless=x"}).valid &&
          !parse({L"tool", L"--task", L"2", L"-t1"}).valid &&
          parse({L"tool", L"--help"}).help && !parse({L"tool", L"-h"}).help,
          "missing values, conflicting task selectors and help");
    for (const auto* component : {L"runtime", L"vision", L"ocr-core", L"ocr-main", L"ocr-ko", L"ocr-regex", L"ui-locales", L"maps", L"all"}) {
        const auto install = parse({L"tool", L"--install-component", component, L"--package-dir",
                                    L"D:\\离线 组件", L"-h"});
        check(install.valid && install.installComponent == component && install.headless &&
              install.packageDirectory == L"D:\\离线 组件" && !install.listComponents &&
              !install.job && !install.triggerId, "component names and offline directory");
    }
    const auto list = parse({L"tool", L"--headless", L"--list-components"});
    check(list.valid && list.listComponents && list.installComponent.empty() && list.headless,
          "inspect components without launching a task");
    check(parse({L"tool", L"--install-component=VISION"}).installComponent == L"vision" &&
          !parse({L"tool", L"--install-component", L"ocr-other"}).valid &&
          !parse({L"tool", L"--install-component=all", L"--install-component=vision"}).valid &&
          !parse({L"tool", L"--install-component=all", L"--list-components"}).valid &&
          !parse({L"tool", L"--install-component=all", L"-e"}).valid &&
          !parse({L"tool", L"--install-component=all", L"-t1"}).valid &&
          !parse({L"tool", L"--list-components", L"-htcombat"}).valid &&
          !parse({L"tool", L"--package-dir", L"D:\\components"}).valid &&
          !parse({L"tool", L"--install-component=vision", L"--package-dir="}).valid,
          "component commands are exclusive and validate their arguments");
    if (!failures) std::puts("CLI task registry, canonical short names, headless triggers and rejection checks passed.");
    return failures != 0;
}
