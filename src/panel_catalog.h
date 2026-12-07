#pragma once
#include "tray_panel.h"
#include "job_numbers.h"

namespace lite::panel {
struct PageItem { int id; const wchar_t* name; const wchar_t* help; TaskGroup group; };
inline constexpr PageItem dailyItems[]{
    {firstDailyId,L"一键日常",L"按账号和任务清单执行日常，可生成汇总报告。",TaskGroup::daily},
    {firstDailyId+1,L"家园每日",L"前往家园收取产出，完成后回到主界面。",TaskGroup::none},
    {firstDailyId+2,L"委托每日",L"按所选关卡完成每日委托，体力不足时结束。",TaskGroup::commission},
    {firstDailyId+3,L"每日收菜",L"依次领取邮件、每日惊喜盒子、日周活跃和大月卡奖励。",TaskGroup::claim},
    {firstDailyId+4,L"一键家园订单",L"提交家园订单，并在材料充足时安排建筑并行制作。",TaskGroup::homeOrders},
    {firstDailyId+5,L"运行路线",L"按队列顺序运行已保存的路线。",TaskGroup::runRoute},
    {firstDailyId+6,L"截图测试",L"在指定延迟后保存游戏截图。",TaskGroup::debugScreenshot},
    {firstDailyId+7,L"交互测试",L"使用指定输入方式测试游戏交互。",TaskGroup::debugInteraction},
    {firstDailyId+8,L"宝箱条带测试",L"查看宝箱条带颜色、候选区域和过滤结果。",TaskGroup::debugBands},
    {firstDailyId+9,L"界面导航测试",L"从当前界面导航至选定目标。",TaskGroup::debugNavigation},
    {firstDailyId+10,L"传送测试",L"选择一个传送点，传送后显示实际地图、坐标和朝向。",TaskGroup::debugTeleport},
};
static_assert(std::size(dailyItems) == jobs::teleport);
constexpr std::size_t dailyItemCount(bool debug) { return debug ? std::size(dailyItems) : jobs::runRoute; }
inline constexpr PageItem management[]{
    {kComponentsRow,L"功能组件",L"按需安装、修复或移除可选功能组件。",TaskGroup::none},
    {kCharactersRow,L"角色管理",L"查看队伍头像和角色策略。",TaskGroup::none},
    {kAccountsRow,L"账号配置",L"编辑账号顺序和各账号的任务覆盖。",TaskGroup::none},
    {kScheduleRow,L"定时日常",L"安排一键日常的执行时间和重复周期。",TaskGroup::none},
    {kRoutesRow,L"路线管理",L"录制、编辑、预览路线并管理路线队列与方案。",TaskGroup::none},
    {kImportRow,L"从上游导入",L"从原版 ok-ap 的本地目录合并任务选项、账号名单和角色头像。",TaskGroup::none},
    {kExportLogsRow,L"导出日志",L"将本地诊断日志和截图导出到 ZIP 文件。",TaskGroup::none},
    {kGeneralRow,L"通用设置",L"调整游戏语言与 UID 遮挡。",TaskGroup::general}
};
inline bool compactManager(int id) {
    return id==kComponentsRow || id==kAccountsRow || id==kCharactersRow || id==kScheduleRow;
}
inline constexpr PageItem debugManagement[]{
    {kTemplateShotRow,L"模板截图",L"保存可用于模板标注的游戏原始尺寸截图。",TaskGroup::none},
    {kTemplateEditorRow,L"模板标注",L"在截图上编辑命名框、保存 COCO 标注并导出识别模板。",TaskGroup::none},
    {kFullOcrRow,L"整帧文字识别",L"读取已选游戏的新画面，保存识别文字、置信度和坐标。",TaskGroup::none},
};

} // namespace lite::panel
