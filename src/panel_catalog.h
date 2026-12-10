#pragma once
#include "tray_panel.h"
#include "job_numbers.h"

namespace lite::panel {
struct PageItem { int id; const wchar_t* name; const wchar_t* help; TaskGroup group; };
inline constexpr PageItem dailyItems[]{
    {firstDailyId,L"一键日常",L"按账号和任务清单执行日常，可生成汇总报告。",TaskGroup::daily},
    {firstDailyId+1,L"家园每日",L"前往家园收取产出，完成后回到主界面。",TaskGroup::home},
    {firstDailyId+2,L"委托每日",L"按所选关卡完成每日委托，体力不足时结束。",TaskGroup::commission},
    {firstDailyId+3,L"每日收菜",L"依次领取邮件、每日惊喜盒子、日周活跃和大月卡奖励。",TaskGroup::claim},
    {firstDailyId+4,L"一键家园订单",L"提交家园订单，并在材料充足时安排建筑并行制作。",TaskGroup::homeOrders},
    {firstDailyId+5,L"运行路线",L"按队列顺序运行已保存的路线。",TaskGroup::runRoute},
    {firstDailyId+6,L"磨坊生产",L"在家园中枢的磨坊里按优先级自动生产。",TaskGroup::homeMill},
    {firstDailyId+7,L"运行巡游",L"按队列顺序执行地图巡游并记录特殊奇波报告。",TaskGroup::runPatrol},
};
static_assert(std::size(dailyItems) == jobs::runPatrol);
inline constexpr PageItem management[]{
    {kComponentsRow,L"功能组件",L"按需安装、修复或移除可选功能组件。",TaskGroup::none},
    {kCharactersRow,L"角色管理",L"查看队伍头像和角色策略。",TaskGroup::none},
    {kAccountsRow,L"账号配置",L"编辑账号顺序和各账号的任务覆盖。",TaskGroup::none},
    {kScheduleRow,L"定时日常",L"安排一键日常的执行时间和重复周期。",TaskGroup::none},
    {kRoutesRow,L"路线管理",L"录制、编辑、预览路线并管理路线队列与方案。",TaskGroup::none},
    {kPatrolRow,L"巡游管理",L"编辑地图巡游路线、子路线和巡游队列并查看实时进度。",TaskGroup::none},
    {kWorkshopRow,L"创意工坊",L"浏览、下载并管理社区路线、巡游与战斗方案。",TaskGroup::none},
    {kKeyMappingRow,L"按键映射",L"设置游戏改键映射，仅在发送按键时生效。",TaskGroup::none},
    {kImportRow,L"从上游导入",L"从原版 ok-ap 的本地目录合并任务选项、账号名单和角色头像。",TaskGroup::none},
    {kExportLogsRow,L"导出日志",L"将本地诊断日志和截图导出到 ZIP 文件。",TaskGroup::none},
    {kGeneralRow,L"通用设置",L"调整游戏语言与 UID 遮挡。",TaskGroup::general}
};
inline bool compactManager(int id) {
    return id==kComponentsRow || id==kAccountsRow || id==kCharactersRow || id==kScheduleRow;
}

} // namespace lite::panel
