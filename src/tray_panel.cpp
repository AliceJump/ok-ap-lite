#include "tray_panel.h"
#include "menu_surface.h"
#include "menu_motion.h"
#include "menu_outside.h"
#include "menu_tip.h"

#include <algorithm>
#include <cwchar>
#include <iterator>
#include <windowsx.h>

namespace lite {
namespace {

constexpr wchar_t rootClass[] = L"OkApTaskFlyout", sideClass[] = L"OkApTaskOptions";
constexpr int dialogRow = 201, starRow = 202, pinRow = 104, exitRow = 105;
constexpr int taskRows = static_cast<int>(std::size(trayTasks));
constexpr int commandRows[]{kPanelOverlayId, kPanelPauseId, pinRow, exitRow};
constexpr UINT closeInactive = WM_APP + 80, closeAfterLeave = 1, switchAfterHover = 2;
constexpr UINT_PTR settleFocus = 3;
constexpr UINT_PTR hoverHelpDelay = 4, hoverHelpExpiry = 5;
constexpr UINT helpDelayMs = 450, helpDurationMs = 30000;
constexpr int inset = 4, menuWidth = 180, checkHitWidth = 24;

struct Popup {
    HWND hwnd{};
    HFONT font{};
    bool material{};
    int scroll{}, viewportHeight{};
    menu::Motion motion;
    menu::FrameBuffer frame;
};
Popup root, side;
menu::OutsideClicks outside;
menu::HoverTip help;
HWND helpRow{};
ULONGLONG helpDue{};
RECT trayIcon{};
DWORD observeSince{};
UINT_PTR watchSession{};
bool observing{};
HWND host{}, hot{}, pressedCheck{};
WNDPROC originalButton{};
menu::Palette palette{};
StarOptions options{};
POINT rootAnchor{};
bool pendingHover{};
TaskSwitches switches{};
PanelCommands commands{};
bool pinned{}, extended{}, keyboard{}, quickClick{}, touchRows{};
wchar_t status[80]{}, feedback[56]{};

int px(HWND w, int dips) { return MulDiv(dips, GetDpiForWindow(w), 96); }
const TaskEntry* taskForRow(int id) {
    const int index = id - dialogRow;
    return index >= 0 && index < taskRows ? &trayTasks[index] : nullptr;
}
int rowHeight() { return touchRows ? 40 : 26; }

bool checked(int id) {
    if (const auto* task = taskForRow(id)) return switches.*task->enabled;
    if (id == kPanelOverlayId) return commands.overlayEnabled;
    if (id == kPanelPauseId) return commands.paused;
    if (id == pinRow) return pinned;
    return id != exitRow && options.get(static_cast<OptionId>(id));
}

int count(const Popup& pane) {
    if (&pane == &root) return taskRows + (extended ? static_cast<int>(std::size(commandRows)) : 0);
    return static_cast<int>(visibleStarOptions.size());
}

int idAt(const Popup& pane, int index) {
    if (&pane == &root) {
        if (index < taskRows) return dialogRow + index;
        return commandRows[index - taskRows];
    }
    return static_cast<int>(visibleStarOptions[index]);
}

const wchar_t* rowText(int id) {
    if (const auto* task = taskForRow(id)) return task->name;
    if (id == kPanelOverlayId) {
        if (!commands.overlayEnabled) return L"打开游戏浮层";
        return commands.overlayEditing ? L"关闭游戏浮层" : L"解锁游戏浮层";
    }
    if (id == kPanelPauseId) return commands.paused ? L"继续全部任务" : L"暂停全部任务";
    if (id == pinRow) return L"固定面板";
    if (id == exitRow) return L"退出 ok-ap";
    return optionSpec(static_cast<OptionId>(id))->label;
}

const wchar_t* commandHelp(const wchar_t* description, bool shortcutAvailable, const wchar_t* shortcut) {
    static wchar_t helpText[120];
    std::swprintf(helpText,std::size(helpText),L"%ls%ls",description,
                  shortcutAvailable ? shortcut : L"快捷键不可用，可直接使用此菜单。");
    return helpText;
}

const wchar_t* rowHelp(int id) {
    if (const auto* task = taskForRow(id)) return task->description;
    if (id == kPanelOverlayId) {
        const wchar_t* description = L"在游戏内打开半透明状态条，选择任务或调整设置。";
        if (commands.overlayEnabled) description = commands.overlayEditing
            ? L"关闭状态条并记住此选择。"
            : L"解锁后可以拖动状态条、选择任务或调整设置。";
        return commandHelp(description,commands.lockKeyAvailable,L"Ctrl+Alt+F10 可锁定或解锁。");
    }
    if (id == kPanelPauseId) return commandHelp(commands.paused ? L"恢复当前已开启任务的自动操作。"
        : L"暂停所有任务的自动操作，保留每项任务的开关设置。",commands.pauseKeyAvailable,L"快捷键 Ctrl+Alt+F11。");
    if (id == pinRow) return L"固定后，切到其他窗口时面板也会保持显示。再点一次可取消固定。";
    if (id == exitRow) return L"退出托盘助手，停止所有正在运行的任务。";
    const auto* spec = optionSpec(static_cast<OptionId>(id));
    return spec && spec->visibleInMenu() ? spec->description : nullptr;
}

void cancelHelp() {
    if (helpRow && root.hwnd) {
        KillTimer(root.hwnd,hoverHelpDelay);
        KillTimer(root.hwnd,hoverHelpExpiry);
    }
    helpRow = nullptr;
    helpDue = 0;
    help.hide();
}

void scheduleHelp(HWND row) {
    if (row == helpRow) return;
    cancelHelp();
    if (!root.hwnd || !rowHelp(GetDlgCtrlID(row))) return;
    helpRow = row;
    helpDue = GetTickCount64() + helpDelayMs;
    if (!SetTimer(root.hwnd,hoverHelpDelay,helpDelayMs,nullptr)) cancelHelp();
}

void showHelp() {
    if (!help.show(helpRow,root.hwnd,side.hwnd,rowHelp(GetDlgCtrlID(helpRow)),palette)) {
        cancelHelp();
        return;
    }
    helpDue = GetTickCount64() + helpDurationMs;
    if (!SetTimer(root.hwnd,hoverHelpExpiry,helpDurationMs,nullptr)) cancelHelp();
}

void tickHelp(UINT_PTR which) {
    if (!helpRow || hot != helpRow || !IsWindowVisible(helpRow) || keyboard) {
        cancelHelp();
        return;
    }
    // A queued timer for an earlier row can arrive after KillTimer.
    if ((which == hoverHelpExpiry) != bool(help.window())) return;
    const auto now = GetTickCount64();
    if (now < helpDue) {
        if (!SetTimer(root.hwnd,which,static_cast<UINT>(helpDue-now),nullptr)) cancelHelp();
        return;
    }
    KillTimer(root.hwnd,which);
    if (which == hoverHelpExpiry) cancelHelp();
    else showHelp();
}

// The usual popup contains only task rows. Status text takes space when
// action is needed; the pinned popup gains a small grip for dragging.
const wchar_t* note(const Popup& pane) {
    if (&pane == &root) return status;
    if (*feedback) return feedback;
    return !options.green && !options.yellow && !options.red
        ? L"全关时检测全部颜色" : L"";
}

int rowTop(const Popup& pane, int i) {
    const bool primary = &pane == &root;
    return inset + (primary && pinned ? 10 : 0) + i * rowHeight() + (primary && i >= taskRows && extended ? 7 : 0);
}

int height(const Popup& pane) {
    return rowTop(pane, count(pane) - 1) + rowHeight() + inset + (*note(pane) ? 22 : 0);
}

void invalidate(HWND hwnd) {
    if (!hwnd) return;
    HWND surface = (hwnd == root.hwnd || hwnd == side.hwnd) ? hwnd : GetParent(hwnd);
    if (surface) RedrawWindow(surface, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_NOCHILDREN);
}

bool inMenu(HWND window) {
    if (!window) return false;
    const HWND top = GetAncestor(window, GA_ROOT);
    return top && (top == root.hwnd || top == side.hwnd);
}

void syncMenuWatch() {
    const bool needed = !pinned && root.hwnd && IsWindowVisible(root.hwnd);
    const bool changed = needed != observing;
    if (changed) {
        observing = needed;
        ++watchSession;
        observeSince = GetTickCount();
    }
    if (needed) outside.watch(root.hwnd, side.hwnd, &trayIcon);
    else if (changed) {
        outside.stop();
        if (root.hwnd) KillTimer(root.hwnd, settleFocus);
    }
    if (changed) SendMessageW(host,kPanelTrackingChanged,0,0);
}

void checkAfterFocusTransfer() {
    if (observing) PostMessageW(root.hwnd,closeInactive,watchSession,0);
}

void dismissUnpinned() {
    if (!observing || pinned) return;
    // The shell can deliver its select *after* the menu loses focus.
    SendMessageW(host,kPanelDeactivating,outside.recentTrayPress(GetTickCount()),0);
    hideTrayPanel();
}

void createFont(Popup& pane) {
    LOGFONTW info{};
    info.lfHeight = -px(pane.hwnd, 12);
    info.lfQuality = CLEARTYPE_QUALITY;
    info.lfCharSet = DEFAULT_CHARSET;
    lstrcpynW(info.lfFaceName, L"Microsoft YaHei UI", LF_FACESIZE);
    HFONT font = CreateFontIndirectW(&info);
    for (int i = 0; i < count(pane); ++i) {
        SendDlgItemMessageW(pane.hwnd, idAt(pane,i), WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
    }
    if (pane.font) DeleteObject(pane.font);
    pane.font = font;
}

void layout(Popup& pane) {
    RECT client{};
    // Only a real work-area constraint should add a scrollbar.
    const int content = px(pane.hwnd,height(pane));
    if (content > pane.viewportHeight) {
        SCROLLINFO info{};
        info.cbSize = sizeof(info);
        info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        info.nMax = content - 1;
        info.nPage = static_cast<UINT>(pane.viewportHeight);
        info.nPos = pane.scroll;
        SetScrollInfo(pane.hwnd, SB_VERT, &info, TRUE);
        pane.scroll = GetScrollPos(pane.hwnd, SB_VERT);
    } else {
        pane.scroll = 0;
        if (GetWindowLongPtrW(pane.hwnd,GWL_STYLE) & WS_VSCROLL) ShowScrollBar(pane.hwnd,SB_VERT,FALSE);
    }
    GetClientRect(pane.hwnd, &client);
    const int pad = px(pane.hwnd,inset);
    for (int i = 0; i < count(pane); ++i) {
        MoveWindow(GetDlgItem(pane.hwnd,idAt(pane,i)),pad,px(pane.hwnd,rowTop(pane,i)) - pane.scroll,
                   std::max<int>(1,client.right - 2*pad),px(pane.hwnd,rowHeight()),FALSE);
    }
    if (!pane.material) {
        RECT outer{};
        GetWindowRect(pane.hwnd, &outer);
        HRGN region = CreateRoundRectRgn(0,0,outer.right-outer.left+1,outer.bottom-outer.top+1,
                                          px(pane.hwnd,16),px(pane.hwnd,16));
        if (region && !SetWindowRgn(pane.hwnd,region,TRUE)) DeleteObject(region);
    }
    invalidate(pane.hwnd);
}

void setMaterial(Popup& pane) {
    const bool previous = pane.material;
    pane.material = menu::applyMaterial(pane.hwnd, palette);
    if (pane.material && !previous) SetWindowRgn(pane.hwnd, nullptr, TRUE);
}

void place(Popup& pane, bool holdPosition = false) {
    if (help.window()) cancelHelp();
    pane.motion.finish(pane.hwnd);
    POINT anchor = rootAnchor;
    RECT parent{};
    if (&pane == &side) {
        parent = root.motion.destination(root.hwnd);
        anchor = {parent.right - 1, parent.top + px(root.hwnd,rowTop(root,1)) - root.scroll};
    } else if (holdPosition) {
        GetWindowRect(pane.hwnd, &parent);
        anchor = {parent.left,parent.top};
    }
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (!GetMonitorInfoW(MonitorFromPoint(anchor,MONITOR_DEFAULTTONEAREST),&monitor)) return;
    const RECT work = monitor.rcWork;
    const int width = std::min<int>(px(pane.hwnd,menuWidth),work.right-work.left);
    const int h = std::min<int>(px(pane.hwnd,height(pane)),work.bottom-work.top);
    pane.viewportHeight = h;
    int x = anchor.x, y = anchor.y;
    if (&pane == &side) {
        x = parent.right;
        if (x + width > work.right) x = parent.left - width;
    } else if (!holdPosition) {
        x -= width / 2;
        y -= h + px(pane.hwnd,8);
        if (y < work.top) y = anchor.y + px(pane.hwnd,8);
    }
    SetWindowPos(pane.hwnd,HWND_TOPMOST,std::clamp<LONG>(x,work.left,work.right-width),
                 std::clamp<LONG>(y,work.top,work.bottom-h),width,h,SWP_NOACTIVATE);
    layout(pane);
}

void scrollTo(Popup& pane, int y) {
    cancelHelp();
    pane.scroll = std::max(0,y);
    layout(pane);
    if (&pane == &root && side.hwnd) place(side);
}

void revealRow(HWND button) {
    const HWND parent = GetParent(button);
    RECT r{};
    GetWindowRect(button,&r);
    MapWindowPoints(nullptr,parent,reinterpret_cast<POINT*>(&r),2);
    Popup& pane = parent==root.hwnd ? root : side;
    if (pane.viewportHeight >= px(parent,height(pane))) return;
    if (r.top < 0) scrollTo(pane,pane.scroll+r.top);
    else if (r.bottom > pane.viewportHeight) scrollTo(pane,pane.scroll+r.bottom-pane.viewportHeight);
}

void stopLeaveTimer() { if (root.hwnd) KillTimer(root.hwnd,closeAfterLeave); }
void stopHoverTimer() {
    if (pendingHover && root.hwnd) KillTimer(root.hwnd,switchAfterHover);
    pendingHover = false;
}
void armLeaveTimer() {
    if (root.hwnd && side.hwnd && !keyboard) SetTimer(root.hwnd,closeAfterLeave,200,nullptr);
}

void closeSide(bool returnFocus = false) {
    stopHoverTimer();
    stopLeaveTimer();
    if (!side.hwnd) return;
    if (helpRow && GetParent(helpRow)==side.hwnd) cancelHelp();
    DestroyWindow(side.hwnd);
    if (returnFocus && root.hwnd) {
        SetForegroundWindow(root.hwnd);
        SetFocus(GetDlgItem(root.hwnd,starRow));
    }
}

bool createPane(Popup& pane, POINT anchor);
void openSide(bool focus) {
    if (!root.hwnd) return;
    stopHoverTimer();
    stopLeaveTimer();
    if (!side.hwnd) {
        *feedback = 0;
        RECT parent = root.motion.destination(root.hwnd);
        if (!createPane(side,{parent.left,parent.top})) return;
        invalidate(GetDlgItem(root.hwnd,starRow));
    }
    if (focus) {
        SetForegroundWindow(side.hwnd);
        SetFocus(GetDlgItem(side.hwnd,static_cast<int>(visibleStarOptions.front())));
    }
}

bool touchMessage() {
    return (static_cast<ULONG_PTR>(GetMessageExtraInfo()) & 0xffffff00U) == 0xff515700U;
}

void navigate(HWND w, WPARAM key) {
    Popup& pane = GetParent(w) == root.hwnd ? root : side;
    const int n = count(pane);
    int i = 0;
    while (i < n && idAt(pane,i) != GetDlgCtrlID(w)) ++i;
    if (key == VK_HOME) i = 0;
    else if (key == VK_END) i = n - 1;
    else i = (i + (key == VK_UP ? -1 : 1) + n) % n;
    SetFocus(GetDlgItem(pane.hwnd,idAt(pane,i)));
}

LRESULT CALLBACK buttonProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    const int id = GetDlgCtrlID(w);
    // Real BUTTONs supply input, focus and accessibility. The popup publishes
    // their visuals together. In particular never let BUTTON erase a row with
    // COLOR_BTNFACE between two animated frames.
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        BeginPaint(w,&ps);
        EndPaint(w,&ps);
        return 0;
    }
    if (msg == WM_PRINT || msg == WM_PRINTCLIENT) return 0;
    if (msg==BM_CLICK || msg==WM_LBUTTONDOWN || msg==WM_RBUTTONDOWN || msg==WM_MBUTTONDOWN ||
        msg==WM_XBUTTONDOWN || msg==WM_KEYDOWN || msg==WM_SYSKEYDOWN || msg==WM_MOUSEWHEEL) cancelHelp();
    if (msg==BM_CLICK) {
        SendMessageW(GetParent(w),WM_COMMAND,MAKEWPARAM(id,BN_CLICKED),reinterpret_cast<LPARAM>(w));
        return 0;
    } else if (msg == WM_MOUSEMOVE && !touchMessage()) {
        const bool entered = keyboard || hot != w;
        keyboard = false;
        if (hot != w) {
            invalidate(hot);
            hot = w;
            invalidate(w);
            TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,w,0};
            TrackMouseEvent(&track);
        }
        if (id==starRow && GET_X_LPARAM(lp)>=px(w,checkHitWidth)) {
            stopLeaveTimer();
            if (!side.hwnd && root.motion.active()) {
                if (!pendingHover) {
                    pendingHover = true;
                    if (!SetTimer(root.hwnd,switchAfterHover,90,nullptr)) openSide(false);
                }
            } else {
                stopHoverTimer();
                if (!side.hwnd) openSide(false);
            }
        } else {
            stopHoverTimer();
            if (GetParent(w)==side.hwnd) stopLeaveTimer();
            else armLeaveTimer();
        }
        if (entered) scheduleHelp(w);
    } else if (msg == WM_MOUSELEAVE || msg == WM_NCDESTROY) {
        if (helpRow == w) cancelHelp();
        if (hot == w) hot = nullptr;
        if (msg == WM_MOUSELEAVE) { invalidate(w); armLeaveTimer(); }
        if (msg == WM_NCDESTROY && pressedCheck == w) pressedCheck = nullptr;
    } else if (msg == WM_LBUTTONDOWN) {
        pressedCheck = id==starRow && GET_X_LPARAM(lp)<px(w,checkHitWidth) ? w : nullptr;
    } else if (msg == WM_LBUTTONUP) {
        quickClick = pressedCheck==w && GET_X_LPARAM(lp)<px(w,checkHitWidth);
        pressedCheck = nullptr;
        const auto result = CallWindowProcW(originalButton,w,msg,wp,lp);
        quickClick = false;
        return result;
    } else if (msg == WM_GETDLGCODE) {
        auto* key = reinterpret_cast<const MSG*>(lp);
        if (key && key->message==WM_KEYDOWN && ((key->wParam>=VK_LEFT && key->wParam<=VK_DOWN) ||
            key->wParam==VK_HOME || key->wParam==VK_END || key->wParam==VK_ESCAPE ||
            key->wParam==VK_RETURN || key->wParam==VK_SPACE)) return DLGC_WANTMESSAGE;
    } else if (msg == WM_KEYDOWN) {
        keyboard = true;
        stopLeaveTimer();
        if (wp==VK_UP || wp==VK_DOWN || wp==VK_HOME || wp==VK_END) { navigate(w,wp); return 0; }
        if (wp==VK_RIGHT && id==starRow) { openSide(true); return 0; }
        if (wp==VK_LEFT || wp==VK_ESCAPE) {
            if (side.hwnd) closeSide(true);
            else if (wp==VK_ESCAPE) hideTrayPanel();
            return 0;
        }
        if (const auto* task = taskForRow(id); wp==VK_SPACE && task) {
            if (!(lp & (1L<<30))) SendMessageW(host,kPanelToggle,task->id,0);
            return 0;
        }
        if (wp==VK_RETURN) {
            if (!(lp & (1L<<30))) SendMessageW(w,BM_CLICK,0,0);
            return 0;
        }
    } else if (msg == WM_SETCURSOR) {
        SetCursor(LoadCursorW(nullptr,IDC_HAND));
        return TRUE;
    } else if (msg == WM_SETFOCUS) {
        revealRow(w);
        invalidate(w);
    } else if (msg == WM_KILLFOCUS) {
        invalidate(w);
    } else if (msg == BM_GETCHECK) {
        return checked(id) ? BST_CHECKED : BST_UNCHECKED;
    }
    return CallWindowProcW(originalButton,w,msg,wp,lp);
}

