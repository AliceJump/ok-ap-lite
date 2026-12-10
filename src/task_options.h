#pragma once
#include "collection/collection_options.h"
#include "daily/options.h"
#include "device/capture_mode.h"
#include "treasure.h"
#include "jenga/jenga.h"
#include <array>
#include <cstddef>
#include <limits>

namespace lite {

enum class OptionId : int {
    ConfirmPopup = 300,
    Green = 301,
    Yellow,
    Red,
    RequireArc,
    MinArea,
    HitFrames,
    CooldownMs,
    HoldMs,
    AfterMs,
    SprintCharacters = 320,
    SprintInterval,
    SwitchInterval,
    SprintAfterSwitch,
    Rhythm = 330,
    InputDelay,
    Treasure,
    Jenga,
    JengaLead,
    JengaFall,
    JengaDrift,
    CombatPreset = 340,
    CombatRedThreshold,
    CombatBarFill,
    CombatDetectTimer,
    CombatForceOnKey,
    CharacterLibrary = 345,
    CombatExitRedThreshold,
    CombatExitBarFill,
    CombatTrackTimers,
    CombatFlashDefense,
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
    CombatFlashSampleHz = 385,
    CombatFlashDodgeKey,
    CombatFlashParryKey,
    AutoStartGame = 390, ExitWhenGameExits, MuteWhenBackground, StartStopKey, TriggerInterval, SystemNotifications, ThemePack,
    AutoRecordGamePath, KeyMapping,
    DailyHome = 510,
    DailyCommission,
    DailyClaim,
    DailyReport,
    DailyOpenReport,
    DailyMulti,
    DailyIndependent,
    AccountList,
    AccountOverrides,
    HomeHatch = 524,
    CommissionStage = 525,
    CommissionAuto,
    ClaimDeleteMail,
    HomeOrderNormal,
    RouteRepeat = 530,
    RouteQueue,
    RouteManager,
    MillSalt = 540,
    MillWheatFlour,
    MillMoonPotato,
    MillWolfPepper,
    MillTomatoSauce,
    MillCornFlour,
    MillPieFlour,
    MillPreferHighQuality,
    MillClaimHomeFirst,
    MillUseMax,
    MillLoop,
    MillLoopIntervalSec,
    MillRelativeDim,
    PatrolQueue = 560,
    PatrolManager
};

enum class TaskGroup {
    none,
    dialog,
    starLink,
    sprint,
    minigame,
    combat,
    collection,
    general,
    daily,
    home,
    commission,
    claim,
    homeOrders,
    runRoute,
    homeMill,
    runPatrol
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

inline constexpr OptionSpec dialogOptionSpecs[] = {
    {OptionId::ConfirmPopup, L"确认提示弹窗", 0, 1, L"ConfirmPopup",
     L"识别到带「取消 / 确认」按钮的系统提示框时自动点击确认；弹窗上有「本次登录不再提示」时一并勾选。"},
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
    {OptionId::CooldownMs, L"_点击冷却(秒)", 0, 600000, L"CooldownMs", {}, 1, EditorKind::value, 1000},
    {OptionId::HoldMs, L"_按下时长(秒)", 0, 600000, L"HoldMs", {}, 1, EditorKind::value, 1000},
    {OptionId::AfterMs, L"_点击后等待(秒)", 0, 600000, L"AfterMs", {}, 1, EditorKind::value, 1000},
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
    {OptionId::JengaLead, L"_input_lead_ms", 0, 150, L"JengaInputLeadMs"},
    {OptionId::JengaFall, L"_fall_time_ms", 0, maxSettingValue, L"JengaFallTimeMs"},
    {OptionId::JengaDrift, L"_drift_time_ms", 0, maxSettingValue, L"JengaDriftTimeMs"},
    {OptionId::TreasureStable, L"_校准稳定帧数", 1, maxSettingValue, L"TreasureStableFrames"},
    {OptionId::TreasureTolerance, L"_校准位置容差", 1, maxSettingValue, L"TreasurePositionTolerance"},
    {OptionId::TreasureCalibration, L"_校准超时(秒)", 0, maxSettingValue, L"TreasureCalibrationTimeoutMs", {}, 1, EditorKind::value, 1000},
    {OptionId::TreasureDisappear, L"_消失确认时长(秒)", 0, maxSettingValue, L"TreasureDisappearanceMs", {}, 1, EditorKind::value, 1000},
    {OptionId::TreasureDisappearTimeout, L"_消失确认超时(秒)", 0, maxSettingValue,
     L"TreasureDisappearanceTimeoutMs", {}, 1, EditorKind::value, 1000},
    {OptionId::TreasurePresence, L"_条带存在阈值", 0, 1000000, L"TreasurePresenceThreshold"},
    {OptionId::TreasureCompletion, L"_完成确认时长(秒)", 0, maxSettingValue, L"TreasureCompletionMs", {}, 1, EditorKind::value, 1000},
    {OptionId::TreasureRetries, L"_点击重试上限", 0, maxSettingValue, L"TreasureRetryLimit"},
    {OptionId::TreasureKeyTimeout, L"_钥匙丢失超时(秒)", 0, maxSettingValue, L"TreasureKeyTimeoutMs", {}, 1, EditorKind::value, 1000},
    {OptionId::TreasureRunTimeout, L"_单次运行时长上限(秒)", 0, maxSettingValue, L"TreasureRunTimeoutMs", {}, 1, EditorKind::value, 1000},
    {OptionId::TreasureInterval, L"_检测间隔(秒)", 20, maxSettingValue, L"TreasureIntervalMs", {}, 1, EditorKind::value, 1000},
};

inline constexpr OptionSpec characterLibraryRow{
    OptionId::CharacterLibrary, L"角色管理", 0, 0, L"", L"采集队伍头像，为识别到的角色绑定战斗策略。", 1,
    EditorKind::command};

inline constexpr OptionSpec combatOptionSpecs[]{
    {OptionId::CombatPreset, L"战斗策略预设", 0, 3, L"Preset",
     L"选择内置角色连招预设，如姬瑟贝露 1 命或璐璐卡减防重击档位。", 1, EditorKind::choice},
    {OptionId::CombatForceOnKey, L"按 E/R 强制进入战斗", 0, 1, L"ForceOnKey",
     L"开启后按下物理 E/R 会强制启动并维持自动战斗 3 秒，防止技能演出遮挡 HUD 导致脱战。"},
    {OptionId::CombatDetectTimer, L"启用倒计时检测", 0, 1, L"DetectTimer",
     L"关闭后不再通过战斗倒计时数字进入战斗，可减少倒计时残留画面导致的误触发。"},
    {OptionId::CombatFlashDefense, L"自动闪避与弹反", 0, 1, L"FlashDefense",
     L"检测敌人红光与黄光十字提示，自动按下闪避或弹反键。"},
    {OptionId::CombatFlashSampleHz, L"闪光采样频率 (Hz)", 1, 120, L"FlashSampleHz",
     L"闪光采样的目标帧率，实际帧率取决于游戏和截图方式。", 5},
    {OptionId::CombatFlashDodgeKey, L"红光闪避键", 0, 0, L"FlashDodgeKey",
     L"红光闪避按键。鼠标键填 mouse_left、mouse_right 或 mouse_middle。", 1, EditorKind::text},
    {OptionId::CombatFlashParryKey, L"黄光弹反键", 0, 0, L"FlashParryKey",
     L"黄光弹反按键。鼠标键填 mouse_left、mouse_right 或 mouse_middle。", 1, EditorKind::text},
    {OptionId::CombatRedThreshold, L"红条灵敏度 (%)", 50, 200, L"RedThreshold",
     L"入战红条检测灵敏度百分比；数值越高要求红色越纯，100 为默认。", 5},
    {OptionId::CombatBarFill, L"红条填充要求 (%)", 10, 100, L"BarFill",
     L"入战判定时血条色带需要横贯的比例百分比，55 为默认。", 1},
    {OptionId::CombatExitRedThreshold, L"脱战红条灵敏度 (%)", 30, 200, L"ExitRedThreshold",
     L"脱战判定时红条检测灵敏度，70 为默认。", 5, EditorKind::value, 1, true},
    {OptionId::CombatExitBarFill, L"脱战红条填充要求 (%)", 30, 100, L"ExitBarFill",
     L"脱战判定时血条色带需要横贯的比例百分比，55 为默认。", 1, EditorKind::value, 1, true},
    {OptionId::CombatTrackTimers, L"启用增益计时器", 0, 1, L"TrackTimers",
     L"跟踪角色减防等持续时间计时器，避免重复补状态。", 1, EditorKind::value, 1, true},
};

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
    {OptionId::SystemNotifications,L"系统通知",0,1,L"SystemNotifications",L"在 Windows 通知区显示日常和宝箱的重要结果，遵循系统免打扰设置。",1,EditorKind::value,1,true},
    {OptionId::AutoStartGame,L"随助手启动游戏",0,1,L"AutoStartGame",L"启动助手时自动打开已选的游戏程序。"},
    {OptionId::ExitWhenGameExits,L"游戏退出时关闭助手",0,1,L"ExitWhenGameExits",L"已连接的游戏退出后关闭助手。",1,EditorKind::value,1,true},
    {OptionId::MuteWhenBackground,L"游戏在后台时静音",0,1,L"MuteWhenBackground",L"游戏切到后台时静音，返回前台后恢复。"},
    {OptionId::StartStopKey,L"暂停或继续快捷键",0,4,L"StartStopKey",L"选择额外的暂停或继续按键。Ctrl+Alt+F11 仍可使用。",1,EditorKind::choice},
    {OptionId::TriggerInterval,L"触发任务间隔 (ms)",0,maxSettingValue,L"TriggerIntervalMs",L"相邻触发任务之间的额外等待时间。增大间隔可降低 CPU 和 GPU 占用。",1,EditorKind::value,1,true},
    {OptionId::UiLanguage,L"界面语言",0,6,L"UiLanguage",L"选择助手窗口与托盘界面的显示语言。",1,EditorKind::choice},
    {OptionId::ThemePack,L"界面主题",0,3,L"",L"选择托盘与浮层的配色和动效主题。",1,EditorKind::choice},
    {OptionId::CaptureMode, L"截图方式", 0, 4, L"CaptureMode",
     L"选择游戏画面来源。前台局部采集最轻量，自动模式会依次尝试可用方式。", 1, EditorKind::choice},
    {OptionId::GameExecutable, L"选择游戏程序", 0, 0, L"GameExecutable",
     L"选择游戏可执行文件，供启动游戏使用。", 1, EditorKind::command},
    {OptionId::AutoRecordGamePath, L"自动记录游戏路径", 0, 1, L"AutoRecordGamePath",
     L"检测到运行中的游戏时自动保存其程序路径；关闭后不会自动覆盖当前配置。"},
    {OptionId::KeyMapping, L"按键映射", 0, 0, L"",
     L"游戏内改键时配置按键替换，仅在发送按键时生效。", 1, EditorKind::command},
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
inline constexpr OptionSpec homeOptionSpecs[]{
    {OptionId::HomeHatch, L"领取孵化奇波", 0, 1, L"Hatch", L"家园收获完成后，自动进入家园建筑扫描孵化柱并领取已孵化的奇波。"}};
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
inline constexpr OptionSpec homeMillOptionSpecs[]{
    {OptionId::MillSalt, L"生产·盐", 0, 1, L"Salt", L"在磨坊队列中排产盐，原料不足时自动跳过。"},
    {OptionId::MillWheatFlour, L"生产·金麦面粉", 0, 1, L"WheatFlour", L"在磨坊队列中排产金麦面粉，原料不足时自动跳过。"},
    {OptionId::MillMoonPotato, L"生产·新月薯泥", 0, 1, L"MoonPotato", L"在磨坊队列中排产新月薯泥，原料不足时自动跳过。"},
    {OptionId::MillWolfPepper, L"生产·狼椒粉", 0, 1, L"WolfPepper", L"在磨坊队列中排产狼椒粉，原料不足时自动跳过。"},
    {OptionId::MillTomatoSauce, L"生产·红茄酱", 0, 1, L"TomatoSauce", L"在磨坊队列中排产红茄酱，原料不足时自动跳过。"},
    {OptionId::MillCornFlour, L"生产·玉米粉", 0, 1, L"CornFlour", L"在磨坊队列中排产玉米粉，原料不足时自动跳过。"},
    {OptionId::MillPieFlour, L"生产·派派粉", 0, 1, L"PieFlour", L"在磨坊队列中排产派派粉，原料不足时自动跳过。"},
    {OptionId::MillPreferHighQuality, L"优先高品质食材", 0, 1, L"PreferHighQuality",
     L"配方原料可替换时，勾选优先高品质，关闭则优先低品质。"},
    {OptionId::MillClaimHomeFirst, L"先执行家园每日收菜", 0, 1, L"ClaimHomeFirst",
     L"开始生产前先执行一次家园收菜，确保原料入账。"},
    {OptionId::MillUseMax, L"生产数量取最大", 0, 1, L"UseMax",
     L"点击 MAX 按现有原料尽量排满；关闭时每次只排 1 个。"},
    {OptionId::MillLoop, L"循环执行", 0, 1, L"Loop",
     L"排满 4 个队列后继续等待空位并轮转排产，无料且队列全空时自动结束。"},
    {OptionId::MillLoopIntervalSec, L"循环间隔 (秒)", 0, 86400, L"LoopIntervalSec",
     L"两轮之间等待秒数；0 表示自动等待队列空出位置。", 10},
    {OptionId::MillRelativeDim, L"灰卡用相对亮度判定", 0, 1, L"RelativeDim",
     L"开启 HDR 或色彩增强时勾上，改为与同帧其他卡片比亮度判断无料灰卡。"},
};
inline constexpr OptionSpec patrolOptionSpecs[]{
    {OptionId::PatrolQueue, L"_巡游队列", 0, 0, L"Queue", L"按换行分隔的已保存巡游队列。", 1, EditorKind::text, 1, true},
    {OptionId::PatrolManager, L"巡游管理", 0, 0, L"", L"打开巡游管理窗口，编辑飞行途径点、子路线与巡游队列。", 1,
     EditorKind::command},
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
inline constexpr OptionChoice combatPresetChoices[]{
    {0, L"默认策略"}, {1, L"姬瑟贝露·1命"}, {2, L"璐璐卡·半蓄减防"}, {3, L"璐璐卡·满蓄减防"}};
inline constexpr OptionChoice captureChoices[]{{0, L"前台局部采集"},
                                               {1, L"自动"},
                                               {2, L"Windows Graphics Capture"},
                                               {3, L"窗口 BitBlt"},
                                               {4, L"窗口完整渲染"}};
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
inline constexpr ChoiceList optionChoices(OptionId id) {
    if(id==OptionId::CombatPreset)return {combatPresetChoices,std::size(combatPresetChoices)};
    if(id==OptionId::StartStopKey)return {startStopChoices,std::size(startStopChoices)};
    if(id==OptionId::UiLanguage)return {uiLanguages,std::size(uiLanguages)};
    if(id==OptionId::ThemePack)return {themeChoices,std::size(themeChoices)};
    if (id == OptionId::CaptureMode)
        return {captureChoices, std::size(captureChoices)};
    if (id == OptionId::Language)
        return {languageChoices, std::size(languageChoices)};
    if (id == OptionId::UidAlgorithm)
        return {blurChoices, std::size(blurChoices)};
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
    if (id == OptionId::ConfirmPopup)
        return &dialogOptionSpecs[0];
    if (id == OptionId::HomeHatch)
        return &homeOptionSpecs[0];
    if (id == OptionId::HomeOrderNormal) return &orderOptionSpecs[0];
    for (const auto& spec : combatOptionSpecs)
        if (spec.id == id)
            return &spec;
    for (const auto& spec : homeMillOptionSpecs)
        if (spec.id == id)
            return &spec;
    for (const auto& spec : patrolOptionSpecs)
        if (spec.id == id)
            return &spec;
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

struct CombatOptions {
    int preset{}; // 0 default, 1 cathbelle C1, 2 luruka half shred, 3 luruka full shred
    int redThreshold = 100;
    int barFill = 55;
    int exitRedThreshold = 70;
    int exitBarFill = 55;
    bool detectTimer = true;
    bool forceOnKey = false;
    bool trackTimers = true;
    bool flashDefense = false;
    int flashSampleHz = 60;
    std::wstring flashDodgeKey = L"lshift";
    std::wstring flashParryKey = L"mouse_right";
};

struct RouteOptions {
    bool repeat{};
    std::wstring queue;
};
struct PatrolOptions {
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
    bool confirmPopup{};
    StarOptions star;
    SprintOptions sprint;
    MinigameOptions minigames;
    CombatOptions combat;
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
    daily::HomeOptions home;
    daily::HomeMillOptions homeMill;
    daily::CommissionOptions commission;
    daily::ClaimOptions claim;
    bool submitNormalOrders{};
    RouteOptions route;
    PatrolOptions patrol;

    int get(OptionId id) const;
    bool set(OptionId id, int value);
    const wchar_t* choiceLabel(OptionId id) const {
        return optionChoiceLabel(id, get(id));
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
    for(auto n:{std::size(generalOptionSpecs),std::size(minigameOptionSpecs),
                std::size(starOptionSpecs),std::size(sprintOptionSpecs),std::size(combatOptionSpecs) + 1,
                std::size(collectionOptionSpecs),std::size(dailyOptionSpecs),std::size(commissionOptionSpecs),
                std::size(claimOptionSpecs),std::size(routeOptionSpecs),std::size(homeMillOptionSpecs),
                std::size(patrolOptionSpecs)})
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
    if (group == TaskGroup::dialog)
        append(OptionId::ConfirmPopup);
    else if (group == TaskGroup::collection)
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
    else if (group == TaskGroup::home)
        append(OptionId::HomeHatch);
    else if (group == TaskGroup::homeOrders)
        append(OptionId::HomeOrderNormal);
    else if (group == TaskGroup::runRoute) {
        append(OptionId::RouteRepeat);
        append(OptionId::RouteManager);
    }
    else if (group == TaskGroup::homeMill) {
        for (const auto& spec : homeMillOptionSpecs) {
            if (!spec.visibleInMenu()) continue;
            if (spec.id == OptionId::MillLoopIntervalSec && !options.homeMill.loop) continue;
            append(spec.id);
        }
    }
    else if (group == TaskGroup::runPatrol) {
        append(OptionId::PatrolManager);
    }
    else if (group == TaskGroup::daily)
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
    else if (group == TaskGroup::combat) {
        append(OptionId::CharacterLibrary);
        for (const auto& spec : combatOptionSpecs) {
            if (!spec.visibleInMenu()) continue;
            if (!options.combat.flashDefense &&
                (spec.id == OptionId::CombatFlashSampleHz || spec.id == OptionId::CombatFlashDodgeKey ||
                 spec.id == OptionId::CombatFlashParryKey))
                continue;
            append(spec.id);
        }
    }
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
