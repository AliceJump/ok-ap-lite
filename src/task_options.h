#pragma once
#include "collection/collection_options.h"
#include "daily/options.h"
#include "diagnostics/options.h"
#include "device/capture_mode.h"
#include "treasure.h"
#include "jenga/jenga.h"
#include <array>
#include <cstddef>
#include <limits>

namespace lite {

enum class OptionId : int {
    Green = 301,
    Yellow,
    Red,
    RequireArc,
    MinArea,
    HitFrames,
    CooldownMs,
    HoldMs,
    AfterMs,
    ClickLog,
    StarDebug,
    SprintCharacters = 320,
    SprintInterval,
    SwitchInterval,
    SprintAfterSwitch,
    Rhythm = 330,
    InputDelay,
    Treasure,
    TreasureDebug,
    Jenga,
    JengaLead,
    JengaFall,
    JengaDrift,
    CharacterLibrary = 345,
    CollectMining = 350,
    CollectLogging,
    CollectPickup,
    MiningRules,
    LoggingRules,
    PickupRules,
    CollectNameFilter,
    Language = 360,
    UidBlur,
    UidAlgorithm,
    UidInterval,
    CaptureMode,
    GameExecutable,
    LaunchDX11,
    LaunchGame,
    UiLanguage,
    TreasureStable = 370,
    TreasureTolerance,
    TreasureCalibration,
    TreasureDisappear,
    TreasureDisappearTimeout,
    TreasurePresence,
    TreasureCompletion,
    TreasureRetries,
    TreasureKeyTimeout,
    TreasureRunTimeout,
    TreasureInterval,
    AutoStartGame = 390, ExitWhenGameExits, MuteWhenBackground, StartStopKey, TriggerInterval, SystemNotifications, ThemePack,
    AutoRecordGamePath,
    DailyHome = 510,
    DailyCommission,
    DailyClaim,
    DailyReport,
    DailyOpenReport,
    DailyMulti,
    DailyIndependent,
    AccountList,
    AccountOverrides,
    CommissionStage = 525,
    CommissionAuto,
    ClaimDeleteMail,
    HomeOrderNormal,
    RouteRepeat = 530,
    RouteQueue,
    RouteManager,
    DebugShotDelay = 550,
    DebugMethod,
    DebugV,
    DebugS,
    DebugHeight,
    DebugWidth,
    DebugAspect,
    DebugRejected,
    DebugOverlay,
    DebugSaveBands,
    DebugBandDuration,
    DebugBandInterval,
    DebugPage,
    DebugTimeout,
    DebugSettle,
    TeleportPoint
};

enum class TaskGroup {
    none,
    starLink,
    sprint,
    minigame,
    combat,
    collection,
    general,
    daily,
    commission,
    claim,
    debugScreenshot,
    debugInteraction,
    debugBands,
    debugNavigation,
    homeOrders,
    runRoute,
    debugTeleport
};
enum class EditorKind { value, text, choice, command };

struct OptionSpec {
    OptionId id;
    const wchar_t* label;
    int min, max;
    const wchar_t* key;
    const wchar_t* description{};
    int step = 1;
    EditorKind editor = EditorKind::value;
    int divisor = 1; // stored integer units per displayed unit
    bool hidden = false;
    constexpr bool visibleInMenu() const { return label[0] != L'_' && !hidden; }
    constexpr bool isToggle() const { return editor == EditorKind::value && min == 0 && max == 1; }
};

inline constexpr OptionSpec starOptionSpecs[] = {
    {OptionId::Green, L"检测绿色", 0, 1, L"Green",
     L"识别绿色的高概率可射击提示。三种颜色全关时，会检测全部颜色。"},
    {OptionId::Yellow, L"检测黄色", 0, 1, L"Yellow",
     L"识别金黄色的中等概率可射击提示。三种颜色全关时，会检测全部颜色。"},
    {OptionId::Red, L"检测红色", 0, 1, L"Red",
     L"识别橙红色的低概率可射击提示。三种颜色全关时，会检测全部颜色。"},
    {OptionId::RequireArc, L"要求环形", 0, 1, L"RequireArc", L"识别彩色圆环或弧形光效。关闭后可匹配实心色块。"},
    {OptionId::MinArea, L"_最小面积", 20, 15744, L"MinArea"},
    {OptionId::HitFrames, L"_连续命中帧数", 1, 9999, L"HitFrames"},
    {OptionId::CooldownMs, L"_点击冷却(秒)", 0, 600000, L"CooldownMs"},
    {OptionId::HoldMs, L"_按下时长(秒)", 0, 600000, L"HoldMs"},
    {OptionId::AfterMs, L"_点击后等待(秒)", 0, 600000, L"AfterMs"},
    {OptionId::ClickLog, L"记录点击日志", 0, 1, L"ClickLog", L"记录辅助星结识别到的提示与点击。"},
    {OptionId::StarDebug, L"画调试框", 0, 1, L"DebugBoxes", L"在星结界面标出识别到的射击提示。"},
};

inline constexpr OptionSpec sprintOptionSpecs[] = {
    {OptionId::SprintCharacters, L"快速奔跑角色数量", 1, 3, L"CharacterCount",
     L"1 人时只冲刺，2–3 人时按队伍顺序切人冲刺。"},
    {OptionId::SprintInterval, L"Shift 连按间隔 (ms)", 50, 10000, L"SprintIntervalMs",
     L"连续两次冲刺按键的目标间隔（毫秒）。", 10, EditorKind::value, 1, true},
    {OptionId::SwitchInterval, L"切换角色间隔 (ms)", 300, 10000, L"SwitchIntervalMs",
     L"连续两次切换角色的目标间隔（毫秒），单人时不生效。", 10, EditorKind::value, 1, true},
    {OptionId::SprintAfterSwitch, L"切人后首次冲刺延迟 (ms)", 50, 2000, L"AfterSwitchDelayMs",
     L"切换角色后，等待多久再按第一次 Shift（毫秒）；仅多名角色时生效。", 10, EditorKind::value, 1, true},
};

inline constexpr int maxSettingValue = (std::numeric_limits<int>::max)();
inline constexpr OptionSpec minigameOptionSpecs[] = {
    {OptionId::Jenga, L"祖赞卡之梯", 0, 1, L"Jenga", L"识别移动图腾和支撑面，在合适时机投放。"},
    {OptionId::Rhythm, L"音游", 0, 1, L"Rhythm", L"识别音游轨道，按蓝、红、紫色音符自动敲击或长按 A、D。"},
    {OptionId::InputDelay, L"输入延迟 (ms)", 0, 150, L"InputDelayMs",
     L"提前发送音游按键，补偿从采集画面到游戏收到输入的延迟。", 1, EditorKind::value, 1, true},
    {OptionId::Treasure, L"宝箱开锁", 0, 1, L"Treasure", L"检测到开锁界面时，在钥匙对准亮色条带时点击。"},
    {OptionId::TreasureDebug, L"画调试框", 0, 1, L"TreasureDebug", L"在开锁界面标出钥匙和目标条带。", 1, EditorKind::value, 1, true},
    {OptionId::JengaLead, L"_input_lead_ms", 0, 150, L"JengaInputLeadMs"},
    {OptionId::JengaFall, L"_fall_time_ms", 0, maxSettingValue, L"JengaFallTimeMs"},
    {OptionId::JengaDrift, L"_drift_time_ms", 0, maxSettingValue, L"JengaDriftTimeMs"},
    {OptionId::TreasureStable, L"_校准稳定帧数", 1, maxSettingValue, L"TreasureStableFrames"},
    {OptionId::TreasureTolerance, L"_校准位置容差", 1, maxSettingValue, L"TreasurePositionTolerance"},
    {OptionId::TreasureCalibration, L"_校准超时(秒)", 0, maxSettingValue, L"TreasureCalibrationTimeoutMs"},
    {OptionId::TreasureDisappear, L"_消失确认时长(秒)", 0, maxSettingValue, L"TreasureDisappearanceMs"},
    {OptionId::TreasureDisappearTimeout, L"_消失确认超时(秒)", 0, maxSettingValue,
     L"TreasureDisappearanceTimeoutMs"},
    {OptionId::TreasurePresence, L"_条带存在阈值", 0, 1000000, L"TreasurePresenceThreshold"},
    {OptionId::TreasureCompletion, L"_完成确认时长(秒)", 0, maxSettingValue, L"TreasureCompletionMs"},
    {OptionId::TreasureRetries, L"_点击重试上限", 0, maxSettingValue, L"TreasureRetryLimit"},
    {OptionId::TreasureKeyTimeout, L"_钥匙丢失超时(秒)", 0, maxSettingValue, L"TreasureKeyTimeoutMs"},
    {OptionId::TreasureRunTimeout, L"_单次运行时长上限(秒)", 0, maxSettingValue, L"TreasureRunTimeoutMs"},
    {OptionId::TreasureInterval, L"_检测间隔(秒)", 20, maxSettingValue, L"TreasureIntervalMs"},
};

inline constexpr OptionSpec characterLibraryRow{
    OptionId::CharacterLibrary, L"角色管理", 0, 0, L"", L"采集队伍头像，为识别到的角色绑定战斗策略。", 1,
    EditorKind::command};

inline constexpr const wchar_t* ruleHelp =
    L"设置名称规则需要文字识别和正则组件。用换行、逗号或顿号分隔。匹配规则或名称识别不清时会跳过当前目标。";
inline constexpr OptionSpec collectionOptionSpecs[]{
    {OptionId::CollectNameFilter,L"高级名称过滤",0,1,L"FilterNames",L"安装文字识别组件后按名称排除商店、调查等交互。基础拾取只核对选中的 F 和图标。"},
    {OptionId::CollectMining, L"挖矿", 0, 1, L"Mining", L"识别 F 当前选中行的挖矿图标。"},
    {OptionId::CollectLogging, L"砍树", 0, 1, L"Logging", L"识别 F 当前选中行的砍树图标。"},
    {OptionId::CollectPickup, L"拾取", 0, 1, L"Pickup", L"识别 F 当前选中行的可拾取物品。"},
    {OptionId::MiningRules, L"挖矿黑名单", 0, 0, L"MiningBlacklist", ruleHelp, 1, EditorKind::text},
    {OptionId::LoggingRules, L"砍树黑名单", 0, 0, L"LoggingBlacklist", ruleHelp, 1, EditorKind::text},
    {OptionId::PickupRules, L"拾取黑名单", 0, 0, L"PickupBlacklist", ruleHelp, 1, EditorKind::text}};
inline constexpr OptionSpec generalOptionSpecs[]{
    {OptionId::SystemNotifications,L"系统通知",0,1,L"SystemNotifications",L"在 Windows 通知区显示日常、宝箱和诊断任务的重要结果，遵循系统免打扰设置。",1,EditorKind::value,1,true},
    {OptionId::AutoStartGame,L"随助手启动游戏",0,1,L"AutoStartGame",L"启动助手时自动打开已选的游戏程序。"},
    {OptionId::ExitWhenGameExits,L"游戏退出时关闭助手",0,1,L"ExitWhenGameExits",L"已连接的游戏退出后关闭助手。",1,EditorKind::value,1,true},
    {OptionId::MuteWhenBackground,L"游戏在后台时静音",0,1,L"MuteWhenBackground",L"游戏切到后台时静音，返回前台后恢复。"},
    {OptionId::StartStopKey,L"暂停或继续快捷键",0,4,L"StartStopKey",L"选择额外的暂停或继续按键。Ctrl+Alt+F11 仍可使用。",1,EditorKind::choice,1,true},
    {OptionId::TriggerInterval,L"触发任务间隔 (ms)",0,maxSettingValue,L"TriggerIntervalMs",L"相邻触发任务之间的额外等待时间。增大间隔可降低 CPU 和 GPU 占用。",1,EditorKind::value,1,true},
    {OptionId::UiLanguage,L"界面语言",0,6,L"UiLanguage",L"选择助手窗口与托盘界面的显示语言。",1,EditorKind::choice},
    {OptionId::ThemePack,L"界面主题",0,3,L"",L"选择托盘与浮层的配色和动效主题。",1,EditorKind::choice},
    {OptionId::CaptureMode, L"截图方式", 0, 4, L"CaptureMode",
     L"选择游戏画面来源。前台局部采集最轻量，自动模式会依次尝试可用方式。", 1, EditorKind::choice},
    {OptionId::GameExecutable, L"选择游戏程序", 0, 0, L"GameExecutable",
     L"选择游戏可执行文件，供启动游戏使用。", 1, EditorKind::command},
    {OptionId::AutoRecordGamePath, L"自动记录游戏路径", 0, 1, L"AutoRecordGamePath",
     L"检测到运行中的游戏时自动保存其程序路径；关闭后不会自动覆盖当前配置。"},
    {OptionId::LaunchDX11, L"使用 DX11 启动", 0, 1, L"LaunchDX11", L"启动游戏时添加 DirectX 11 启动参数。", 1, EditorKind::value, 1, true},
    {OptionId::LaunchGame, L"启动游戏", 0, 0, L"", L"启动已选的游戏程序，再次点击可取消等待。", 1,
     EditorKind::command},
    {OptionId::Language, L"游戏语言", 0, 6, L"Language", L"选择游戏界面的语言，用于资源名称和文字识别。", 1,
     EditorKind::choice},
    {OptionId::UidBlur, L"遮挡 UID", 0, 1, L"UidBlur", L"在游戏画面中遮挡个人 UID。"},
    {OptionId::UidAlgorithm, L"遮挡算法", 0, 1, L"UidAlgorithm", L"选择模糊或图像修复。", 1,
     EditorKind::choice, 1, true},
    {OptionId::UidInterval, L"刷新间隔（秒）", 0, maxSettingValue, L"UidIntervalMs",
     L"设置 UID 区域的刷新间隔。", 100, EditorKind::value, 1000, true}};
inline constexpr OptionSpec dailyOptionSpecs[]{
    {OptionId::DailyHome, L"家园每日", 0, 1, L"Home", L"领取家园建筑和牧场产出。"},
    {OptionId::DailyCommission, L"委托每日", 0, 1, L"Commission", L"消耗体力完成选定的每日委托。"},
    {OptionId::DailyClaim, L"每日收菜", 0, 1, L"Claim", L"领取邮件、惊喜盒子、活跃度和大月卡奖励。"},
    {OptionId::DailyReport, L"生成汇总文件", 0, 1, L"Report", L"日常结束后将各项执行结果保存为报告。"},
    {OptionId::DailyOpenReport, L"自动打开汇总文件", 0, 1, L"OpenReport", L"生成报告后用系统默认程序打开。", 1, EditorKind::value, 1, true},
    {OptionId::DailyMulti, L"多账户模式", 0, 1, L"MultiAccount", L"按账号列表顺序逐个切换并执行日常。"},
    {OptionId::DailyIndependent, L"多账户独立配置", 0, 1, L"Independent", L"为各账户分别指定任务和参数。"},
    {OptionId::AccountList, L"账号列表", 0, 0, L"", L"每行一个账号，排列顺序就是执行顺序。", 1,
     EditorKind::command, 1, true},
    {OptionId::AccountOverrides, L"账号配置", 0, 0, L"", L"编辑每个账号独立使用的任务选项。", 1,
     EditorKind::command}};
inline constexpr OptionSpec commissionOptionSpecs[]{
    {OptionId::CommissionStage, L"选择委托", 0, static_cast<int>(daily::commissionStages.size()) - 1, L"Stage",
     L"从基础材料、首领挑战和装备委托中选择关卡。", 1, EditorKind::choice},
    {OptionId::CommissionAuto, L"使用游戏内自动战斗", 0, 1, L"GameAuto",
     L"关闭时由助手战斗，通关后开启游戏内自动战斗领取奖励。"}};
inline constexpr OptionSpec claimOptionSpecs[]{
    {OptionId::ClaimDeleteMail, L"删除已读邮件", 0, 1, L"DeleteReadMail", L"领取邮件奖励后清理已读邮件。"}};
inline constexpr OptionSpec orderOptionSpecs[]{
    {OptionId::HomeOrderNormal, L"提交普通订单", 0, 1, L"SubmitNormal", L"提交材料齐全的普通订单，缺少材料的普通订单留在看板上。"}};
inline constexpr OptionSpec routeOptionSpecs[]{
    {OptionId::RouteRepeat, L"循环运行", 0, 1, L"Repeat", L"按队列顺序重复运行已选择的路线。"},
    {OptionId::RouteQueue, L"_路线队列", 0, 0, L"Queue", L"按换行分隔的已保存路线队列。", 1, EditorKind::text, 1, true},
    {OptionId::RouteManager, L"路线管理", 0, 0, L"", L"打开路线管理窗口，录制路线或编辑路线队列与方案。", 1,
     EditorKind::command}};
inline constexpr OptionSpec diagnosticSpecs[]{
    {OptionId::TeleportPoint, L"目标传送点", 0, static_cast<int>(std::size(waypoints::destinations)) - 1, L"TeleportPoint",
     L"按地图选择目的地，传送后核对玩家的位置。", 1, EditorKind::choice},
    {OptionId::DebugShotDelay, L"截图延迟(秒)", 0, maxSettingValue, L"ScreenshotDelayMs",
     L"等待后截取当前游戏画面。", 100, EditorKind::value, 1000, true},
    {OptionId::DebugMethod, L"点击方式", 0, 4, L"InteractionMethod", L"选择交互测试使用的点击方式。", 1,
     EditorKind::choice},
    {OptionId::DebugV, L"V 下限", 0, 255, L"MinValue", L"检测条带的最低亮度。"},
    {OptionId::DebugS, L"S 上限", 0, 255, L"MaxSaturation", L"检测条带的最高饱和度。"},
    {OptionId::DebugHeight, L"最小高度", 1, 1080, L"MinHeight", L"候选条带需要达到的最小高度。"},
    {OptionId::DebugWidth, L"最大宽度", 1, 1920, L"MaxWidth", L"候选条带允许的最大宽度。"},
    {OptionId::DebugAspect, L"最小长宽比", 0, 100000, L"MinAspectMilli", L"候选条带高度与宽度的最小比例。", 100,
     EditorKind::value, 1000},
    {OptionId::DebugRejected, L"显示被过滤候选", 0, 1, L"ShowRejected",
     L"用不同颜色标出没有通过筛选的候选区域。"},
    {OptionId::DebugOverlay, L"自动开启覆盖层", 0, 1, L"AutoOverlay", L"运行检测时开启标框覆盖层。"},
    {OptionId::DebugSaveBands, L"结束时保存截图", 0, 1, L"SaveBandImage", L"保存检测到的首个命中画面。"},
    {OptionId::DebugBandDuration, L"_运行时长(秒)", 0, maxSettingValue, L"BandDurationMs"},
    {OptionId::DebugBandInterval, L"_检测间隔(秒)", 50, maxSettingValue, L"BandIntervalMs"},
    {OptionId::DebugPage, L"目标界面", 1, static_cast<int>(daily::Page::count) - 1, L"TargetPage",
     L"选择要导航前往的游戏界面。", 1, EditorKind::choice},
    {OptionId::DebugTimeout, L"超时时间(秒)", 0, maxSettingValue, L"NavigateTimeoutMs",
     L"界面导航的最长等待时间。", 100, EditorKind::value, 1000, true},
    {OptionId::DebugSettle, L"防抖等待(秒)", 0, maxSettingValue, L"NavigateSettleMs",
     L"页面切换动作后的等待时间。", 100, EditorKind::value, 1000, true},
};

struct OptionChoice {
    int value;
    const wchar_t* label;
    const wchar_t* group{};
};
struct ChoiceList {
    const OptionChoice* values{};
    std::size_t length{};
    constexpr const OptionChoice* begin() const { return values; }
    constexpr const OptionChoice* end() const { return length ? values + length : values; }
    constexpr std::size_t size() const { return length; }
    constexpr bool empty() const { return !length; }
    constexpr const OptionChoice& operator[](std::size_t i) const { return values[i]; }
};
inline constexpr OptionChoice languageChoices[]{{0, L"自动"},    {1, L"简体中文"}, {2, L"繁體中文"},
                                                {3, L"English"}, {4, L"日本語"},   {5, L"한국어"},
                                                {6, L"Español"}};
inline constexpr OptionChoice blurChoices[]{{0, L"Blur"}, {1, L"Inpaint"}};
inline constexpr OptionChoice startStopChoices[]{{0,L"无"},{1,L"F9"},{2,L"F10"},{3,L"F11"},{4,L"F12"}};
inline constexpr OptionChoice uiLanguages[]{{0,L"简体中文"},{1,L"跟随系统"},{2,L"繁體中文"},{3,L"English"},
                                           {4,L"日本語"},{5,L"한국어"},{6,L"Español"}};
inline constexpr OptionChoice themeChoices[]{{0,L"默认"},{1,L"樱落暮色"},{2,L"极夜霓虹"},{3,L"珍珠浅色"}};
inline constexpr OptionChoice captureChoices[]{{0, L"前台局部采集"},
                                               {1, L"自动"},
                                               {2, L"Windows Graphics Capture"},
                                               {3, L"窗口 BitBlt"},
                                               {4, L"窗口完整渲染"}};
inline constexpr OptionChoice methodChoices[]{
    {0, L"post"}, {1, L"foreground_post"}, {2, L"pynput"}, {3, L"pydirect"}, {4, L"alt_click"}};
inline constexpr OptionChoice pageChoices[]{
    {1, L"主界面"},        {2, L"菜单"},           {3, L"家园"},           {4, L"家园建筑"},
    {5, L"制造台"},        {6, L"饲养锅"},         {7, L"餐厅"},           {8, L"委托"},
    {9, L"委托·基础材料"}, {10, L"委托·首领挑战"}, {11, L"委托·武备获取"}, {12, L"邮件"},
    {13, L"商店"},         {14, L"活跃度"},        {15, L"大月卡"},        {16, L"登录"}, {static_cast<int>(daily::Page::homeOrder), L"家园订单"}};
inline constexpr auto commissionChoices = [] {
    std::array<OptionChoice, daily::commissionStages.size()> choices{};
    for (std::size_t i = 0; i < choices.size(); ++i) {
        const auto& s = daily::commissionStages[i];
        choices[i] = {static_cast<int>(i), s.name,
                      s.group == daily::Page::material
                          ? L"每日委托-基础材料"
                          : (s.group == daily::Page::boss ? L"每日委托-首领挑战" : L"每日委托-武备获取")};
    }
    return choices;
}();
inline constexpr auto teleportChoices = [] {
    std::array<OptionChoice, std::size(waypoints::destinations)> result{};
    for (std::size_t i = 0; i < result.size(); ++i) {
        const auto& point = waypoints::destinations[i];
        result[i] = {static_cast<int>(i), point.name, point.area};
    }
    return result;
}();
inline constexpr ChoiceList optionChoices(OptionId id) {
    if (id == OptionId::TeleportPoint) return {teleportChoices.data(), teleportChoices.size()};
    if(id==OptionId::StartStopKey)return {startStopChoices,std::size(startStopChoices)};
    if(id==OptionId::UiLanguage)return {uiLanguages,std::size(uiLanguages)};
    if(id==OptionId::ThemePack)return {themeChoices,std::size(themeChoices)};
    if (id == OptionId::CaptureMode)
        return {captureChoices, std::size(captureChoices)};
    if (id == OptionId::Language)
        return {languageChoices, std::size(languageChoices)};
    if (id == OptionId::UidAlgorithm)
        return {blurChoices, std::size(blurChoices)};
    if (id == OptionId::DebugMethod)
        return {methodChoices, std::size(methodChoices)};
    if (id == OptionId::DebugPage)
        return {pageChoices, std::size(pageChoices)};
    if (id == OptionId::CommissionStage)
        return {commissionChoices.data(), commissionChoices.size()};
    return {};
}
inline constexpr const wchar_t* optionChoiceLabel(OptionId id, int value) {
    for (auto c : optionChoices(id))
        if (c.value == value)
            return c.label;
    return L"";
}

inline std::wstring optionNumberText(const OptionSpec& spec, int value) {
    if (spec.divisor <= 1)
        return std::to_wstring(value);
    long long magnitude = value;
    const bool negative = magnitude < 0;
    if (negative)
        magnitude = -magnitude;
    auto text = (negative ? L"-" : L"") + std::to_wstring(magnitude / spec.divisor);
    const auto fraction = magnitude % spec.divisor;
    if (!fraction)
        return text;
    auto tail = std::to_wstring(fraction + spec.divisor).substr(1);
    while (!tail.empty() && tail.back() == L'0')
        tail.pop_back();
    return text + L"." + tail;
}

// Use the same underscore rule as ok-script's task form. The INI key and
// millisecond representation stay independent of the original task labels.
constexpr std::size_t visibleOptionCount() {
    std::size_t count = 0;
    for (const auto& spec : starOptionSpecs)
        if (spec.visibleInMenu())
            ++count;
    return count;
}
inline constexpr auto visibleStarOptions = [] {
    std::array<OptionId, visibleOptionCount()> result{};
    std::size_t index = 0;
    for (const auto& spec : starOptionSpecs)
        if (spec.visibleInMenu())
            result[index++] = spec.id;
    return result;
}();

inline constexpr const OptionSpec* optionSpec(OptionId id) {
    if (id == OptionId::CharacterLibrary)
        return &characterLibraryRow;
    if (id == OptionId::HomeOrderNormal) return &orderOptionSpecs[0];
    for (const auto& spec : routeOptionSpecs)
        if (spec.id == id)
            return &spec;
    for (const auto& spec : collectionOptionSpecs)
        if (spec.id == id)
            return &spec;
    for (const auto& spec : generalOptionSpecs)
        if (spec.id == id)
            return &spec;
    for (const auto& spec : dailyOptionSpecs)
        if (spec.id == id)
            return &spec;
    for (const auto& spec : commissionOptionSpecs)
        if (spec.id == id)
            return &spec;
    for (const auto& spec : claimOptionSpecs)
        if (spec.id == id)
            return &spec;
    for (const auto& spec : diagnosticSpecs)
        if (spec.id == id)
            return &spec;
    for (const auto& spec : starOptionSpecs)
        if (spec.id == id)
            return &spec;
    for (const auto& spec : sprintOptionSpecs)
        if (spec.id == id)
            return &spec;
    for (const auto& spec : minigameOptionSpecs)
        if (spec.id == id)
            return &spec;
    return nullptr;
}

struct StarOptions {
    bool green = true, yellow = true, red = true, requireArc = true;
    int minArea = 60, hitFrames = 1, cooldownMs = 350, holdMs = 10, afterMs = 0;
    bool clickLog = true, drawDebug = true;