bool addRow(HWND parent, int id) {
    auto b = CreateWindowExW(0,L"BUTTON",rowText(id),WS_VISIBLE|WS_CHILD|WS_TABSTOP|BS_OWNERDRAW,0,0,0,0,
                             parent,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
    if (!b) return false;
    originalButton = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(b,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(buttonProc)));
    return true;
}

void paintExtras(Popup& pane, HDC dc, bool printing) {
    RECT r{};
    GetClientRect(pane.hwnd,&r);
    const bool material = pane.material && !printing;
    const float opacity = printing ? 1.0f : pane.motion.opacity();
    if (&pane==&root && extended) {
        const int y = px(pane.hwnd,rowTop(pane,taskRows)-4) - pane.scroll;
        RECT line{px(pane.hwnd,10),y,r.right-px(pane.hwnd,10),y+1};
        menu::paintRule(dc,line,palette,material,opacity);
    }
    if (&pane == &root && pinned) {
        const int y = px(pane.hwnd,6)-pane.scroll;
        RECT grip{r.right/2-px(pane.hwnd,9),y,r.right/2+px(pane.hwnd,9),y+px(pane.hwnd,2)};
        menu::paintRule(dc,grip,palette,material,opacity);
    }
    if (*note(pane)) {
        r.left=px(pane.hwnd,inset); r.right-=r.left;
        r.top=px(pane.hwnd,height(pane)-inset-22)-pane.scroll;
        r.bottom=r.top+px(pane.hwnd,22);
        DRAWITEMSTRUCT item{};
        item.hwndItem=pane.hwnd;
        item.hDC=dc;
        item.rcItem=r;
        item.itemState=ODS_DISABLED;
        menu::drawMenuRow(item,palette,material,note(pane),false,false,false,false,pane.font,opacity);
    }
}

