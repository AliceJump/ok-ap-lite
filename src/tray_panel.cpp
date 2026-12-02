#include "tray_panel.h"
#include "i18n/text.h"
#include "panel_catalog.h"
#include "option_editor.h"
#include "option_access.h"
#include "menu_surface.h"
#include "menu_motion.h"
#include "menu_outside.h"
#include "menu_tip.h"
#include "ui_canvas.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <iterator>
#include <string>
#include <vector>
#include <windowsx.h>

namespace lite {
namespace {

constexpr wchar_t rootClass[] = L"OkApTaskFlyout", sideClass[] = L"OkApTaskOptions";
constexpr int dialogRow = 201, pinRow = 104, exitRow = 105;
constexpr int taskRows = static_cast<int>(std::size(trayTasks));
constexpr int commandRows[]{kPanelPauseId, kPanelOverlayId, pinRow, exitRow};
constexpr const wchar_t* categoryNames[]{L"常驻",L"日常",L"管理"};
constexpr int sideBackId=1450, choiceFirst=1500, groupFirst=1600;
constexpr int categoryCount=static_cast<int>(std::size(categoryNames));
constexpr UINT closeInactive = WM_APP + 80, closeAfterLeave = 1, switchAfterHover = 2;
constexpr UINT_PTR settleFocus = 3;
constexpr UINT_PTR hoverHelpDelay = 4, hoverHelpExpiry = 5, rowAnim = 6;
constexpr UINT helpDelayMs = 450, helpDurationMs = 30000;
constexpr int inset = 4, minMenuWidth = 96, maxMenuWidth = 180, splitWidth = 22;

struct Popup {
    HWND hwnd{};
    HFONT font{}, smallFont{};
    bool material{};
    int scroll{}, viewportHeight{};
    menu::Motion motion;
    menu::FrameBuffer frame;
};

struct PopAnim {
    ULONGLONG started{};
    bool active{};
    bool on{};
};

Popup root, side;
PanelPage page=PanelPage::triggers;
enum class SideMode { options, groups, values };
SideMode sideMode=SideMode::options;
OptionId choiceId{};
std::wstring choiceGroup;
std::vector<int> choiceRows;
int sideOwnerRow{};
OptionList sideItems;
bool showReset{};
bool editingNumber{};
menu::OutsideClicks outside;
menu::HoverTip help;
HWND helpRow{};
ULONGLONG helpDue{}, helpHiddenAt{};
POINT helpCursor{};
bool helpFastReshow{};
RECT trayIcon{};
DWORD observeSince{};
UINT_PTR watchSession{};
bool observing{};
HWND host{}, hot{}, pressedRow{};
WNDPROC originalButton{};
menu::Palette palette{};
TaskOptions options{};
POINT rootAnchor{};
bool pendingHover{}, hotSplit{}, pressedSplit{}, splitClick{};
ULONGLONG hotSince{};
PopAnim pops[taskRows]{};
TaskSwitches switches{};
PanelCommands commands{};
bool pinned{}, keyboard{};
MenuDensity menuDensity = MenuDensity::compact;
wchar_t status[80]{};
menu::StatusTone statusTone{menu::StatusTone::muted};

int px(HWND w, int dips) { return MulDiv(dips, GetDpiForWindow(w), 96); }

const TaskEntry* taskForRow(int id) {
    const int index = id - dialogRow;
    return index >= 0 && index < taskRows ? &trayTasks[index] : nullptr;
}

const panel::PageItem* extraItem(int id) {
    for(const auto& item:panel::dailyItems) if(item.id==id) return &item;
    for(const auto& item:panel::management) if(item.id==id) return &item;
    for(const auto& item:panel::debugManagement) if(item.id==id) return &item;
    return nullptr;
}
TaskGroup groupFor(int id) {
    if(const auto* t=taskForRow(id)) return t->group;
    if(const auto* t=extraItem(id)) return t->group;
    return TaskGroup::none;
}
bool sideLocked() { return optionsLocked(groupFor(sideOwnerRow),switches,commands); }
bool hasOptions(int id) { return groupFor(id)!=TaskGroup::none; }
int bodyCount() {
    if(page==PanelPage::daily) return commands.debug ? static_cast<int>(std::size(panel::dailyItems)) : 4;
    if(page==PanelPage::manage)
        return static_cast<int>(std::size(panel::management)+(commands.debug?std::size(panel::debugManagement):0));
    return taskRows;
}
int bodyId(int i) {
    if(page==PanelPage::daily) return panel::dailyItems[i].id;
    if(page==PanelPage::manage) {
        constexpr int ordinary=static_cast<int>(std::size(panel::management));
        return i<ordinary ? panel::management[i].id : panel::debugManagement[i-ordinary].id;
    }
    return dialogRow+i;
}
bool isJob(int id) { return id>=firstDailyId && id<firstDailyId+static_cast<int>(std::size(panel::dailyItems)); }
const OptionChoice* choice(int id) {
    const auto choices=optionChoices(choiceId);
    const int i=id-(id>=groupFirst ? groupFirst : choiceFirst);
    return i>=0 && static_cast<std::size_t>(i)<choices.size() ? &choices[i] : nullptr;
}

int rowHeight() { return menuDensity == MenuDensity::touch ? 40 : 26; }

bool animationsAllowed() {
    BOOL enabled = TRUE;
    return !palette.highContrast && SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) && enabled;
}

bool checked(int id) {
    if(id>=choiceFirst && id<groupFirst) { const auto* c=choice(id); return c && options.get(choiceId)==c->value; }
    if (const auto* task = taskForRow(id)) return switches.*task->enabled;
    if (id == kPanelOverlayId) return commands.overlayEnabled;
    if (id == kPanelPauseId) return commands.paused;
    if (id == pinRow) return pinned;
    const auto* spec=optionSpec(static_cast<OptionId>(id));
    return spec && spec->isToggle() && options.get(spec->id);
}

int count(const Popup& pane) {
    if (&pane == &root) return bodyCount() + static_cast<int>(std::size(commandRows));
    return sideMode==SideMode::options ? static_cast<int>(sideItems.count) + (showReset ? 1 : 0) : static_cast<int>(choiceRows.size());
}

int idAt(const Popup& pane, int index) {
    if (&pane == &root) {
        if (index < bodyCount()) return bodyId(index);
        return commandRows[index - bodyCount()];
    }
    if(sideMode!=SideMode::options)return choiceRows[index];
    return static_cast<std::size_t>(index)==sideItems.count ? kResetOptionsRow : static_cast<int>(sideItems[index]);
}

const wchar_t* sourceRowText(int id) {
    if(id==static_cast<int>(OptionId::LaunchGame) && commands.launchingGame) return L"取消启动";
    if(id==firstPageId) return categoryNames[static_cast<int>(page)];
    if(id==kResetOptionsRow) return L"恢复默认";
    if(id==sideBackId) return L"返回";
    if(id>=choiceFirst) { const auto* c=choice(id); return c ? (id>=groupFirst ? c->group : c->label) : L""; }
    if(const auto* item=extraItem(id)) return item->name;
    if (const auto* task = taskForRow(id)) return task->name;
    if (id == kPanelOverlayId) {
        if (!commands.overlayEnabled) return L"开浮层";
        return commands.overlayEditing ? L"关浮层" : L"解锁";
    }
    if (id == kPanelPauseId) return commands.paused ? L"继续" : L"暂停";
    if (id == pinRow) return L"固定";
    if (id == exitRow) return L"退出";
    return optionSpec(static_cast<OptionId>(id))->label;
}

const wchar_t* rowText(int id) { return i18n::tr(sourceRowText(id)); }

const wchar_t* commandHelp(const wchar_t* description, bool shortcutAvailable, const wchar_t* shortcut) {
    static std::wstring helpText;
    helpText=i18n::tr(description);
    if(i18n::lookup) helpText+=L" ";
    helpText+=i18n::tr(shortcutAvailable ? shortcut : L"快捷键不可用，可直接使用此菜单。");
    return helpText.c_str();
}

const wchar_t* rowHelp(int id) {
    if(id==firstPageId) {
        static constexpr const wchar_t* next[]{L"当前为常驻任务，点击切换到日常。",L"当前为日常任务，点击切换到管理。",L"当前为管理，点击切换到常驻任务。"};
        return next[static_cast<int>(page)];
    }
    if(id==kResetOptionsRow) return L"恢复此任务的默认设置，包括隐藏的调节参数。";
    if(id==sideBackId) return L"返回上一级选项。";
    if(id>=choiceFirst) return rowText(id);
    if(const auto* item=extraItem(id)) return item->help;
    if (const auto* task = taskForRow(id)) return task->description;
    if (id == kPanelOverlayId) {
        const wchar_t* description = L"在游戏内打开半透明状态条，选择任务或调整设置。";
        if (commands.overlayEnabled) description = commands.overlayEditing
            ? L"关闭状态条并记住此选择。"
            : L"解锁后可以拖动状态条、选择任务或调整设置。";
        return commandHelp(description, commands.lockKeyAvailable, L"Ctrl+Alt+F10 可锁定或解锁。");
    }
    if (id == kPanelPauseId) return commandHelp(commands.paused ? L"恢复当前已开启任务的自动操作。"
        : L"暂停所有任务的自动操作，保留每项任务的开关设置。", commands.pauseKeyAvailable, L"快捷键 Ctrl+Alt+F11。");
    if (id == pinRow) return L"固定后，切到其他窗口时面板也会保持显示。再点一次可取消固定。";
    if (id == exitRow) return L"退出托盘助手，停止所有正在运行的任务。";
    const auto* spec = optionSpec(static_cast<OptionId>(id));
    return spec && spec->visibleInMenu() ? spec->description : nullptr;
}

void cancelHelp(bool clearReshow = true) {
    if (clearReshow) {
        helpHiddenAt = 0;
        helpFastReshow = false;
    }
    if (helpRow && root.hwnd) {
        KillTimer(root.hwnd, hoverHelpDelay);
        KillTimer(root.hwnd, hoverHelpExpiry);
    }
    helpRow = nullptr;
    helpDue = 0;
    help.hide();
}

void scheduleHelp(HWND row) {
    if (row == helpRow) return;
    const auto now = GetTickCount64();
    const bool reshow = helpHiddenAt && (now - helpHiddenAt <= 180);
    cancelHelp(true);
    if (!root.hwnd || !rowHelp(GetDlgCtrlID(row))) return;
    helpRow = row;
    helpFastReshow = reshow;
    const UINT delay = reshow ? 60u : helpDelayMs;
    helpDue = now + delay;
    if (!SetTimer(root.hwnd, hoverHelpDelay, delay, nullptr)) cancelHelp();
}

void showHelp(bool fadeIn = true) {
    if (!help.show(helpRow, helpCursor, rowHelp(GetDlgCtrlID(helpRow)), palette, fadeIn)) {
        cancelHelp();
        return;
    }
    helpDue = GetTickCount64() + helpDurationMs;
    if (!SetTimer(root.hwnd, hoverHelpExpiry, helpDurationMs, nullptr)) cancelHelp();
}

void tickHelp(UINT_PTR which) {
    if (!helpRow || hot != helpRow || !IsWindowVisible(helpRow) || keyboard) {
        cancelHelp();
        return;
    }
    if ((which == hoverHelpExpiry) != bool(help.window())) return;
    const auto now = GetTickCount64();
    if (now < helpDue) {
        if (!SetTimer(root.hwnd, which, static_cast<UINT>(helpDue - now), nullptr)) cancelHelp();
        return;
    }
    KillTimer(root.hwnd, which);
    if (which == hoverHelpExpiry) cancelHelp();
    else {
        const bool fade = !helpFastReshow;
        helpFastReshow = false;
        showHelp(fade);
    }
}

const wchar_t* note(const Popup& pane) {
    if (&pane == &root) return L"";
    if (commands.settingsSaveFailed) return L"设置保存失败";
    if (sideLocked()) return L"运行中，只读";
    const auto* owner = taskForRow(sideOwnerRow);
    return owner && owner->group == TaskGroup::starLink && !options.star.green && !options.star.yellow && !options.star.red
        ? L"全关时检测全部颜色" : L"";
}

int rowTop(const Popup& pane, int i) {
    const bool primary = &pane == &root;
    return inset + (primary && pinned ? 10 : 0) + (primary ? (menuDensity==MenuDensity::touch ? 32 : 22) : 0) +
           i * rowHeight() + (primary && i >= bodyCount() ? 7 : 0);
}

RECT categoryBounds(LONG width) {
    const int top=inset+(pinned ? 10 : 0);
    const int hit=menuDensity==MenuDensity::touch ? 32 : 22;
    return {width-px(root.hwnd,inset+hit),px(root.hwnd,top),width-px(root.hwnd,inset),px(root.hwnd,top+hit)};
}

int height(const Popup& pane) {
    const bool primary = &pane == &root;
    return rowTop(pane, count(pane) - 1) + rowHeight() + inset + (!primary && *note(pane) ? 22 : 0);
}

// Round the two DIP edges, not the top and the height independently.
// At fractional scaling the bottom of one row must meet the top of the next.
RECT rowBounds(const Popup& pane, int index, LONG clientWidth) {
    const int dpi = GetDpiForWindow(pane.hwnd);
    const int pad = MulDiv(inset, dpi, 96);
    const int top = rowTop(pane, index);
    const int scroll=&pane==&root && index>=bodyCount()
        ? std::max(0,px(root.hwnd,height(root))-root.viewportHeight) : pane.scroll;
    return {pad, MulDiv(top, dpi, 96) - scroll, std::max<LONG>(pad + 1, clientWidth - pad),
            MulDiv(top + rowHeight(), dpi, 96) - scroll};
}

RECT taskViewport(const RECT& client) {
    return {client.left,px(root.hwnd,rowTop(root,0)),client.right,
            root.viewportHeight-px(root.hwnd,inset+static_cast<int>(std::size(commandRows))*rowHeight()+7)};
}

void invalidate(HWND hwnd) {
    if (!hwnd) return;
    HWND surface = (hwnd == root.hwnd || hwnd == side.hwnd) ? hwnd : GetParent(hwnd);
    if (surface) RedrawWindow(surface, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_NOCHILDREN);
}

bool rowAnimationsRunning() {
    if (!animationsAllowed()) return false;
    const auto now = GetTickCount64();
    if (hot && now - hotSince < 80) return true;
    for (const auto& pop : pops) {
        if (pop.active && now - pop.started < 160) return true;
    }
    return false;
}

void syncRowAnimTimer() {
    if (!root.hwnd) return;
    if (rowAnimationsRunning()) SetTimer(root.hwnd, rowAnim, 16, nullptr);
    else KillTimer(root.hwnd, rowAnim);
}

bool inMenu(HWND window) {
    if (!window) return false;
    const HWND top = GetAncestor(window, GA_ROOT);
    return top && (top == root.hwnd || top == side.hwnd);
}

void syncMenuWatch() {
    const bool needed = !editingNumber && !pinned && root.hwnd && IsWindowVisible(root.hwnd);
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
    if (changed) SendMessageW(host, kPanelTrackingChanged, 0, 0);
}

void checkAfterFocusTransfer() {
    if (observing) PostMessageW(root.hwnd, closeInactive, watchSession, 0);
}

void dismissUnpinned() {
    if (!observing || pinned) return;
    SendMessageW(host, kPanelDeactivating, outside.recentTrayPress(GetTickCount()), 0);
    hideTrayPanel();
}

void createFont(Popup& pane) {
    const int dpi = GetDpiForWindow(pane.hwnd);
    LOGFONTW info{};
    info.lfHeight = -MulDiv(12, dpi, 96);
    info.lfQuality = CLEARTYPE_QUALITY;
    info.lfCharSet = DEFAULT_CHARSET;
    lstrcpynW(info.lfFaceName, L"Microsoft YaHei UI", LF_FACESIZE);
    HFONT font = CreateFontIndirectW(&info);
    info.lfHeight = -MulDiv(21, dpi, 192);
    HFONT smallFont = CreateFontIndirectW(&info);
    for (int i = 0; i < count(pane); ++i) {
        SendDlgItemMessageW(pane.hwnd, idAt(pane, i), WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
    }
    if (pane.font) DeleteObject(pane.font);
    if (pane.smallFont) DeleteObject(pane.smallFont);
    pane.font = font;
    pane.smallFont = smallFont;
}

void layout(Popup& pane) {
    RECT client{};
    const int content = px(pane.hwnd, height(pane));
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
        if (GetWindowLongPtrW(pane.hwnd, GWL_STYLE) & WS_VSCROLL) ShowScrollBar(pane.hwnd, SB_VERT, FALSE);
    }
    GetClientRect(pane.hwnd, &client);
    if(&pane==&root) {
        const auto b=categoryBounds(client.right);
        MoveWindow(GetDlgItem(pane.hwnd,firstPageId),b.left,b.top,b.right-b.left,b.bottom-b.top,FALSE);
    }
    for (int i = 0; i < count(pane); ++i) {
        RECT bounds = rowBounds(pane, i, client.right);
        bool visible=true;
        if(&pane==&root && i<bodyCount()) {
            const auto viewport=taskViewport(client);
            visible=IntersectRect(&bounds,&bounds,&viewport)!=FALSE;
        }
        SetWindowPos(GetDlgItem(pane.hwnd,idAt(pane,i)),nullptr,bounds.left,bounds.top,bounds.right-bounds.left,bounds.bottom-bounds.top,
                     SWP_NOACTIVATE|SWP_NOZORDER|(visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    }
    if (!pane.material) {
        RECT outer{};
        GetWindowRect(pane.hwnd, &outer);
        HRGN region = CreateRoundRectRgn(0, 0, outer.right - outer.left + 1, outer.bottom - outer.top + 1,
                                         px(pane.hwnd, 16), px(pane.hwnd, 16));
        if (region && !SetWindowRgn(pane.hwnd, region, TRUE)) DeleteObject(region);
    }
    invalidate(pane.hwnd);
}

void setMaterial(Popup& pane) {
    const bool previous = pane.material;
    pane.material = menu::applyMaterial(pane.hwnd, palette);
    if (pane.material && !previous) SetWindowRgn(pane.hwnd, nullptr, TRUE);
}

int measureWidth(const Popup& pane) {
    int maxRowW = 0;
    if(&pane==&root) {
        // Switching the list under the pointer keeps its original tray width.
        for(const auto& t:trayTasks) {
            const int extra=t.group==TaskGroup::none ? 38 : 35+splitWidth;
            maxRowW=std::max(maxRowW,ui::textWidth(pane.font,t.name)+px(pane.hwnd,extra));
        }
        if(i18n::lookup) {
            auto include=[&](const panel::PageItem& row) {
                maxRowW=std::max(maxRowW,ui::textWidth(pane.font,row.name)+px(pane.hwnd,hasOptions(row.id)?35+splitWidth:38));
            };
            const std::size_t visible=commands.debug?std::size(panel::dailyItems):4;
            for(std::size_t i=0;i<visible;++i)include(panel::dailyItems[i]);
            for(const auto& row:panel::management)include(row);
        }
    }
    const int n = count(pane);
    for (int i = 0; i < n; ++i) {
        const int id = idAt(pane, i);
        const int labelW = ui::textWidth(pane.font, rowText(id));
        const bool conflict = (id == kPanelPauseId && !commands.pauseKeyAvailable) ||
                              (id == kPanelOverlayId && !commands.lockKeyAvailable);
        if (conflict) {
            maxRowW = std::max(maxRowW, labelW + ui::textWidth(pane.smallFont, L"占用") + px(pane.hwnd, 43));
        } else {
            const auto* spec = optionSpec(static_cast<OptionId>(id));
            const int extra = hasOptions(id) ? (35 + splitWidth) : (spec && !spec->isToggle() ? 68 : 38);
            maxRowW = std::max(maxRowW, labelW + px(pane.hwnd, extra));
            if(i18n::lookup && spec && spec->editor==EditorKind::choice) {
                const auto* name=optionChoiceLabel(spec->id,options.get(spec->id));
                maxRowW=std::max(maxRowW,labelW+ui::textWidth(pane.smallFont,name)+px(pane.hwnd,43));
            }
        }
    }
    if (&pane == &root && *status) {
        maxRowW = std::max(maxRowW, ui::textWidth(pane.font, status) + px(pane.hwnd, 40));
    } else if (&pane != &root && *note(pane)) {
        maxRowW = std::max(maxRowW, ui::textWidth(pane.smallFont ? pane.smallFont : pane.font, note(pane)) + px(pane.hwnd, 26));
    }
    return std::clamp(maxRowW, px(pane.hwnd, minMenuWidth), px(pane.hwnd, i18n::lookup?320:maxMenuWidth));
}

void place(Popup& pane, bool holdPosition = false) {
    if (help.window()) cancelHelp();
    pane.motion.finish(pane.hwnd);
    POINT anchor = rootAnchor;
    RECT parent{};
    if (&pane == &side) {
        parent = root.motion.destination(root.hwnd);
        int i=0;
        while(i<bodyCount() && bodyId(i)!=sideOwnerRow) ++i;
        anchor = {parent.right - 1, parent.top + px(root.hwnd, rowTop(root, i)) - root.scroll};
    } else if (holdPosition) {
        GetWindowRect(pane.hwnd, &parent);
        anchor = {parent.left, parent.top};
    }
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (!GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    const RECT work = monitor.rcWork;
    const int width = std::min<int>(measureWidth(pane), work.right - work.left);
    const int h = std::min<int>(px(pane.hwnd, height(pane)), work.bottom - work.top);
    pane.viewportHeight = h;
    int x = anchor.x, y = anchor.y;
    if (&pane == &side) {
        x = parent.right;
        if (x + width > work.right) x = parent.left - width;
    } else if (!holdPosition) {
        x -= width / 2;
        y -= h + px(pane.hwnd, 8);
        if (y < work.top) y = anchor.y + px(pane.hwnd, 8);
    }
    SetWindowPos(pane.hwnd, HWND_TOPMOST, std::clamp<LONG>(x, work.left, work.right - width),
                 std::clamp<LONG>(y, work.top, work.bottom - h), width, h, SWP_NOACTIVATE);
    layout(pane);
}

void scrollTo(Popup& pane, int y) {
    cancelHelp();
    pane.scroll = std::max(0, y);
    layout(pane);
    if (&pane == &root && side.hwnd) place(side);
}

void revealRow(HWND button) {
    const HWND parent = GetParent(button);
    RECT r{};
    GetWindowRect(button, &r);
    MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&r), 2);
    Popup& pane = parent == root.hwnd ? root : side;
    if (pane.viewportHeight >= px(parent, height(pane))) return;
    if (&pane==&root) {
        RECT client{};GetClientRect(parent,&client);
        const auto available=taskViewport(client);
        for(int i=0;i<bodyCount();++i)if(bodyId(i)==GetDlgCtrlID(button)){
            const auto logical=rowBounds(root,i,client.right);
            if(logical.top<available.top)scrollTo(root,root.scroll+logical.top-available.top);
            else if(logical.bottom>available.bottom)scrollTo(root,root.scroll+logical.bottom-available.bottom);
            break;
        }
        return;
    }
    if (r.top < 0) scrollTo(pane, pane.scroll + r.top);
    else if (r.bottom > pane.viewportHeight) scrollTo(pane, pane.scroll + r.bottom - pane.viewportHeight);
}

void stopLeaveTimer() { if (root.hwnd) KillTimer(root.hwnd, closeAfterLeave); }
void stopHoverTimer() {
    if (pendingHover && root.hwnd) KillTimer(root.hwnd, switchAfterHover);
    pendingHover = false;
}
void armLeaveTimer() {
    if (root.hwnd && side.hwnd && !keyboard) SetTimer(root.hwnd, closeAfterLeave, 200, nullptr);
}

void closeSide(bool returnFocus = false) {
    stopHoverTimer();
    stopLeaveTimer();
    if (!side.hwnd) return;
    if (helpRow && GetParent(helpRow) == side.hwnd) cancelHelp();
    DestroyWindow(side.hwnd);
    if (returnFocus && root.hwnd) {
        SetForegroundWindow(root.hwnd);
        SetFocus(GetDlgItem(root.hwnd, sideOwnerRow));
    }
}

bool createPane(Popup& pane, POINT anchor);
void cyclePage(int delta);
void choiceBack();
void openSide(int row, bool focus) {
    if (!root.hwnd || !hasOptions(row)) return;
    stopHoverTimer();
    stopLeaveTimer();
    if (side.hwnd && sideOwnerRow != row) closeSide();
    if (!side.hwnd) {
        sideOwnerRow = row;
        sideMode=SideMode::options;
        choiceRows.clear(); choiceGroup.clear();
        sideItems = optionsFor(groupFor(row), options);
        showReset = groupModified(options,groupFor(row));
        if (!sideItems.count) return;
        RECT parent = root.motion.destination(root.hwnd);
        if (!createPane(side, {parent.left, parent.top})) return;
        invalidate(GetDlgItem(root.hwnd, row));
    }
    if (focus) {
        SetForegroundWindow(side.hwnd);
        SetFocus(GetDlgItem(side.hwnd, static_cast<int>(sideItems[0])));
    }
}

bool touchMessage() {
    return (static_cast<ULONG_PTR>(GetMessageExtraInfo()) & 0xffffff00U) == 0xff515700U;
}

bool inSplit(HWND w, int x) {
    if (!hasOptions(GetDlgCtrlID(w))) return false;
    RECT rc{};
    GetClientRect(w, &rc);
    return x >= rc.right - px(w, splitWidth);
}

void navigate(HWND w, WPARAM key) {
    Popup& pane = GetParent(w) == root.hwnd ? root : side;
    const int n = count(pane);
    int i = 0;
    while (i < n && idAt(pane, i) != GetDlgCtrlID(w)) ++i;
    if(GetDlgCtrlID(w)==firstPageId) i=key==VK_UP ? 0 : -1;
    if (key == VK_HOME) i = 0;
    else if (key == VK_END) i = n - 1;
    else i = (i + (key == VK_UP ? -1 : 1) + n) % n;
    HWND next=GetDlgItem(pane.hwnd,idAt(pane,i));
    revealRow(next);
    SetFocus(next);
}

LRESULT CALLBACK buttonProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    const int id = GetDlgCtrlID(w);
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        BeginPaint(w, &ps);
        EndPaint(w, &ps);
        return 0;
    }
    if (msg == WM_PRINT || msg == WM_PRINTCLIENT) return 0;
    if (msg == BM_CLICK || msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN ||
        msg == WM_XBUTTONDOWN || msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN || msg == WM_MOUSEWHEEL) cancelHelp();
    if (msg == BM_CLICK) {
        SendMessageW(GetParent(w), WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), reinterpret_cast<LPARAM>(w));
        return 0;
    } else if (msg == WM_MOUSEMOVE && !touchMessage()) {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ClientToScreen(w, &pt);
        helpCursor = pt;
        const bool inSp = inSplit(w, GET_X_LPARAM(lp));
        const bool entered = keyboard || hot != w;
        keyboard = false;
        if (hot != w || hotSplit != inSp) {
            if (hot != w) {
                invalidate(hot);
                hot = w;
                hotSince = GetTickCount64();
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, w, 0};
                TrackMouseEvent(&track);
            }
            hotSplit = inSp;
            invalidate(w);
            syncRowAnimTimer();
        }
        if (inSp) {
            stopLeaveTimer();
            if ((!side.hwnd || id != sideOwnerRow) && !pendingHover) {
                pendingHover = true;
                if (!SetTimer(root.hwnd, switchAfterHover, 90, nullptr)) openSide(id, false);
            }
        } else {
            stopHoverTimer();
            if (GetParent(w) == side.hwnd) stopLeaveTimer();
            else armLeaveTimer();
        }
        if (help.window()) {
            if (helpRow == w) {
                help.moveTo(helpCursor);
            } else if (rowHelp(id)) {
                KillTimer(root.hwnd, hoverHelpDelay);
                KillTimer(root.hwnd, hoverHelpExpiry);
                helpRow = w;
                showHelp(false);
            } else {
                cancelHelp(true);
            }
        } else if (entered) {
            scheduleHelp(w);
        }
    } else if (msg == WM_MOUSELEAVE || msg == WM_NCDESTROY) {
        if (helpRow == w) {
            if (msg == WM_MOUSELEAVE && help.window()) {
                helpHiddenAt = GetTickCount64();
                cancelHelp(false);
            } else {
                cancelHelp(true);
            }
        }
        if (hot == w) {
            hot = nullptr;
            hotSplit = false;
            syncRowAnimTimer();
        }
        if (msg == WM_MOUSELEAVE) {
            if (hasOptions(id)) stopHoverTimer();
            invalidate(w);
            armLeaveTimer();
        }
        if (msg == WM_NCDESTROY && pressedRow == w) { pressedRow = nullptr; pressedSplit = false; }
    } else if (msg == WM_LBUTTONDOWN) {
        pressedRow = w;
        pressedSplit = inSplit(w, GET_X_LPARAM(lp));
    } else if (msg == WM_LBUTTONUP) {
        splitClick = (pressedRow == w && pressedSplit && inSplit(w, GET_X_LPARAM(lp)));
        pressedRow = nullptr;
        pressedSplit = false;
        const auto result = CallWindowProcW(originalButton, w, msg, wp, lp);
        splitClick = false;
        return result;
    } else if (msg == WM_GETDLGCODE) {
        auto* key = reinterpret_cast<const MSG*>(lp);
        if(key && key->message==WM_KEYDOWN && key->wParam==VK_TAB && (GetKeyState(VK_CONTROL)&0x8000)) return DLGC_WANTMESSAGE;
        if (key && key->message == WM_KEYDOWN && ((key->wParam >= VK_LEFT && key->wParam <= VK_DOWN) ||
            key->wParam == VK_HOME || key->wParam == VK_END || key->wParam == VK_ESCAPE ||
            key->wParam == VK_RETURN || key->wParam == VK_SPACE)) return DLGC_WANTMESSAGE;
    } else if (msg == WM_KEYDOWN) {
        keyboard = true;
        stopLeaveTimer();
        if ((wp==VK_TAB && (GetKeyState(VK_CONTROL)&0x8000)) ||
            (id==firstPageId && (wp==VK_LEFT || wp==VK_RIGHT || wp==VK_SPACE || wp==VK_RETURN))) {
            if(!(lp&(1L<<30))) cyclePage(wp==VK_LEFT || (wp==VK_TAB && (GetKeyState(VK_SHIFT)&0x8000)) ? -1 : 1);
            return 0;
        }
        if (wp == VK_UP || wp == VK_DOWN || wp == VK_HOME || wp == VK_END) { navigate(w, wp); return 0; }
        if (wp == VK_RIGHT && hasOptions(id)) { openSide(id, true); return 0; }
        if (wp == VK_LEFT || wp == VK_ESCAPE) {
            if (side.hwnd && GetParent(w)==side.hwnd && sideMode!=SideMode::options) choiceBack();
            else if (side.hwnd) closeSide(true);
            else if (wp == VK_ESCAPE) hideTrayPanel();
            return 0;
        }
        if (const auto* task = taskForRow(id); wp == VK_SPACE && task) {
            if (!(lp & (1L << 30))) SendMessageW(host, kPanelToggle, task->id, 0);
            return 0;
        }
        if (wp == VK_RETURN) {
            if (!(lp & (1L << 30))) SendMessageW(w, BM_CLICK, 0, 0);
            return 0;
        }
    } else if (msg == WM_SETCURSOR) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
    } else if (msg == WM_SETFOCUS) {
        revealRow(w);
        invalidate(w);
    } else if (msg == WM_KILLFOCUS) {
        invalidate(w);
    } else if (msg == BM_GETCHECK) {
        return checked(id) ? BST_CHECKED : BST_UNCHECKED;
    }
    return CallWindowProcW(originalButton, w, msg, wp, lp);
}

