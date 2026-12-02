#include "upstream.h"
#include "detail.h"
#include "../i18n/text.h"
#include <shobjidl.h>
#include <cstring>

namespace lite::upstream {
namespace {
template <class Fn> Fn entry(HMODULE lib, const char* symbol) {
    FARPROC address = lib ? GetProcAddress(lib, symbol) : nullptr;
    Fn result{};
    static_assert(sizeof(result) == sizeof(address));
    std::memcpy(&result, &address, sizeof(result));
    return result;
}
HRESULT choose(HWND owner, fs::path& source) {
    HMODULE ole = LoadLibraryExW(L"ole32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ole)
        return E_FAIL;
    const auto init = entry<decltype(&CoInitializeEx)>(ole, "CoInitializeEx");
    const auto uninit = entry<decltype(&CoUninitialize)>(ole, "CoUninitialize");
    const auto create = entry<decltype(&CoCreateInstance)>(ole, "CoCreateInstance");
    const auto freeMemory = entry<decltype(&CoTaskMemFree)>(ole, "CoTaskMemFree");
    HRESULT hr = E_FAIL;
    if (init && uninit && create && freeMemory) {
        const auto apt = init(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(apt) || apt == RPC_E_CHANGED_MODE) {
            // Local constants keep COM and the shell out of the starter's idle imports.
            constexpr CLSID picker{0xdc1c5a9c, 0xe88a, 0x4dde, {0xa5, 0xa1, 0x60, 0xf8, 0x2a, 0x20, 0xae, 0xf7}};
            constexpr IID iid{0xd57c7288, 0xd4ad, 0x4768, {0xbe, 0x02, 0x9d, 0x96, 0x95, 0x32, 0xd9, 0x60}};
            IFileOpenDialog* dialog{};
            hr = create(picker, nullptr, CLSCTX_INPROC_SERVER, iid, reinterpret_cast<void**>(&dialog));
            if (SUCCEEDED(hr)) {
                DWORD flags{};
                hr = dialog->GetOptions(&flags);
                if (SUCCEEDED(hr))
                    hr = dialog->SetOptions(flags | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST |
                                            FOS_NOCHANGEDIR | FOS_DONTADDTORECENT);
                if (SUCCEEDED(hr))
                    hr = dialog->SetTitle(i18n::tr(L"选择原版 ok-ap 目录"));
                if (SUCCEEDED(hr))
                    hr = dialog->Show(owner);
                IShellItem* item{};
                if (SUCCEEDED(hr))
                    hr = dialog->GetResult(&item);
                if (item) {
                    PWSTR path{};
                    hr = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
                    if (SUCCEEDED(hr) && path)
                        source = path;
                    freeMemory(path);
                    item->Release();
                }
                dialog->Release();
            }
            if (SUCCEEDED(apt))
                uninit();
        }
    }
    FreeLibrary(ole);
    return hr;
}
} // namespace

ImportResult importFromUpstream(HWND owner) {
    const wchar_t* title = i18n::tr(L"从上游导入");
    fs::path original;
    const auto chosen = choose(owner, original);
    if (chosen == HRESULT_FROM_WIN32(ERROR_CANCELLED))
        return ImportResult::cancelled;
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