void paintFrame(Popup& pane, HDC target, bool printing) {
    RECT client{};
    if (!GetClientRect(pane.hwnd,&client) || client.right <= 0 || client.bottom <= 0) return;
    const HDC frame = pane.frame.begin(target,client.right,client.bottom);
    const HDC dc = frame ? frame : target;
    const float opacity = printing ? 1.0f : pane.motion.opacity();
    menu::paintSurface(pane.hwnd,dc,palette,pane.material,printing,opacity);
    paintExtras(pane,dc,printing);
    const int pad = px(pane.hwnd,inset), h = px(pane.hwnd,rowHeight());
    HWND focused = GetFocus();
    for (int i=0;i<count(pane);++i) {
        const int y = px(pane.hwnd,rowTop(pane,i)) - pane.scroll;
        if (y+h<=0 || y>=client.bottom) continue;
        const int id = idAt(pane,i);
        HWND row = GetDlgItem(pane.hwnd,id);
        if (!row) continue;
        DRAWITEMSTRUCT item{};
        item.CtlType = ODT_BUTTON;
        item.CtlID = static_cast<UINT>(id);
        item.hwndItem = row;
        item.hDC = dc;
        item.rcItem = {pad,y,client.right-pad,y+h};
        const bool selected = hot==row || (SendMessageW(row,BM_GETSTATE,0,0) & BST_PUSHED) ||
                              (id==starRow && side.hwnd);
        menu::drawMenuRow(item,palette,pane.material && !printing,rowText(id),checked(id),id==starRow,selected,
                          keyboard && focused==row,pane.font,opacity);
    }
    if (frame) pane.frame.present(target,client.right,client.bottom);
}