bool addRow(HWND parent, int id) {
    auto b = CreateWindowExW(0, L"BUTTON", rowText(id), WS_VISIBLE | WS_CHILD | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0,
                             parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    if (!b) return false;
    originalButton = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(b, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(buttonProc)));
    return true;
}

void cyclePage(int delta) {
    if(!root.hwnd) return;
    closeSide();
    cancelHelp();
    SetFocus(GetDlgItem(root.hwnd,firstPageId));
    for(int i=0; i<bodyCount(); ++i) DestroyWindow(GetDlgItem(root.hwnd,bodyId(i)));
    page=static_cast<PanelPage>((static_cast<int>(page)+delta+categoryCount)%categoryCount);
    root.scroll=0;
    for(int i=0; i<bodyCount(); ++i) if(!addRow(root.hwnd,bodyId(i))) { hideTrayPanel(); return; }
    SetDlgItemTextW(root.hwnd,firstPageId,rowText(firstPageId));
    place(root,true);
    SendMessageW(host,kPanelPageChanged,static_cast<WPARAM>(page),0);
}

void changeChoiceView(SideMode mode,std::wstring group={},int focus=0) {
    if(!side.hwnd) return;
    cancelHelp();
    SetFocus(side.hwnd);
    for(int i=0;i<count(side);++i) DestroyWindow(GetDlgItem(side.hwnd,idAt(side,i)));
    sideMode=mode; choiceGroup=std::move(group); choiceRows.clear();
    if(mode==SideMode::options) {
        sideItems=optionsFor(groupFor(sideOwnerRow),options);
        showReset=groupModified(options,groupFor(sideOwnerRow));
    }
    else {
        choiceRows.push_back(sideBackId);
        const auto values=optionChoices(choiceId);
        for(std::size_t i=0;i<values.size();++i) {
            const auto* g=values[i].group;
            if(mode==SideMode::values) {
                if(choiceGroup.empty() || (g && choiceGroup==g)) choiceRows.push_back(choiceFirst+static_cast<int>(i));
            } else if(g && (!i || !values[i-1].group || std::wcscmp(g,values[i-1].group)!=0))
                choiceRows.push_back(groupFirst+static_cast<int>(i));
        }
    }
    for(int i=0;i<count(side);++i) if(!addRow(side.hwnd,idAt(side,i))) { closeSide(true); return; }
    side.scroll=0; place(side);
    HWND target=GetDlgItem(side.hwnd,focus ? focus : idAt(side,0));
    SetFocus(target);
}
void choiceBack() {
    if(sideMode==SideMode::values && !choiceGroup.empty()) { changeChoiceView(SideMode::groups); return; }
    changeChoiceView(SideMode::options,{},static_cast<int>(choiceId));
}

