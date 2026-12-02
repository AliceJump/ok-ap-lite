#include "tray_inline.h"
#include <cstdio>
#include <stdexcept>

namespace {
using namespace lite;
menu::InlineEdit editor;
std::wstring persisted, feedback;
unsigned saves{};
constexpr wchar_t mixed[] = L"  原始\n\r\n规则\\d+\r尾  ";
bool save(int id, const std::wstring& value, std::wstring& error) {
    if (id == int(OptionId::PickupRules)) {
        if (auto e = collectionRuleError(value)) {
            error = *e;
            return false;
        }
    } else if (!parseOptionNumber(*optionSpec(static_cast<OptionId>(id)), value.c_str())) {
        error = L"范围";
        return false;
    }
    persisted = value;
    ++saves;
    return true;
}
void notify(const std::wstring& message) {
    feedback = message;
}
void check(bool ok, const char* why) {
    if (!ok)
        throw std::runtime_error(why);
}
LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == menu::InlineEdit::lostFocus) {
        if (editor.window == reinterpret_cast<HWND>(wp) && GetFocus() != editor.window)
            editor.finish(true, true, false);
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}
DWORD WINAPI exercise(void* desktop) {
    if (!SetThreadDesktop(static_cast<HDESK>(desktop)))
        return 1;
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"OkApPrivateInlineOptions";
    if (!RegisterClassW(&wc))
        return 1;
    auto parent = CreateWindowW(wc.lpszClassName, L"", WS_POPUP | WS_VISIBLE, 0, 0, 280, 80, nullptr, nullptr,
                                wc.hInstance, nullptr);
    auto row = CreateWindowW(L"BUTTON", L"setting", WS_CHILD | WS_VISIBLE, 4, 4, 260, 30, parent,
                             reinterpret_cast<HMENU>(11), wc.hInstance, nullptr);
    DWORD result = 0;
    try {
        auto open = [&](OptionId id, const std::wstring& current, bool readOnly = false) {
            const auto* s = optionSpec(id);
            bool number = s->editor == EditorKind::value;
            check(editor.start(parent, row, int(id), s, current, number, readOnly,
                               reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT)), save, notify),
                  "create inline control");
            check(GetParent(editor.window) == parent && GetFocus() == editor.window &&
                      !FindWindowW(L"#32770", nullptr),
                  "inline ownership or focus");
            return editor.window;
        };
        auto edit = open(OptionId::PickupRules, mixed);
        check(GetWindowTextLengthW(edit) == static_cast<int>(optionTextLineEndings(mixed, true).size()),
              "multiline text display");
        SendMessageW(edit, WM_KEYDOWN, VK_RETURN, 0);
        check(!editor.window && !saves,
              "unchanged row should preserve original CR/LF and spacing without a save");
        edit = open(OptionId::PickupRules, mixed);
        SetWindowTextW(edit, L"有效\r\n(");
        SendMessageW(edit, WM_KEYDOWN, VK_RETURN, 0);
        check(editor.window == edit && feedback.find(L"2") != feedback.npos &&
                  feedback.find(L"(") != feedback.npos && !saves,
              "invalid regex did not retain its row and exact rule");
        constexpr wchar_t valid[] = L"  ^尘.{1,2}石$  \r\n\\d+、[木,枝]  ";
        SetWindowTextW(edit, valid);
        SendMessageW(edit, WM_IME_STARTCOMPOSITION, 0, 0);
        SendMessageW(edit, WM_KEYDOWN, VK_RETURN, 0);
        check(editor.window == edit && !saves, "IME conversion committed early");
        SendMessageW(edit, WM_IME_ENDCOMPOSITION, 0, 0);
        SendMessageW(edit, WM_KEYDOWN, VK_RETURN, 0);
        check(saves == 1 && persisted == valid && feedback.empty(),
              "corrected multiline value did not round-trip");
        edit = open(OptionId::PickupRules, persisted, true);
        check((GetWindowLongPtrW(edit, GWL_STYLE) & ES_READONLY) != 0, "inspect running configuration");
        SetWindowTextW(edit, L"ignored");
        SendMessageW(edit, WM_KEYDOWN, VK_RETURN, 0);
        check(saves == 1 && persisted == valid, "read-only edit committed");
        edit = open(OptionId::UidInterval, L"0.5");
        SetWindowTextW(edit, L" ");
        SendMessageW(edit, WM_KEYDOWN, VK_RETURN, 0);
        check(editor.window == edit && saves == 1, "invalid number accepted");
        SetWindowTextW(edit, L"0.42");
        SendMessageW(edit, WM_KEYDOWN, VK_UP, 0);
        SendMessageW(edit, WM_KEYDOWN, VK_RETURN, 0);
        check(saves == 2 && persisted == L"0.52", "fractional step and commit");
        edit = open(OptionId::UidInterval, persisted);
        SetWindowTextW(edit, L"1.4");
        SendMessageW(edit, WM_KEYDOWN, VK_ESCAPE, 0);
        check(saves == 2 && persisted == L"0.52", "Escape did not discard");
        edit = open(OptionId::UidInterval, persisted);
        SetWindowTextW(edit, L"0.6");
        SetFocus(row);
        MSG m{};
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        check(!editor.window && saves == 3 && persisted == L"0.6", "focus loss did not commit");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Private inline editor: %s\n", e.what());
        result = 1;
    }
    DestroyWindow(parent);
    return result;
}
} // namespace
int main() {
    auto name = L"OkApPrivateInlineEdit-" + std::to_wstring(GetCurrentProcessId());
    auto desk = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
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
