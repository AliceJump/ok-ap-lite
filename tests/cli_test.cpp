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
    const auto opts = parse({L"tool", L"-h", L"-e", L"-t", L"4", L"--debug"});
    check(opts.valid && opts.job == 4 && !opts.triggerId && opts.exitAfter && opts.headless &&
          opts.debug && !opts.help, "existing short switches");
    struct Entry { const wchar_t* name; const wchar_t* display; int target; };
    const Entry jobs[]{
        {L"src.tasks.onetime.daily_task.DailyTask", L"一键日常", 1},
        {L"src.tasks.onetime.home_daily_task.HomeDailyTask", L"家园每日", 2},
        {L"src.tasks.onetime.commission_daily_task.CommissionDailyTask", L"委托每日", 3},
        {L"src.tasks.onetime.claim_daily_task.ClaimDailyTask", L"每日收菜", 4},
        {L"src.tasks.onetime.home_order_task.HomeOrderTask", L"一键家园订单", 5},
        {L"src.tasks.onetime.run_route_task.RunRouteTask", L"运行路线", 6},
        {L"src.tasks.test.test_screenshot_task.TestScreenshotTask", L"截图测试", 7},
        {L"src.tasks.test.test_interaction_task.TestInteractionTask", L"输入方式测试", 8},
        {L"src.tasks.test.test_treasure_band_task.TestTreasureBandTask", L"颜色带检测", 9},
        {L"src.tasks.test.test_ui_navigate_task.TestUINavigateTask", L"UI导航测试", 10},
        {L"src.tasks.test.test_teleport_task.TestTeleportTask", L"传送测试", 11},
    };
    for (const auto& entry : jobs) {
        const auto number = std::to_wstring(entry.target);
        for (const auto* value : {number.c_str(), entry.name, entry.display}) {
            const auto job = parse({L"tool", L"--task", value, L"--exit"});
            check(job.valid && job.job == entry.target && !job.triggerId && job.exitAfter,
                  "one-time index, upstream module path or display name");
        }
    }
    check(parse({L"tool", L"-t", L"00011"}).job==11 && !parse({L"tool",L"-t",L"12"}).valid &&
          parse({L"tool",L"--task=農園の注文を一括納品"}).job==5 &&
          parse({L"tool",L"--task=Prueba de teletransporte"}).job==11,"two-digit task and translated names");
    check(lite::jobs::fromLegacy(5)==7 && lite::jobs::fromLegacy(8)==10 && lite::jobs::toLegacy(5)==0 &&
          lite::jobs::toLegacy(11)==0 && lite::jobs::toLegacy(7)==5 &&
          lite::jobs::fromProtocol3(6)==7 && lite::jobs::fromProtocol3(10)==11 &&
          lite::jobs::toProtocol3(6)==0 && lite::jobs::toProtocol3(11)==10,"older tray must not dispatch a different task");
    const Entry triggers[]{
        {L"src.tasks.trigger.auto_combat_task.AutoCombatTask", L"自动战斗", kCombatId},
        {L"src.tasks.trigger.skip_dialog_task.SkipDialogTask", L"跳剧情", kDialogId},
        {L"src.tasks.trigger.star_link_assist_task.StarLinkAssistTask", L"辅助星结", kStarId},
        {L"src.tasks.trigger.auto_sprint_task.AutoSprintTask", L"自动冲刺", kSprintId},
        {L"src.tasks.trigger.auto_pickup_task.AutoPickupTask", L"自动收集", kPickupId},
        {L"src.tasks.trigger.auto_minigame_task.AutoMinigameTask", L"自动小游戏", kMinigameId},
    };
    for (const auto& entry : triggers) {
        for (const auto* value : {entry.name, entry.display}) {
            const auto job = parse({L"tool", L"-t", value, L"--headless"});
            check(job.valid && !job.job && job.triggerId == entry.target && job.headless,
                  "named trigger must select a single temporary target");
            check(!parse({L"tool", L"-t", value}).valid, "GUI startup accepts one-time tasks");
        }
    }
    check(parse({L"tool", L"--task=old.install.hOmEdAiLyTaSk"}).job == 2,
          "renamed module resolves by stable class");
    check(parse({L"tool", L"-t", L" TestScreenshot "}).job == 7,
          "unique partial class and surrounding whitespace");
    check(parse({L"tool", L"-t", L"交互测试"}).job == 8 &&
          parse({L"tool", L"-t", L"宝箱条带测试"}).job == 9 &&
          parse({L"tool", L"-t", L"界面导航测试"}).job == 10, "native tray labels");
    check(parse({L"tool", L"-t=Home Daily"}).job == 2 &&
          parse({L"tool", L"-t", L"cOmMiSsIoN DaIlY"}).job == 3 &&
          parse({L"tool", L"-he", L"--task=008"}).job == 8, "English and attached forms");
    check(parse({L"tool", L"-htAutoPickup"}).triggerId == kPickupId &&
          parse({L"tool", L"-t", L"Auto Combat", L"-h"}).triggerId == kCombatId &&
          parse({L"tool", L"-ht", L"自動戦闘"}).triggerId == kCombatId &&
          parse({L"tool", L"-ht", L"Star Link Assist"}).triggerId == kStarId,
          "localized and unique partial trigger aliases");
    for (const auto* invalid : {L"0", L"-1", L"12", L"111", L"名称", L"", L"  ", L"Task", L"Daily", L"每日", L"自动"})
        check(!parse({L"tool", L"--headless", L"--task", invalid}).valid,
              "out-of-range, unknown or ambiguous selector accepted");
    check(parse({L"tool", L"-t1", L"--timeout-hours=12"}).timeoutHours == 12 &&
          !parse({L"tool", L"-t", L"1", L"--timeout-hours", L"13"}).valid &&
          !parse({L"tool", L"--timeout-hours", L"1"}).valid &&
          !parse({L"tool", L"-htAutoSprint", L"--timeout-hours=1"}).valid,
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
          !parse({L"tool", L"--list-components", L"-htAutoCombatTask"}).valid &&
          !parse({L"tool", L"--package-dir", L"D:\\components"}).valid &&
          !parse({L"tool", L"--install-component=vision", L"--package-dir="}).valid,
          "component commands are exclusive and validate their arguments");
    if (!failures) std::puts("CLI task registry, aliases, headless triggers and ambiguity checks passed.");
    return failures != 0;
}