    int get(OptionId id) const;
    bool set(OptionId id, int value);
};

struct SprintOptions {
    int characterCount = 2;
    int sprintIntervalMs = 150;
    int switchIntervalMs = 1000;
    int afterSwitchDelayMs = 250;
};

struct MinigameOptions {
    bool rhythm{}, treasure{}, jenga{};
    int inputDelayMs = 50;
    TreasureOptions treasureOptions{};
    JengaOptions jengaOptions{};
    int jengaFallMs = 500, jengaDriftMs = 340;
};

struct RouteOptions {
    bool repeat{};
    std::wstring queue;
};

inline std::vector<std::wstring> splitRouteQueue(std::wstring_view raw) {
    std::vector<std::wstring> out;
    std::size_t pos = 0;
    while (pos < raw.size()) {
        const auto end = raw.find(L'\n', pos);
        std::wstring_view line = end == std::wstring_view::npos ? raw.substr(pos) : raw.substr(pos, end - pos);
        while (!line.empty() && (line.front() == L' ' || line.front() == L'\t' || line.front() == L'\r'))
            line.remove_prefix(1);
        while (!line.empty() && (line.back() == L' ' || line.back() == L'\t' || line.back() == L'\r'))
            line.remove_suffix(1);
        if (!line.empty())
            out.emplace_back(line);
        if (end == std::wstring_view::npos)
            break;
        pos = end + 1;
    }
    return out;
}

inline std::wstring joinRouteQueue(const std::vector<std::wstring>& queue) {
    std::wstring out;
    for (const auto& item : queue) {
        if (item.empty())
            continue;
        if (!out.empty())
            out += L'\n';
        out += item;
    }
    return out;
}

struct TaskOptions {
    StarOptions star;
    SprintOptions sprint;
    MinigameOptions minigames;
    CollectionOptions collection;
    int language{}; // 0 automatic, otherwise CollectionLanguage + 1
    int uiLanguage{}; // 0 simplified Chinese, 1 system language, 2..6 optional localizations
    int themePack{}; // 0 default, 1 sakura, 2 neon, 3 pearl
    bool uidBlur{};
    int uidAlgorithm = 1, uidIntervalMs = 1000;
    device::CaptureMode captureMode = device::CaptureMode::foreground;
    std::wstring gameExecutable;
    bool autoRecordGamePath = true;
    bool launchDX11{};
    bool systemNotifications=true;
    bool autoStartGame{},exitWhenGameExits{},muteWhenBackground{};
    int startStopKey=1; // 0 = None, 1..4 = F9..F12
    int triggerIntervalMs=1;
    daily::DailyOptions daily;
    daily::CommissionOptions commission;
    daily::ClaimOptions claim;
    bool submitNormalOrders{};
    RouteOptions route;
    diagnostics::Options debug;

