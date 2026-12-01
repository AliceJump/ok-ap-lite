#include "menu_tip.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace lite::menu {
namespace {
constexpr wchar_t tipClass[] = L"OkApMenuTip";
constexpr UINT textFlags = DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX | DT_EXTERNALLEADING;

struct Layout { POINT position; SIZE size; RECT text; };

bool place(Layout& layout, HDC dc, const wchar_t* label, HWND row, HWND root, HWND side, UINT dpi) {
    RECT anchor{}, primary{}, other{};
    MONITORINFO monitor{sizeof(MONITORINFO), {}, {}, 0};
    if (!GetWindowRect(row, &anchor) || !GetWindowRect(root, &primary) ||
        !GetMonitorInfoW(MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST), &monitor)) return false;
    RECT group = primary;
    if (side && IsWindowVisible(side) && GetWindowRect(side,&other)) UnionRect(&group,&group,&other);
    const RECT& pane = GetParent(row) == side ? other : primary;
    const RECT work = monitor.rcWork;
    const int gap = MulDiv(6,dpi,96), xPad = MulDiv(12,dpi,96), yPad = MulDiv(9,dpi,96);
    enum Edge { below, above, right, left };
    struct Slot { RECT room; Edge edge; };
    const Slot slots[] = {
        {{work.left, std::max<LONG>(work.top,group.bottom+gap), work.right, work.bottom}, below},
        {{work.left, work.top, work.right, std::min<LONG>(work.bottom,group.top-gap)}, above},
        {{std::max<LONG>(work.left,group.right+gap), work.top, work.right, work.bottom}, right},
        {{work.left, work.top, std::min<LONG>(work.right,group.left-gap), work.bottom}, left},
        // On a short display, space below/above the shorter of the two
        // adjacent menus may still be available inside their bounding box.
        {{std::max(work.left,pane.left), std::max<LONG>(work.top,pane.bottom+gap),
          std::min(work.right,pane.right), work.bottom}, below},
        {{std::max(work.left,pane.left), work.top, std::min(work.right,pane.right),
          std::min<LONG>(work.bottom,pane.top-gap)}, above},
    };
    for (const auto& slot : slots) {
        const RECT a = slot.room;
        const LONG maxText = std::min<LONG>(MulDiv(340,dpi,96),a.right-a.left-2*xPad);
        if (maxText <= 0 || a.bottom-a.top <= 2*yPad) continue;
        RECT text{0,0,maxText,0};
        if (!DrawTextW(dc,label,-1,&text,textFlags|DT_CALCRECT)) continue;
        const LONG w = text.right + 2*xPad, h = text.bottom + 2*yPad;
        if (w > a.right-a.left || h > a.bottom-a.top) continue;
        LONG x = std::clamp(anchor.left,a.left,a.right-w);
        LONG y = std::clamp(anchor.top,a.top,a.bottom-h);
        switch (slot.edge) {
            case below: y=a.top; break;
            case above: y=a.bottom-h; break;
            case right: x=a.left; break;
            case left: x=a.right-w; break;
        }
        RECT bounds{x,y,x+w,y+h}, overlap{};
        if (IntersectRect(&overlap,&bounds,&primary) || IntersectRect(&overlap,&bounds,&other)) continue;
        layout = {{x,y},{w,h},{xPad,yPad,w-xPad,h-yPad}};
        return true;
    }
    return false;
}