void paintExtras(Popup& pane, HDC dc, bool printing) {
    RECT r{};
    GetClientRect(pane.hwnd, &r);
    const bool material = pane.material && !printing;
    const float opacity = printing ? 1.0f : pane.motion.opacity();
    if (&pane == &root) {
        const HWND category=GetDlgItem(pane.hwnd,firstPageId);
        const RECT icon=categoryBounds(r.right);
        if (pinned) {
            const int y = px(pane.hwnd, 6) - pane.scroll;
            RECT grip{r.right / 2 - px(pane.hwnd, 9), y, r.right / 2 + px(pane.hwnd, 9), y + px(pane.hwnd, 2)};
            menu::paintRule(dc, grip, palette, material, opacity);
        }
        if (*status) {
            RECT sr{px(pane.hwnd,inset),icon.top,icon.left,icon.bottom};
            menu::drawStatusRow(dc, sr, pane.hwnd, palette, material, status, statusTone, pane.font, opacity);
        }
        menu::drawCategoryIcon(dc,icon,pane.hwnd,palette,material,static_cast<int>(page),hot==category,
                               keyboard && GetFocus()==category,opacity);
        const int sepY = rowBounds(root,bodyCount(),r.right).top - px(pane.hwnd,4);
        RECT line{px(pane.hwnd, 10), sepY, r.right - px(pane.hwnd, 10), sepY + 1};
        menu::paintRule(dc, line, palette, material, opacity);
    } else if (*note(pane)) {
        r.left = px(pane.hwnd, inset);
        r.right -= r.left;
        r.top = px(pane.hwnd, height(pane) - inset - 22) - pane.scroll;
        r.bottom = r.top + px(pane.hwnd, 22);
        DRAWITEMSTRUCT item{};
        item.hwndItem = pane.hwnd;
        item.hDC = dc;
        item.rcItem = r;
        item.itemState = ODS_DISABLED;
        menu::RowLook look;
        look.label = note(pane);
        look.disabled = true;
        menu::drawMenuRow(item, palette, material, look, pane.smallFont ? pane.smallFont : pane.font, opacity);
    }
}