    int get(OptionId id) const;
    bool set(OptionId id, int value);
    const wchar_t* choiceLabel(OptionId id) const {
        const auto index=get(id);
        if(id==OptionId::TeleportPoint && index<0) return debug.teleportPoint.c_str();
        return optionChoiceLabel(id,index);
    }
    const std::wstring* text(OptionId id) const;
    bool setText(OptionId id, const std::wstring& value);
};
TaskGroup optionGroup(OptionId id);
bool groupModified(const TaskOptions& options,TaskGroup group);
bool resetGroup(TaskOptions& options,TaskGroup group);

// Computed only for menus. Hidden tuning values stay available in the INI,
// and dependent controls follow the selected gameplay switch.
constexpr std::size_t optionCapacity() {
    std::size_t result=0;
    for(auto n:{std::size(generalOptionSpecs),std::size(minigameOptionSpecs),std::size(diagnosticSpecs),
                std::size(starOptionSpecs),std::size(sprintOptionSpecs),std::size(collectionOptionSpecs),
                std::size(dailyOptionSpecs),std::size(commissionOptionSpecs),std::size(claimOptionSpecs),
                std::size(routeOptionSpecs)})
        if(n>result)result=n;
    return result;
}
struct OptionList {
    std::array<OptionId, optionCapacity()> ids{};
    std::size_t count{};
    const OptionId* begin() const { return ids.data(); }
    const OptionId* end() const { return begin() + count; }
    OptionId operator[](std::size_t i) const { return ids[i]; }
    bool contains(OptionId id) const {
        for (auto value : *this)
            if (value == id)
                return true;
        return false;
    }
    bool operator==(const OptionList& other) const { return count == other.count && ids == other.ids; }
};

inline OptionList optionsFor(TaskGroup group, const TaskOptions& options) {
    OptionList list;
    auto append = [&](OptionId id) { list.ids[list.count++] = id; };
    if (group == TaskGroup::collection)
        for (const auto& spec : collectionOptionSpecs) {
            if (spec.visibleInMenu()) append(spec.id);
        }
    else if (group == TaskGroup::general)
        for (const auto& spec : generalOptionSpecs) {
            if (!spec.visibleInMenu()) continue;
            if (!options.uidBlur && (spec.id == OptionId::UidAlgorithm || spec.id == OptionId::UidInterval))
                continue;
            append(spec.id);
        }
    else if (group == TaskGroup::homeOrders)
        append(OptionId::HomeOrderNormal);
    else if (group == TaskGroup::runRoute) {
        append(OptionId::RouteRepeat);
        append(OptionId::RouteManager);
    }
    else if (group == TaskGroup::debugTeleport)
        append(OptionId::TeleportPoint);
    else if (group == TaskGroup::debugScreenshot) {
        if (optionSpec(OptionId::DebugShotDelay)->visibleInMenu()) append(OptionId::DebugShotDelay);
    } else if (group == TaskGroup::debugInteraction)
        append(OptionId::DebugMethod);
    else if (group == TaskGroup::debugBands) {
        for (const auto& spec : diagnosticSpecs)
            if (spec.id >= OptionId::DebugV && spec.id <= OptionId::DebugBandInterval && spec.visibleInMenu())
                append(spec.id);
    } else if (group == TaskGroup::debugNavigation) {
        for (OptionId id : {OptionId::DebugPage, OptionId::DebugTimeout, OptionId::DebugSettle})
            if (optionSpec(id)->visibleInMenu()) append(id);
    } else if (group == TaskGroup::daily)
        for (const auto& spec : dailyOptionSpecs) {
            if (!spec.visibleInMenu()) continue;
            if (!options.daily.multi &&
                (spec.id == OptionId::DailyIndependent || spec.id == OptionId::AccountList ||
                 spec.id == OptionId::AccountOverrides))
                continue;
            append(spec.id);
        }
    else if (group == TaskGroup::commission)
        for (const auto& spec : commissionOptionSpecs) {
            if (spec.visibleInMenu()) append(spec.id);
        }
    else if (group == TaskGroup::claim)
        for (const auto& spec : claimOptionSpecs) {
            if (spec.visibleInMenu()) append(spec.id);
        }
    else if (group == TaskGroup::combat)
        append(OptionId::CharacterLibrary);
    else if (group == TaskGroup::starLink) {
        for (auto id : visibleStarOptions)
            append(id);
    } else if (group == TaskGroup::sprint) {
        for (const auto& spec : sprintOptionSpecs)
            if (spec.visibleInMenu()) append(spec.id);
    } else if (group == TaskGroup::minigame) {
        for (const auto& spec : minigameOptionSpecs) {
            if (!spec.visibleInMenu())
                continue;
            if (spec.id == OptionId::InputDelay && !options.minigames.rhythm)
                continue;
            if (spec.id == OptionId::TreasureDebug && !options.minigames.treasure)
                continue;
            append(spec.id);
        }
    }
    return list;
}

struct TaskSwitches {
    bool dialogs{}, star{}, pickup{}, sprint{}, minigame{}, combat{};
    constexpr bool visual() const { return dialogs || star || pickup || minigame || combat; }
    constexpr bool any() const { return visual() || sprint; }
};

} // namespace lite