void choose(HWND w, int id) {
    if (const auto* task = taskForRow(id)) {
        if (id!=starRow || quickClick) {
            if (id!=starRow) closeSide();
            SendMessageW(host,kPanelToggle,task->id,0);
        } else openSide(true);
    } else if (id==kPanelOverlayId || id==kPanelPauseId) {
        closeSide();
        SendMessageW(host,id==kPanelOverlayId ? kPanelOverlay : kPanelPause,0,0);
    } else if (id==pinRow) {
        SendMessageW(host,kPanelPin,0,0);
    } else if (id==exitRow) {
        PostMessageW(host,kPanelExit,0,0);
    } else if (w == side.hwnd) {
        for (auto option : visibleStarOptions) {
            if (static_cast<int>(option)!=id) continue;
            const bool accepted = SendMessageW(host,kPanelOption,id,!checked(id))!=0;
            const bool hadNote = *note(side)!=0;
            lstrcpynW(feedback,accepted ? L"" : L"设置保存失败",static_cast<int>(std::size(feedback)));
            if (side.hwnd && hadNote!=(*note(side)!=0)) place(side);
            else invalidate(side.hwnd);
            break;
        }
    }
}

LRESULT CALLBACK panelProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg==WM_NCCREATE) {
        auto* pane = static_cast<Popup*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        pane->hwnd = w;
        SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(pane));
    }
    auto* pane = reinterpret_cast<Popup*>(GetWindowLongPtrW(w,GWLP_USERDATA));
    if (!pane) return DefWindowProcW(w,msg,wp,lp);
    const bool primary = pane==&root;
    switch (msg) {
        case WM_CREATE:
            for (int i=0;i<count(*pane);++i) if (!addRow(w,idAt(*pane,i))) return -1;
            return 0;
        case WM_ERASEBKGND: return TRUE;
        case WM_PRINT:
        case WM_PRINTCLIENT:
            paintFrame(*pane,reinterpret_cast<HDC>(wp),true);
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(w,&ps);
            paintFrame(*pane,dc,false);
            EndPaint(w,&ps);
            return 0;
        }
        case WM_DRAWITEM:
            invalidate(w);
            return TRUE;
        case WM_COMMAND: {
            const int id = LOWORD(wp);
            if (id==IDCANCEL) { SendMessageW(w,WM_CLOSE,0,0); return 0; }
            if (HIWORD(wp)==BN_CLICKED && lp && reinterpret_cast<HWND>(lp)==GetDlgItem(w,id)) choose(w,id);
            return 0;
        }
        case WM_MOUSEMOVE:
            if (primary) armLeaveTimer(); else stopLeaveTimer();
            break;
        case WM_TIMER:
            if (primary && (wp==hoverHelpDelay || wp==hoverHelpExpiry)) { tickHelp(wp); return 0; }
            if (wp==menu::kMotionTimer) { pane->motion.tick(w); return 0; }
            if (primary && wp==settleFocus) {
                KillTimer(w,settleFocus);
                if (observing && !inMenu(GetForegroundWindow())) dismissUnpinned();
                return 0;
            }
            if (wp==switchAfterHover && primary) {
                const bool wanted = pendingHover;
                stopHoverTimer();
                if (wanted && !keyboard && hot==GetDlgItem(w,starRow))
                    openSide(false);
                return 0;
            }
            if (wp==closeAfterLeave && primary) {
                stopLeaveTimer();
                POINT cursor{};
                RECT owner{}, child{};
                if (!side.hwnd || !GetCursorPos(&cursor)) return 0;
                GetWindowRect(GetDlgItem(w,starRow),&owner);
                GetWindowRect(side.hwnd,&child);
                if (!PtInRect(&owner,cursor) && !PtInRect(&child,cursor)) closeSide();
            }
            return 0;
        case WM_VSCROLL: {
            SCROLLINFO si{}; si.cbSize=sizeof(si); si.fMask=SIF_ALL;
            GetScrollInfo(w,SB_VERT,&si);
            int y=pane->scroll;
            switch (LOWORD(wp)) {
                case SB_LINEUP: y-=px(w,rowHeight()); break;
                case SB_LINEDOWN: y+=px(w,rowHeight()); break;
                case SB_PAGEUP: y-=static_cast<int>(si.nPage); break;
                case SB_PAGEDOWN: y+=static_cast<int>(si.nPage); break;
                case SB_THUMBPOSITION: case SB_THUMBTRACK: y=si.nTrackPos; break;
                case SB_TOP: y=0; break;
                case SB_BOTTOM: y=si.nMax; break;
                default: return 0;
            }
            scrollTo(*pane,y);
            return 0;
        }
        case WM_MOUSEWHEEL:
            scrollTo(*pane,pane->scroll-MulDiv(GET_WHEEL_DELTA_WPARAM(wp),px(w,rowHeight()),WHEEL_DELTA));
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp)==WA_INACTIVE && !inMenu(reinterpret_cast<HWND>(lp))) {
                cancelHelp();
                checkAfterFocusTransfer();
            }
            break;
        case WM_ACTIVATEAPP:
            if (!wp && primary) checkAfterFocusTransfer();
            break;
        case WM_CANCELMODE:
            // Cancel active menu tracking, e.g. an external modal operation.
            cancelHelp();
            checkAfterFocusTransfer();
            break;
        case menu::kOutsidePress:
            if (primary && observing && outside.current(lp)) dismissUnpinned();
            return 0;
        case closeInactive:
            if (primary && observing && wp==watchSession) {
                HWND foreground = GetForegroundWindow();
                if (foreground && !inMenu(foreground)) dismissUnpinned();
                // Across input queues WA_INACTIVE can precede the foreground change.
                // Check once after the handoff instead of relying on this snapshot.
                else SetTimer(w,settleFocus,75,nullptr);
            }
            return 0;
        case WM_CLOSE:
            if (primary) hideTrayPanel(); else closeSide(true);
            return 0;
        case WM_NCHITTEST:
            if (pinned && primary) {
                POINT point{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
                ScreenToClient(w,&point);
                if (point.y<=px(w,12)) return HTCAPTION;
            }
            break;
        case WM_ENTERSIZEMOVE:
            cancelHelp();
            pane->motion.finish(w);
            if (primary) closeSide();
            break;
        case WM_DPICHANGED: {
            cancelHelp();
            pane->motion.finish(w);
            if (primary) closeSide();
            RECT rect=*reinterpret_cast<const RECT*>(lp);
            SetWindowPos(w,nullptr,rect.left,rect.top,rect.right-rect.left,rect.bottom-rect.top,SWP_NOACTIVATE|SWP_NOZORDER);
            createFont(*pane);
            place(*pane,true);
            return 0;
        }
        case WM_SETTINGCHANGE: case WM_THEMECHANGED: case WM_DWMCOMPOSITIONCHANGED:
            if (primary) {
                cancelHelp();
                palette = menu::palette();
                setMaterial(root);
                layout(root);
                if (side.hwnd) { setMaterial(side); layout(side); }
            }
            return 0;
        case WM_NCDESTROY:
            if (primary || (helpRow && GetParent(helpRow)==w)) cancelHelp();
            pane->motion.cancel(w);
            if (pane->font) DeleteObject(pane->font);
            *pane = {};
            syncMenuWatch();
            if (!primary && root.hwnd) invalidate(GetDlgItem(root.hwnd,starRow));
            break;
    }
    return DefWindowProcW(w,msg,wp,lp);
}

