#include "upstream.h"
#include "detail.h"
#include "../i18n/text.h"
#include "../native_picker.h"

namespace lite::upstream {

ImportResult importFromUpstream(HWND owner) {
    const wchar_t* title = i18n::tr(L"从上游导入");
    std::wstring selected;
    const HRESULT chosen = picker::choose(owner, picker::Kind::folder, i18n::tr(L"选择原版 ok-ap 目录"), selected);
    if (chosen == picker::cancelled)
        return ImportResult::cancelled;
    const fs::path original(selected);
    Plan plan;
    if (FAILED(chosen) || original.empty())
        plan.error = L"无法打开原版 ok-ap 目录选择器。";
    const auto destination = files::dataRoot();
    if (plan.error.empty() && recover(destination, plan.error))
        preview(original, destination, plan);
    if (!plan.error.empty()) {
        MessageBoxW(owner, i18n::tr(plan.error.c_str()), title, MB_OK | MB_ICONERROR);
        return ImportResult::failed;
    }
    std::wstring summary = i18n::format(L"任务参数和开关  {0}", {std::to_wstring(plan.settings)});
    summary += L"\n" + i18n::format(L"头像绑定  {0}    头像图片  {1}",
                                      {std::to_wstring(plan.bindings), std::to_wstring(plan.pictures)});
    summary += L"\n" + i18n::format(L"账号  {0}    独立参数  {1}",
                                      {std::to_wstring(plan.accounts), std::to_wstring(plan.overrides)});
    if (plan.accountList)
        summary += std::wstring(L"\n") + i18n::tr(L"将采用上游的账号执行顺序");
    summary += L"\n" + i18n::format(L"已有设置保留  {0}    无效项跳过  {1}",
                                      {std::to_wstring(plan.kept), std::to_wstring(plan.skipped)});
    if (plan.changes.empty()) {
        summary = std::wstring(i18n::tr(L"没有需要合并的新配置。")) + L"\n\n" + summary;
        MessageBoxW(owner, summary.c_str(), title, MB_OK | MB_ICONINFORMATION);
        return ImportResult::unchanged;
    }
    summary += std::wstring(L"\n\n") + i18n::tr(L"仅合并缺少的项目。账号只取用户名，原目录保持原样。");
    if (MessageBoxW(owner, summary.c_str(), i18n::tr(L"确认导入预览"), MB_OKCANCEL | MB_ICONINFORMATION | MB_DEFBUTTON2) !=
        IDOK)
        return ImportResult::cancelled;
    if (!apply(plan)) {
        MessageBoxW(owner, i18n::tr(plan.error.c_str()), title, MB_OK | MB_ICONERROR);
        return ImportResult::failed;
    }
    return ImportResult::applied;
}
} // namespace lite::upstream
