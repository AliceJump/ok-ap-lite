#include "option_editor.h"
#include <cstdio>
#include <stdexcept>

namespace {
using namespace lite;
enum class Case { none, text, unchanged, cancel, number, readOnly };
struct Driver {
    Case test = Case::none;
    const wchar_t* title{};
    bool accepted{};
    unsigned polls{};
};
thread_local Driver driver;
constexpr wchar_t corrected[] = L"  ^尘.{1,2}石$  \r\n\\d+、[木,枝]  ";
VOID CALLBACK click(HWND, UINT, UINT_PTR timer, DWORD) {
    HWND dlg = FindWindowW(L"#32770", driver.title);
    if (!dlg) {
        if (++driver.polls > 100) {
            KillTimer(nullptr, timer);
            PostQuitMessage(1);
        }
        return;
    }
    KillTimer(nullptr, timer);
    auto edit = GetDlgItem(dlg, 10);
    if (!edit) {
        EndDialog(dlg, IDCANCEL);
        return;
    }
    switch (driver.test) {
    case Case::text: {
        SetWindowTextW(edit, L"有效\r\n(");
        SendMessageW(dlg, WM_COMMAND, IDOK, 0);
        wchar_t error[256]{};
        GetDlgItemTextW(dlg, 11, error, 256);
        if (!IsWindow(dlg) || !wcsstr(error, L"2") || !wcsstr(error, L"(")) {
            EndDialog(dlg, IDCANCEL);
            return;
        }
        SendMessageW(edit, EM_SETSEL, 0, -1);
        SendMessageW(edit, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(corrected));
        if (GetWindowTextLengthW(GetDlgItem(dlg, 11))) {
            EndDialog(dlg, IDCANCEL);
            return;
        }
        break;
    }
    case Case::cancel:
        SetWindowTextW(edit, L"未经保存");
        driver.accepted = true;
        SendMessageW(dlg, WM_COMMAND, IDCANCEL, 0);
        return;
    case Case::readOnly:
        driver.accepted=(GetWindowLongPtrW(edit,GWL_STYLE)&ES_READONLY) && !GetDlgItem(dlg,IDOK) &&
            GetDlgItem(dlg,IDCANCEL) && GetWindowTextLengthW(GetDlgItem(dlg,11));
        SendMessageW(dlg,WM_COMMAND,IDOK,0);
        if(IsWindow(dlg))SendMessageW(dlg,WM_COMMAND,IDCANCEL,0);
        return;
    case Case::number: {
        wchar_t shown[32]{};
        GetWindowTextW(edit, shown, 32);
        if (wcscmp(shown, L"0.5")) {
            EndDialog(dlg, IDCANCEL);
            return;
        }
        SetWindowTextW(edit, L" ");
        SendMessageW(dlg, WM_COMMAND, IDOK, 0);
        if (!IsWindow(dlg))
            return;
        SetWindowTextW(edit, L"0.42");
        SendMessageW(edit, WM_KEYDOWN, VK_UP, 0);
        GetWindowTextW(edit, shown, 32);
        if (wcscmp(shown, L"0.52")) {
            EndDialog(dlg, IDCANCEL);
            return;
        }
        break;
    }
    default:
        break;
    }
    driver.accepted = true;
    SendMessageW(dlg, WM_COMMAND, IDOK, 0);
}
void arm(Case test, const OptionSpec& spec) {
    driver = {test, spec.label, false, 0};
    if (!SetTimer(nullptr, 0, 20, click))
        throw std::runtime_error("test timer unavailable");
}
DWORD WINAPI exercise(void* desktop) {
    if (!SetThreadDesktop(static_cast<HDESK>(desktop)))
        return 1;
    auto owner = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 100, 100, nullptr, nullptr,
                               GetModuleHandleW(nullptr), nullptr);
    if (!owner)
        return 1;
    DWORD rc = 0;
    try {
        const auto& rules = *optionSpec(OptionId::PickupRules);
        arm(Case::text, rules);
        auto value = editOptionText(owner, rules, L"旧项目\r\n");
        if (!driver.accepted || !value || *value != corrected)
            throw std::runtime_error("multiline save after regex feedback failed");
        const std::wstring mixed = L"  旧\n换行\r\n夹杂\r末尾  ";
        arm(Case::unchanged, rules);
        if (editOptionText(owner, rules, mixed) != mixed || !driver.accepted)
            throw std::runtime_error("no-op save modified line endings");
        arm(Case::cancel, rules);
        if (editOptionText(owner, rules, mixed) || !driver.accepted)
            throw std::runtime_error("cancel accepted text");
        arm(Case::readOnly,rules);
        if(editOptionText(owner,rules,mixed,nullptr,true) || !driver.accepted)
            throw std::runtime_error("read-only editor accepted a save or lost the inspection field");
        const auto& numeric = *optionSpec(OptionId::UidInterval);
        arm(Case::number, numeric);
        if (editOptionNumber(owner, numeric, 500) != 520 || !driver.accepted)
            throw std::runtime_error("decimal editing or step navigation failed");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Option editor: %s\n", error.what());
        rc = 1;
    }
    DestroyWindow(owner);
    return rc;
}
} // namespace
int main() {
    wchar_t name[64]{};
    std::swprintf(name, 64, L"OkApOptionEdit-%lu", GetCurrentProcessId());
    auto desk = CreateDesktopW(name, nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desk)
        return 1;
    auto worker = CreateThread(nullptr, 0, exercise, desk, 0, nullptr);
    DWORD code = 1;
    if (worker) {
        WaitForSingleObject(worker, INFINITE);
        GetExitCodeThread(worker, &code);
        CloseHandle(worker);
    }
    CloseDesktop(desk);
    return static_cast<int>(code);
}