void paintFrame(Popup& pane, HDC target, bool printing) {
    RECT client{};
    if (!GetClientRect(pane.hwnd, &client) || client.right <= 0 || client.bottom <= 0) return;
    const HDC frame = pane.frame.begin(target, client.right, client.bottom);
    const HDC dc = frame ? frame : target;
    const float opacity = printing ? 1.0f : pane.motion.opacity();
    menu::paintSurface(pane.hwnd, dc, palette, pane.material, printing, opacity);
    paintExtras(pane, dc, printing);
    HWND focused = GetFocus();
    const auto now = GetTickCount64();
    const bool anim = animationsAllowed();

    for (int i = 0; i < count(pane); ++i) {
        const RECT bounds = rowBounds(pane, i, client.right);
        const bool body=&pane==&root && i<bodyCount();
        const RECT viewport=body ? taskViewport(client) : client;
        if (bounds.bottom <= viewport.top || bounds.top >= viewport.bottom) continue;
        const int id = idAt(pane, i);
        HWND row = GetDlgItem(pane.hwnd, id);
        if (!row) continue;
        DRAWITEMSTRUCT item{};
        item.CtlType = ODT_BUTTON;
        item.CtlID = static_cast<UINT>(id);
        item.hwndItem = row;
        item.hDC = dc;
        item.rcItem = bounds;

        menu::RowLook look;
        look.label = rowText(id);
        look.selected = hot == row || (SendMessageW(row, BM_GETSTATE, 0, 0) & BST_PUSHED) ||
                        (id == sideOwnerRow && side.hwnd);
        look.selectedAlpha = (hot == row && anim)
            ? std::min(1.0f, static_cast<float>(now - hotSince) / 80.0f) : 1.0f;
        look.keyboardFocus = keyboard && focused == row;

        std::wstring value;
        if(hasOptions(id)) {
            look.split=true; look.splitHot=(hot==row && hotSplit) || (id==sideOwnerRow && side.hwnd);
        }
        if (taskForRow(id)) {
            const int idx = id - dialogRow;
            look.mark = checked(id) ? menu::RowMark::boxOn : menu::RowMark::boxOff;
            if (anim && pops[idx].active) {
                const ULONGLONG elapsed = now - pops[idx].started;
                if (elapsed < 160) {
                    const float t = static_cast<float>(elapsed) / 160.0f;
                    look.markScale = t < 0.6f
                        ? (0.7f + 0.45f * (t / 0.6f))
                        : (1.15f - 0.15f * ((t - 0.6f) / 0.4f));
                    if (pops[idx].on) {
                        look.markFill = std::min(1.0f, static_cast<float>(elapsed) / 120.0f);
                    }
                } else {
                    pops[idx].active = false;
                }
            }
        } else if (isJob(id)) {
            const int job=id-firstDailyId+1;
            look.mark=commands.runningOneTime==job ? menu::RowMark::pause : menu::RowMark::play;
            look.disabled=commands.runningOneTime && commands.runningOneTime!=job;
        } else if (id == kPanelPauseId || id == kPanelOverlayId) {
            const COLORREF amber = palette.light ? RGB(194, 124, 18) : RGB(242, 180, 90);
            const bool pauseRow = id == kPanelPauseId;
            look.mark = pauseRow
                ? (commands.paused ? menu::RowMark::play : menu::RowMark::pause)
                : menu::RowMark::overlay;
            if (pauseRow && commands.paused && !palette.highContrast) look.markColor = amber;
            const bool conflict = pauseRow ? !commands.pauseKeyAvailable : !commands.lockKeyAvailable;
            if (conflict) {
                look.trailing = L"占用";
                look.trailingFont = pane.smallFont;
                if (!palette.highContrast) look.trailingColor = amber;
            }
        } else if (id == pinRow) {
            look.mark = pinned ? menu::RowMark::check : menu::RowMark::none;
        } else if (id == exitRow) {
            look.mark = menu::RowMark::none;
        } else if(id==sideBackId) {
            look.mark=menu::RowMark::back;
        } else if (const auto* spec=optionSpec(static_cast<OptionId>(id)); spec && spec->editor==EditorKind::command) {
            look.mark = menu::RowMark::none;
        } else if (const auto* spec = optionSpec(static_cast<OptionId>(id)); spec && !spec->isToggle()) {
            if(spec->editor==EditorKind::choice) value=optionChoiceLabel(spec->id,options.get(spec->id));
            else if(spec->editor==EditorKind::text) {
                const auto* text=options.text(spec->id);
                value=text && !text->empty() ? L"已设置" : L"未设置";
            } else value=optionNumberText(*spec,options.get(spec->id));
            look.trailing = value.c_str();
            look.trailingFont = pane.smallFont;
        } else {
            look.mark = checked(id) ? menu::RowMark::check : menu::RowMark::none;
        }

        if(&pane==&side && sideLocked() && id!=sideBackId && id<groupFirst) {
            const auto* spec=optionSpec(static_cast<OptionId>(id));
            look.disabled=!spec || (spec->editor!=EditorKind::text && spec->editor!=EditorKind::choice);
        }
        const int saved=body ? SaveDC(dc) : 0;
        if(saved) IntersectClipRect(dc,viewport.left,viewport.top,viewport.right,viewport.bottom);
        menu::drawMenuRow(item, palette, pane.material && !printing, look, pane.font, opacity);
        if(saved) RestoreDC(dc,saved);
    }
    if (frame) pane.frame.present(target, client.right, client.bottom);
}

