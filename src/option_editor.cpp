#include "option_editor.h"
#include "i18n/text.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <iterator>

namespace lite {
namespace {
constexpr int valueId = 10;
struct NumberDialog {
    const OptionSpec& spec;
    int value;
    WNDPROC previous{};
};

std::optional<int> enteredValue(HWND dlg, const OptionSpec& spec) {
    wchar_t text[80]{};
    GetDlgItemTextW(dlg, valueId, text, static_cast<int>(std::size(text)));
    wchar_t* end{};
    const double value = std::wcstod(text, &end);
    if (end == text)
        return {};
    while (*end == L' ' || *end == L'\t')
        ++end;
    const double scaled = value * spec.divisor;
    if (*end || !std::isfinite(scaled) || scaled < spec.min || scaled > spec.max ||
        std::abs(scaled - std::round(scaled)) > 1e-7)
        return {};
    return static_cast<int>(std::lround(scaled));
}

LRESULT CALLBACK numberEdit(HWND edit, UINT message, WPARAM w, LPARAM l) {
    HWND dlg = GetParent(edit);
    auto* data = reinterpret_cast<NumberDialog*>(GetWindowLongPtrW(dlg, DWLP_USER));
    if (message == WM_GETDLGCODE && l) {
        const auto* msg = reinterpret_cast<const MSG*>(l);
        if (msg->wParam == VK_UP || msg->wParam == VK_DOWN)
            return DLGC_WANTARROWS;
    }
    if (message == WM_KEYDOWN && (w == VK_UP || w == VK_DOWN)) {
        const int previous = enteredValue(dlg, data->spec).value_or(data->value);
        const int delta = w == VK_UP ? data->spec.step : -data->spec.step;
        const int value = static_cast<int>(
            std::clamp<long long>(static_cast<long long>(previous) + delta, data->spec.min, data->spec.max));
        SetDlgItemTextW(dlg, valueId, optionNumberText(data->spec, value).c_str());
        SendMessageW(edit, EM_SETSEL, 0, -1);
        return 0;
    }
    return CallWindowProcW(data->previous, edit, message, w, l);
}

HWND control(HWND parent, DWORD ex, const wchar_t* type, const wchar_t* text, DWORD style, int id, RECT units) {
    MapDialogRect(parent, &units);
    auto child =
        CreateWindowExW(ex, type, i18n::tr(text), WS_CHILD | WS_VISIBLE | style, units.left, units.top,
                        units.right - units.left, units.bottom - units.top, parent,
                        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    if (child)
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), FALSE);
    return child;
}

INT_PTR CALLBACK numberProc(HWND dlg, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_INITDIALOG) {
        auto* data = reinterpret_cast<NumberDialog*>(l);
        SetWindowLongPtrW(dlg, DWLP_USER, l);
        SetWindowTextW(dlg, i18n::tr(data->spec.label));
        const auto range =
            data->spec.max == maxSettingValue
                ? std::wstring(i18n::tr(L"最小值")) + L"  " + optionNumberText(data->spec, data->spec.min)
                : std::wstring(i18n::tr(L"范围")) + L"  " + optionNumberText(data->spec, data->spec.min) +
                      L" – " + optionNumberText(data->spec, data->spec.max);
        control(dlg, 0, L"STATIC", range.c_str(), 0, -1, {8, 7, 167, 19});
        const DWORD numeric = data->spec.divisor == 1 && data->spec.min >= 0 ? ES_NUMBER : 0;
        HWND edit = control(dlg, WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | numeric | ES_AUTOHSCROLL, valueId,
                            {8, 21, 167, 35});
        if (!edit ||
            !control(dlg, 0, L"BUTTON", L"确定", WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK, {61, 43, 111, 59}) ||
            !control(dlg, 0, L"BUTTON", L"取消", WS_TABSTOP | BS_PUSHBUTTON, IDCANCEL, {117, 43, 167, 59})) {
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        SetDlgItemTextW(dlg, valueId, optionNumberText(data->spec, data->value).c_str());
        data->previous = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(numberEdit)));
        SendMessageW(edit, EM_SETLIMITTEXT, 32, 0);
        SendMessageW(edit, EM_SETSEL, 0, -1);
        SetFocus(edit);
        return FALSE;
    }
    if (message == WM_CLOSE) {
        EndDialog(dlg, IDCANCEL);
        return TRUE;
    }
    if (message != WM_COMMAND)
        return FALSE;
    if (LOWORD(w) == IDCANCEL) {
        EndDialog(dlg, IDCANCEL);
        return TRUE;
    }
    if (LOWORD(w) != IDOK)
        return FALSE;
    auto* data = reinterpret_cast<NumberDialog*>(GetWindowLongPtrW(dlg, DWLP_USER));
    const auto value = enteredValue(dlg, data->spec);
    if (!value) {
        HWND edit = GetDlgItem(dlg, valueId);
        SetFocus(edit);
        SendMessageW(edit, EM_SETSEL, 0, -1);
        return TRUE;
    }
    data->value = *value;
    EndDialog(dlg, IDOK);
    return TRUE;
}
constexpr int errorId = 11;
struct TextDialog {
    const OptionSpec& spec;
    std::wstring value, shown;
    TextValidator validate;
    bool readOnly{};
    WNDPROC previous{};
};
std::wstring lineEndings(const std::wstring& s, bool windows) {
    std::wstring out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != L'\r' && s[i] != L'\n') {
            out += s[i];
            continue;
        }
        if (s[i] == L'\r' && i + 1 < s.size() && s[i + 1] == L'\n')
            ++i;
        if (windows)
            out += L'\r';
        out += L'\n';
    }
    return out;
}
LRESULT CALLBACK textEdit(HWND edit, UINT message, WPARAM w, LPARAM l) {
    auto dlg = GetParent(edit);
    auto* data = reinterpret_cast<TextDialog*>(GetWindowLongPtrW(dlg, DWLP_USER));
    if (message == WM_GETDLGCODE && l) {
        auto* msg = reinterpret_cast<MSG*>(l);
        if (msg->wParam == VK_RETURN && GetKeyState(VK_CONTROL) < 0)
            return DLGC_WANTMESSAGE;
    }
    if (message == WM_KEYDOWN && w == VK_RETURN && GetKeyState(VK_CONTROL) < 0) {
        SendMessageW(dlg, WM_COMMAND, IDOK, 0);
        return 0;
    }
    return CallWindowProcW(data->previous, edit, message, w, l);
}
INT_PTR CALLBACK textProc(HWND dlg, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_INITDIALOG) {
        auto* d = reinterpret_cast<TextDialog*>(l);
        SetWindowLongPtrW(dlg, DWLP_USER, l);
        SetWindowTextW(dlg, i18n::tr(d->spec.label));
        control(dlg, 0, L"STATIC", d->spec.description ? d->spec.description : L"", 0, -1, {8, 6, 228, 29});
        HWND edit = control(dlg, WS_EX_CLIENTEDGE, L"EDIT", L"",
                            WS_TABSTOP | ES_MULTILINE | ES_WANTRETURN | ES_AUTOVSCROLL | WS_VSCROLL |
                                (d->readOnly ? ES_READONLY : 0),
                            valueId, {8, 31, 228, 104});
        if (!edit || !control(dlg, 0, L"STATIC", L"", SS_NOPREFIX, errorId, {8, 108, 228, 137}) ||
            (!d->readOnly &&
             !control(dlg, 0, L"BUTTON", L"保存", WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK, {123, 140, 174, 156})) ||
            !control(dlg, 0, L"BUTTON", d->readOnly ? L"关闭" : L"取消",
                     WS_TABSTOP | (d->readOnly ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON), IDCANCEL,
                     {178, 140, 228, 156})) {
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        SendMessageW(edit, EM_SETLIMITTEXT, 0x7ffffffd, 0);
        d->shown = lineEndings(d->value, true);
        SetWindowTextW(edit, d->shown.c_str());
        if (d->readOnly)
            SetDlgItemTextW(dlg, errorId, i18n::tr(L"当前任务的设置为只读。"));
        d->previous = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(textEdit)));
        SetFocus(edit);
        return FALSE;
    }
    if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(w) == IDCANCEL)) {
        EndDialog(dlg, IDCANCEL);
        return TRUE;
    }
    if (msg != WM_COMMAND)
        return FALSE;
    if (LOWORD(w) == valueId && HIWORD(w) == EN_CHANGE) {
        SetDlgItemTextW(dlg, errorId, L"");
        return TRUE;
    }
    if (LOWORD(w) != IDOK)
        return FALSE;
    auto* d = reinterpret_cast<TextDialog*>(GetWindowLongPtrW(dlg, DWLP_USER));
    if (d->readOnly) {
        EndDialog(dlg, IDCANCEL);
        return TRUE;
    }
    auto edit = GetDlgItem(dlg, valueId);
    const int length = GetWindowTextLengthW(edit);
    std::wstring entered(static_cast<std::size_t>(length) + 1, L'\0');
    const int got = GetWindowTextW(edit, entered.data(), length + 1);
    entered.resize(got);
    // A no-op save preserves even a mixture of historical line endings.
    auto value =
        entered == d->shown ? d->value : lineEndings(entered, d->value.find(L'\r') != std::wstring::npos);
    if (d->validate)
        if (auto error = d->validate(value)) {
            SetDlgItemTextW(dlg, errorId, i18n::tr(error->c_str()));
            SetFocus(edit);
            return TRUE;
        }
    d->value = std::move(value);
    EndDialog(dlg, IDOK);
    return TRUE;
}
} // namespace

