#include "events.h"
#include "../panel_catalog.h"
#include "../i18n/text.h"
#include <algorithm>

namespace lite::notices {
namespace {
std::wstring title(int job) {
    if (job < 1 || job > static_cast<int>(std::size(panel::dailyItems))) return {};
    return std::wstring(L"ok-ap · ") + i18n::tr(panel::dailyItems[job - 1].name);
}
std::wstring detail(std::wstring_view text) {
    constexpr std::wstring_view prefix = L"ok-ap · ";
    if (text.substr(0, prefix.size()) == prefix) text.remove_prefix(prefix.size());
    return i18n::display(text);
}
}
std::optional<Message> Events::start(unsigned serial, int job, const diagnostics::Options& options) {
    if (!serial || serial == started_ || serial == ended_ || title(job).empty()) return {};
    started_ = serial;
    round_ = 0;
    std::wstring text;
    switch (job) {
    case jobs::daily: text = i18n::tr(L"开始执行日常任务"); break;
    case jobs::runRoute: text = i18n::tr(L"开始运行路线"); break;
    case jobs::screenshot: return {}; // the upstream screenshot task only notifies when saving finishes
    case jobs::interaction: text = i18n::format(L"测试输入方式：{0}", {optionChoiceLabel(OptionId::DebugMethod, int(options.method))}); break;
    case jobs::bands: text = i18n::tr(options.autoOverlay ? L"颜色带检测已开始，覆盖层正在画框" : L"颜色带检测已开始，覆盖层未开启"); break;
    case jobs::navigation: text = i18n::format(L"开始导航前往{0}", {i18n::tr(optionChoiceLabel(OptionId::DebugPage, int(options.target)))}); break;
    default: text = i18n::tr(L"任务已开始"); break;
    }
    return Message{title(job), std::move(text), false, true};
}
std::optional<Message> Events::finish(unsigned serial, int job, bool failed, std::wstring_view status) {
    if (!serial || serial == ended_ || title(job).empty()) return {};
    ended_ = serial;
    auto text = detail(status);
    if (text.empty() || text == L"完成")
        text = i18n::tr(failed ? L"任务执行失败" : (job == 1 ? L"所有任务均成功完成" : L"任务已完成"));
    return Message{title(job), std::move(text), failed, false};
}
std::optional<Message> Events::round(unsigned serial, const Round& result) {
    if (!serial || serial != started_ || result.total < 2 || !result.number || result.number <= round_) return {};
    round_ = result.number;
    return Message{title(1), i18n::format(L"第 {0}/{1} 轮完成，成功 {2} 项，失败 {3} 项，跳过 {4} 项",
        {std::to_wstring(result.number), std::to_wstring(result.total), std::to_wstring(result.success),
         std::to_wstring(result.failed), std::to_wstring(result.skipped)}), result.failed != 0, false};
}
std::optional<Message> Events::report(unsigned serial, std::wstring_view issue) {
    if (!serial || serial == reported_ || issue.empty()) return {};
    reported_ = serial;
    return Message{title(1), detail(issue), true, false};
}
std::optional<Message> Events::treasure(TreasureEvent event, const std::vector<Rect>* bands) {
    if (event == TreasureEvent::none || event == previous_) return {};
    switch (event) {
    case TreasureEvent::detected:
        previous_ = event;
        return Message{i18n::tr(L"宝箱开锁"),i18n::tr(L"检测到宝箱，进入条带校准阶段"), false, true};
    case TreasureEvent::calibrated: {
        previous_ = event;
        const auto count = bands ? bands->size() : 0;
        std::wstring ranges;
        if (bands) for (const auto& rect : *bands) {
            if (!ranges.empty()) ranges += L", ";
            ranges += std::to_wstring(rect.y) + L"–" + std::to_wstring(rect.y + rect.h);
        }
        return Message{i18n::tr(L"宝箱开锁"), i18n::format(L"条带校准完成，共 {0} 条，Y 区间 [{1}]",
                                   {std::to_wstring(count), ranges}), false, true};
    }
    case TreasureEvent::completed:
        previous_ = event;
        return Message{i18n::tr(L"宝箱开锁"),i18n::tr(L"宝箱开锁完成"), false, false};
    case TreasureEvent::timedOut:
    case TreasureEvent::calibrationTimedOut:
        previous_ = event;
        return Message{i18n::tr(L"宝箱开锁"),i18n::tr(event == TreasureEvent::timedOut
                       ? L"宝箱开锁超时" : L"条带校准超时"), true, false};
    case TreasureEvent::closed:
        resetTreasure();
        break;
    default: break;
    }
    return {};
}
} // namespace lite::notices