void choose(HWND w, int id) {
    if(id==firstPageId) { cyclePage(1); return; }
    if(id==sideBackId) { choiceBack(); return; }
    if(w==side.hwnd && id==kResetOptionsRow) {
        if(showReset && !sideLocked())SendMessageW(host,kResetTaskOptions,static_cast<WPARAM>(groupFor(sideOwnerRow)),0);
        return;
    }
    if(w==side.hwnd && id>=choiceFirst) {
        if(sideLocked() && id<groupFirst)return;
        const auto* c=choice(id);
        if(!c) return;
        if(id>=groupFirst) changeChoiceView(SideMode::values,c->group);
        else if(SendMessageW(host,kPanelOption,static_cast<WPARAM>(choiceId),c->value))
            changeChoiceView(SideMode::options,{},static_cast<int>(choiceId));
        return;
    }
    if(const auto* entry=extraItem(id)) {
        if(hasOptions(id) && (splitClick || id==kGeneralRow)) { openSide(id,true); return; }
        if(isJob(id) && commands.runningOneTime && commands.runningOneTime!=id-firstDailyId+1) return;
        const HWND owner=host;
        hideTrayPanel();
        if(isJob(id)) PostMessageW(owner,kRunOneTime,id-firstDailyId+1,0);
        else PostMessageW(owner,id==kCharactersRow ? kOpenCharacters : kManageSettings,entry->id,0);
    } else if (const auto* task = taskForRow(id)) {
        if (hasOptions(id) && splitClick) {
            openSide(id, true);
        } else {
            if (id != sideOwnerRow) closeSide();
            SendMessageW(host, kPanelToggle, task->id, 0);
        }
    } else if (id == kPanelOverlayId || id == kPanelPauseId) {
        closeSide();
        SendMessageW(host, id == kPanelOverlayId ? kPanelOverlay : kPanelPause, 0, 0);
    } else if (id == pinRow) {
        SendMessageW(host, kPanelPin, 0, 0);
    } else if (id == exitRow) {
        PostMessageW(host, kPanelExit, 0, 0);
    } else if (w == side.hwnd) {
        const auto* spec = optionSpec(static_cast<OptionId>(id));
        if (!spec || !spec->visibleInMenu()) return;
        const bool locked=sideLocked();
        if(locked && spec->editor!=EditorKind::text && spec->editor!=EditorKind::choice)return;
        if (spec->editor==EditorKind::command) {
            const HWND owner=host;
            hideTrayPanel();
            PostMessageW(owner,spec->id==OptionId::CharacterLibrary ? kOpenCharacters : kManageSettings,id,0);
        } else if(spec->editor==EditorKind::choice) {
            choiceId=spec->id;
            const auto values=optionChoices(choiceId);
            if(!values.empty()) changeChoiceView(values[0].group ? SideMode::groups : SideMode::values);
        } else if (spec->isToggle()) SendMessageW(host, kPanelOption, id, !checked(id));
        else {
            if(spec->editor==EditorKind::text && !locked && SendMessageW(host,kPrepareTextField,id,0)) return;
            editingNumber = true;
            stopLeaveTimer();
            cancelHelp();
            syncMenuWatch();
            if(spec->editor==EditorKind::text) {
                if(const auto* current=options.text(spec->id)) {
                    const auto value=editOptionText(w,*spec,*current,collectionRuleError,locked);
                    if(value && IsWindow(host)) sendTextOption(host,w,spec->id,*value);
                }
            } else {
                const auto value=editOptionNumber(w,*spec,options.get(spec->id));
                if(value && IsWindow(host)) SendMessageW(host,kPanelOption,id,*value);
            }
            editingNumber = false;
            syncMenuWatch();
        }
    }
}