bool render(HDC dc, const Layout& layout, UINT dpi, const Palette& colors, const wchar_t* text) {
    DIBSECTION dib{};
    if (GetObjectW(GetCurrentObject(dc, OBJ_BITMAP),sizeof(dib),&dib)!=sizeof(dib) || !dib.dsBm.bmBits)
        return false;
    const COLORREF bg = colors.highContrast ? GetSysColor(COLOR_INFOBK)
                          : colors.light ? RGB(247,249,253) : RGB(30,39,53);
    const COLORREF ink = colors.highContrast ? GetSysColor(COLOR_INFOTEXT)
                           : colors.light ? RGB(29,41,59) : RGB(239,244,253);
    const COLORREF border = colors.highContrast ? ink : colors.light ? RGB(203,213,225) : RGB(76,92,115);
    const LONG w=layout.size.cx, h=layout.size.cy;
    RECT r{0,0,w,h}, body=layout.text;
    SetDCBrushColor(dc,bg);
    FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    SetTextColor(dc,ink); SetBkMode(dc,TRANSPARENT);
    DrawTextW(dc,text,-1,&body,textFlags);
    GdiFlush();

    // GDI text does not set an alpha channel. Keep it opaque inside the
    // padded body and premultiply only the antialiased one-DIP outline.
    auto* pixels=static_cast<std::uint32_t*>(dib.dsBm.bmBits);
    const int stride=dib.dsBm.bmWidthBytes/4;
    const float stroke=dpi/96.0f;
    const float radius=std::min({9.0f*stroke,w/2.0f,h/2.0f});
    for (int y=0;y<h;++y) {
        for (int x=0;x<w;++x) {
            auto& pixel=pixels[y*stride+x];
            const float dx=std::min(x+0.5f,w-x-0.5f), dy=std::min(y+0.5f,h-y-0.5f);
            const float depth=dx<radius && dy<radius ? radius-std::hypot(radius-dx,radius-dy) : std::min(dx,dy);
            if (depth>=stroke+0.5f) { pixel|=0xff000000u; continue; }
            const float coverage=std::clamp(depth+0.5f,0.0f,1.0f);
            const float edge=std::clamp(stroke+0.5f-depth,0.0f,1.0f);
            auto channel=[=](BYTE fill,BYTE line) {
                return static_cast<unsigned>((fill+(line-fill)*edge)*coverage+0.5f);
            };
            pixel=(static_cast<unsigned>(255*coverage+0.5f)<<24) |
                (channel(GetRValue(bg),GetRValue(border))<<16) |
                (channel(GetGValue(bg),GetGValue(border))<<8) | channel(GetBValue(bg),GetBValue(border));
        }
    }
    return true;
}
} // namespace

bool HoverTip::show(HWND row, HWND root, HWND side, const wchar_t* text, const Palette& colors) {
    hide();
    if (!row || !root || !text || !*text || !IsWindowVisible(row)) return false;
    WNDCLASSW wc{};
    wc.lpfnWndProc=proc; wc.hInstance=GetModuleHandleW(nullptr); wc.lpszClassName=tipClass;
    if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;

    const UINT dpi=GetDpiForWindow(row);
    HDC src=GetDC(row);
    if (!src || !dpi) { if (src) ReleaseDC(row,src); return false; }
    HGDIOBJ font=reinterpret_cast<HFONT>(SendMessageW(row,WM_GETFONT,0,0));
    if (!font) font=GetStockObject(DEFAULT_GUI_FONT);
    auto old=SelectObject(src,font);
    Layout layout{};
    HDC dc=place(layout,src,text,row,root,side,dpi) ? frame_.begin(src,layout.size.cx,layout.size.cy) : nullptr;
    SelectObject(src,old);
    ReleaseDC(row,src);
    if (!dc) return false;
    old=SelectObject(dc,font);
    const bool drawn=render(dc,layout,dpi,colors,text);
    SelectObject(dc,old);
    if (!drawn) { frame_.reset(); return false; }

    size_=layout.size;
    const DWORD style=WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_LAYERED|WS_EX_TRANSPARENT;
    if (!CreateWindowExW(style,tipClass,text,WS_POPUP,layout.position.x,layout.position.y,size_.cx,size_.cy,
                         GetParent(row),nullptr,wc.hInstance,this)) { hide(); return false; }
    POINT origin{};
    BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
    if (!UpdateLayeredWindow(hwnd_,nullptr,&layout.position,&size_,dc,&origin,0,&blend,ULW_ALPHA) ||
        !SetWindowPos(hwnd_,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW)) {
        hide(); return false;
    }
    return true;
}

void HoverTip::hide() {
    if (hwnd_) DestroyWindow(hwnd_);
    frame_.reset();
}

LRESULT CALLBACK HoverTip::proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg==WM_NCCREATE) {
        auto* self=static_cast<HoverTip*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->hwnd_=w;
        SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
    }
    auto* self=reinterpret_cast<HoverTip*>(GetWindowLongPtrW(w,GWLP_USERDATA));
    switch (msg) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_NCHITTEST: return HTTRANSPARENT;
        case WM_ERASEBKGND: return TRUE;
        case WM_PRINT: case WM_PRINTCLIENT:
            if (self) self->frame_.present(reinterpret_cast<HDC>(wp),self->size_.cx,self->size_.cy);
            return 0;
        case WM_NCDESTROY:
            if (self) { self->hwnd_=nullptr; self->frame_.reset(); }
            break;
    }
    return DefWindowProcW(w,msg,wp,lp);
}

} // namespace lite::menu