bool createPane(Popup& pane, POINT point) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = panelProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr,IDC_ARROW);
    wc.lpszClassName = &pane==&root ? rootClass : sideClass;
    if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
    const DWORD extendedStyle = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_CONTROLPARENT;
    const HWND owner = &pane==&root ? host : root.hwnd;
    if (!CreateWindowExW(extendedStyle,wc.lpszClassName,&pane==&root ? L"ok-ap" : rowText(starRow),
                         WS_POPUP,point.x,point.y,1,1,owner,nullptr,wc.hInstance,&pane)) return false;
    // Showing an empty DWM window and filling each child afterwards exposes
    // the bare backdrop. Keep this HWND cloaked through its first full frame.
    const bool cloaked = menu::cloak(pane.hwnd,true);
    createFont(pane);
    setMaterial(pane);
    place(pane);
    RECT final = pane.motion.destination(pane.hwnd);
    const bool primary = &pane == &root;
    POINT origin{};
    if (primary) origin.y = final.top + (final.bottom-final.top)/2 < rootAnchor.y ? 8 : -8;
    else origin.x = final.left >= root.motion.destination(root.hwnd).right ? -8 : 8;
    pane.motion.prepare(pane.hwnd,origin,palette.highContrast);
    SetWindowPos(pane.hwnd,nullptr,0,0,0,0,SWP_SHOWWINDOW|SWP_NOACTIVATE|SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER);
    RedrawWindow(pane.hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW|RDW_NOERASE|RDW_NOCHILDREN);
    if (cloaked) {
        menu::flushComposition();
        menu::cloak(pane.hwnd,false);
    }
    pane.motion.start(pane.hwnd);
    syncMenuWatch();
    return true;
}
} // namespace

