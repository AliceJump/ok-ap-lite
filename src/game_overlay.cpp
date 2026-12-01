#include "game_overlay.h"
#include "menu_surface.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <new>
#include <string>
#include <windowsx.h>

namespace lite {
namespace {
constexpr wchar_t editorClass[]=L"OkApGameEditor", hudClass[]=L"OkApGameHud";
constexpr int lockId=401, pauseId=402, closeId=403, optionsId=404;
constexpr int barWidth=154, settingsWidth=156, hudWidth=104, rowHeight=25, headHeight=27;
constexpr int taskCount=static_cast<int>(std::size(trayTasks));
constexpr int optionCount=static_cast<int>(visibleStarOptions.size());
constexpr int barHeight=headHeight+taskCount*rowHeight+33, settingsHeight=headHeight+optionCount*rowHeight+5;
constexpr UINT repaint=WM_APP+1, reflow=WM_APP+2, saveResult=WM_APP+3;
enum class SaveOutcome : WPARAM { optionFailed, optionSaved, positionFailed, positionSaved };

bool gameArea(HWND game, RECT& r) {
    POINT origin{};
    if (!game || !IsWindowVisible(game) || IsIconic(game) || !GetClientRect(game,&r) ||
        IsRectEmpty(&r) || !ClientToScreen(game,&origin)) return false;
    OffsetRect(&r,origin.x,origin.y);
    MONITORINFO monitor{}; monitor.cbSize=sizeof(monitor);
    RECT visible{};
    if (GetMonitorInfoW(MonitorFromRect(&r,MONITOR_DEFAULTTONEAREST),&monitor)) {
        if (!IntersectRect(&visible,&monitor.rcWork,&r)) return false;
        r=visible;
    }
    return true;
}
const TaskEntry* taskFor(int id) {
    for (const auto& t:trayTasks) if (t.id==id) return &t;
    return nullptr;
}
void fill(HDC dc, RECT r, COLORREF color) {
    SetDCBrushColor(dc,color);
    FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}
void disk(HDC dc,int x,int y,int d,COLORREF fillColor,COLORREF outline) {
    auto brush=SelectObject(dc,GetStockObject(DC_BRUSH));
    auto pen=SelectObject(dc,GetStockObject(DC_PEN));
    SetDCBrushColor(dc,fillColor);SetDCPenColor(dc,outline);
    Ellipse(dc,x,y,x+d,y+d);
    SelectObject(dc,pen);SelectObject(dc,brush);
}
void writeLabel(HDC dc,RECT r,const wchar_t* text,HFONT font,COLORREF color,UINT align=DT_LEFT) {
    auto old=SelectObject(dc,font ? static_cast<HGDIOBJ>(font) : GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(dc,TRANSPARENT);SetTextColor(dc,color);
    DrawTextW(dc,text,-1,&r,DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX|align);
    SelectObject(dc,old);
}
float cornerCoverage(int x,int y,const RECT& r,float radius) {
    if (x<r.left || x>=r.right || y<r.top || y>=r.bottom) return 0;
    const float dx=std::min(x-r.left+.5f,r.right-x-.5f);
    const float dy=std::min(y-r.top+.5f,r.bottom-y-.5f);
    if (dx>=radius || dy>=radius) return 1;
    return std::clamp(radius+.5f-std::hypot(radius-dx,radius-dy),0.f,1.f);
}
} // namespace

struct GameOverlay::View {
    HWND owner{},game{},window{},hot{};
    bool editing{}, paused{}, lockKey{}, pauseKey{}, expanded{}, inlineSettings{}, dragging{}, dirty{};
    bool optionError{},positionError{}, highContrast{};
    TaskSwitches tasks{};
    StarOptions options{};
    OverlayPosition* saved{};
    const std::wstring* status{};
    HFONT normal{},heading{};
    WNDPROC standardButton{};
    menu::FrameBuffer frame;
    RECT work{},mainRect{},sideRect{}; // last usable game area (screen), two cards (client)
    int dpi=96, scroll{}, maxScroll{};
    int px(int n) const { return MulDiv(n,dpi,96); }
    int selected() const {
        int n=0;for (const auto& t:trayTasks) n+=tasks.*t.enabled;
        return n;
    }
    bool checked(int id) const {
        if (const auto* t=taskFor(id)) return tasks.*t->enabled;
        if (const auto* spec=optionSpec(static_cast<OptionId>(id)); spec && spec->visibleInMenu())
            return options.get(spec->id)!=0;
        return false;
    }
    ~View() {
        if (window) DestroyWindow(window);
        if (normal) DeleteObject(normal);
        if (heading) DeleteObject(heading);
    }
    void invalidate() {
        if (window && !dirty) dirty=PostMessageW(window,repaint,0,0)!=FALSE;
    }
    void setFonts(UINT value) {
        dpi=value ? static_cast<int>(value) : 96;
        LOGFONTW lf{};
        lf.lfHeight=-px(12); lf.lfQuality=ANTIALIASED_QUALITY;
        lstrcpynW(lf.lfFaceName,L"Microsoft YaHei UI",LF_FACESIZE);
        HFONT body=CreateFontIndirectW(&lf);
        lf.lfWeight=FW_SEMIBOLD;
        HFONT bold=CreateFontIndirectW(&lf);
        for (HWND child=GetWindow(window,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT))
            SendMessageW(child,WM_SETFONT,reinterpret_cast<WPARAM>(body),FALSE);
        if (normal) DeleteObject(normal);
        if (heading) DeleteObject(heading);
        normal=body; heading=bold;
    }
    void setNames() {
        if (!window) return;
        if (editing) {
            SetDlgItemTextW(window,pauseId,paused?L"继续任务":L"暂停任务");
            SetDlgItemTextW(window,optionsId,expanded?L"收起星结设置":L"打开星结设置");
        } else {
            std::wstring summary=L"ok-ap · ";
            if (paused) summary+=L"已暂停";
            else if (!tasks.any()) summary+=L"待机";
            else {
                bool first=true;
                for (const auto& t:trayTasks) if (tasks.*t.enabled) {
                    if (!first) summary+=L"、";
                    summary+=t.name; first=false;
                }
            }
            if (!status->empty()) {summary+=L" · ";summary+=*status;}
            SetWindowTextW(window,summary.c_str());
        }
    }
    bool add(int id,const wchar_t* name) {
        HWND row=CreateWindowExW(0,L"BUTTON",name,WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_OWNERDRAW,0,0,1,1,
            window,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
        if (!row) return false;
        standardButton=reinterpret_cast<WNDPROC>(SetWindowLongPtrW(row,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(buttonProc)));
        if (normal) SendMessageW(row,WM_SETFONT,reinterpret_cast<WPARAM>(normal),FALSE);
        return standardButton!=nullptr;
    }
    bool create(const RECT& area) {
        WNDCLASSW wc{};
        wc.hInstance=GetModuleHandleW(nullptr);wc.lpfnWndProc=proc;
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.lpszClassName=editing?editorClass:hudClass;
        if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
        DWORD ex=WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_LAYERED;
        ex|=editing ? WS_EX_CONTROLPARENT : WS_EX_TRANSPARENT|WS_EX_NOACTIVATE;
        window=CreateWindowExW(ex,wc.lpszClassName,L"ok-ap",WS_POPUP,area.left,area.top,1,1,
                               owner,nullptr,wc.hInstance,this);
        if (!window) return false;
        highContrast=menu::palette().highContrast;
        if (editing) {
            for (const auto& t:trayTasks) {
                if (!add(t.id,t.name)) return false;
                if (t.id==kStarId && !add(optionsId,L"打开星结设置")) return false;
            }
            if (!add(pauseId,L"暂停任务") || !add(lockId,L"锁定浮层") || !add(closeId,L"关闭浮层")) return false;
        } else SetWindowDisplayAffinity(window,0x00000011);
        setFonts(GetDpiForWindow(window));setNames();
        position(area,true);
        if (!paint()) return false;
        if (!SetWindowPos(window,HWND_TOPMOST,0,0,0,0,SWP_SHOWWINDOW|SWP_NOACTIVATE|SWP_NOMOVE|SWP_NOSIZE)) return false;
        const HWND fg=GetForegroundWindow();
        if (editing && (fg==game || fg==window) && SetForegroundWindow(window))
            SetFocus(GetDlgItem(window,kDialogId));
        return true;
    }
    int travelX() const { return std::max<int>(0,work.right-work.left-px(barWidth)); }
    int travelY() const { return std::max<int>(0,work.bottom-work.top-px(barHeight)); }

    void position(const RECT& area,bool force=false) {
        if (!force && EqualRect(&work,&area)) return;
        work=area;
        const int aw=area.right-area.left, ah=area.bottom-area.top;
        const int maxX=travelX(), maxY=travelY();
        // Use the collapsed editor as the reference in both modes. Showing
        // settings or locking in place therefore cannot shift the saved anchor.
        const int x=area.left+(saved->placed()?MulDiv(maxX,saved->x,10000):std::min(maxX,px(14)));
        const int y=area.top+(saved->placed()?MulDiv(maxY,saved->y,10000):maxY/5);
        int w=std::min(px(editing?barWidth:hudWidth),aw);
        int listRows=std::max(1,selected()) + (status->empty()?0:1);
        int h=std::min(px(editing?barHeight:8+listRows*22),ah);
        RECT primary{x,y,x+w,y+h}, secondary{}, bounds=primary;
        inlineSettings=false;
        if (editing && expanded) {
            const int gap=px(3), right=area.right-primary.right-gap, left=primary.left-area.left-gap;
            const bool toRight=right>=px(settingsWidth) || (left<px(settingsWidth)&&right>=left);
            const int sw=std::min(px(settingsWidth),toRight?right:left);
            inlineSettings=sw<px(116) || ah<px(settingsHeight);
            if (inlineSettings) {
                h=std::min(px(settingsHeight),ah);
                primary.top=std::min<LONG>(primary.top,area.bottom-h);
                primary.bottom=primary.top+h;bounds=primary;
            } else {
                const int sx=toRight ? primary.right+gap : primary.left-gap-sw;
                const int sh=px(settingsHeight), sy=std::min<int>(primary.top,area.bottom-sh);
                secondary={sx,sy,sx+sw,sy+sh};
                UnionRect(&bounds,&primary,&secondary);
            }
        }
        mainRect=primary; OffsetRect(&mainRect,-bounds.left,-bounds.top);
        sideRect=secondary;
        if (!IsRectEmpty(&sideRect)) OffsetRect(&sideRect,-bounds.left,-bounds.top);
        maxScroll=editing ? std::max<int>(0,px(inlineSettings?settingsHeight:barHeight)-(mainRect.bottom-mainRect.top)) : 0;
        scroll=std::clamp(scroll,0,maxScroll);
        SetWindowPos(window,HWND_TOPMOST,bounds.left,bounds.top,bounds.right-bounds.left,bounds.bottom-bounds.top,SWP_NOACTIVATE);
        if (editing) layout();
        invalidate();
    }

    void layout() {
        auto set=[&](int id,const RECT& r,int left,int y,int right,int h,bool visible) {
            HWND c=GetDlgItem(window,id);
            if (!c) return;
            if (!visible) { ShowWindow(c,SW_HIDE);return; }
            SetWindowPos(c,nullptr,r.left+left,r.top+y,std::max(1,right-left),h,SWP_NOACTIVATE|SWP_NOZORDER|SWP_SHOWWINDOW);
        };
        const int w=mainRect.right-mainRect.left, row=px(rowHeight), edge=px(5), head=px(headHeight);
        set(closeId,mainRect,w-px(25),px(2)-scroll,w-edge,px(22),true);
        for (int i=0;i<taskCount;++i)
            set(trayTasks[i].id,mainRect,edge,head+i*row-scroll,
                w-(trayTasks[i].id==kStarId?px(28):edge),row,!inlineSettings);
        if (inlineSettings) set(optionsId,mainRect,edge,px(2)-scroll,px(27),px(22),true);
        else set(optionsId,mainRect,w-px(28),head+row-scroll,w-edge,row,true);
        const int mid=w/2, foot=head+row*taskCount+px(3)-scroll;
        set(pauseId,mainRect,edge,foot,mid-px(2),px(24),!inlineSettings);
        set(lockId,mainRect,mid+px(2),foot,w-edge,px(24),!inlineSettings);
        if (expanded) {
            const RECT& r=inlineSettings?mainRect:sideRect;
            for (int i=0;i<optionCount;++i)
                set(static_cast<int>(visibleStarOptions[i]),r,edge,head+i*row-(inlineSettings?scroll:0),
                    r.right-r.left-edge,row,true);
        }
    }
    void setScroll(int value) {
        const int next=std::clamp(value,0,maxScroll);
        if (next!=scroll) {scroll=next; layout();invalidate();}
    }
    void reveal(HWND child) {
        if (!maxScroll) return;
        RECT r{};GetWindowRect(child,&r);MapWindowPoints(nullptr,window,reinterpret_cast<POINT*>(&r),2);
        if (r.top<mainRect.top) setScroll(scroll+r.top-mainRect.top);
        else if (r.bottom>mainRect.bottom) setScroll(scroll+r.bottom-mainRect.bottom);
    }
    void toggleOptions() {
        if (expanded) {
            SetFocus(GetDlgItem(window,optionsId));
            for (auto id:visibleStarOptions) {
                if (HWND r=GetDlgItem(window,static_cast<int>(id))) {
                    if (hot==r) hot=nullptr;
                    DestroyWindow(r);
                }
            }
            expanded=false;frame.reset();
        } else {
            for (auto id:visibleStarOptions) if (!add(static_cast<int>(id),optionSpec(id)->label)) {
                for (auto old:visibleStarOptions)
                    if (HWND r=GetDlgItem(window,static_cast<int>(old))) DestroyWindow(r);
                return;
            }
            expanded=true;
        }
        setNames();scroll=0;position(work,true);
    }
    void activate(int id) {
        if (id==optionsId) {toggleOptions();return;}
        if (id==lockId || id==closeId) {PostMessageW(owner,id==lockId?kOverlayLock:kOverlayClose,0,0);return;}
        if (id==pauseId) {SendMessageW(owner,kOverlayPause,0,0);return;}
        if (taskFor(id)) {SendMessageW(owner,kPanelToggle,id,0);return;}
        if (const auto* s=optionSpec(static_cast<OptionId>(id));s && s->visibleInMenu()) {
            HWND editor=window;
            const auto ok=SendMessageW(owner,kPanelOption,id,!checked(id));
            PostMessageW(editor,saveResult,static_cast<WPARAM>(ok?SaveOutcome::optionSaved:SaveOutcome::optionFailed),0);
        }
    }
    void moved() {
        RECT windowRect{}; RECT area{};
        if (!GetWindowRect(window,&windowRect) || !gameArea(game,area)) return;
        work=area;
        int x=std::clamp<int>(windowRect.left+mainRect.left-area.left,0,travelX());
        int y=std::clamp<int>(windowRect.top+mainRect.top-area.top,0,travelY());
        if (travelX()) saved->x=MulDiv(x,10000,travelX());
        else if (!saved->placed()) saved->x=0;
        if (travelY()) saved->y=MulDiv(y,10000,travelY());
        else if (!saved->placed()) saved->y=0;
        position(area,true);
        HWND editor=window;
        auto ok=SendMessageW(owner,kOverlayMoved,static_cast<WPARAM>(saved->x),static_cast<LPARAM>(saved->y));
        PostMessageW(editor,saveResult,static_cast<WPARAM>(ok?SaveOutcome::positionSaved:SaveOutcome::positionFailed),0);
    }

    bool paint() {
        RECT r{}; if (!GetClientRect(window,&r) || IsRectEmpty(&r)) return false;
        const int w=r.right, h=r.bottom;
        HDC ref=GetDC(window);
        HDC dc=ref?frame.begin(ref,w,h):nullptr;
        if(ref) ReleaseDC(window,ref);
        if(!dc) return false;
        const COLORREF bg=highContrast?GetSysColor(COLOR_WINDOW):RGB(22,25,32);
        const COLORREF ink=highContrast?GetSysColor(COLOR_WINDOWTEXT):RGB(241,243,247);
        const COLORREF dim=highContrast?ink:RGB(190,197,209);
        const COLORREF active=highContrast?ink:RGB(110,228,164);
        const COLORREF wash=highContrast?GetSysColor(COLOR_HIGHLIGHT):RGB(53,60,74);
        fill(dc,r,bg);
        auto text=[&](RECT a,const wchar_t* t,COLORREF color,HFONT f,UINT align=DT_LEFT) {writeLabel(dc,a,t,f,color,align);};
        if(!editing) {
            int i=0;
            auto item=[&](const wchar_t* name,COLORREF marker) {
                int y=px(4+22*i++);
                disk(dc,px(8),y+px(8),px(6),marker,marker);
                text({px(22),y,r.right-px(5),y+px(22)},name,paused?dim:ink,heading);
            };
            for (const auto& t:trayTasks) if (tasks.*t.enabled) item(t.name,paused?RGB(246,186,107):active);
            if (!i) item(paused?L"已暂停":L"待机",paused?RGB(246,186,107):dim);
            else if (paused) {
                // One compact pause marker serves the whole list.
                text({r.right-px(18),px(4),r.right-px(3),px(26)},L"Ⅱ",dim,heading,DT_CENTER);
            }
            if (!status->empty()) item(status->c_str(),highContrast?ink:RGB(246,186,107));
        } else {
            auto header=[&](RECT a,const wchar_t* title,bool secondary) {
                int dy=secondary&&!inlineSettings ? 0:scroll;
                OffsetRect(&a,0,-dy);
                const int left=secondary&&inlineSettings?27:9;
                text({a.left+px(left),a.top,a.right-px(secondary&&!inlineSettings?4:25),a.top+px(headHeight)},
                     title,dim,heading);
                fill(dc,{a.left+px(6),a.top+px(headHeight)-1,a.right-px(6),a.top+px(headHeight)},wash);
            };
            const int hotId=hot ? GetDlgCtrlID(hot) : 0;
            const wchar_t* caption=positionError ? L"位置未保存" : optionError ? L"选项未保存" :
                !status->empty() ? status->c_str() :
                hotId==pauseId ? (pauseKey ? L"Ctrl+Alt+F11" : L"暂停快捷键已占用") :
                hotId==lockId ? (lockKey ? L"Ctrl+Alt+F10" : L"锁定快捷键已占用") :
                inlineSettings ? L"星结设置" : paused ? L"ok-ap · 已暂停" : L"ok-ap";
            header(mainRect,caption,inlineSettings);
            if (expanded && !inlineSettings) header(sideRect,L"星结设置",true);
            for(HWND row=GetWindow(window,GW_CHILD);row;row=GetWindow(row,GW_HWNDNEXT)) {
                if (!(GetWindowLongPtrW(row,GWL_STYLE)&WS_VISIBLE)) continue;
                RECT a{}; GetWindowRect(row,&a);MapWindowPoints(nullptr,window,reinterpret_cast<POINT*>(&a),2);
                if (a.bottom<=0 || a.top>=h) continue;
                const int id=GetDlgCtrlID(row); bool hover=hot==row, focus=GetFocus()==row;
                const auto* task=taskFor(id);
                const auto* spec=optionSpec(static_cast<OptionId>(id));
                if (hover || focus) fill(dc,a,wash);
                const COLORREF c=highContrast && (hover||focus) ? GetSysColor(COLOR_HIGHLIGHTTEXT) : ink;
                if(task || spec) {
                    const bool on=checked(id);const int cy=(a.top+a.bottom)/2;
                    disk(dc,a.left+px(5),cy-px(3),px(6),on?active:hover||focus?wash:bg,on?active:dim);
                    text({a.left+px(18),a.top,a.right-px(3),a.bottom},task?task->name:spec->label,c,normal);
                } else {
                    if(id==pauseId || id==lockId) {
                        if (!hover && !focus) fill(dc,a,highContrast?bg:RGB(43,49,60));
                    }
                    const wchar_t* cmd=id==optionsId ? expanded?L"‹":L"›" : id==closeId ? L"×" :
                                       id==lockId ? L"锁定" : paused?L"继续":L"暂停";
                    text(a,cmd,c,(id==optionsId||id==closeId)?heading:normal,DT_CENTER);
                }
            }
            if (maxScroll) {
                const int areaH=mainRect.bottom-mainRect.top;
                const int contentH=areaH+maxScroll, thumb=std::max(px(5),areaH*areaH/contentH);
                const int y=mainRect.top+scroll*(areaH-thumb)/maxScroll;
                fill(dc,{mainRect.right-px(2),y,mainRect.right,y+thumb},dim);
            }
        }
        GdiFlush();
        DIBSECTION dib{};
        if(GetObjectW(GetCurrentObject(dc,OBJ_BITMAP),sizeof(dib),&dib)!=sizeof(dib) || !dib.dsBm.bmBits) return false;
        auto* data=static_cast<std::uint32_t*>(dib.dsBm.bmBits);
        const int stride=dib.dsBm.bmWidthBytes/4;
        const int baseAlpha=highContrast?255:editing?207:146;
        for(int y=0;y<h;++y) for(int x=0;x<w;++x) {
            const float cover=std::max(cornerCoverage(x,y,mainRect,px(7)),cornerCoverage(x,y,sideRect,px(7)));
            auto& pixel=data[y*stride+x];
            if (cover<=0) {pixel=0;continue;}
            const int b=pixel&255,g=(pixel>>8)&255,red=(pixel>>16)&255;
            const int diff=std::max({std::abs(red-int(GetRValue(bg))),std::abs(g-int(GetGValue(bg))),std::abs(b-int(GetBValue(bg)))});
            const int a=static_cast<int>((baseAlpha+(255-baseAlpha)*std::min(1.f,diff/155.f))*cover+.5f);
            pixel=(static_cast<unsigned>(a)<<24)|((red*a/255)<<16)|((g*a/255)<<8)|(b*a/255);
        }
        RECT abs{};GetWindowRect(window,&abs);
        POINT dst{abs.left,abs.top},src{};SIZE size{w,h};
        BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
        return UpdateLayeredWindow(window,nullptr,&dst,&size,dc,&src,0,&blend,ULW_ALPHA)!=FALSE;
    }

    static LRESULT CALLBACK buttonProc(HWND row,UINT msg,WPARAM wp,LPARAM lp) {
        auto* self=reinterpret_cast<View*>(GetWindowLongPtrW(GetParent(row),GWLP_USERDATA));
        if(!self) return DefWindowProcW(row,msg,wp,lp);
        if(msg==WM_ERASEBKGND)return TRUE;
        if(msg==WM_PAINT){PAINTSTRUCT ps{};BeginPaint(row,&ps);EndPaint(row,&ps);return 0;}
        if(msg==WM_PRINT || msg==WM_PRINTCLIENT)return 0;
        if(msg==BM_GETCHECK)return self->checked(GetDlgCtrlID(row)) ? BST_CHECKED : BST_UNCHECKED;
        if(msg==BM_CLICK){self->activate(GetDlgCtrlID(row));return 0;}
        if(msg==WM_MOUSEMOVE && self->hot!=row) {
            self->hot=row;TRACKMOUSEEVENT t{sizeof(t),TME_LEAVE,row,0};TrackMouseEvent(&t);self->invalidate();
        }
        if(msg==WM_MOUSELEAVE && self->hot==row){self->hot=nullptr;self->invalidate();}
        if(msg==WM_SETFOCUS){self->reveal(row);self->invalidate();}
        if(msg==WM_KILLFOCUS)self->invalidate();
        if(msg==WM_GETDLGCODE) {
            auto* key=reinterpret_cast<const MSG*>(lp);
            if(key && (key->wParam==VK_ESCAPE || key->wParam==VK_RETURN || key->wParam==VK_LEFT || key->wParam==VK_RIGHT))
                return DLGC_WANTMESSAGE;
        }
        if(msg==WM_KEYDOWN) {
            const int id=GetDlgCtrlID(row);
            if(wp==VK_ESCAPE){PostMessageW(self->owner,kOverlayLock,0,0);return 0;}
            if(wp==VK_RETURN){if(!(lp&(1L<<30)))self->activate(id);return 0;}
            if(wp==VK_RIGHT && (id==kStarId || id==optionsId)&&!self->expanded){self->toggleOptions(); SetFocus(GetDlgItem(self->window,int(visibleStarOptions.front())));return 0;}
            if(wp==VK_LEFT && self->expanded){self->toggleOptions();return 0;}
        }
        return CallWindowProcW(self->standardButton,row,msg,wp,lp);
    }

    static LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
        if(msg==WM_NCCREATE) {
            auto* create=reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto* self=reinterpret_cast<View*>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if(!self) return DefWindowProcW(w,msg,wp,lp);
        switch(msg) {
            case repaint: self->dirty=false;self->paint();return 0;
            case WM_PAINT: {
                PAINTSTRUCT ps{};BeginPaint(w,&ps);EndPaint(w,&ps);return 0;
            }
            case WM_PRINT:case WM_PRINTCLIENT: {
                RECT r{};GetClientRect(w,&r);
                if(self->dirty)self->paint();
                self->frame.present(reinterpret_cast<HDC>(wp),r.right,r.bottom);
                return 0;
            }
            case WM_ERASEBKGND:return TRUE;
            case WM_MOUSEACTIVATE: if(!self->editing)return MA_NOACTIVATE;break;
            case WM_NCHITTEST: {
                if(!self->editing)return HTTRANSPARENT;
                POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};ScreenToClient(w,&p);
                if(!PtInRect(&self->mainRect,p)&&!PtInRect(&self->sideRect,p))return HTTRANSPARENT;
                if(!self->inlineSettings && PtInRect(&self->mainRect,p) &&
                   p.y>=self->mainRect.top && p.y<self->mainRect.top+self->px(headHeight)-self->scroll &&
                   p.x<self->mainRect.right-self->px(27))return HTCAPTION;
                break;
            }
            case WM_COMMAND:
                if(LOWORD(wp)==IDCANCEL){PostMessageW(self->owner,kOverlayLock,0,0);return 0;}
                if(lp && reinterpret_cast<HWND>(lp)==GetDlgItem(w,LOWORD(wp)) && HIWORD(wp)==BN_CLICKED)self->activate(LOWORD(wp));
                return 0;
            case WM_CLOSE:PostMessageW(self->owner,kOverlayClose,0,0);return 0;
            case WM_MOUSEWHEEL:self->setScroll(self->scroll-MulDiv(GET_WHEEL_DELTA_WPARAM(wp),self->px(rowHeight*2),WHEEL_DELTA));return 0;
            case WM_VSCROLL:
                if(LOWORD(wp)==SB_BOTTOM)self->setScroll(self->maxScroll);
                if(LOWORD(wp)==SB_TOP)self->setScroll(0);
                return 0;
            case WM_ENTERSIZEMOVE:self->dragging=true;return 0;
            case WM_MOVING: {
                auto& moved=*reinterpret_cast<RECT*>(lp);
                const RECT& area=self->work;
                const LONG x=std::clamp<LONG>(moved.left,area.left,std::max(area.left,area.right-(moved.right-moved.left)));
                const LONG y=std::clamp<LONG>(moved.top,area.top,std::max(area.top,area.bottom-(moved.bottom-moved.top)));
                OffsetRect(&moved,x-moved.left,y-moved.top);
                return TRUE;
            }
            case WM_EXITSIZEMOVE:
                if(self->dragging){self->dragging=false;self->moved();}
                return 0;
            case WM_DPICHANGED:PostMessageW(w,reflow,HIWORD(wp),0);return 0;
            case reflow:{
                self->setFonts(static_cast<UINT>(wp));RECT r{};
                if(gameArea(self->game,r))self->position(r,true);
                return 0;
            }
            case WM_SETTINGCHANGE:case WM_THEMECHANGED:
                self->highContrast=menu::palette().highContrast;self->invalidate();return 0;
            case saveResult:
                switch(static_cast<SaveOutcome>(wp)) {
                    case SaveOutcome::optionFailed:self->optionError=true;break;
                    case SaveOutcome::optionSaved:self->optionError=false;break;
                    case SaveOutcome::positionFailed:self->positionError=true;break;
                    case SaveOutcome::positionSaved:self->positionError=false;break;
                }
                self->invalidate();return 0;
            case WM_NCDESTROY:
                self->window=nullptr;
                SetWindowLongPtrW(w,GWLP_USERDATA,0);
                break;
        }
        return DefWindowProcW(w,msg,wp,lp);
    }
};

GameOverlay::GameOverlay()=default;
GameOverlay::~GameOverlay()=default;
void GameOverlay::hide(){view_.reset();}
bool GameOverlay::owns(HWND w)const{return w && view_ && GetAncestor(w,GA_ROOT)==view_->window;}
HWND GameOverlay::editorWindow()const{return view_&&view_->editing?view_->window:nullptr;}
void GameOverlay::setStatus(const wchar_t* title) {
    const wchar_t* value=title ? std::wcsstr(title,L" · ") : nullptr;
    value=value ? value+3 : L"";
    if (!std::wcscmp(value,L"已连接") || !std::wcscmp(value,L"等待游戏") || std::wcsstr(value,L"编辑") ||
        std::wcsstr(value,L"已暂停")) value=L"";
    else if (std::wcsstr(value,L"16:9")) value=L"需 16:9 画面";
    else if (std::wcsstr(value,L"管理员")) value=L"需管理员权限";
    if (status_==value) return;
    status_=value;
    if (view_ && view_->window) {
        view_->setNames();
        if (!view_->editing && !IsRectEmpty(&view_->work)) view_->position(view_->work,true);
        else view_->invalidate();
    }
}
void GameOverlay::setPosition(OverlayPosition position) {
    if(position_.x==position.x && position_.y==position.y)return;
    position_=position;
    if(view_ && view_->window && !view_->dragging) {
        RECT r{};if(gameArea(view_->game,r))view_->position(r,true);
    }
}

bool GameOverlay::show(HWND owner, HWND game, bool editing, const TaskSwitches& tasks,const StarOptions& options,
                       bool paused,bool lockKeyAvailable,bool pauseKeyAvailable) {
    RECT area{};
    if(!owner || !gameArea(game,area)){hide();return false;}
    bool fresh=!view_||!view_->window||view_->owner!=owner||view_->game!=game||view_->editing!=editing;
    if(fresh) {
        hide();view_.reset(new(std::nothrow)View{});
        if(!view_)return false;
        view_->owner=owner;view_->game=game;view_->editing=editing;view_->saved=&position_;view_->status=&status_;
    }
    update(tasks,options,paused,lockKeyAvailable,pauseKeyAvailable);
    if(fresh && !view_->create(area)){hide();return false;}
    if(!fresh && !view_->dragging)view_->position(area);
    return true;
}
void GameOverlay::update(const TaskSwitches& tasks,const StarOptions& options,bool paused,bool lockKeyAvailable,bool pauseKeyAvailable) {
    if(!view_)return;
    auto& v=*view_;
    bool changed=v.paused!=paused || v.lockKey!=lockKeyAvailable || v.pauseKey!=pauseKeyAvailable;
    for(const auto& t:trayTasks)changed|=(v.tasks.*t.enabled)!=(tasks.*t.enabled);
    for(auto id:visibleStarOptions)changed|=v.options.get(id)!=options.get(id);
    const bool countChanged=v.selected()!=([&]{int n=0;for(const auto& t:trayTasks)n+=tasks.*t.enabled;return n;})();
    v.tasks=tasks;v.options=options;v.paused=paused;v.lockKey=lockKeyAvailable;v.pauseKey=pauseKeyAvailable;
    if(!changed || !v.window)return;
    v.setNames();
    if(countChanged && !v.editing && !IsRectEmpty(&v.work))v.position(v.work,true);
    else v.invalidate();
}
} // namespace lite
