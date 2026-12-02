#pragma once
#include "locale.h"
#include "text.h"
#include <algorithm>

namespace lite::i18n {
inline int captionWidth(HWND control,int minimum,int padding) {
    if(!lookup || !control)return minimum;
    const int n=GetWindowTextLengthW(control);
    if(n<=0 || n>4096)return minimum;
    std::wstring caption(static_cast<std::size_t>(n)+1,L'\0');
    if(!GetWindowTextW(control,caption.data(),n+1))return minimum;
    HDC dc=GetDC(control);
    if(!dc)return minimum;
    const auto font=reinterpret_cast<HFONT>(SendMessageW(control,WM_GETFONT,0,0));
    auto old=SelectObject(dc,font?font:GetStockObject(DEFAULT_GUI_FONT));
    SIZE size{};
    const bool ok=GetTextExtentPoint32W(dc,caption.data(),n,&size)!=FALSE;
    SelectObject(dc,old);
    ReleaseDC(control,dc);
    return ok?std::max(minimum,MulDiv(size.cx,96,GetDpiForWindow(control))+padding):minimum;
}
} // namespace lite::i18n
