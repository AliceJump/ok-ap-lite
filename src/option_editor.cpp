#include "option_editor.h"

#include <algorithm>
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

LRESULT CALLBACK numberEdit(HWND edit, UINT message, WPARAM w, LPARAM l) {
    HWND dlg = GetParent(edit);
    auto* data = reinterpret_cast<NumberDialog*>(GetWindowLongPtrW(dlg, DWLP_USER));
    if (message == WM_GETDLGCODE && l) {
        const auto* msg = reinterpret_cast<const MSG*>(l);
        if (msg->wParam == VK_UP || msg->wParam == VK_DOWN) return DLGC_WANTARROWS;
    }
    if (message == WM_KEYDOWN && (w == VK_UP || w == VK_DOWN)) {
        BOOL valid{};
        const int previous = static_cast<int>(GetDlgItemInt(dlg, valueId, &valid, FALSE));
        const int delta = w == VK_UP ? data->spec.step : -data->spec.step;
        const int value = std::clamp((valid ? previous : data->value) + delta, data->spec.min, data->spec.max);
        SetDlgItemInt(dlg, valueId, value, FALSE);
        SendMessageW(edit, EM_SETSEL, 0, -1);
        return 0;
    }
    return CallWindowProcW(data->previous, edit, message, w, l);
}

HWND control(HWND parent, DWORD ex, const wchar_t* type, const wchar_t* text,
             DWORD style, int id, RECT units) {
    MapDialogRect(parent, &units);
    auto child = CreateWindowExW(ex, type, text, WS_CHILD | WS_VISIBLE | style,
                                 units.left, units.top, units.right - units.left, units.bottom - units.top,
                                 parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    if (child) SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), FALSE);
    return child;
}

INT_PTR CALLBACK numberProc(HWND dlg, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_INITDIALOG) {
        auto* data = reinterpret_cast<NumberDialog*>(l);
        SetWindowLongPtrW(dlg, DWLP_USER, l);
        SetWindowTextW(dlg, data->spec.label);
        wchar_t range[64]{};
        std::swprintf(range, std::size(range), L"范围  %d – %d", data->spec.min, data->spec.max);
        control(dlg, 0, L"STATIC", range, 0, -1, {8,7,167,19});
        HWND edit = control(dlg, WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL,
                            valueId, {8,21,167,35});
        if (!edit || !control(dlg, 0, L"BUTTON", L"确定", WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK, {61,43,111,59}) ||
            !control(dlg, 0, L"BUTTON", L"取消", WS_TABSTOP | BS_PUSHBUTTON, IDCANCEL, {117,43,167,59})) {
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        SetDlgItemInt(dlg, valueId, data->value, FALSE);
        data->previous = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(numberEdit)));
        SendMessageW(edit, EM_SETLIMITTEXT, 8, 0);
        SendMessageW(edit, EM_SETSEL, 0, -1);
        SetFocus(edit);
        return FALSE;
    }
    if (message == WM_CLOSE) { EndDialog(dlg, IDCANCEL); return TRUE; }
    if (message != WM_COMMAND) return FALSE;
    if (LOWORD(w) == IDCANCEL) { EndDialog(dlg, IDCANCEL); return TRUE; }
    if (LOWORD(w) != IDOK) return FALSE;
    auto* data = reinterpret_cast<NumberDialog*>(GetWindowLongPtrW(dlg, DWLP_USER));
    BOOL valid{};
    const auto value = GetDlgItemInt(dlg, valueId, &valid, FALSE);
    if (!valid || value < static_cast<UINT>(data->spec.min) || value > static_cast<UINT>(data->spec.max)) {
        HWND edit = GetDlgItem(dlg, valueId);
        SetFocus(edit);
        SendMessageW(edit, EM_SETSEL, 0, -1);
        return TRUE;
    }
    data->value = static_cast<int>(value);
    EndDialog(dlg, IDOK);
    return TRUE;
}
} // namespace

std::optional<int> editOptionNumber(HWND owner, const OptionSpec& spec, int current) {
    struct alignas(DWORD) Template { DLGTEMPLATE layout; WORD menu, klass, title; };
    Template form{};
    form.layout.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER;
    form.layout.cx = 175;
    form.layout.cy = 66;
    NumberDialog data{spec, current};
    if (DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &form.layout, owner, numberProc,
                                reinterpret_cast<LPARAM>(&data)) == IDOK) return data.value;
    return {};
}
} // namespace lite