std::optional<int> editOptionNumber(HWND owner, const OptionSpec& spec, int current) {
    struct alignas(DWORD) Template {
        DLGTEMPLATE layout;
        WORD menu, klass, title;
    };
    Template form{};
    form.layout.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER;
    form.layout.cx = 175;
    form.layout.cy = 66;
    NumberDialog data{spec, current};
    if (DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &form.layout, owner, numberProc,
                                reinterpret_cast<LPARAM>(&data)) == IDOK)
        return data.value;
    return {};
}
std::optional<std::wstring> editOptionText(HWND owner, const OptionSpec& spec, const std::wstring& current,
                                           TextValidator validate, bool readOnly) {
    if (!validate && (spec.id == OptionId::PickupRules || spec.id == OptionId::MiningRules ||
                      spec.id == OptionId::LoggingRules))
        validate = collectionRuleError;
    struct alignas(DWORD) Template {
        DLGTEMPLATE layout;
        WORD menu, klass, title;
    };
    Template form{};
    form.layout.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER;
    form.layout.cx = 236;
    form.layout.cy = 163;
    TextDialog data{spec, current, {}, validate, readOnly};
    if (DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &form.layout, owner, textProc,
                                reinterpret_cast<LPARAM>(&data)) == IDOK)
        return data.value;
    return {};
}
} // namespace lite