LRESULT CALLBACK panelProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* pane = static_cast<Popup*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        pane->hwnd = w;
        SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pane));
    }
    auto* pane = reinterpret_cast<Popup*>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (!pane) return DefWindowProcW(w, msg, wp, lp);
    const bool primary = pane == &root;
    switch (msg) {
        case WM_CREATE:
            if(primary && !addRow(w,firstPageId)) return -1;
            for (int i = 0; i < count(*pane); ++i) if (!addRow(w, idAt(*pane, i))) return -1;
            return 0;
        case WM_ERASEBKGND: return TRUE;
        case WM_SIZE:
            if(pane->viewportHeight && HIWORD(lp) && HIWORD(lp)!=pane->viewportHeight) {
                pane->viewportHeight=HIWORD(lp); layout(*pane);
            }
            return 0;
        case WM_PRINT:
        case WM_PRINTCLIENT:
            paintFrame(*pane, reinterpret_cast<HDC>(wp), true);
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(w, &ps);
            paintFrame(*pane, dc, false);
            EndPaint(w, &ps);
            return 0;
        }
        case WM_DRAWITEM:
            invalidate(w);
            return TRUE;
        case WM_COMMAND: {
            const int id = LOWORD(wp);
            if (id == IDCANCEL) { SendMessageW(w, WM_CLOSE, 0, 0); return 0; }
            if (HIWORD(wp) == BN_CLICKED && lp && reinterpret_cast<HWND>(lp) == GetDlgItem(w, id)) choose(w, id);
            return 0;
        }
        case WM_MOUSEMOVE:
            if (primary) armLeaveTimer(); else stopLeaveTimer();
            break;
        case WM_TIMER:
            if (primary && (wp == hoverHelpDelay || wp == hoverHelpExpiry)) { tickHelp(wp); return 0; }
            if (wp == menu::kMotionTimer) { pane->motion.tick(w); return 0; }
            if (primary && wp == rowAnim) {
                invalidate(root.hwnd);
                if (side.hwnd && hot && GetParent(hot) == side.hwnd) invalidate(side.hwnd);
                syncRowAnimTimer();
                return 0;
            }
            if (primary && wp == settleFocus) {
                KillTimer(w, settleFocus);
                if (observing && !inMenu(GetForegroundWindow())) dismissUnpinned();
                return 0;
            }
            if (wp == switchAfterHover && primary) {
                const bool wanted = pendingHover;
                stopHoverTimer();
                if (wanted && !keyboard && hot && GetParent(hot) == w && hotSplit)
                    openSide(GetDlgCtrlID(hot), false);
                return 0;
            }
            if (wp == closeAfterLeave && primary) {
                stopLeaveTimer();
                POINT cursor{};
                RECT owner{}, child{};
                if (editingNumber || !side.hwnd || !GetCursorPos(&cursor)) return 0;
                GetWindowRect(GetDlgItem(w, sideOwnerRow), &owner);
                GetWindowRect(side.hwnd, &child);
                if (child.left >= owner.left)
                    owner.left = std::max(owner.left, owner.right - px(w, splitWidth));
                if (!PtInRect(&owner, cursor) && !PtInRect(&child, cursor)) closeSide();
            }
            return 0;
        case WM_VSCROLL: {
            SCROLLINFO si{}; si.cbSize = sizeof(si); si.fMask = SIF_ALL;
            GetScrollInfo(w, SB_VERT, &si);
            int y = pane->scroll;
            switch (LOWORD(wp)) {
                case SB_LINEUP: y -= px(w, rowHeight()); break;
                case SB_LINEDOWN: y += px(w, rowHeight()); break;
                case SB_PAGEUP: y -= static_cast<int>(si.nPage); break;
                case SB_PAGEDOWN: y += static_cast<int>(si.nPage); break;
                case SB_THUMBPOSITION: case SB_THUMBTRACK: y = si.nTrackPos; break;
                case SB_TOP: y = 0; break;
                case SB_BOTTOM: y = si.nMax; break;
                default: return 0;
            }
            scrollTo(*pane, y);
            return 0;
        }
        case WM_MOUSEWHEEL:
            scrollTo(*pane, pane->scroll - MulDiv(GET_WHEEL_DELTA_WPARAM(wp), px(w, rowHeight()), WHEEL_DELTA));
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && !inMenu(reinterpret_cast<HWND>(lp))) {
                cancelHelp();
                checkAfterFocusTransfer();
            }
            break;
        case WM_ACTIVATEAPP:
            if (!wp && primary) checkAfterFocusTransfer();
            break;
        case WM_CANCELMODE:
            cancelHelp();
            checkAfterFocusTransfer();
            break;
        case menu::kOutsidePress:
            if (primary && observing && outside.current(lp)) dismissUnpinned();
            return 0;
        case closeInactive:
            if (primary && observing && wp == watchSession) {
                HWND foreground = GetForegroundWindow();
                if (foreground && !inMenu(foreground)) dismissUnpinned();
                else SetTimer(w, settleFocus, 75, nullptr);
            }
            return 0;
        case WM_CLOSE:
            if (primary) hideTrayPanel(); else closeSide(true);
            return 0;
        case WM_NCHITTEST:
            if (pinned && primary) {
                POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                ScreenToClient(w, &point);
                if (point.y <= px(w, 12)) return HTCAPTION;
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
            RECT rect = *reinterpret_cast<const RECT*>(lp);
            SetWindowPos(w, nullptr, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, SWP_NOACTIVATE | SWP_NOZORDER);
            createFont(*pane);
            place(*pane, true);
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
            if (primary || (helpRow && GetParent(helpRow) == w)) cancelHelp();
            if (primary) {
                KillTimer(w, rowAnim);
                hot = nullptr;
                hotSplit = false;
                hotSince = 0;
                std::fill(std::begin(pops), std::end(pops), PopAnim{});
            }
            pane->motion.cancel(w);
            if (pane->font) DeleteObject(pane->font);
            if (pane->smallFont) DeleteObject(pane->smallFont);
            *pane = {};
            syncMenuWatch();
            if (!primary && root.hwnd) invalidate(GetDlgItem(root.hwnd, sideOwnerRow));
            break;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

bool createPane(Popup& pane, POINT point) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = panelProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = &pane == &root ? rootClass : sideClass;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    const DWORD extendedStyle = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_CONTROLPARENT;
    const HWND owner = &pane == &root ? host : root.hwnd;
    if (!CreateWindowExW(extendedStyle, wc.lpszClassName, &pane == &root ? L"ok-ap" : rowText(sideOwnerRow),
                         WS_POPUP, point.x, point.y, 1, 1, owner, nullptr, wc.hInstance, &pane)) return false;
    const bool cloaked = menu::cloak(pane.hwnd, true);
    createFont(pane);
    setMaterial(pane);
    place(pane);
    RECT final = pane.motion.destination(pane.hwnd);
    const bool primary = &pane == &root;
    POINT origin{};
    if (primary) origin.y = final.top + (final.bottom - final.top) / 2 < rootAnchor.y ? 8 : -8;
    else origin.x = final.left >= root.motion.destination(root.hwnd).right ? -8 : 8;
    pane.motion.prepare(pane.hwnd, origin, palette.highContrast);
    SetWindowPos(pane.hwnd, nullptr, 0, 0, 0, 0, SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
    RedrawWindow(pane.hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE | RDW_NOCHILDREN);
    if (cloaked) {
        menu::flushComposition();
        menu::cloak(pane.hwnd, false);
    }
    pane.motion.start(pane.hwnd);
    syncMenuWatch();
    return true;
}

void parseStatus(const wchar_t* title) {
    const wchar_t* message = title ? std::wcsstr(title, L" · ") : nullptr;
    message = message ? message + 3 : L"";
    if (!*message) {
        lstrcpynW(status,L"待机",static_cast<int>(std::size(status)));
        statusTone = menu::StatusTone::muted;
    } else if(std::wcscmp(message,L"已连接")==0) {
        lstrcpynW(status,message,static_cast<int>(std::size(status)));
        statusTone=menu::StatusTone::connected;
    } else if (std::wcscmp(message, L"等待游戏") == 0 || std::wcscmp(message, L"等待画面") == 0) {
        lstrcpynW(status, message, static_cast<int>(std::size(status)));
        statusTone = menu::StatusTone::muted;
    } else if (std::wcscmp(message, L"全部任务已暂停") == 0) {
        lstrcpynW(status, L"已暂停", static_cast<int>(std::size(status)));
        statusTone = menu::StatusTone::warn;
    } else if (std::wcscmp(message, L"正在编辑浮层") == 0) {
        lstrcpynW(status, L"正在编辑浮层", static_cast<int>(std::size(status)));
        statusTone = menu::StatusTone::accent;
    } else if (std::wcsstr(message, L"16:9")) {
        lstrcpynW(status, L"需 16:9 窗口", static_cast<int>(std::size(status)));
        statusTone = menu::StatusTone::warn;
    } else if (std::wcsstr(message, L"管理员")) {
        lstrcpynW(status, L"需管理员权限", static_cast<int>(std::size(status)));
        statusTone = menu::StatusTone::warn;
    } else {
        lstrcpynW(status, message, static_cast<int>(std::size(status)));
        statusTone = menu::StatusTone::warn;
    }
}

} // namespace

