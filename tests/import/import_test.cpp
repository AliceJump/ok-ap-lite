#include "import/detail.h"
#include "settings_store.h"
#include "daily/accounts.h"
#include "native_png.h"
#include <windows.h>
#include <array>
#include <clocale>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

using namespace lite;
using namespace lite::upstream;
namespace {
void require(bool result, const char* why) {
    if (!result)
        throw std::runtime_error(why);
}
constexpr wchar_t firstId[] = L"aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee";
constexpr wchar_t secondId[] = L"00000000-1111-4222-8333-444444444444";
struct Setup {
    fs::path dir, source, destination;
    Setup() {
        const auto id = files::uniqueId();
        require(!id.empty(), "create private fixture id");
        dir = fs::temp_directory_path() / ("okap-upstream-fixture-" + id);
        source = dir / L"upstream";
        destination = dir / L"native" / L"ok-ap-lite";
        fs::create_directories(source / L"configs");
        fs::create_directories(destination.parent_path());
        require(SetEnvironmentVariableW(L"LOCALAPPDATA", destination.parent_path().c_str()), "private profile");
    }
    ~Setup() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    void put(const fs::path& path, std::string_view data) const {
        require(files::write(path, data), "write fixture");
    }
    void task(const wchar_t* name, std::string_view json) const {
        put(source / L"configs" / (std::wstring(name) + L".json"), json);
    }
    Plan view() const {
        Plan result;
        if (!preview(source, destination, result)) {
            std::wcerr << result.error << L"\n";
            require(false, "read-only preview");
        }
        return result;
    }
    void commit(Plan& plan) const {
        if (!apply(plan)) {
            std::wcerr << plan.error << L"\n";
            require(false, "publish");
        }
    }
};
std::string contents(const fs::path& path) {
    Bytes data;
    require(readBytes(path, data) && data, "read regular file");
    return *data;
}
void collectionCases() {
    constexpr int states[][3]{{0, 0, 0}, {1, 1, 0}, {0, -1, -1}, {-1, 1, -1}, {-1, -1, 1}};
    const wchar_t* names[]{L"AutoPickupTask", L"AutoMiningTask", L"AutoLoggingTask"};
    for (const auto& row : states) {
        Setup p;
        for (size_t i = 0; i < 3; ++i)
            if (row[i] >= 0)
                p.task(names[i], row[i] ? R"json({"_enabled":true})json" : R"json({"_enabled":false})json");
        auto draft = p.view();
        require(!fs::exists(p.destination), "preview created a destination");
        p.commit(draft);
        auto native = loadAppSettings();
        require(native.tasks.pickup == (row[0] > 0 || row[1] > 0 || row[2] > 0), "combined master");
        require(native.options.collection.pickup == (row[0] > 0) &&
                    native.options.collection.mining == (row[1] > 0) &&
                    native.options.collection.logging == (row[2] > 0) && native.options.collection.filterNames,
                "official independent collection switches");
        require(p.view().changes.empty(), "independent migration re-applied");
    }
    Setup partial;
    partial.task(L"AutoPickupTask", u8R"json({"_enabled":false,"挖矿":false,"拾取黑名单":"a\nb"})json");
    partial.task(L"AutoMiningTask", R"json({"_enabled":true})json");
    partial.task(L"AutoLoggingTask", R"json({"_enabled":true})json");
    auto draft = partial.view();
    partial.commit(draft);
    auto app = loadAppSettings();
    require(!app.tasks.pickup && app.options.collection.pickup && !app.options.collection.mining &&
                app.options.collection.logging && app.options.collection.pickupBlacklist == L"a\nb",
            "updated collection primary");
    Setup fresh;
    Plan blank;
    require(!preview(fresh.source, fresh.destination, blank) && !fs::exists(fresh.destination), "empty source");
    fresh.task(L"AutoPickupTask", u8R"json({"挖矿":true,"砍树黑名单":"红果"})json");
    draft = fresh.view();
    fresh.commit(draft);
    app = loadAppSettings();
    require(!app.tasks.pickup && app.options.collection.pickup && app.options.collection.mining,
            "new defaults on partial");
}
void minigameAndTaskCases() {
    Setup p;
    p.task(L"AutoJengaTask",
           R"json({"_enabled":false,"_input_lead_ms":70,"_fall_time_ms":470,"_drift_time_ms":300})json");
    p.task(L"AutoJengaTriggerTask", R"json({"_enabled":true,"_input_lead_ms":12})json");
    p.task(L"AutoRhythmTask", u8R"json({"输入延迟 (ms)":80})json");
    p.task(L"AutoRhythmTriggerTask", u8R"json({"_enabled":true,"输入延迟 (ms)":35})json");
    p.task(L"TreasureUnlockTask", u8R"json({"画调试框":true})json");
    const std::string treasure =
        u8R"json({"_enabled":true,"_校准稳定帧数":7,"_校准位置容差":4,"_校准超时(秒)":5.0,"_消失确认时长(秒)":0.4,"_消失确认超时(秒)":5.0,"_条带存在阈值":0.18000000000012345,"_完成确认时长(秒)":2.0,"_点击重试上限":5,"_钥匙丢失超时(秒)":4.0,"_单次运行时长上限(秒)":30.0,"_检测间隔(秒)":0.12,"画调试框":false})json";
    p.task(L"TreasureUnlockTriggerTask", treasure);
    p.task(L"StarLinkAssistTask",
           u8R"json({"_enabled":true,"检测绿色":false,"_按下时长(秒)":0.012,"_点击冷却(秒)":0.197})json");
    p.task(L"AutoSprintTask",
           u8R"json({"冲刺间隔 (ms)":409,"快速奔跑角色数量":17,"切换角色间隔 (ms)":"900"})json");
    p.task(L"SkipDialogTask", R"json({"_enabled":true,"password":"PRIVATE-SECRET"})json");
    p.task(L"AutoCombatTask", R"json({"_enabled":true})json");
    p.task(L"DailyTask", u8R"json({"家园每日":false,"生成汇总文件":false,"多账户独立配置":true})json");
    p.task(L"CommissionDailyTask", u8R"json({"选择委托":"湍流之守","使用游戏内自动战斗":true})json");
    p.task(L"HomeOrderTask",u8R"json({"提交普通订单":true})json");
    p.task(L"TestTeleportTask",u8R"json({"目标传送点":"701001/70103"})json");
    p.task(L"ClaimDailyTask", u8R"json({"删除已读邮件":false})json");
    p.task(L"TestScreenshotTask", u8R"json({"截图延迟(秒)":1.25})json");
    p.task(L"TestInteractionTask", u8R"json({"点击方式":"foreground_post"})json");
    p.task(L"TestTreasureBandTask",
           u8R"json({"最小长宽比":1.85,"_检测间隔(秒)":0.31,"目标界面":"page_login"})json");
    p.task(L"TestUINavigateTask",
           u8R"json({"目标界面":"page_home_building_crafting_table","超时时间(秒)":1.55})json");
    p.task(
        L"Basic Options",
        R"json({"Auto Start Game When App Starts":true,"Exit App when Game Exits":true,"Mute Game while in Background":true,"Launch with DX11":true,"Start/Stop":"None","Trigger Interval":71,"Enable Blur":true,"Blur Algorithm":"Blur","Blur Interval":1.56,"Enable MCP Server":true,"Discord Webhook":"PRIVATE-SECRET"})json");
    const std::string ini = "[StarLink]\nGreen=1\n[External]\nManual=keep\n";
    p.put(p.destination / L"settings.ini", ini);
    auto draft = p.view();
    require(draft.kept == 1 && draft.settings > 32 && contents(p.destination / L"settings.ini") == ini,
            "preview counters");
    p.commit(draft);
    auto app = loadAppSettings();
    require(app.tasks.minigame && app.tasks.dialogs && app.tasks.combat && app.tasks.star,
            "upstream trigger switches");
    require(app.options.star.green && app.options.star.holdMs == 12 && app.options.star.cooldownMs == 197,
            "INI explicit default wins");
    const auto& opt = app.options;
    require(opt.submitNormalOrders && opt.debug.teleportPoint==L"701001/70103" &&
            std::wstring_view(opt.choiceLabel(OptionId::TeleportPoint))==L"牧场","upstream order option and persistent map ID");
    require(!opt.minigames.jenga && opt.minigames.rhythm && opt.minigames.treasure &&
                opt.get(OptionId::JengaLead) == 70 && opt.get(OptionId::JengaFall) == 470 &&
                opt.get(OptionId::JengaDrift) == 300 && opt.minigames.inputDelayMs == 35 &&
                !opt.get(OptionId::TreasureDebug),
            "official per-game config/trigger precedence");
    const std::pair<OptionId, int> values[]{{OptionId::TreasureStable, 7},
                                            {OptionId::TreasureTolerance, 4},
                                            {OptionId::TreasureCalibration, 5000},
                                            {OptionId::TreasureDisappear, 400},
                                            {OptionId::TreasureDisappearTimeout, 5000},
                                            {OptionId::TreasurePresence, 180000},
                                            {OptionId::TreasureCompletion, 2000},
                                            {OptionId::TreasureRetries, 5},
                                            {OptionId::TreasureKeyTimeout, 4000},
                                            {OptionId::TreasureRunTimeout, 30000},
                                            {OptionId::TreasureInterval, 120},
                                            {OptionId::SprintCharacters, 3},
                                            {OptionId::SprintInterval, 409},
                                            {OptionId::SwitchInterval, 1000},
                                            {OptionId::DebugShotDelay, 1250},
                                            {OptionId::DebugMethod, 1},
                                            {OptionId::DebugAspect, 1850},
                                            {OptionId::DebugBandInterval, 310},
                                            {OptionId::DebugPage, 5},
                                            {OptionId::DebugTimeout, 1550},
                                            {OptionId::AutoStartGame, 1},
                                            {OptionId::ExitWhenGameExits, 1},
                                            {OptionId::MuteWhenBackground, 1},
                                            {OptionId::LaunchDX11, 1},
                                            {OptionId::StartStopKey, 0},
                                            {OptionId::TriggerInterval, 71},
                                            {OptionId::UidBlur, 1},
                                            {OptionId::UidAlgorithm, 0},
                                            {OptionId::UidInterval, 1560}};
    for (const auto& [id, expected] : values)
        require(opt.get(id) == expected, "stored unit/option mismatch");
    require(opt.minigames.treasureOptions.presenceThreshold == 0.18000000000012345,
            "import rounded the original double threshold to integer PPM");
    require(!opt.daily.home && !opt.daily.report && opt.daily.independent && opt.commission.stage == L"湍流之守" &&
                opt.commission.gameAuto && !opt.claim.deleteReadMail,
            "daily child configurations");
    const auto saved = contents(p.destination / L"settings.ini");
    const std::wstring wide(reinterpret_cast<const wchar_t*>(saved.data()), saved.size() / 2);
    require(wide.find(L"Manual=keep") != wide.npos && wide.find(L"PRIVATE-SECRET") == wide.npos,
            "allowlist/in-place INI");
    require(p.view().changes.empty() &&
                contents(p.source / L"configs" / L"TreasureUnlockTriggerTask.json") == treasure,
            "idempotent and source untouched");
    Setup newer;
    newer.task(L"AutoMinigameTask",
               u8R"json({"_enabled":false,"音游":false,"输入延迟 (ms)":0,"祖赞卡之梯":true})json");
    newer.task(L"AutoRhythmTriggerTask", u8R"json({"_enabled":true,"输入延迟 (ms)":80})json");
    newer.task(L"AutoSprintTask", u8R"json({"Shift 连按间隔 (ms)":560,"冲刺间隔 (ms)":400})json");
    draft = newer.view();
    newer.commit(draft);
    app = loadAppSettings();
    require(!app.tasks.minigame && app.options.minigames.jenga && !app.options.minigames.rhythm &&
                !app.options.minigames.treasure && app.options.minigames.inputDelayMs == 0 &&
                app.options.sprint.sprintIntervalMs == 560,
            "aggregate/current value wins");
}
void accountAndPortraitCases() {
    Setup p;
    const auto relative = fs::path(L"configs") / L"account_scoped_overrides.json";
    p.put(p.source / relative, R"json({"account_list_text":"ignored"})json");
    p.task(L"DailyTask", u8R"json({"账号列表":" Alice,FAKE-SECRET\nBob,FAKE-SECRET\nAlice\n,FAKE-SECRET"})json");
    const auto raw =
        u8R"json({"account_list_text":"stale","cookie":"FAKE-SECRET","account_registry":{"acc_0123456789ab":{"username":"Alice,FAKE-SECRET","aliases":["old,FAKE-SECRET","Alice"],"password":"FAKE-SECRET"}},"accounts":{"old":{"DailyTask":{"委托每日":" yes ","生成汇总文件":false,"token":"FAKE-SECRET"},"CommissionDailyTask":{"选择委托":"湍流之守","使用游戏内自动战斗":true},"ClaimDailyTask":{"删除已读邮件":false},"Unknown":{"api":"FAKE-SECRET"}}}})json";
    p.put(p.source / L"user_data" / relative, raw);
    const auto from = p.source / L"user_data" / L"chara";
    p.put(
        from / L"bindings.json",
        R"json({"aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee":null,"00000000-1111-4222-8333-444444444444":"RetiredHero","../unknown":"Private"})json");
    NativePng codec;
    std::array<std::uint32_t, 112 * 112> input;
    input.fill(0xff113355u);
    const auto png = from / (std::wstring(firstId) + L".png");
    require(codec.write(png, input.data(), 112, 112, 112), "legacy crop");
    auto pngBytes = contents(png);
    p.put(png, pngBytes + "FAKE-SECRET");
    auto draft = p.view();
    require(draft.accounts == 2 && draft.overrides == 4 && draft.bindings == 2 && draft.pictures == 1 &&
                draft.accountList && draft.skipped == 2 && !fs::exists(p.destination),
            "read-only portrait/account preview");
    p.commit(draft);
    daily::AccountStore accounts(p.destination / relative);
    require(accounts.load(), "load imported file through normal account UI");
    const auto ordered = accounts.ordered();
    require(ordered.size() == 3 && ordered[0].username == L"Alice" && ordered[0].id == L"acc_0123456789ab" &&
                ordered[1].username == L"Bob" && ordered[2].id == ordered[0].id &&
                ordered[0].overrides.commission == true && ordered[0].overrides.deleteReadMail == false &&
                ordered[0].overrides.stage == L"湍流之守" && !ordered[0].overrides.home &&
                ordered[0].overrides.gameAuto == true,
            "account order, aliases and inherited fields");
    const auto record = contents(p.destination / relative);
    require(record.find("FAKE-SECRET") == record.npos && record.find("ignored") == record.npos &&
                record.find("token") == record.npos && record.find("Unknown") == record.npos,
            "never copy credentials/unknown keys");
    const auto photo = p.destination / L"char" / (std::wstring(firstId) + L".png");
    std::array<std::uint32_t, 56 * 56> out{};
    require(codec.read(photo, out.data(), 56, 56) && out[0] == input[0] &&
                contents(photo).find("FAKE-SECRET") == std::string::npos,
            "resample and discard metadata");
    const auto index = contents(p.destination / L"char" / L"bindings.json");
    require(index.find("BaseChar") != index.npos && index.find("RetiredHero") != index.npos &&
                !fs::exists(p.destination / L"char" / (std::wstring(secondId) + L".png")),
            "missing portrait remains editable");
    auto changed = ordered[0].overrides;
    changed.commission = false;
    require(accounts.setOverrides(ordered[0].id, changed) && accounts.setList(L"Bob"), "manual native edit");
    require(p.view().changes.empty(), "explicit local changes win on repeat");
    require(accounts.load() && accounts.ordered().size() == 1 && accounts.ordered()[0].username == L"Bob",
            "preserve account execution order");
    require(contents(p.source / L"user_data" / relative) == raw && contents(png) == pngBytes + "FAKE-SECRET",
            "upstream files unchanged");
    Setup newer;
    newer.put(newer.source / L"user_data" / L"chara" / L"bindings.json",
              R"json({"aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee":null})json");
    fs::create_directories(newer.source / L"user_data" / L"char");
    newer.task(L"SkipDialogTask", "{}");
    require(newer.view().changes.empty(), "empty current char directory supersedes legacy");

    Setup overlapping;
    overlapping.task(L"DailyTask", u8R"json({"账号列表":"\n"})json");
    overlapping.put(
        overlapping.destination / relative,
        u8R"json({"account_registry":{"acc_999999999999":{"username":"Alice","aliases":["Alice"]}},"accounts":{"Alice":{"DailyTask":{"家园每日":false}}}})json");
    overlapping.put(
        overlapping.source / L"user_data" / relative,
        u8R"json({"account_list_text":"Alice","account_registry":{"acc_222222222222":{"username":"Alice","aliases":["zOld"]}},"accounts":{"zOld":{"DailyTask":{"家园每日":true,"委托每日":true,"每日收菜":true}},"acc_222222222222":{"DailyTask":{"委托每日":false}}}})json");
    draft = overlapping.view();
    overlapping.commit(draft);
    daily::AccountStore merged(overlapping.destination / relative);
    require(merged.load() && merged.ordered().size() == 1 && merged.ordered()[0].id == L"acc_999999999999" &&
                merged.ordered()[0].overrides.home == false && merged.ordered()[0].overrides.commission == false &&
                merged.ordered()[0].overrides.claim == true,
            "blank task list, legacy names, native priority and upstream insertion-order update");
    require(overlapping.view().changes.empty(), "mixed-format alias import remains idempotent");
}
void unsafeSources() {
    Setup p;
    const auto secret = p.dir / L"private-only-for-fixture";
    p.put(secret / L"bindings.json", R"json({"aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee":"RetiredHero"})json");
    p.put(p.source / L"configs" / L"Notification.json", R"json({"password":"FAKE-SECRET"})json");
    p.task(L"SkipDialogTask", R"json({"_enabled":true})json");
    p.task(L"AutoMinigameTask", "{bad json");
    const auto from = p.source / L"user_data" / L"char";
    fs::create_directories(from.parent_path());
    if (CreateSymbolicLinkW(from.c_str(), secret.c_str(), 3) ||
        CreateSymbolicLinkW(from.c_str(), secret.c_str(), 1)) {
        Plan plan;
        require(!preview(p.source, p.destination, plan) && !fs::exists(p.destination),
                "reject user_data directory links");
        require(RemoveDirectoryW(from.c_str()) != FALSE, "remove only fixture link");
    }
    auto draft = p.view();
    require(draft.settings == 1 && draft.skipped == 1 && draft.changes.size() == 1,
            "ignore unrelated credential files and report malformed known files");
    p.commit(draft);
    const auto before = contents(p.destination / L"settings.ini");
    require(!preview(p.dir, p.destination, draft) && contents(p.destination / L"settings.ini") == before,
            "never import into the original tree");
}
void ordinarySaveBeforeImport() {
    Setup p;
    auto native = loadAppSettings();
    native.tasks.sprint = true;
    native.options.star.red = false;
    require(saveAppSettings(native), "ordinary task and option change");
    native.tasks.sprint = false;
    native.options.star.red = true;
    require(saveAppSettings(native), "ordinary restore of explicitly saved values");
    p.task(L"AutoSprintTask", R"json({"_enabled":true})json");
    p.task(L"StarLinkAssistTask", u8R"json({"_enabled":true,"检测绿色":false,"检测红色":false})json");
    auto draft = p.view();
    require(draft.kept == 2 && draft.settings == 2, "ordinary save makes only previously saved fields explicit");
    p.commit(draft);
    const auto loaded = loadAppSettings();
    require(!loaded.tasks.sprint && loaded.tasks.star && loaded.options.star.red && !loaded.options.star.green,
            "explicitly restored local defaults survive while untouched fields import");
}
void transactionCases() {
    Setup p;
    p.task(L"SkipDialogTask", R"json({"_enabled":true})json");
    p.task(L"DailyTask", u8R"json({"账号列表":"offline"})json");
    p.put(p.destination / L"settings.ini", "[User]\nUntouched=A\n");
    const auto accounts = p.destination / L"configs" / L"account_scoped_overrides.json";
    p.put(accounts, "{}");
    auto draft = p.view();
    p.put(p.destination / L"settings.ini", "[User]\nUntouched=CHANGED\n");
    require(!apply(draft) && contents(accounts) == "{}" &&
                contents(p.destination / L"settings.ini") == "[User]\nUntouched=CHANGED\n",
            "reject stale preview before any publication");
    draft = p.view();
    const auto before = contents(p.destination / L"settings.ini");
    HANDLE busy = CreateFileW((p.destination / L"settings.ini").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    require(busy != INVALID_HANDLE_VALUE, "lock final output");
    const auto result = apply(draft);
    CloseHandle(busy);
    require(!result && contents(p.destination / L"settings.ini") == before && contents(accounts) == "{}" &&
                !fs::exists(p.destination / L".upstream-import.pending"),
            "rollback after an actual locked second output");
    draft = p.view();
    p.commit(draft);
    require(p.view().changes.empty(), "retry succeeds after sharing violation");
    Setup crash;
    const auto journal = crash.destination / L".upstream-import.pending";
    crash.put(crash.destination / L"settings.ini", "after");
    crash.put(journal / L"0.old", "before");
    crash.put(journal / L"0.new", "after");
    crash.put(journal / L"0.swap", "recent external edit");
    crash.put(journal / L"0.started", "ok-ap-lite/upstream-import/1");
    crash.put(
        journal / L"manifest.json",
        R"json({"format":"ok-ap-lite/upstream-import/1","changes":[{"path":"settings.ini","before":true}]})json");
    std::wstring error;
    require(recover(crash.destination, error) &&
                contents(crash.destination / L"settings.ini") == "recent external edit" && !fs::exists(journal),
            "recover interrupted atomic exchange, including a raced editor's original");
    crash.put(crash.destination / L"settings.ini", "after");
    crash.put(journal / L"0.new", "after");
    crash.put(journal / L"0.put", "after");
    crash.put(journal / L"0.started", "ok-ap-lite/upstream-import/1");
    crash.put(
        journal / L"manifest.json",
        R"json({"format":"ok-ap-lite/upstream-import/1","changes":[{"path":"settings.ini","before":false}]})json");
    require(recover(crash.destination, error) && contents(crash.destination / L"settings.ini") == "after",
            "identical file created by another process before our rename is preserved");
    crash.put(
        journal / L"manifest.json",
        R"json({"format":"ok-ap-lite/upstream-import/1","changes":[{"path":"../forbidden","before":true}]})json");
    require(!recover(crash.destination, error) && contents(crash.destination / L"settings.ini") == "after",
            "never follow arbitrary journal paths");
}
} // namespace
int main() {
    try {
        collectionCases();
        require(std::setlocale(LC_NUMERIC,"de-DE") && std::string(std::localeconv()->decimal_point)==",",
                "test needs a comma-decimal numeric locale");
        minigameAndTaskCases();
        std::setlocale(LC_NUMERIC,"C");
        accountAndPortraitCases();
        unsafeSources();
        ordinarySaveBeforeImport();
        transactionCases();
        std::cout << "Private upstream migration fixtures, account/portrait privacy, preview, rollback and "
                     "retries passed.\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