HWND trayPanelWindow() { return side.hwnd && GetForegroundWindow()==side.hwnd ? side.hwnd : root.hwnd; }
bool trayPanelVisible() { return root.hwnd && IsWindowVisible(root.hwnd); }
void trayForegroundChanged(HWND foreground, DWORD eventTime) {
    if (!observing || !foreground || inMenu(foreground)) return;
    // An event queued for the previous popup must not dismiss the newly opened one.
    if (eventTime && static_cast<LONG>(eventTime - observeSince) <= 0) return;
    checkAfterFocusTransfer();
}
void hideTrayPanel() {
    cancelHelp();
    closeSide();
    if (root.hwnd) DestroyWindow(root.hwnd);
}

void updateTrayPanel(const TaskSwitches& tasks, const wchar_t* title, bool fixed, const StarOptions& settings,
                     PanelCommands current) {
    const bool hadNote = *note(side)!=0, priorPinned = pinned, hadStatus = *status!=0;
    const bool overlayChanged = commands.overlayEnabled != current.overlayEnabled ||
        commands.overlayEditing != current.overlayEditing || commands.lockKeyAvailable != current.lockKeyAvailable;
    const bool pauseChanged = commands.paused != current.paused || commands.pauseKeyAvailable != current.pauseKeyAvailable;
    switches=tasks; pinned=fixed; options=settings; commands=current;
    const wchar_t* message = title ? std::wcsstr(title,L" · ") : nullptr;
    message = message ? message+3 : L"";
    if (std::wcscmp(message,L"等待游戏")==0 || std::wcscmp(message,L"已连接")==0) message=L"";
    lstrcpynW(status,message,static_cast<int>(std::size(status)));
    if (!root.hwnd) return;
    HWND changedHelp{};
    const bool helpVisible = help.window()!=nullptr;
    if (extended) {
        for (int id : {kPanelOverlayId, kPanelPauseId}) {
            if (!(id==kPanelOverlayId ? overlayChanged : pauseChanged)) continue;
            HWND row = GetDlgItem(root.hwnd,id);
            SetWindowTextW(row,rowText(id));
            if (row==helpRow) changedHelp=row;
        }
    }
    if (priorPinned != pinned) {
        syncMenuWatch();
        if (!pinned && !inMenu(GetForegroundWindow())) checkAfterFocusTransfer();
    }
    if (hadStatus!=(*status!=0) || priorPinned!=pinned) place(root,true);
    invalidate(root.hwnd);
    if (side.hwnd) {
        if (hadNote!=(*note(side)!=0) || priorPinned!=pinned) place(side);
        invalidate(side.hwnd);
    }
    if (changedHelp && hot==changedHelp && !keyboard) {
        if (helpVisible) {
            helpRow=changedHelp;
            showHelp();
        } else if (!helpRow) scheduleHelp(changedHelp);
    }
}

bool showTrayPanel(HWND owner, POINT anchor, const TaskSwitches& tasks, const wchar_t* title,
                   bool fixed, const StarOptions& settings, bool contextMenu, const RECT* iconBounds, PanelCommands current) {
    cancelHelp();
    host=owner;
    if (root.hwnd && extended!=contextMenu) hideTrayPanel();
    extended=contextMenu;
    rootAnchor=anchor;
    trayIcon = iconBounds ? *iconBounds : RECT{};
    updateTrayPanel(tasks,title,fixed,settings,current);
    if (!root.hwnd) {
        palette=menu::palette();
        touchRows=GetSystemMetrics(SM_MAXIMUMTOUCHES)>0;
        keyboard=false;
        if (!createPane(root,anchor)) return false;
    }
    SetForegroundWindow(root.hwnd);
    syncMenuWatch();
    SendMessageW(root.hwnd,WM_CHANGEUISTATE,MAKEWPARAM(UIS_SET,UISF_HIDEFOCUS),0);
    if (inMenu(GetForegroundWindow())) SetFocus(GetDlgItem(root.hwnd,dialogRow));
    else if (observing && !outside.installed()) checkAfterFocusTransfer();
    return true;
}
} // namespace lite