HWND trayPanelWindow() { return side.hwnd && GetForegroundWindow() == side.hwnd ? side.hwnd : root.hwnd; }
bool trayPanelVisible() { return root.hwnd && IsWindowVisible(root.hwnd); }

void trayForegroundChanged(HWND foreground, DWORD eventTime) {
    if (!observing || !foreground || inMenu(foreground)) return;
    if (eventTime && static_cast<LONG>(eventTime - observeSince) <= 0) return;
    checkAfterFocusTransfer();
}

void hideTrayPanel() {
    cancelHelp();
    closeSide();
    if (root.hwnd) {
        if (IsWindowVisible(root.hwnd) && animationsAllowed()) {
            AnimateWindow(root.hwnd, 90, AW_HIDE | AW_BLEND);
        }
        DestroyWindow(root.hwnd);
    }
}

void updateTrayPanel(const TaskSwitches& tasks, const wchar_t* title, bool fixed, const TaskOptions& settings,
                     PanelCommands current) {
    static unsigned generation{};
    const bool languageChanged=options.uiLanguage!=settings.uiLanguage || generation!=i18n::generation;
    generation=i18n::generation;
    const bool hadNote = *note(side) != 0, priorPinned = pinned, hadStatus = *status != 0;
    const bool overlayChanged = commands.overlayEnabled != current.overlayEnabled ||
        commands.overlayEditing != current.overlayEditing || commands.lockKeyAvailable != current.lockKeyAvailable;
    const bool pauseChanged = commands.paused != current.paused || commands.pauseKeyAvailable != current.pauseKeyAvailable;
    const TaskSwitches priorSwitches = switches;
    switches = tasks;
    pinned = fixed;
    options = settings;
    commands = current;
    parseStatus(title);
    if (!root.hwnd) return;
    if(languageChanged) {
        cancelHelp();
        for(auto* pane:{&root,&side}) if(pane->hwnd) {
            for(int i=0;i<count(*pane);++i) {
                const int id=idAt(*pane,i);
                SetDlgItemTextW(pane->hwnd,id,rowText(id));
            }
        }
        SetDlgItemTextW(root.hwnd,firstPageId,rowText(firstPageId));
    }

    bool sideRowsChanged = false;
    if (side.hwnd && sideMode==SideMode::options) {
        if(HWND button=GetDlgItem(side.hwnd,static_cast<int>(OptionId::LaunchGame)))
            SetWindowTextW(button,rowText(static_cast<int>(OptionId::LaunchGame)));
        const bool resetNeeded=groupModified(options,groupFor(sideOwnerRow));
        if(showReset!=resetNeeded) {
            if(resetNeeded) {
                if(!addRow(side.hwnd,kResetOptionsRow)) { closeSide(); return; }
            } else {
                HWND row=GetDlgItem(side.hwnd,kResetOptionsRow);
                if(GetFocus()==row)SetFocus(GetDlgItem(side.hwnd,static_cast<int>(sideItems[0])));
                if(helpRow==row)cancelHelp();
                DestroyWindow(row);
            }
            showReset=resetNeeded;
            sideRowsChanged=true;
        }
        const auto next = optionsFor(groupFor(sideOwnerRow), options);
        if (!(next == sideItems)) {
            for (auto id : sideItems) {
                if (next.contains(id)) continue;
                HWND control = GetDlgItem(side.hwnd, static_cast<int>(id));
                if (control == GetFocus()) SetFocus(GetDlgItem(side.hwnd, static_cast<int>(next[0])));
                DestroyWindow(control);
            }
            for (auto id : next) {
                if (!sideItems.contains(id) && !addRow(side.hwnd, static_cast<int>(id))) {
                    closeSide();
                    break;
                }
            }
            sideItems = next;
            sideRowsChanged = true;
        }
    }

    const auto now = GetTickCount64();
    for (int i = 0; i < taskRows; ++i) {
        const bool was = priorSwitches.*trayTasks[i].enabled;
        const bool nowOn = switches.*trayTasks[i].enabled;
        if (was != nowOn) {
            pops[i] = {now, true, nowOn};
        }
    }
    syncRowAnimTimer();

    HWND changedHelp{};
    const bool helpVisible = help.window() != nullptr;
    for (int id : {kPanelOverlayId, kPanelPauseId}) {
        if (!(id == kPanelOverlayId ? overlayChanged : pauseChanged)) continue;
        HWND row = GetDlgItem(root.hwnd, id);
        SetWindowTextW(row, rowText(id));
        if (row == helpRow) changedHelp = row;
    }
    if (priorPinned != pinned) {
        syncMenuWatch();
        if (!pinned && !inMenu(GetForegroundWindow())) checkAfterFocusTransfer();
    }
    const bool rootWidthChanged = [&] {
        RECT r{};
        return GetWindowRect(root.hwnd, &r) && (r.right - r.left) != measureWidth(root);
    }();
    const bool sideWidthChanged = [&] {
        RECT r{};
        return side.hwnd && GetWindowRect(side.hwnd, &r) && (r.right - r.left) != measureWidth(side);
    }();
    if (hadStatus != (*status != 0) || priorPinned != pinned || rootWidthChanged) {
        place(root, true);
        if (side.hwnd) place(side);
    }
    invalidate(root.hwnd);
    if (side.hwnd) {
        if (sideRowsChanged || hadNote != (*note(side) != 0) || priorPinned != pinned || sideWidthChanged) place(side);
        invalidate(side.hwnd);
    }
    if (changedHelp && hot == changedHelp && !keyboard) {
        if (helpVisible) {
            helpRow = changedHelp;
            showHelp(false);
        } else if (!helpRow) scheduleHelp(changedHelp);
    }
}

bool showTrayPanel(HWND owner, POINT anchor, const TaskSwitches& tasks, const wchar_t* title,
                   bool fixed, const TaskOptions& settings, const RECT* iconBounds, PanelCommands current,
                   MenuDensity density) {
    cancelHelp();
    host = owner;
    rootAnchor = anchor;
    trayIcon = iconBounds ? *iconBounds : RECT{};
    updateTrayPanel(tasks, title, fixed, settings, current);
    if (!root.hwnd) {
        palette = menu::palette();
        page=current.page;
        menuDensity = density;
        keyboard = false;
        if (!createPane(root, anchor)) return false;
    }
    SetForegroundWindow(root.hwnd);
    syncMenuWatch();
    SendMessageW(root.hwnd, WM_CHANGEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEFOCUS), 0);
    if (inMenu(GetForegroundWindow())) SetFocus(GetDlgItem(root.hwnd, bodyId(0)));
    else if (observing && !outside.installed()) checkAfterFocusTransfer();
    return true;
}

} // namespace lite
