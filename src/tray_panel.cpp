#include "tray_panel.h"
#include "tray_details.h"
#include "tray_inline.h"
#include "components/features.h"
#include "i18n/text.h"
#include "panel_catalog.h"
#include "option_editor.h"
#include "option_access.h"
#include "menu_surface.h"
#include "menu_motion.h"
#include "menu_outside.h"
#include "menu_tip.h"
#include "theme_config.h"
#include "ui_canvas.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <iterator>
#include <string>
#include <unordered_set>
#include <vector>
#include <windowsx.h>

namespace lite {
namespace {

constexpr wchar_t rootClass[] = L"OkApTaskFlyout", sideClass[] = L"OkApTaskOptions";
constexpr wchar_t choiceClass[]=L"OkApTaskChoices", branchClass[]=L"OkApTaskChoiceGroup";
constexpr int dialogRow = 201, pinRow = 104, exitRow = 105;
constexpr int taskRows = static_cast<int>(std::size(trayTasks));
constexpr int commandRows[]{kPanelPauseId, kPanelOverlayId, pinRow, exitRow};
constexpr const wchar_t* categoryNames[]{L"常驻",L"日常",L"管理"};
constexpr int sideBackId=1450, choiceFirst=1500, groupFirst=1600;
constexpr int kOverlayUnlockRow = 2960, kOverlayResetPosRow = 2961;
constexpr int categoryCount=static_cast<int>(std::size(categoryNames));
constexpr UINT closeInactive = WM_APP + 80, closeAfterLeave = 1, switchAfterHover = 2;
constexpr UINT_PTR settleFocus = 3;
constexpr UINT refreshDetailRows=WM_APP+0x284;
constexpr UINT_PTR hoverHelpDelay = 4, hoverHelpExpiry = 5, rowAnim = 6;
constexpr UINT_PTR rotaryHoverTimer = 7, rotaryLeaveTimer = 8, rotaryDwellTimer = 9;
constexpr UINT helpDelayMs = 450, helpDurationMs = 30000;
constexpr int inset = 4, splitWidth = 22;

struct Popup {
    HWND hwnd{};
    HFONT font{}, smallFont{};
    bool material{};
    int scroll{}, viewportHeight{}, maxScroll{};
    bool openedLeft{};
    menu::Motion motion;
    menu::FrameBuffer frame;
    menu::SpringPill pill;
    ULONGLONG pillLastTick{};
    int ownerRow{};
    std::vector<int> rows;
    std::vector<TrayDetailRow> details;
    std::unordered_set<int> squeezedRows;
};

struct PopAnim {
    ULONGLONG started{};
    bool active{};
    bool on{};
};

Popup root, side, choices, branch;
Popup* fieldErrorPane{};
menu::RotaryState headerRotary;
int headerClickZone{};
bool headerPressedExpanded{};
ULONGLONG pageSlideStart{}, crownSparkStart{};
int pageSlideDir{1};
bool liveMouseActive{};
POINT lastCursorPos{};
bool hasLastCursor{};
struct HudAnchor {
    HWND editor{},row{};
    RECT area{},lastRow{};
    int taskId{};
    menu::Palette colors{};
    const TaskOptions* published{};
};
HudAnchor hud;
HWND timerWindow(){return hud.editor?side.hwnd:root.hwnd;}
HWND parentSurface(Popup& p){return &p==&root && hud.editor?hud.editor:p.hwnd;}
HWND parentRow(Popup& p,int id){return &p==&root && hud.editor?hud.row:GetDlgItem(p.hwnd,id);}
int hudRowId(int id) {
    for(std::size_t i=0;i<std::size(trayTasks);++i)if(trayTasks[i].id==id)return dialogRow+static_cast<int>(i);
    return id;
}
PanelPage page=PanelPage::triggers;
OptionId choiceId{};
TrayMenuProvider extension;
menu::InlineEdit inlineField;
std::wstring fieldError;
int sideOwnerRow{};
OptionList sideItems;
bool showReset{}, resetArmed{};
std::wstring activeThemePack;
theme::ModeOverride activeHudTheme{theme::ModeOverride::autoMode};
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
const menu::Palette& paneColors(const Popup& p){return hud.editor && &p!=&root && !palette.highContrast?hud.colors:palette;}
TaskOptions options{};
POINT rootAnchor{};
bool pendingHover{}, hotSplit{}, pressedSplit{}, splitClick{};
HWND hoverAnchor{};
ULONGLONG hotSince{};
PopAnim pops[taskRows]{};
TaskSwitches switches{};
PanelCommands commands{};
bool pinned{}, keyboard{};
MenuDensity menuDensity = MenuDensity::compact;
enum class StatusKind { idle, connected, waitingGame, waitingFrame, paused, editing, warning, active };
wchar_t status[80]{};
menu::StatusTone statusTone{menu::StatusTone::muted};
StatusKind statusKind{StatusKind::idle};

int px(HWND w, int dips) { return MulDiv(dips, GetDpiForWindow(w), 96); }

Popup* level(HWND hwnd) {
    for(auto* p:{&root,&side,&choices,&branch})if(hwnd && p->hwnd==hwnd)return p;
    return nullptr;
}
Popup* parentOf(const Popup& p) { return &p==&branch?&choices:&p==&choices?&side:&p==&side?&root:nullptr; }
Popup* childOf(const Popup& p) { return &p==&root?&side:&p==&side?&choices:&p==&choices?&branch:nullptr; }
const TrayDetailRow* detail(int id) {
    if(id<2500)return nullptr;
    for(auto* p:{&side,&choices,&branch})for(const auto& d:p->details)if(d.id==id)return &d;
    return nullptr;
}

const TaskEntry* taskForRow(int id) {
    const int index = id - dialogRow;
    return index >= 0 && index < taskRows ? &trayTasks[index] : nullptr;
}

const panel::PageItem* extraItem(int id) {
    for(const auto& item:panel::dailyItems) if(item.id==id) return &item;
    for(const auto& item:panel::management) if(item.id==id) return &item;
    return nullptr;
}
TaskGroup groupFor(int id) {
    if(const auto* t=taskForRow(id)) return t->group;
    if(const auto* t=extraItem(id)) return t->group;
    return TaskGroup::none;
}
bool sideLocked() { return optionsLocked(groupFor(sideOwnerRow),switches,commands); }
bool hasOptions(int id) {
    return groupFor(id)!=TaskGroup::none || panel::compactManager(id) || id == kPanelOverlayId;
}
int bodyCount() {
    if(page==PanelPage::daily) return static_cast<int>(std::size(panel::dailyItems));
    if(page==PanelPage::manage) return static_cast<int>(std::size(panel::management));
    return taskRows;
}
int bodyId(int i) {
    if(page==PanelPage::daily) return panel::dailyItems[i].id;
    if(page==PanelPage::manage) return panel::management[i].id;
    return dialogRow+i;
}
bool isJob(int id) { return id>=firstDailyId && id<firstDailyId+static_cast<int>(std::size(panel::dailyItems)); }
const OptionChoice* choice(int id) {
    const auto choices=optionChoices(choiceId);
    const int i=id-(id>=groupFirst ? groupFirst : choiceFirst);
    return i>=0 && static_cast<std::size_t>(i)<choices.size() ? &choices[i] : nullptr;
}

components::Mask missing(int id) {
    if(const auto* task=taskForRow(id))
        return switches.*task->enabled?0:components::missingRow(task->id,options,commands);
    if(const auto* item=extraItem(id)) {
        if(isJob(id) && commands.runningOneTime==id-firstDailyId+1)return 0;
        return components::missingRow(item->id,options,commands);
    }
    if(id>=choiceFirst && id<groupFirst) {
        const auto* c=choice(id);
        return c?components::missingField(choiceId,c->value,options,commands):0;
    }
    if(const auto* s=optionSpec(static_cast<OptionId>(id));s && s->editor!=EditorKind::choice)
        return components::missingField(s->id,s->isToggle()?!options.get(s->id):s->editor==EditorKind::text?1:options.get(s->id),options,commands);
    return 0;
}
bool disabled(int id) {
    if(const auto* d=detail(id))return d->disabled;
    return missing(id)!=0 || (isJob(id) && commands.runningOneTime && commands.runningOneTime!=id-firstDailyId+1);
}
bool expands(const Popup& p,int id) {
    if(&p==&root)return hasOptions(id);
    if(auto* d=detail(id))return d->kind==TrayRowKind::branch;
    auto* spec=optionSpec(static_cast<OptionId>(id));
    return (&p==&side && spec && spec->editor==EditorKind::choice) || (&p==&choices && id>=groupFirst);
}

int rowHeight() { return menuDensity == MenuDensity::touch ? 40 : 26; }

bool animationsAllowed() {
    BOOL enabled = TRUE;
    return !palette.highContrast && SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) && enabled;
}

bool checked(int id) {
    if(const auto* d=detail(id))return d->checked;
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
    if(!pane.details.empty())return static_cast<int>(pane.details.size());
    if(&pane!=&side)return static_cast<int>(pane.rows.size());
    return static_cast<int>(sideItems.count) + (showReset ? 1 : 0);
}

int idAt(const Popup& pane, int index) {
    if (&pane == &root) {
        if (index < bodyCount()) return bodyId(index);
        return commandRows[index - bodyCount()];
    }
    if(!pane.details.empty())return pane.details[index].id;
    if(&pane!=&side)return pane.rows[index];
    return static_cast<std::size_t>(index)==sideItems.count ? kResetOptionsRow : static_cast<int>(sideItems[index]);
}

const wchar_t* sourceRowText(int id) {
    if(const auto* d=detail(id))return d->label.c_str();
    if(id==static_cast<int>(OptionId::LaunchGame) && commands.launchingGame) return L"取消启动";
    if(id==firstPageId) return categoryNames[static_cast<int>(page)];
    if(id==kResetOptionsRow) return resetArmed ? L"确认恢复默认" : L"恢复默认";
    if(id==sideBackId) return L"返回";
    if(id>=choiceFirst) { const auto* c=choice(id); return c ? (id>=groupFirst ? c->group : c->label) : L""; }
    if(const auto* item=extraItem(id)) return item->name;
    if (const auto* task = taskForRow(id)) return task->name;
    if (id == kPanelOverlayId) return L"游戏浮层";
    if (id == kPanelPauseId) return commands.paused ? L"继续" : L"暂停";
    if (id == pinRow) return L"固定";
    if (id == exitRow) return L"退出";
    return optionSpec(static_cast<OptionId>(id))->label;
}

const wchar_t* rowText(int id) { return detail(id)?sourceRowText(id):i18n::tr(sourceRowText(id)); }

const wchar_t* commandHelp(const wchar_t* description, bool shortcutAvailable, const wchar_t* shortcut) {
    static std::wstring helpText;
    helpText=i18n::tr(description);
    if(i18n::lookup) helpText+=L" ";
    helpText+=i18n::tr(shortcutAvailable ? shortcut : L"快捷键不可用，可直接使用此菜单。");
    return helpText.c_str();
}

const wchar_t* rowHelp(HWND targetRow, int id) {
    static std::wstring helpText;
    auto decorate = [&](const wchar_t* body, const wchar_t* errorWhy = nullptr) -> const wchar_t* {
        const Popup* pane = targetRow ? level(GetParent(targetRow)) : nullptr;
        const bool squeezed = pane && pane->squeezedRows.count(id) != 0;
        const auto* d = detail(id);
        const auto* spec = optionSpec(static_cast<OptionId>(id));
        std::wstring val;
        if (d && !d->value.empty()) val = d->value;
        else if (spec && !spec->isToggle()) {
            if (spec->editor == EditorKind::choice) val = i18n::tr(options.choiceLabel(spec->id));
            else if (spec->editor == EditorKind::text) {
                const auto* t = options.text(spec->id);
                val = i18n::tr(t && !t->empty() ? L"已设置" : L"未设置");
            } else if (spec->editor == EditorKind::value) val = optionNumberText(*spec, options.get(spec->id));
        }
        if (!squeezed && !errorWhy) return body;
        helpText.clear();
        const wchar_t* title = rowText(id);
        if (title && *title) {
            if (!val.empty()) {
                helpText += i18n::format(L"{0}：{1}", {title, val});
            } else {
                helpText += title;
            }
            if ((errorWhy && *errorWhy) || (body && *body)) helpText += L"\n";
        }
        if (errorWhy && *errorWhy) {
            helpText += errorWhy;
            if (body && *body) helpText += L"\n";
        }
        if (body && *body) helpText += d ? body : i18n::tr(body);
        return helpText.empty() ? nullptr : helpText.c_str();
    };
    if(auto required=missing(id)) {
        static std::wstring why;
        why=components::missingReason(required);
        return decorate(why.c_str());
    }
    if(const auto* d=detail(id))return decorate(d->help.empty()?nullptr:d->help.c_str());
    if(id==firstPageId) {
        static constexpr const wchar_t* next[]{L"当前为常驻任务，点击切换到日常。",L"当前为日常任务，点击切换到管理。",L"当前为管理，点击切换到常驻任务。"};
        helpText = i18n::format(L"{0}：{1}", {i18n::tr(L"状态"), i18n::tr(*status ? status : L"待机")});
        if (!commands.lockKeyAvailable || !commands.pauseKeyAvailable) {
            helpText += L" · ";
            helpText += i18n::tr(L"快捷键被占用");
        }
        helpText += L"\n";
        helpText += i18n::tr(next[static_cast<int>(page)]);
        return helpText.c_str();
    }
    if(id==kResetOptionsRow) return resetArmed ? L"再次点击恢复此任务的默认设置。" : L"恢复此任务的默认设置，包括隐藏的调节参数。";
    if(id==sideBackId) return L"返回上一级选项。";
    if(id>=choiceFirst) return decorate(nullptr);
    if(const auto* item=extraItem(id)) return decorate(item->help);
    if (const auto* task = taskForRow(id)) {
        const wchar_t* err = nullptr;
        if (task->id == kPickupId && switches.pickup && options.collection.filterNames) {
            if (collectionRuleError(options.collection.miningBlacklist) ||
                collectionRuleError(options.collection.loggingBlacklist) ||
                collectionRuleError(options.collection.pickupBlacklist))
                err = i18n::tr(L"正则规则语法有误，请在黑名单中修正。");
        }
        if (!err && commands.non169Window && switches.*task->enabled && taskRequires16By9(task->id, options)) {
            err = i18n::tr(L"当前游戏窗口非 16:9，此任务暂不生效。");
        }
        return decorate(task->description, err);
    }
    if (id == kPanelOverlayId) {
        return commandHelp(L"在游戏内显示半透明状态胶囊；右侧展开可解锁编辑或重置位置。",
                           commands.lockKeyAvailable, L"Ctrl+Alt+F9 可锁定或解锁。");
    }
    if (id == kPanelPauseId) return commandHelp(commands.paused ? L"恢复当前已开启任务的自动操作。"
        : L"暂停所有任务的自动操作，保留每项任务的开关设置。", commands.pauseKeyAvailable, L"快捷键 Ctrl+Alt+F11。");
    if (id == pinRow) return L"固定后，切到其他窗口时面板也会保持显示。再点一次可取消固定。";
    if (id == exitRow) return L"退出托盘助手，停止所有正在运行的任务。";
    const auto* spec = optionSpec(static_cast<OptionId>(id));
    if (spec && spec->visibleInMenu()) {
        const wchar_t* err = nullptr;
        if (spec->editor == EditorKind::text) {
            if (const auto* txt = options.text(spec->id)) {
                static std::wstring ruleErr;
                if (auto e = collectionRuleError(*txt)) { ruleErr = *e; err = ruleErr.c_str(); }
            }
        } else if (id == static_cast<int>(OptionId::CollectNameFilter) && options.collection.filterNames) {
            if (collectionRuleError(options.collection.miningBlacklist) ||
                collectionRuleError(options.collection.loggingBlacklist) ||
                collectionRuleError(options.collection.pickupBlacklist))
                err = i18n::tr(L"下方黑名单正则存在语法错误。");
        }
        return decorate(spec->description, err);
    }
    return nullptr;
}

void cancelHelp(bool clearReshow = true) {
    if (clearReshow) {
        helpHiddenAt = 0;
        helpFastReshow = false;
    }
    if (helpRow && timerWindow()) {
        KillTimer(timerWindow(), hoverHelpDelay);
        KillTimer(timerWindow(), hoverHelpExpiry);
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
    if (!timerWindow() || !rowHelp(row, GetDlgCtrlID(row))) return;
    helpRow = row;
    helpFastReshow = reshow;
    const UINT delay = reshow ? 60u : helpDelayMs;
    helpDue = now + delay;
    if (!SetTimer(timerWindow(), hoverHelpDelay, delay, nullptr)) cancelHelp();
}

void showHelp(bool fadeIn = true) {
    const auto* pane=level(GetParent(helpRow));
    RECT exclude{};
    const RECT* avoid = nullptr;
    if (pane) {
        if (const auto* child = childOf(*pane); child && child->hwnd && IsWindowVisible(child->hwnd)) {
            GetWindowRect(child->hwnd, &exclude);
            avoid = &exclude;
        }
    }
    if (!help.show(helpRow, helpCursor, rowHelp(helpRow, GetDlgCtrlID(helpRow)), pane?paneColors(*pane):palette, fadeIn, avoid)) {
        cancelHelp();
        return;
    }
    helpDue = GetTickCount64() + helpDurationMs;
    if (!SetTimer(timerWindow(), hoverHelpExpiry, helpDurationMs, nullptr)) cancelHelp();
}

void tickHelp(UINT_PTR which) {
    if (!helpRow || hot != helpRow || !IsWindowVisible(helpRow) || keyboard) {
        cancelHelp();
        return;
    }
    if ((which == hoverHelpExpiry) != bool(help.window())) return;
    const auto now = GetTickCount64();
    if (now < helpDue) {
        if (!SetTimer(timerWindow(), which, static_cast<UINT>(helpDue - now), nullptr)) cancelHelp();
        return;
    }
    KillTimer(timerWindow(), which);
    if (which == hoverHelpExpiry) cancelHelp();
    else {
        const bool fade = !helpFastReshow;
        helpFastReshow = false;
        showHelp(fade);
    }
}

bool rowHasError(int id) {
    if (id == kPanelPauseId) return !commands.pauseKeyAvailable;
    if (id == kPanelOverlayId) return !commands.lockKeyAvailable;
    if (id == kGeneralRow) return commands.settingsSaveFailed;
    if (const auto* t = taskForRow(id)) {
        if (switches.*t->enabled && components::missingRow(t->id, options, commands) != 0) return true;
        if (t->id == kPickupId && switches.pickup && options.collection.filterNames) {
            if (collectionRuleError(options.collection.miningBlacklist) ||
                collectionRuleError(options.collection.loggingBlacklist) ||
                collectionRuleError(options.collection.pickupBlacklist))
                return true;
        }
        if (commands.non169Window && switches.*t->enabled && taskRequires16By9(t->id, options)) return true;
        return false;
    }
    if (isJob(id) && commands.runningOneTime == id - firstDailyId + 1 && components::missingRow(id, options, commands) != 0)
        return true;
    if (const auto* spec = optionSpec(static_cast<OptionId>(id))) {
        if (spec->editor == EditorKind::text) {
            if (const auto* txt = options.text(spec->id)) return static_cast<bool>(collectionRuleError(*txt));
        }
        if (id == static_cast<int>(OptionId::CollectNameFilter) && options.collection.filterNames) {
            return collectionRuleError(options.collection.miningBlacklist) ||
                   collectionRuleError(options.collection.loggingBlacklist) ||
                   collectionRuleError(options.collection.pickupBlacklist);
        }
    }
    return false;
}

void computePageErrors(bool out[3]) {
    out[0] = out[1] = out[2] = false;
    for (int i = 0; i < taskRows; ++i) {
        if (rowHasError(dialogRow + i)) { out[0] = true; break; }
    }
    for (int i = 0; i < static_cast<int>(std::size(panel::dailyItems)); ++i) {
        if (rowHasError(panel::dailyItems[i].id)) { out[1] = true; break; }
    }
    out[2] = commands.settingsSaveFailed || !commands.lockKeyAvailable || !commands.pauseKeyAvailable;
}

menu::LampState computeLampState(const bool pageErrors[3]) {
    if (commands.settingsSaveFailed || !commands.lockKeyAvailable || !commands.pauseKeyAvailable ||
        (statusTone == menu::StatusTone::warn && !commands.paused) ||
        pageErrors[1] || pageErrors[2])
        return menu::LampState::error;
    if (pageErrors[0]) {
        int runnable = 0, blocked = 0;
        for (int i = 0; i < taskRows; ++i) {
            const auto& t = trayTasks[i];
            if (!(switches.*t.enabled)) continue;
            if (rowHasError(dialogRow + i)) ++blocked;
            else ++runnable;
        }
        if (blocked > 0 && runnable == 0) return menu::LampState::error;
    }
    if (commands.paused) return menu::LampState::paused;
    if (commands.runningOneTime != 0) return menu::LampState::job;
    if (switches.any() || statusTone == menu::StatusTone::connected) return menu::LampState::active;
    return menu::LampState::idle;
}

const wchar_t* note(const Popup& pane) {
    if (!fieldError.empty() && (&pane == fieldErrorPane || (!fieldErrorPane && &pane == &side)))
        return fieldError.c_str();
    if (&pane != &side || !pane.details.empty()) return L"";
    if (commands.settingsSaveFailed) return L"设置保存失败";
    if (sideLocked()) return L"运行中，只读";
    const auto* owner = taskForRow(sideOwnerRow);
    return owner && owner->group == TaskGroup::starLink && !options.star.green && !options.star.yellow && !options.star.red
        ? L"全关时检测全部颜色" : L"";
}

int rowHeightAt(const Popup& pane, int index) {
    if (pane.hwnd && inlineField.window && GetParent(inlineField.window) == pane.hwnd) {
        const int id = idAt(pane, index);
        if (inlineField.isMultilineRow(GetDlgItem(pane.hwnd, id)))
            return menu::InlineEdit::multilineRowDip;
    }
    return rowHeight();
}

bool showStatusBanner() {
    if (commands.settingsSaveFailed || !commands.lockKeyAvailable || !commands.pauseKeyAvailable) return true;
    if (statusTone == menu::StatusTone::warn || commands.runningOneTime != 0) return true;
    if (!*status) return false;
    return statusKind == StatusKind::waitingFrame || statusKind == StatusKind::warning ||
           statusKind == StatusKind::active;
}

const wchar_t* bannerText() {
    if (commands.settingsSaveFailed) return i18n::tr(L"设置保存失败");
    if ((!commands.lockKeyAvailable || !commands.pauseKeyAvailable) && statusTone != menu::StatusTone::warn)
        return i18n::tr(L"快捷键被占用");
    return i18n::tr(status);
}

int rowTop(const Popup& pane, int i) {
    const bool primary = &pane == &root;
    const int hdrTop = inset + (pinned ? 4 : 1);
    const int hdrHit = menuDensity == MenuDensity::touch ? 32 : 26;
    int top = primary
        ? hdrTop + hdrHit + (showStatusBanner() ? 22 : 0)
        : inset;
    for (int k = 0; k < i; ++k) {
        top += rowHeightAt(pane, k);
        if (primary && k == bodyCount() - 1) top += 7;
    }
    return top;
}

RECT categoryBounds(LONG width) {
    const int top = inset + (pinned ? 4 : 1);
    const int hit = menuDensity == MenuDensity::touch ? 32 : 26;
    return {px(root.hwnd, inset), px(root.hwnd, top),
            std::max<LONG>(px(root.hwnd, inset) + 1, width - px(root.hwnd, inset)),
            px(root.hwnd, top + hit)};
}

int height(const Popup& pane) {
    const bool primary = &pane == &root;
    const int n = count(pane);
    const int last = n > 0 ? rowTop(pane, n - 1) + rowHeightAt(pane, n - 1) : inset;
    return last + inset + (!primary && *note(pane) ? 22 : 0);
}

// Round the two DIP edges, not the top and the height independently.
// At fractional scaling the bottom of one row must meet the top of the next.
RECT rowBounds(const Popup& pane, int index, LONG clientWidth) {
    const int dpi = GetDpiForWindow(pane.hwnd);
    const int pad = MulDiv(inset, dpi, 96);
    const int top = rowTop(pane, index);
    const int rh = rowHeightAt(pane, index);
    const int scroll=&pane==&root && index>=bodyCount()
        ? std::max(0,px(root.hwnd,height(root))-root.viewportHeight) : pane.scroll;
    return {pad, MulDiv(top, dpi, 96) - scroll, std::max<LONG>(pad + 1, clientWidth - pad),
            MulDiv(top + rh, dpi, 96) - scroll};
}

RECT taskViewport(const RECT& client) {
    return {client.left,px(root.hwnd,rowTop(root,0)),client.right,
            root.viewportHeight-px(root.hwnd,inset+static_cast<int>(std::size(commandRows))*rowHeight()+7)};
}

void invalidate(HWND hwnd) {
    if (!hwnd) return;
    HWND surface = level(hwnd) ? hwnd : GetParent(hwnd);
    if (surface) RedrawWindow(surface, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_NOCHILDREN);
}

bool pillAnimating(const Popup& pane) {
    if (!pane.hwnd || !IsWindowVisible(pane.hwnd)) return false;
    const auto& p = pane.pill;
    if (!p.initialized) return p.targetAlpha > 0.008f;
    return std::abs(p.x - p.tx) > 0.15f || std::abs(p.y - p.ty) > 0.15f ||
           std::abs(p.w - p.tw) > 0.15f || std::abs(p.h - p.th) > 0.15f ||
           std::abs(p.vx) > 0.6f || std::abs(p.vy) > 0.6f ||
           std::abs(p.alpha - p.targetAlpha) > 0.008f;
}

void syncPanePillTarget(Popup& pane) {
    if (!pane.hwnd) return;
    RECT client{};
    if (!GetClientRect(pane.hwnd, &client) || client.right <= 0) return;
    const float sc = static_cast<float>(GetDpiForWindow(pane.hwnd)) / 96.0f;

    if (&pane == &root && hot && hot == GetDlgItem(root.hwnd, firstPageId)) {
        const RECT hdr = categoryBounds(client.right);
        const float dialTop = static_cast<float>(hdr.top) + 5.0f * sc;
        const float dialBot = static_cast<float>(hdr.bottom) - 1.0f * sc;
        const float dialH = std::max(6.0f, dialBot - dialTop);
        const float vpW = std::max(12.0f, static_cast<float>(hdr.right - hdr.left) - 8.0f * sc);
        const float vcx = (hdr.left + hdr.right) * 0.5f;
        if (headerRotary.expanded && headerRotary.hotZone != 0) {
            const float shift = std::clamp(vpW * 0.34f, 28.0f * sc, 42.0f * sc);
            const float wcx = vcx + headerRotary.hotZone * shift;
            const float ww = std::clamp(vpW * 0.30f, 34.0f * sc, 56.0f * sc);
            pane.pill.setTarget(wcx - ww * 0.5f, dialTop + 1.0f * sc, ww, std::max(4.0f, dialH - 2.0f * sc),
                                5.5f * sc, 1.0f);
        } else {
            const float cw = std::clamp(vpW * 0.36f, 40.0f * sc, 64.0f * sc);
            pane.pill.setTarget(vcx - cw * 0.5f, dialTop + 0.5f * sc, cw, std::max(4.0f, dialH - 1.0f * sc),
                                6.0f * sc, 1.0f);
        }
        return;
    }

    if (hot && GetParent(hot) == pane.hwnd) {
        const int hotId = GetDlgCtrlID(hot);
        for (int i = 0; i < count(pane); ++i) {
            if (idAt(pane, i) != hotId) continue;
            const RECT b = rowBounds(pane, i, client.right);
            const bool sp = expands(pane, hotId);
            const int spW = sp ? px(pane.hwnd, splitWidth) : 0;
            if (sp && hotSplit) {
                pane.pill.setTarget(static_cast<float>(b.right - spW + 1), static_cast<float>(b.top + 1),
                                    static_cast<float>(std::max(1, spW - 2)),
                                    static_cast<float>(std::max<LONG>(1L, b.bottom - b.top - 2)), 6.0f * sc, 1.0f);
            } else {
                pane.pill.setTarget(static_cast<float>(b.left), static_cast<float>(b.top + 1),
                                    static_cast<float>(std::max<LONG>(1L, b.right - b.left - spW)),
                                    static_cast<float>(std::max<LONG>(1L, b.bottom - b.top - 2)), 6.5f * sc, 1.0f);
            }
            return;
        }
    }

    if (auto* child = childOf(pane); child && child->hwnd && IsWindowVisible(child->hwnd)) {
        for (int i = 0; i < count(pane); ++i) {
            if (idAt(pane, i) != child->ownerRow) continue;
            const RECT b = rowBounds(pane, i, client.right);
            pane.pill.setTarget(static_cast<float>(b.left), static_cast<float>(b.top + 1),
                                static_cast<float>(std::max<LONG>(1L, b.right - b.left)),
                                static_cast<float>(std::max<LONG>(1L, b.bottom - b.top - 2)), 6.5f * sc, 0.50f);
            return;
        }
    }

    pane.pill.setTarget(pane.pill.tx, pane.pill.ty, pane.pill.tw, pane.pill.th, pane.pill.tr, 0.0f);
}

void syncAllPillTargets() {
    for (auto* p : {&root, &side, &choices, &branch}) {
        if (p->hwnd) syncPanePillTarget(*p);
    }
}

ULONGLONG lastRevealTick{};
POINT lastRevealPt{};

void invalidateNearbyRevealPanes(POINT screenPt) {
    const ULONGLONG now = GetTickCount64();
    if (lastRevealTick && now >= lastRevealTick && now - lastRevealTick < 15 &&
        std::abs(screenPt.x - lastRevealPt.x) + std::abs(screenPt.y - lastRevealPt.y) < 12) {
        return;
    }
    if (lastRevealTick && screenPt.x == lastRevealPt.x && screenPt.y == lastRevealPt.y) return;
    lastRevealTick = now;
    lastRevealPt = screenPt;
    for (auto* p : {&root, &side, &choices, &branch}) {
        if (!p->hwnd || !IsWindowVisible(p->hwnd)) continue;
        RECT r{};
        if (!GetWindowRect(p->hwnd, &r)) continue;
        InflateRect(&r, px(p->hwnd, 136), px(p->hwnd, 136));
        if (PtInRect(&r, screenPt)) invalidate(p->hwnd);
    }
}

void invalidateRootHeader() {
    if (!root.hwnd || !IsWindowVisible(root.hwnd)) return;
    RECT client{};
    if (!GetClientRect(root.hwnd, &client) || client.right <= 0) return;
    RECT hdr = categoryBounds(client.right);
    RedrawWindow(root.hwnd, &hdr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_NOCHILDREN);
}

bool fastRowAnimationsRunning() {
    if (!animationsAllowed()) return false;
    const auto now = GetTickCount64();
    if (hot && now - hotSince < 80) return true;
    const auto& cfg = theme::current();
    if (root.hwnd && cfg.headerMode == theme::HeaderMode::ring && headerRotary.expandAnimStart &&
        now - headerRotary.expandAnimStart < static_cast<ULONGLONG>(cfg.headerTransitionMs))
        return true;
    if (pageSlideStart && now - pageSlideStart < 230) return true;
    if (crownSparkStart && now - crownSparkStart < 380) return true;
    for (const auto& pop : pops) {
        if (pop.active && now - pop.started < 160) return true;
    }
    for (const auto* p : {&root, &side, &choices, &branch}) {
        if (pillAnimating(*p)) return true;
    }
    return false;
}

bool crownBreathingNeeded() {
    if (!animationsAllowed() || !root.hwnd || !IsWindowVisible(root.hwnd)) return false;
    bool pageErrors[3]{};
    computePageErrors(pageErrors);
    return computeLampState(pageErrors) != menu::LampState::idle;
}

void syncRowAnimTimer() {
    if (!timerWindow()) return;
    if (fastRowAnimationsRunning()) SetTimer(timerWindow(), rowAnim, 16, nullptr);
    else if (crownBreathingNeeded()) SetTimer(timerWindow(), rowAnim, 33, nullptr);
    else KillTimer(timerWindow(), rowAnim);
}

bool inMenu(HWND window) {
    if (!window) return false;
    const HWND top = GetAncestor(window, GA_ROOT);
    return level(top)!=nullptr || (hud.editor && top==hud.editor) || inlineField.ownsIme(window);
}

void syncMenuWatch() {
    const bool needed = hud.editor?side.hwnd && IsWindowVisible(side.hwnd):!pinned && root.hwnd && IsWindowVisible(root.hwnd);
    const bool changed = needed != observing;
    if (changed) {
        observing = needed;
        ++watchSession;
        observeSince = GetTickCount();
    }
    if (needed) outside.watch(timerWindow(), side.hwnd, hud.editor?nullptr:&trayIcon,inMenu);
    else if (changed) {
        outside.stop();
        if (timerWindow()) KillTimer(timerWindow(), settleFocus);
    }
    if (changed) SendMessageW(host, kPanelTrackingChanged, 0, 0);
}

void checkAfterFocusTransfer() {
    if (observing && timerWindow()) PostMessageW(timerWindow(), closeInactive, watchSession, 0);
}

void dismissUnpinned() {
    if(hud.editor){closeHudOptions(hud.editor);return;}
    if (!observing || pinned) return;
    SendMessageW(host, kPanelDeactivating, outside.recentTrayPress(GetTickCount()), 0);
    hideTrayPanel();
}

void createFont(Popup& pane) {
    const int dpi = GetDpiForWindow(pane.hwnd);
    auto info = trayMenuFont(dpi, options.uiLanguage);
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
    GetClientRect(pane.hwnd, &client);
    if (&pane == &root) {
        const auto viewport = taskViewport(client);
        const int vpH = std::max<int>(1, viewport.bottom - viewport.top);
        const int bodyStart = rowTop(root, 0);
        const int bodyEnd = bodyCount() > 0 ? (rowTop(root, bodyCount() - 1) + rowHeightAt(root, bodyCount() - 1)) : bodyStart;
        const int bodyPx = px(root.hwnd, std::max(0, bodyEnd - bodyStart));
        pane.maxScroll = std::max(0, bodyPx - vpH);
        pane.scroll = std::clamp(pane.scroll, 0, pane.maxScroll);
        const auto b=categoryBounds(client.right);
        MoveWindow(GetDlgItem(pane.hwnd,firstPageId),b.left,b.top,b.right-b.left,b.bottom-b.top,FALSE);
    } else {
        const int content = px(pane.hwnd, height(pane));
        pane.maxScroll = std::max(0, content - pane.viewportHeight);
        pane.scroll = std::clamp(pane.scroll, 0, pane.maxScroll);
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
    if(inlineField.window && GetParent(inlineField.window)==pane.hwnd)inlineField.position();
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
    pane.material = menu::applyMaterial(pane.hwnd,paneColors(pane));
    if (pane.material && !previous) SetWindowRgn(pane.hwnd, nullptr, TRUE);
}

int measureWidth(const Popup& pane) {
    const auto& cfg = theme::current();
    int maxRowW = 0;
    if(&pane==&root) {
        // Switching pages keeps a stable, compact tray width fitting current page items and command rows.
        for(const auto& t:trayTasks) {
            const int extra=t.group==TaskGroup::none ? 38 : 35+splitWidth;
            maxRowW=std::max(maxRowW,ui::textWidth(pane.font,t.name)+px(pane.hwnd,extra));
        }
        if(i18n::lookup) {
            auto include=[&](const panel::PageItem& row) {
                maxRowW=std::max(maxRowW,ui::textWidth(pane.font,row.name)+px(pane.hwnd,hasOptions(row.id)?35+splitWidth:38));
            };
            for(const auto& row:panel::dailyItems)include(row);
            for(const auto& row:panel::management)include(row);
        }
        maxRowW = std::max(maxRowW, px(pane.hwnd, 118));
    }
    const int n = count(pane);
    for (int i = 0; i < n; ++i) {
        const int id = idAt(pane, i);
        const auto* data=detail(id);
        const int labelW = ui::textWidth(pane.font,rowText(id),data!=nullptr) + 2;
        if(data){
            const bool singleText=data->kind==TrayRowKind::text && !data->multiline;
            const int valueWidth=data->value.empty()?0:ui::textWidth(pane.smallFont,data->value.c_str(),true);
            const int trailing=singleText?std::max(valueWidth,px(pane.hwnd,70)):valueWidth;
            const int badgeW=(data->badge || (id==kScheduleRow && commands.scheduleActive))?px(pane.hwnd,12):0;
            const int leftW=data->hasImage?24:21;
            const int space=2*inset+leftW+8+(data->kind==TrayRowKind::branch?splitWidth:0)+(trailing?6:0);
            maxRowW=std::max(maxRowW,labelW+trailing+badgeW+px(pane.hwnd,space)+2);
            continue;
        }
        const bool hasBadge = rowHasError(id) || (id == kScheduleRow && commands.scheduleActive) ||
            (isJob(id) && commands.runningOneTime == id - firstDailyId + 1);
        const int badgePx = hasBadge ? px(pane.hwnd, id == kScheduleRow ? 15 : 10) : 0;
        const auto* spec = optionSpec(static_cast<OptionId>(id));
        const int extra = expands(pane,id) ? (35 + splitWidth) : (spec && !spec->isToggle() ? 68 : 38);
        maxRowW = std::max(maxRowW, labelW + badgePx + px(pane.hwnd, extra));
        if(spec && spec->editor==EditorKind::choice) {
            const auto* name=options.choiceLabel(spec->id);
            maxRowW=std::max(maxRowW,labelW+ui::textWidth(pane.smallFont,name)+px(pane.hwnd,59));
        }
    }
    if (&pane != &root && showReset) {
        maxRowW = std::max(maxRowW, ui::textWidth(pane.font, i18n::tr(L"确认恢复默认")) + px(pane.hwnd, 38));
    }
    if (&pane != &root && *note(pane)) {
        maxRowW = std::max(maxRowW, ui::textWidth(pane.smallFont ? pane.smallFont : pane.font, note(pane)) + px(pane.hwnd, 26));
    }
    const int maximum=i18n::lookup ? (hud.editor && &pane!=&root?360:320) : cfg.maxMenuWidth;
    const int minimum=std::min(cfg.minMenuWidth, maximum);
    return std::clamp(maxRowW,px(pane.hwnd,minimum),px(pane.hwnd,maximum));
}

RECT helpExcludeRect(Popup* pane);

void place(Popup& pane, bool holdPosition = false) {
    if (help.window() && helpRow && GetParent(helpRow) == pane.hwnd) cancelHelp();
    pane.motion.finish(pane.hwnd);
    POINT anchor = rootAnchor;
    RECT parent{};
    Popup* owner = parentOf(pane);
    if (owner) {
        if(owner==&root && hud.editor){
            RECT row{};if(!GetWindowRect(hud.row,&row) || !GetWindowRect(hud.editor,&parent))return;
            anchor={parent.right-1,row.top};
        }else{
            parent=owner->motion.destination(owner->hwnd);
            anchor={parent.right-1,parent.top+px(owner->hwnd,rowTop(*owner,0))};
            for(int i=0;i<count(*owner);++i) {
                if(idAt(*owner,i)==pane.ownerRow) {
                    const int s = (&*owner == &root && i >= bodyCount()) ? 0 : owner->scroll;
                    anchor.y = parent.top + px(owner->hwnd, rowTop(*owner, i)) - s;
                    break;
                }
            }
        }
    } else if (holdPosition) {
        GetWindowRect(pane.hwnd, &parent);
        anchor = {parent.left, parent.top};
    }
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (!GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    RECT work = monitor.rcWork;
    const int width = std::min<int>(measureWidth(pane), work.right - work.left);
    const int h = std::min<int>(px(pane.hwnd, height(pane)), work.bottom - work.top);
    if (&pane != &root && hud.editor) {
        RECT bounded{};
        if (IntersectRect(&bounded, &work, &hud.area) &&
            (parent.right + width <= bounded.right || parent.left - width >= bounded.left))
            work = bounded;
    }
    pane.viewportHeight = h;
    int x = anchor.x, y = anchor.y;
    if (owner) {
        const bool preferLeft = owner->openedLeft;
        const int tryRight = parent.right;
        const int tryLeft = parent.left - width;
        if (preferLeft) {
            if (tryLeft >= work.left) { x = tryLeft; pane.openedLeft = true; }
            else if (tryRight + width <= work.right) { x = tryRight; pane.openedLeft = false; }
            else { x = std::min<int>(work.right - width, parent.left + px(pane.hwnd, 28)); pane.openedLeft = false; }
        } else {
            if (tryRight + width <= work.right) { x = tryRight; pane.openedLeft = false; }
            else if (tryLeft >= work.left) { x = tryLeft; pane.openedLeft = true; }
            else { x = std::max<int>(work.left, parent.right - px(pane.hwnd, 28) - width); pane.openedLeft = true; }
        }
    } else if (!holdPosition) {
        pane.openedLeft = false;
        x -= width / 2;
        y -= h + px(pane.hwnd, 8);
        if (y < work.top) y = anchor.y + px(pane.hwnd, 8);
    }
    SetWindowPos(pane.hwnd, HWND_TOPMOST, std::clamp<LONG>(x, work.left, work.right - width),
                 std::clamp<LONG>(y, work.top, work.bottom - h), width, h, SWP_NOACTIVATE);
    layout(pane);
    if (help.window() && helpRow && IsWindowVisible(pane.hwnd)) {
        const RECT ex = helpExcludeRect(level(GetParent(helpRow)));
        help.moveTo(helpCursor, IsRectEmpty(&ex) ? nullptr : &ex);
    }
}

void scrollTo(Popup& pane, int y) {
    cancelHelp();
    pane.scroll = std::max(0, y);
    layout(pane);
    for(auto* child=childOf(pane);child && child->hwnd;child=childOf(*child))place(*child);
}

void revealRow(HWND button) {
    const HWND parent = GetParent(button);
    RECT r{};
    GetWindowRect(button, &r);
    MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&r), 2);
    auto* own=level(parent);if(!own)return;
    Popup& pane=*own;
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

void stopLeaveTimer() { if (timerWindow()) KillTimer(timerWindow(), closeAfterLeave); }
void stopHoverTimer() {
    if (pendingHover && timerWindow()) KillTimer(timerWindow(), switchAfterHover);
    pendingHover = false;
    hoverAnchor=nullptr;
}
void armLeaveTimer() {
    if (timerWindow() && side.hwnd && !keyboard) SetTimer(timerWindow(), closeAfterLeave, 320, nullptr);
}

void closePane(Popup& pane,bool focus=false) {
    if(!pane.hwnd)return;
    auto* parent=parentOf(pane);
    HWND source=parent?parentRow(*parent,pane.ownerRow):nullptr;
    if(auto* child=childOf(pane);child && child->hwnd)closePane(*child);
    if(inlineField.window && GetParent(inlineField.window)==pane.hwnd)inlineField.finish(true,true,false);
    if(fieldErrorPane == &pane) { fieldErrorPane = nullptr; fieldError.clear(); }
    if(helpRow && GetParent(helpRow)==pane.hwnd)cancelHelp();
    DestroyWindow(pane.hwnd);
    if(&pane==&side && hud.editor){auto editor=hud.editor;hud={};syncMenuWatch();PostMessageW(editor,kHudOptionsChanged,0,0);}
    if(source && IsWindow(source)){
        invalidate(source);
        if(focus){SetForegroundWindow(GetParent(source));SetFocus(source);}
    }
}
void closeSide(bool focus=false) {
    stopHoverTimer();stopLeaveTimer();
    resetArmed = false;
    closePane(side,focus);fieldError.clear();
}
bool createPane(Popup& pane, POINT anchor);
void cyclePage(int delta);
constexpr int firstPack=kFirstComponentRow, firstPackAction=2700;
bool componentDetails(int owner,std::vector<TrayDetailRow>& out) {
    using namespace components;
    if(owner==kComponentsRow){
        for(const auto& pack:catalog()){
            bool installed=(commands.installedComponents&bit(pack.id))!=0;
            const bool busy = commands.busyComponent==static_cast<int>(pack.id);
            const auto bytes=pack.downloadBytes;
            auto size=bytes>=1048576?std::to_wstring((bytes+524288)/1048576)+L" MiB":std::to_wstring((bytes+512)/1024)+L" KiB";
            auto helpStr = i18n::tr(installed ? L"已安装" : L"未安装") + std::wstring(L" · ") + size;
            std::uint8_t badge = 0;
            if(commands.componentFeedback) {
                const auto& fb=commands.componentFeedback(static_cast<int>(pack.id));
                if(!fb.empty()) {
                    helpStr+=L" · "+i18n::display(fb);
                }
            }
            std::wstring val;
            if (busy) val = i18n::tr(L"处理中");
            else if (installed) val = i18n::tr(L"已安装");
            else val = size;
            if (busy) badge = static_cast<std::uint8_t>(menu::RightBadge::updateDot);
            else if (installed && badge == 0) badge = static_cast<std::uint8_t>(menu::RightBadge::okDot);
            out.push_back({componentRowId(pack.id),TrayRowKind::branch,i18n::tr(pack.name.c_str()),
                           std::move(val), std::move(helpStr), installed, false, false, false, badge});
        }
        return true;
    }
    if(owner<firstPack || owner>=firstPack+32)return false;
    auto id=static_cast<PackId>(owner-firstPack);
    auto* pack=package(id);if(!pack)return false;
    bool installed=(commands.installedComponents&bit(id))!=0, busy=commands.busyComponent>=0;
    auto add=[&](PanelComponentAction act,const wchar_t* name,bool block){
        out.push_back({firstPackAction+static_cast<int>(id)*8+static_cast<int>(act),TrayRowKind::action,
                       i18n::tr(name),{},{},false,block});
    };
    if(commands.busyComponent==static_cast<int>(id))add(PanelComponentAction::cancel,L"取消",false);
    else {
        add(installed?PanelComponentAction::repair:PanelComponentAction::install,installed?L"修复":L"安装",busy);
        add(PanelComponentAction::local,L"从本地安装",busy);
        if(installed)add(PanelComponentAction::remove,L"卸载",busy);
    }
    return true;
}
bool detailList(int row,std::vector<TrayDetailRow>& out) {
    if(row==kPanelOverlayId){
        out.push_back({kOverlayUnlockRow,TrayRowKind::action,
                       i18n::tr(commands.overlayEditing ? L"锁定浮层" : L"解锁浮层"),
                       commands.lockKeyAvailable ? L"Ctrl+Alt+F9" : std::wstring{},
                       i18n::tr(commands.overlayEditing ? L"锁定面板并恢复操作游戏。" : L"解锁后可以拖动状态条、选择任务或调整设置。"),
                       false,false});
        out.push_back({kOverlayResetPosRow,TrayRowKind::action,
                       i18n::tr(L"重置浮层位置"),{},
                       i18n::tr(L"将游戏内浮层恢复到左侧默认位置。"),
                       false,false});
        return true;
    }
    if(componentDetails(row,out) || (extension.children && extension.children(extension.context,row,out)))return true;
    if(!panel::compactManager(row))return false;
    const auto missing=components::missingRow(row,options,commands);
    const auto* item=extraItem(row);
    out.push_back({2980,TrayRowKind::action,item?i18n::tr(item->name):L"",i18n::tr(L"不可用"),missing?components::missingReason(missing):std::wstring{},false,true});
    return true;
}
bool addRow(HWND parent,int id);
void openNext(Popup& parent,int id,bool focus) {
    auto* next=childOf(parent);
    if(!next || !parentSurface(parent) || !expands(parent,id))return;
    stopHoverTimer();stopLeaveTimer();
    if(!next->hwnd || next->ownerRow!=id){
        if(inlineField.window && !inlineField.finish(true,false,false))return;
        std::vector<TrayDetailRow> details;
        std::vector<int> rows;
        OptionList optionsList;
        auto field=choiceId;
        const bool dynamic=panel::compactManager(id) || id==kPanelOverlayId || detail(id);
        if(dynamic){
            if(!detailList(id,details) || details.empty()){closePane(*next);return;}
        }else if(&parent==&root){
            optionsList=optionsFor(groupFor(id),options);
            if(!optionsList.count){closePane(*next);return;}
        }else{
            const wchar_t* group=nullptr;
            if(&parent==&side)field=static_cast<OptionId>(id);
            else{const auto* c=choice(id);if(!c)return;group=c->group;}
            const auto list=optionChoices(field);
            if(list.empty())return;
            const bool grouped=(&parent==&side && list[0].group);
            for(std::size_t i=0;i<list.size();++i){
                const auto* g=list[i].group;
                if(grouped){if(g && (!i || !list[i-1].group || std::wcscmp(g,list[i-1].group)!=0))rows.push_back(groupFirst+static_cast<int>(i));}
                else if(!group || (g && std::wcscmp(group,g)==0))rows.push_back(choiceFirst+static_cast<int>(i));
            }
            if(rows.empty())return;
        }
        std::vector<int> previous;
        const bool reuse=next->hwnd!=nullptr;
        bool refocus=false;
        if(reuse){
            if(auto* nested=childOf(*next);nested && nested->hwnd)closePane(*nested);
            for(int i=0;i<count(*next);++i)previous.push_back(idAt(*next,i));
            refocus=GetFocus() && IsChild(next->hwnd,GetFocus());
            invalidate(parentRow(parent,next->ownerRow));
            if (helpRow && GetParent(helpRow) == next->hwnd) cancelHelp();
        }
        next->details=std::move(details);next->rows=std::move(rows);next->ownerRow=id;next->scroll=0;
        choiceId=field;
        if(&parent==&root){sideOwnerRow=id;sideItems=optionsList;showReset=!dynamic && groupModified(options,groupFor(id));resetArmed=false;fieldError.clear();}
        if(reuse){
            for(int i=0;i<count(*next);++i){
                int current=idAt(*next,i);
                if(auto row=GetDlgItem(next->hwnd,current))SetWindowTextW(row,rowText(current));
                else if(!addRow(next->hwnd,current)){closePane(*next);return;}
                previous.erase(std::remove(previous.begin(),previous.end(),current),previous.end());
            }
            for(int old:previous)DestroyWindow(GetDlgItem(next->hwnd,old));
            SetWindowTextW(next->hwnd,rowText(id));
            place(*next);
            if(refocus && !IsChild(next->hwnd,GetFocus()))SetFocus(GetDlgItem(next->hwnd,idAt(*next,0)));
        } else {
            RECT origin{};GetWindowRect(parentSurface(parent),&origin);
            if(!createPane(*next,{origin.right,origin.top})){next->rows.clear();next->details.clear();return;}
        }
        invalidate(parentRow(parent,id));
    }
    if(focus && count(*next)){
        SetForegroundWindow(next->hwnd);SetFocus(GetDlgItem(next->hwnd,idAt(*next,0)));
    }
}
void openSide(int row,bool focus){openNext(root,row,focus);}
void hoverNext(HWND row) {
    auto* p=level(GetParent(row));if(!p || inlineField.window)return;
    auto* child=childOf(*p);if(!child)return;
    const int id=GetDlgCtrlID(row);
    if(child->hwnd && child->ownerRow==id){stopHoverTimer();stopLeaveTimer();return;}
    if(!child->hwnd && !expands(*p,id)){stopHoverTimer();return;}
    UINT delay = 100;
    if (child->hwnd && hasLastCursor) {
        POINT cur{};
        RECT cr{};
        if (GetCursorPos(&cur) && GetWindowRect(child->hwnd, &cr)) {
            const int dx = cur.x - lastCursorPos.x;
            const bool towardRight = !child->openedLeft && cr.left >= cur.x && dx > 1;
            const bool towardLeft = child->openedLeft && cr.right <= cur.x && dx < -1;
            if (towardRight || towardLeft) delay = 320;
        }
    }
    if(!pendingHover || hoverAnchor!=row){
        stopHoverTimer();pendingHover=true;hoverAnchor=row;
        if(!SetTimer(timerWindow(),switchAfterHover,delay,nullptr)){
            stopHoverTimer();if(expands(*p,id))openNext(*p,id,false);else closePane(*child);
        }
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
    auto* p=level(GetParent(w));if(!p)return;Popup& pane=*p;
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

void cyclePage(int delta);
bool finishInline(bool commit, bool cancelInvalid, bool focusRow) {
    Popup* pane = inlineField.window ? level(GetParent(inlineField.window)) : nullptr;
    const bool wasMultiline = pane && inlineField.row && inlineField.isMultilineRow(inlineField.row);
    const bool ok = inlineField.finish(commit, cancelInvalid, focusRow);
    if (pane && pane->hwnd && wasMultiline) {
        place(*pane, pane == &root);
        for (auto* c = childOf(*pane); c && c->hwnd; c = childOf(*c)) place(*c);
    }
    return ok;
}

RECT helpExcludeRect(Popup* pane) {
    RECT r{};
    if (pane) {
        if (const auto* child = childOf(*pane); child && child->hwnd && IsWindowVisible(child->hwnd))
            GetWindowRect(child->hwnd, &r);
    }
    return r;
}

void rotateHeader(int dir, bool fromMouse) {
    const ULONGLONG now = GetTickCount64();
    if (fromMouse) {
        headerRotary.lockedZone = dir;
        headerRotary.cooldownUntil = now + 440;
        headerRotary.pendingZone = 0;
        headerRotary.dwellStart = 0;
        if (timerWindow()) KillTimer(timerWindow(), rotaryDwellTimer);
    }
    cyclePage(dir < 0 ? -1 : 1);
}

LRESULT CALLBACK buttonProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if(hud.editor && root.hwnd && GetParent(w)==root.hwnd &&
       (msg==WM_MOUSEMOVE || msg==WM_KEYDOWN || msg==BM_CLICK || msg==WM_LBUTTONDOWN))closeHudOptions(hud.editor);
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
    if (msg == WM_MOUSEWHEEL && id == firstPageId) {
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        if (delta) rotateHeader(delta < 0 ? 1 : -1, false);
        return 0;
    }
    if (msg == BM_CLICK) {
        SendMessageW(GetParent(w), WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), reinterpret_cast<LPARAM>(w));
        return 0;
    } else if (msg == WM_MOUSEMOVE && !touchMessage()) {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ClientToScreen(w, &pt);
        helpCursor = pt;
        liveMouseActive = true;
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
            syncAllPillTargets();
            invalidate(w);
            syncRowAnimTimer();
        }
        if (id == firstPageId) {
            const auto& cfg = theme::current();
            const ULONGLONG now = GetTickCount64();
            headerRotary.hovered = true;
            if (timerWindow()) KillTimer(timerWindow(), rotaryLeaveTimer);
            if (!headerRotary.expanded && cfg.headerMode == theme::HeaderMode::ring) {
                if (cfg.ringHoverDelayMs <= 0) {
                    headerRotary.expandStartVal = headerRotary.currentExpand(now, cfg.headerTransitionMs, animationsAllowed());
                    headerRotary.expanded = true;
                    headerRotary.expandAnimStart = now;
                    syncAllPillTargets();
                    invalidate(root.hwnd);
                    syncRowAnimTimer();
                } else if (timerWindow()) {
                    SetTimer(timerWindow(), rotaryHoverTimer, static_cast<UINT>(cfg.ringHoverDelayMs), nullptr);
                }
            } else if (headerRotary.expanded) {
                RECT rc{};
                GetClientRect(w, &rc);
                const float sc = static_cast<float>(GetDpiForWindow(w)) / 96.0f;
                const int zone = headerRotary.zoneAt(GET_X_LPARAM(lp), px(w, 4),
                                                     std::max(px(w, 5), static_cast<int>(rc.right) - px(w, 4)), sc);
                if (headerRotary.hotZone != zone) {
                    headerRotary.hotZone = zone;
                    syncAllPillTargets();
                    invalidate(root.hwnd);
                    syncRowAnimTimer();
                }
                if (zone == 0) {
                    headerRotary.lockedZone = 0;
                    headerRotary.pendingZone = 0;
                    headerRotary.dwellStart = 0;
                    if (timerWindow()) KillTimer(timerWindow(), rotaryDwellTimer);
                } else if (cfg.ringAutoCenterMs > 0 && zone != headerRotary.lockedZone && now >= headerRotary.cooldownUntil &&
                           (zone != headerRotary.pendingZone || !headerRotary.dwellStart)) {
                    headerRotary.pendingZone = zone;
                    headerRotary.dwellStart = now;
                    if (timerWindow()) SetTimer(timerWindow(), rotaryDwellTimer, static_cast<UINT>(cfg.ringAutoCenterMs), nullptr);
                }
            }
        }
        invalidateNearbyRevealPanes(pt);
        if(GetParent(w)!=root.hwnd || expands(root,id))stopLeaveTimer();
        else armLeaveTimer();
        hoverNext(w);
        POINT realCur{};
        if (GetCursorPos(&realCur)) { lastCursorPos = realCur; hasLastCursor = true; }
        if (help.window()) {
            const RECT ex = helpExcludeRect(level(GetParent(w)));
            const RECT* avoid = IsRectEmpty(&ex) ? nullptr : &ex;
            if (helpRow == w) {
                help.moveTo(helpCursor, avoid);
            } else if (rowHelp(w, id)) {
                KillTimer(timerWindow(), hoverHelpDelay);
                KillTimer(timerWindow(), hoverHelpExpiry);
                helpRow = w;
                showHelp(false);
            } else {
                cancelHelp(true);
            }
        } else if (entered) {
            scheduleHelp(w);
        }
    } else if (msg == WM_MOUSELEAVE || msg == WM_NCDESTROY) {
        if (id == firstPageId) {
            headerRotary.hovered = false;
            headerRotary.hotZone = 0;
            headerRotary.pendingZone = 0;
            headerRotary.dwellStart = 0;
            if (timerWindow()) {
                KillTimer(timerWindow(), rotaryHoverTimer);
                KillTimer(timerWindow(), rotaryDwellTimer);
                if (msg == WM_MOUSELEAVE && headerRotary.expanded)
                    SetTimer(timerWindow(), rotaryLeaveTimer, 180, nullptr);
                else {
                    headerRotary.expanded = false;
                    headerRotary.lockedZone = 0;
                }
            }
        }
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
            syncAllPillTargets();
            syncRowAnimTimer();
        }
        if (msg == WM_MOUSELEAVE) {
            if (hoverAnchor==w) stopHoverTimer();
            invalidate(w);
            armLeaveTimer();
        }
        if (msg == WM_NCDESTROY && pressedRow == w) { pressedRow = nullptr; pressedSplit = false; }
    } else if (msg == WM_LBUTTONDOWN) {
        pressedRow = w;
        pressedSplit = inSplit(w, GET_X_LPARAM(lp));
        headerClickZone = 0;
        headerPressedExpanded = false;
        if (id == firstPageId && headerRotary.expanded) {
            headerPressedExpanded = true;
            RECT rc{};
            GetClientRect(w, &rc);
            const float sc = static_cast<float>(GetDpiForWindow(w)) / 96.0f;
            headerClickZone = headerRotary.zoneAt(GET_X_LPARAM(lp), px(w, 4),
                                                  std::max(px(w, 5), static_cast<int>(rc.right) - px(w, 4)), sc);
        }
    } else if (msg == WM_LBUTTONUP) {
        splitClick = (pressedRow == w && pressedSplit && inSplit(w, GET_X_LPARAM(lp)));
        pressedRow = nullptr;
        pressedSplit = false;
        const auto result = CallWindowProcW(originalButton, w, msg, wp, lp);
        splitClick = false;
        headerClickZone = 0;
        headerPressedExpanded = false;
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
        if (wp == VK_RIGHT) {
            if(auto* p=level(GetParent(w));p && expands(*p,id)){openNext(*p,id,true);return 0;}
        }
        if (wp == VK_LEFT || wp == VK_ESCAPE) {
            auto* p=level(GetParent(w));
            if(p && p!=&root)closePane(*p,true);
            else if (side.hwnd) closeSide(true);
            else if (wp == VK_ESCAPE) hideTrayPanel();
            return 0;
        }
        if (const auto* task = taskForRow(id); wp == VK_SPACE && task) {
            if (!(lp & (1L << 30)) && !disabled(id)) SendMessageW(host, kPanelToggle, task->id, 0);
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
    headerRotary.page=static_cast<int>(page);
    pageSlideStart = GetTickCount64();
    crownSparkStart = pageSlideStart;
    pageSlideDir = delta < 0 ? -1 : 1;
    root.scroll=0;
    for(int i=0; i<bodyCount(); ++i) if(!addRow(root.hwnd,bodyId(i))) { hideTrayPanel(); return; }
    SetDlgItemTextW(root.hwnd,firstPageId,rowText(firstPageId));
    place(root,true);
    syncAllPillTargets();
    syncRowAnimTimer();
    SendMessageW(host,kPanelPageChanged,static_cast<WPARAM>(page),0);
}

void paintRootHeader(HDC dc, const RECT& client, bool printing, bool liveFx) {
    const auto& palette = paneColors(root);
    const bool material = root.material && !printing;
    const float opacity = printing ? 1.0f : root.motion.opacity();
    const HWND category = GetDlgItem(root.hwnd, firstPageId);
    const RECT hdrRect = categoryBounds(client.right);
    const auto now = GetTickCount64();
    const float sc = static_cast<float>(GetDpiForWindow(root.hwnd)) / 96.0f;
    bool pageErrors[3]{};
    computePageErrors(pageErrors);
    const menu::LampState lamp = computeLampState(pageErrors);
    headerRotary.page = static_cast<int>(page);
    float pageSlidePx = 0.0f;
    if (liveFx && pageSlideStart && now >= pageSlideStart && now - pageSlideStart < 210) {
        const float u = 1.0f - static_cast<float>(now - pageSlideStart) / 210.0f;
        pageSlidePx = static_cast<float>(pageSlideDir) * (u * u * u) * 20.0f * sc;
    }
    float crownSpark = 1.0f;
    if (liveFx && crownSparkStart && now >= crownSparkStart && now - crownSparkStart < 360) {
        crownSpark = static_cast<float>(now - crownSparkStart) / 360.0f;
    }
    const wchar_t* labels[3]{i18n::tr(categoryNames[0]), i18n::tr(categoryNames[1]), i18n::tr(categoryNames[2])};
    menu::drawRotaryHeader(dc, hdrRect, root.hwnd, palette, material, labels, headerRotary, lamp, true, pageErrors,
                           root.font, root.smallFont ? root.smallFont : root.font,
                           keyboard && GetFocus() == category, now, liveFx, opacity,
                           pageSlidePx, liveFx, crownSpark, pageSlideDir,
                           liveFx ? &root.pill : nullptr);
}

void paintExtras(Popup& pane, HDC dc, bool printing, bool liveFx) {
    const auto& palette=paneColors(pane);
    RECT r{};
    GetClientRect(pane.hwnd, &r);
    const bool material = pane.material && !printing;
    const float opacity = printing ? 1.0f : pane.motion.opacity();
    if (&pane == &root) {
        const RECT hdrRect=categoryBounds(r.right);
        paintRootHeader(dc, r, printing, liveFx);
        if (showStatusBanner()) {
            const float sc = static_cast<float>(GetDpiForWindow(pane.hwnd)) / 96.0f;
            const RECT ban{px(pane.hwnd, inset), hdrRect.bottom + px(pane.hwnd, 2),
                           r.right - px(pane.hwnd, inset), hdrRect.bottom + px(pane.hwnd, 20)};
            ui::Canvas bc(dc, pane.frame.pixels(), pane.frame.width(), pane.frame.height());
            const bool err = commands.settingsSaveFailed || !commands.lockKeyAvailable || !commands.pauseKeyAvailable ||
                             statusTone == menu::StatusTone::warn;
            const COLORREF banCol = palette.highContrast
                ? GetSysColor(COLOR_HIGHLIGHT)
                : (err ? (palette.error != CLR_INVALID ? palette.error : RGB(248, 113, 113))
                       : (palette.accent != CLR_INVALID ? palette.accent : RGB(63, 169, 245)));
            const unsigned banAlpha = static_cast<unsigned>(std::lround((palette.highContrast ? 255.0f : 34.0f) * opacity));
            bc.fillRound(ban, 4.0f * sc, banCol, banAlpha);
            const COLORREF txtCol = palette.highContrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : banCol;
            bc.text({ban.left + px(pane.hwnd, 6), ban.top, ban.right - px(pane.hwnd, 6), ban.bottom},
                    bannerText(), pane.smallFont ? pane.smallFont : pane.font, txtCol,
                    DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX,
                    static_cast<unsigned>(std::lround(255.0f * opacity)), true);
        }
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
        look.fullLeft = true;
        menu::drawMenuRow(item, palette, material, look, pane.smallFont ? pane.smallFont : pane.font, opacity);
    }
}

void paintFrame(Popup& pane, HDC target, bool printing, const RECT* dirtyRect = nullptr) {
    const auto& palette=paneColors(pane);
    RECT client{};
    if (!GetClientRect(pane.hwnd, &client) || client.right <= 0 || client.bottom <= 0) return;
    const bool anim = animationsAllowed();
    const bool liveFx = !printing && anim && !palette.highContrast;
    // Fast-path: header-only crown breathing / rotary refresh reuses the warm frame buffer
    // without re-measuring or repainting any body rows.
    if (!printing && &pane == &root && dirtyRect && !IsRectEmpty(dirtyRect) &&
        pane.frame.pixels() && pane.frame.width() == client.right && pane.frame.height() == client.bottom) {
        const RECT hdr = categoryBounds(client.right);
        if (dirtyRect->top >= hdr.top && dirtyRect->bottom <= hdr.bottom &&
            dirtyRect->left >= hdr.left && dirtyRect->right <= hdr.right) {
            const HDC dc = pane.frame.begin(target, client.right, client.bottom);
            if (dc) {
                paintRootHeader(dc, client, false, liveFx);
                const int bw = std::max<int>(0, dirtyRect->right - dirtyRect->left);
                const int bh = std::max<int>(0, dirtyRect->bottom - dirtyRect->top);
                if (bw > 0 && bh > 0) {
                    BitBlt(target, dirtyRect->left, dirtyRect->top, bw, bh, dc, dirtyRect->left, dirtyRect->top, SRCCOPY);
                }
                return;
            }
        }
    }
    const HDC frame = pane.frame.begin(target, client.right, client.bottom);
    const HDC dc = frame ? frame : target;
    const float opacity = printing ? 1.0f : pane.motion.opacity();
    const float paneScale = static_cast<float>(GetDpiForWindow(pane.hwnd)) / 96.0f;
    menu::paintSurface(pane.hwnd, dc, palette, pane.material, printing, opacity);
    if (liveFx && pane.frame.pixels() && pane.pill.alpha > 0.01f) {
        ui::Canvas pillCanvas(dc, pane.frame.pixels(), pane.frame.width(), pane.frame.height());
        menu::paintSpringPill(pillCanvas, pane.pill, palette, pane.material, paneScale, opacity);
    }
    paintExtras(pane, dc, printing, liveFx);
    pane.squeezedRows.clear();
    HWND focused = GetFocus();
    const auto now = GetTickCount64();

    for (int i = 0; i < count(pane); ++i) {
        const RECT bounds = rowBounds(pane, i, client.right);
        const bool body=&pane==&root && i<bodyCount();
        const RECT viewport=body ? taskViewport(client) : client;
        if (bounds.bottom <= viewport.top || bounds.top >= viewport.bottom) continue;
        const int id = idAt(pane, i);
        HWND row = GetDlgItem(pane.hwnd, id);
        if (!row) continue;

        if (inlineField.row == row && inlineField.isMultilineRow(row)) {
            const int saved = body ? SaveDC(dc) : 0;
            if (saved) IntersectClipRect(dc, viewport.left, viewport.top, viewport.right, viewport.bottom);
            const float sc = static_cast<float>(GetDpiForWindow(pane.hwnd)) / 96.0f;
            ui::Canvas c(dc, pane.frame.pixels(), pane.frame.width(), pane.frame.height());
            c.setClip(bounds);
            c.fillRound(bounds, 6.0f * sc, palette.hover, palette.highContrast ? 255 : 85);
            const COLORREF accCol = palette.accent != CLR_INVALID ? palette.accent : RGB(63, 169, 245);
            const COLORREF errCol = palette.error != CLR_INVALID ? palette.error : RGB(248, 113, 113);
            const bool hasErr = !fieldError.empty() || rowHasError(id);
            const int headH = px(pane.hwnd, 20);
            const wchar_t* hint = L"Shift+Enter";
            const int hw = ui::textWidth(pane.smallFont ? pane.smallFont : pane.font, hint);
            c.text({bounds.left + px(pane.hwnd, 7), bounds.top, bounds.right - px(pane.hwnd, 10) - hw, bounds.top + headH},
                   rowText(id), pane.smallFont ? pane.smallFont : pane.font, palette.highContrast ? palette.ink : accCol,
                   DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
            c.text({bounds.right - px(pane.hwnd, 7) - hw, bounds.top, bounds.right - px(pane.hwnd, 7), bounds.top + headH},
                   hint, pane.smallFont ? pane.smallFont : pane.font, palette.muted,
                   DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
            const RECT box{bounds.left + px(pane.hwnd, 4), bounds.top + headH, bounds.right - px(pane.hwnd, 4), bounds.bottom - px(pane.hwnd, 3)};
            c.strokeRound(box, 4.0f * sc, std::max(1.0f, sc), hasErr ? errCol : accCol, 220);
            c.clearClip();
            if (saved) RestoreDC(dc, saved);
            continue;
        }

        DRAWITEMSTRUCT item{};
        item.CtlType = ODT_BUTTON;
        item.CtlID = static_cast<UINT>(id);
        item.hwndItem = row;
        item.hDC = dc;
        item.rcItem = bounds;

        bool rowSqueezed = false;
        menu::RowLook look;
        look.label = rowText(id);
        look.outSqueezed = &rowSqueezed;
        auto* nested=childOf(pane);const bool expanded=nested&&nested->hwnd&&nested->ownerRow==id;
        look.selected = hot == row || (SendMessageW(row, BM_GETSTATE, 0, 0) & BST_PUSHED) || expanded;
        look.selectedAlpha = (hot == row && anim)
            ? std::min(1.0f, static_cast<float>(now - hotSince) / 80.0f) : 1.0f;
        look.keyboardFocus = keyboard && focused == row;

        std::wstring value;
        int iw{}, ih{};
        const std::uint32_t* avPixels{};
        if(expands(pane,id)) {
            look.split=true; look.splitHot=(hot==row && hotSplit) || (id==sideOwnerRow && side.hwnd);
        }
        if(const auto* d=detail(id)) {
            look.literal=true;
            const bool isComponentPack = id >= firstPack && id < firstPack + 32;
            if (isComponentPack) {
                look.mark = menu::RowMark::none;
            } else if (d->kind == TrayRowKind::toggle) {
                look.mark = d->checked ? menu::RowMark::boxOn : menu::RowMark::boxOff;
            } else if (d->kind == TrayRowKind::choice) {
                look.mark = d->checked ? menu::RowMark::radioOn : menu::RowMark::radioOff;
            } else {
                look.mark = menu::RowMark::none;
            }
            look.trailing=d->value.empty() ? (d->kind==TrayRowKind::text ? i18n::tr(L"输入") : nullptr) : d->value.c_str();
            look.trailingFont=pane.smallFont;
            if (d->badge) look.rightBadge = static_cast<menu::RightBadge>(d->badge);
            if (d->hasImage && extension.image) {
                avPixels = extension.image(extension.context, id, iw, ih);
                if (avPixels && iw > 0 && ih > 0) {
                    look.avatarPixels = avPixels;
                    look.avatarW = iw;
                    look.avatarH = ih;
                }
            }
        } else if (taskForRow(id)) {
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
            if (commands.runningOneTime == job) look.rightBadge = menu::RightBadge::runningDot;
        } else if (extraItem(id)) {
            look.mark = menu::RowMark::none;
        } else if (id == kPanelOverlayId) {
            look.mark = commands.overlayEnabled ? menu::RowMark::boxOn : menu::RowMark::boxOff;
            if (commands.overlayEnabled && commands.overlayEditing) {
                value = i18n::tr(L"编辑中");
                look.trailing = value.c_str();
                look.trailingFont = pane.smallFont;
                look.trailingColor = palette.light ? RGB(194, 124, 18) : RGB(242, 180, 90);
            }
        } else if (id == kPanelPauseId) {
            const COLORREF amber = palette.light ? RGB(194, 124, 18) : RGB(242, 180, 90);
            look.mark = commands.paused ? menu::RowMark::play : menu::RowMark::pause;
            if (commands.paused && !palette.highContrast) look.markColor = amber;
        } else if (id == pinRow) {
            look.mark = pinned ? menu::RowMark::check : menu::RowMark::none;
        } else if (id == exitRow) {
            look.mark = menu::RowMark::none;
        } else if (id == kResetOptionsRow) {
            look.mark = menu::RowMark::none;
            if (resetArmed && !palette.highContrast) {
                look.trailing = L"!";
                look.trailingFont = pane.smallFont;
                look.trailingColor = palette.warn != CLR_INVALID ? palette.warn : (palette.light ? RGB(194, 124, 18) : RGB(242, 180, 90));
            }
        } else if (id >= choiceFirst && id < groupFirst) {
            look.mark = checked(id) ? menu::RowMark::radioOn : menu::RowMark::radioOff;
        } else if (id >= groupFirst) {
            look.mark = menu::RowMark::none;
        } else if(id==sideBackId) {
            look.mark=menu::RowMark::back;
        } else if (const auto* spec=optionSpec(static_cast<OptionId>(id)); spec && spec->editor==EditorKind::command) {
            look.mark = menu::RowMark::none;
        } else if (const auto* spec = optionSpec(static_cast<OptionId>(id)); spec && !spec->isToggle()) {
            look.mark = menu::RowMark::none;
            if(spec->editor==EditorKind::choice) value=options.choiceLabel(spec->id);
            else if(spec->editor==EditorKind::text) {
                const auto* text=options.text(spec->id);
                value=text && !text->empty() ? L"已设置" : L"未设置";
            } else value=optionNumberText(*spec,options.get(spec->id));
            look.trailing = value.c_str();
            look.trailingFont = pane.smallFont;
        } else if (const auto* spec = optionSpec(static_cast<OptionId>(id)); spec && spec->isToggle()) {
            look.mark = checked(id) ? menu::RowMark::boxOn : menu::RowMark::boxOff;
        } else {
            look.mark = menu::RowMark::none;
        }

        if (id == kScheduleRow && commands.scheduleActive && look.rightBadge == menu::RightBadge::none) {
            look.rightBadge = menu::RightBadge::alarm;
        }
        if (rowHasError(id)) {
            look.rightBadge = menu::RightBadge::errorDot;
        }

        if(&pane!=&root && !detail(id) && sideLocked() && id!=sideBackId && id<groupFirst) {
            const auto* spec=optionSpec(static_cast<OptionId>(id));
            look.disabled=!spec || (spec->editor!=EditorKind::text && spec->editor!=EditorKind::choice);
        }
        look.disabled|=disabled(id);
        if(inlineField.row==row && inlineField.window) {
            look.trailing=nullptr;
            RECT input{};GetWindowRect(inlineField.window,&input);
            MapWindowPoints(nullptr,pane.hwnd,reinterpret_cast<POINT*>(&input),2);
            look.editInset=std::max<int>(0,bounds.right-input.left+px(pane.hwnd,2));
        }
        const int saved=body ? SaveDC(dc) : 0;
        if(saved) IntersectClipRect(dc,viewport.left,viewport.top,viewport.right,viewport.bottom);
        if (liveFx) {
            look.suppressHoverFill = true;
            look.sharedPill = &pane.pill;
            if (body && pageSlideStart && now >= pageSlideStart) {
                const ULONGLONG delay = static_cast<ULONGLONG>(std::min(i, 6)) * 14u;
                const ULONGLONG el = now - pageSlideStart;
                if (el < delay + 175u) {
                    const float localT = el <= delay ? 0.0f : std::clamp(static_cast<float>(el - delay) / 175.0f, 0.0f, 1.0f);
                    const float u = 1.0f - localT;
                    look.contentOffsetX = static_cast<int>(std::lround(pageSlideDir * (u * u * u) * 18.0f * paneScale));
                }
            }
        }
        menu::drawMenuRow(item, palette, pane.material && !printing, look, pane.font, opacity);
        if (inlineField.row == row && inlineField.window && !inlineField.isMultilineRow(row) && pane.frame.pixels()) {
            RECT input{};
            GetWindowRect(inlineField.window, &input);
            MapWindowPoints(nullptr, pane.hwnd, reinterpret_cast<POINT*>(&input), 2);
            const float sc = static_cast<float>(GetDpiForWindow(pane.hwnd)) / 96.0f;
            const RECT box{std::max<LONG>(bounds.left, input.left - px(pane.hwnd, 3)),
                           std::max<LONG>(bounds.top + 1, input.top - 1),
                           std::min<LONG>(bounds.right - 1, input.right + px(pane.hwnd, 3)),
                           std::min<LONG>(bounds.bottom - 1, input.bottom + 1)};
            ui::Canvas c(dc, pane.frame.pixels(), pane.frame.width(), pane.frame.height());
            const COLORREF accCol = palette.accent != CLR_INVALID ? palette.accent : RGB(63, 169, 245);
            const COLORREF errCol = palette.error != CLR_INVALID ? palette.error : RGB(248, 113, 113);
            const bool hasErr = !fieldError.empty() || rowHasError(id);
            c.fillRound(box, 4.0f * sc, palette.surface, 255);
            c.strokeRound(box, 4.0f * sc, std::max(1.0f, sc), hasErr ? errCol : accCol, 220);
        }
        if (rowSqueezed) pane.squeezedRows.insert(id);
        if(saved) RestoreDC(dc,saved);
    }

    // Minimalist 3dp rounded custom scrollbar thumb (never alters window width)
    if (pane.maxScroll > 0 && pane.frame.pixels()) {
        const RECT vp = &pane == &root ? taskViewport(client) : client;
        const int areaH = std::max<int>(1, vp.bottom - vp.top);
        const int contentH = areaH + pane.maxScroll;
        const int thumb = std::max(px(pane.hwnd, 12), areaH * areaH / std::max(1, contentH));
        const int sy = vp.top + pane.scroll * (areaH - thumb) / pane.maxScroll;
        ui::Canvas c(dc, pane.frame.pixels(), pane.frame.width(), pane.frame.height());
        c.setClip(vp);
        const int tw = std::max(2, px(pane.hwnd, 3));
        c.fillRound({client.right - tw - 1, sy, client.right - 1, sy + thumb}, tw * 0.5f, palette.muted, 150);
        c.clearClip();
    }

    // Cross-Window Cursor-Proximity Specular Reveal Rim (live painting only, deterministic WM_PRINTCLIENT)
    if (liveFx && liveMouseActive && pane.frame.pixels()) {
        POINT cur{};
        if (GetCursorPos(&cur)) {
            ScreenToClient(pane.hwnd, &cur);
            ui::Canvas rc(dc, pane.frame.pixels(), pane.frame.width(), pane.frame.height());
            COLORREF glowCol = CLR_INVALID;
            if (&pane == &root) {
                bool pageErrors[3]{};
                computePageErrors(pageErrors);
                switch (computeLampState(pageErrors)) {
                    case menu::LampState::error: glowCol = palette.error != CLR_INVALID ? palette.error : RGB(248, 113, 113); break;
                    case menu::LampState::paused: glowCol = palette.warn != CLR_INVALID ? palette.warn : RGB(242, 180, 90); break;
                    case menu::LampState::active: glowCol = palette.ok != CLR_INVALID ? palette.ok : RGB(91, 214, 154); break;
                    default: break;
                }
            }
            menu::drawRevealBorder(rc, {0, 0, client.right, client.bottom}, 8.0f * paneScale, cur, palette,
                                   paneScale, glowCol, opacity);
        }
    }

    if (frame) {
        const int saved=inlineField.window && GetParent(inlineField.window)==pane.hwnd && !printing?SaveDC(target):0;
        if(saved){RECT r{};GetWindowRect(inlineField.window,&r);MapWindowPoints(nullptr,pane.hwnd,reinterpret_cast<POINT*>(&r),2);ExcludeClipRect(target,r.left,r.top,r.right,r.bottom);}
        pane.frame.present(target, client.right, client.bottom);
        if(saved)RestoreDC(target,saved);
    }
}

void refreshDetails() {
    for(auto* pane:{&side,&choices,&branch}){
        if(!pane->hwnd || pane->details.empty())continue;
        std::vector<TrayDetailRow> next;
        if(!detailList(pane->ownerRow,next) || next.empty()){closePane(*pane);break;}
        auto exists=[&](int id){return std::any_of(next.begin(),next.end(),[&](const auto& d){return d.id==id;});};
        if(auto* sub=childOf(*pane);sub && sub->hwnd && !exists(sub->ownerRow))closePane(*sub);
        for(const auto& old:pane->details)if(!exists(old.id)){
            HWND row=GetDlgItem(pane->hwnd,old.id);
            if(row==inlineField.row)finishInline(false,true,false);
            DestroyWindow(row);
        }
        pane->details=std::move(next);
        for(const auto& d:pane->details) {
            if(auto r=GetDlgItem(pane->hwnd,d.id))SetWindowTextW(r,d.label.c_str());
            else if(!addRow(pane->hwnd,d.id)){closePane(*pane);return;}
        }
        place(*pane);invalidate(pane->hwnd);
    }
}
void fieldFeedback(const std::wstring& text) {
    Popup* target = inlineField.window ? level(GetParent(inlineField.window)) : (fieldErrorPane ? fieldErrorPane : &side);
    if (fieldError == text && fieldErrorPane == (text.empty() ? nullptr : target)) return;
    fieldError = text;
    fieldErrorPane = text.empty() ? nullptr : target;
    if (target && target->hwnd) { place(*target, target == &root); invalidate(target->hwnd); }
    else if (side.hwnd) { place(side); invalidate(side.hwnd); }
}
bool commitInline(int id,const std::wstring& text,std::wstring& error) {
    if(const auto* d=detail(id)){
        if(d->disabled || !extension.commit)return false;
        const bool ok=extension.commit(extension.context,id,text,error);
        if(ok && timerWindow())PostMessageW(timerWindow(),refreshDetailRows,0,0);
        return ok;
    }
    const auto* s=optionSpec(static_cast<OptionId>(id));
    if(!s || sideLocked() || disabled(id))return false;
    if(s->editor==EditorKind::text) {
        if(auto invalid=collectionRuleError(text)){error=*invalid;return false;}
        if(sendTextOption(host,side.hwnd,s->id,text))return true;
    }else{
        auto n=parseOptionNumber(*s,text.c_str());
        if(!n){error=i18n::tr(L"范围");error+=L" "+optionNumberText(*s,s->min)+L" – "+optionNumberText(*s,s->max);return false;}
        if(SendMessageW(host,kPanelOption,id,*n))return true;
    }
    error=i18n::tr(L"设置保存失败");return false;
}
bool startField(Popup& p,int id,bool resume=false) {
    auto row=GetDlgItem(p.hwnd,id);if(!row || disabled(id))return false;
    const auto* spec=optionSpec(static_cast<OptionId>(id));
    bool numeric=false,readOnly=false,multiline=true;std::wstring current;
    if(auto* d=detail(id)){
        if(d->kind!=TrayRowKind::text && d->kind!=TrayRowKind::number)return false;
        numeric=d->kind==TrayRowKind::number;multiline=d->multiline;current=d->value;
    }else if(spec){
        readOnly=sideLocked();
        if(spec->editor==EditorKind::text){
            if(!resume && !readOnly && SendMessageW(host,kPrepareTextField,id,hud.editor?0:kEditFromTray))return false;
            auto* s=options.text(spec->id);if(!s)return false;current=*s;
        }
        else if(spec->editor==EditorKind::value && !spec->isToggle() && !readOnly){numeric=true;current=optionNumberText(*spec,options.get(spec->id));}
        else return false;
    }else return false;
    if(auto* child=childOf(p);child && child->hwnd)closePane(*child);
    stopHoverTimer();stopLeaveTimer();cancelHelp();fieldFeedback({});
    const bool ok = inlineField.start(p.hwnd,row,id,spec,current,numeric,readOnly,p.font,commitInline,fieldFeedback,multiline);
    if (ok && inlineField.isMultilineRow(row)) {
        place(p, &p == &root);
        for (auto* c = childOf(p); c && c->hwnd; c = childOf(*c)) place(*c);
    }
    return ok;
}
void choose(HWND w, int id) {
    auto* pane=level(w);if(!pane)return;
    if(inlineField.window && inlineField.row!=GetDlgItem(w,id) && !finishInline(true,true,false))return;
    if(id != kResetOptionsRow && resetArmed) {
        resetArmed = false;
        if(side.hwnd) {
            if(HWND r = GetDlgItem(side.hwnd, kResetOptionsRow)) SetWindowTextW(r, rowText(kResetOptionsRow));
            invalidate(side.hwnd);
        }
    }
    if(id==firstPageId){
        if (headerPressedExpanded) {
            if (headerClickZone != 0) rotateHeader(headerClickZone, true);
            else {
                const ULONGLONG now = GetTickCount64();
                headerRotary.expandStartVal = headerRotary.currentExpand(now, theme::current().headerTransitionMs, animationsAllowed());
                headerRotary.expanded = false;
                headerRotary.lockedZone = 0;
                headerRotary.expandAnimStart = now;
                invalidate(root.hwnd);
                syncRowAnimTimer();
            }
        } else {
            cyclePage(1);
        }
        return;
    }
    if(id==kOverlayUnlockRow) {
        SendMessageW(host, kPanelOverlay, 1, 0);
        refreshDetails();
        return;
    }
    if(id==kOverlayResetPosRow) {
        SendMessageW(host, kPanelOverlay, 2, 0);
        closeSide();
        return;
    }
    if(auto* d=detail(id)){
        const auto kind=d->kind;
        if(kind==TrayRowKind::branch){openNext(*pane,id,keyboard);return;}
        if(d->disabled)return;
        if(d->kind==TrayRowKind::text || d->kind==TrayRowKind::number){startField(*pane,id);return;}
        if(id>=firstPackAction && id<firstPackAction+8*32){
            const auto command=id-firstPackAction;
            SendMessageW(host,kPanelComponentAction,command/8,command%8);
            refreshDetails();
        }else if(extension.activate && extension.activate(extension.context,id)){
            if(kind==TrayRowKind::choice && pane!=&side)closePane(*pane,keyboard);
            refreshDetails();
        }
        return;
    }
    if(pane==&choices || pane==&branch){
        if(id>=groupFirst){openNext(*pane,id,keyboard);return;}
        auto* c=choice(id);
        if(c && !sideLocked() && !disabled(id) && SendMessageW(host,kPanelOption,static_cast<WPARAM>(choiceId),c->value))
            closePane(choices,keyboard);
        return;
    }
    if(pane==&side && id==kResetOptionsRow){
        if(showReset && !sideLocked()) {
            if(!resetArmed) {
                resetArmed = true;
                if(HWND r = GetDlgItem(side.hwnd, kResetOptionsRow)) SetWindowTextW(r, rowText(kResetOptionsRow));
                place(side);
                invalidate(side.hwnd);
            } else {
                resetArmed = false;
                SendMessageW(host,kResetTaskOptions,static_cast<WPARAM>(groupFor(sideOwnerRow)),0);
            }
        }
        return;
    }
    if(pane==&root && hasOptions(id) && (splitClick || (page==PanelPage::manage))){openSide(id,keyboard);return;}
    if(disabled(id))return;
    if(const auto* entry=extraItem(id)){
        const HWND owner=host;hideTrayPanel();
        if(isJob(id))PostMessageW(owner,kRunOneTime,id-firstDailyId+1,0);
        else PostMessageW(owner,id==kCharactersRow?kOpenCharacters:kManageSettings,entry->id,0);
    }else if(auto* task=taskForRow(id)){
        if(id!=sideOwnerRow)closeSide();
        SendMessageW(host,kPanelToggle,task->id,0);
    }else if(id==kPanelOverlayId){
        if(sideOwnerRow!=kPanelOverlayId)closeSide();
        SendMessageW(host,kPanelOverlay,0,0);
        if(side.hwnd && sideOwnerRow==kPanelOverlayId)refreshDetails();
    }else if(id==kPanelPauseId){
        closeSide();SendMessageW(host,kPanelPause,0,0);
    }else if(id==pinRow)SendMessageW(host,kPanelPin,0,0);
    else if(id==exitRow)PostMessageW(host,kPanelExit,0,0);
    else if(pane==&side){
        const auto* spec=optionSpec(static_cast<OptionId>(id));if(!spec||!spec->visibleInMenu())return;
        if(sideLocked() && spec->editor!=EditorKind::text && spec->editor!=EditorKind::choice)return;
        if(spec->editor==EditorKind::choice){openNext(*pane,id,keyboard);return;}
        if(spec->editor==EditorKind::command){
            const HWND owner=host;
            if(hud.editor && (spec->id==OptionId::AccountList || spec->id==OptionId::AccountOverrides ||
                              spec->id==OptionId::CharacterLibrary)){
                const int manageRow = spec->id==OptionId::CharacterLibrary ? kCharactersRow : kAccountsRow;
                PostMessageW(hud.editor,kHudManageRow,manageRow,0);return;
            }
            if(!hud.editor)hideTrayPanel();
            const WPARAM manageTarget = spec->id==OptionId::RouteManager ? static_cast<WPARAM>(kRoutesRow)
                                      : spec->id==OptionId::PatrolManager ? static_cast<WPARAM>(kPatrolRow)
                                      : spec->id==OptionId::KeyMapping ? static_cast<WPARAM>(kKeyMappingRow)
                                      : static_cast<WPARAM>(id);
            PostMessageW(owner,spec->id==OptionId::CharacterLibrary?kOpenCharacters:kManageSettings,manageTarget,0);
        }else if(spec->isToggle())SendMessageW(host,kPanelOption,id,!checked(id));
        else startField(*pane,id);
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
    const bool timers = w==timerWindow();
    switch (msg) {
        case refreshDetailRows:refreshDetails();return 0;
        case menu::InlineEdit::lostFocus:
            if(inlineField.window==reinterpret_cast<HWND>(wp) && GetFocus()!=inlineField.window &&
               !inlineField.ownsIme(GetForegroundWindow()))finishInline(true,true,false);
            return 0;
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORSTATIC:
            if(inlineField.window && reinterpret_cast<HWND>(lp)==inlineField.window){
                const auto& palette=paneColors(*pane);
                HDC dc=reinterpret_cast<HDC>(wp);SetTextColor(dc,palette.ink);SetBkColor(dc,palette.surface);
                SetDCBrushColor(dc,palette.surface);return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
            }
            break;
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
            paintFrame(*pane, dc, false, &ps.rcPaint);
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
            liveMouseActive = true;
            {
                POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                ClientToScreen(w, &pt);
                invalidateNearbyRevealPanes(pt);
            }
            if (primary) armLeaveTimer(); else stopLeaveTimer();
            break;
        case WM_TIMER:
            if (timers && (wp == hoverHelpDelay || wp == hoverHelpExpiry)) { tickHelp(wp); return 0; }
            if (wp == menu::kMotionTimer) { pane->motion.tick(w); return 0; }
            if (timers && wp == rowAnim) {
                const ULONGLONG now = GetTickCount64();
                const auto& cfg = theme::current();
                bool anyPopRunning = false;
                for (const auto& pop : pops) {
                    if (pop.active && now >= pop.started && now - pop.started < 160) {
                        anyPopRunning = true;
                        break;
                    }
                }
                const bool slideRunning = pageSlideStart && now >= pageSlideStart && now - pageSlideStart < 230;
                const bool headerOnlyAnim =
                    (cfg.headerMode == theme::HeaderMode::ring && headerRotary.expandAnimStart &&
                     now - headerRotary.expandAnimStart < static_cast<ULONGLONG>(cfg.headerTransitionMs)) ||
                    (crownSparkStart && now >= crownSparkStart && now - crownSparkStart < 380) ||
                    crownBreathingNeeded();
                for (auto* p : {&root, &side, &choices, &branch}) {
                    if (!p->hwnd || !IsWindowVisible(p->hwnd)) continue;
                    const float dt = p->pillLastTick ? static_cast<float>(now - p->pillLastTick) * 0.001f : 0.016f;
                    p->pillLastTick = now;
                    const bool moved = p->pill.step(dt);
                    const bool hotFade = hot && GetParent(hot) == p->hwnd && now >= hotSince && now - hotSince < 80;
                    if (moved || hotFade || (p == &root && (slideRunning || anyPopRunning))) {
                        invalidate(p->hwnd);
                    } else if (p == &root && headerOnlyAnim) {
                        invalidateRootHeader();
                    }
                }
                syncRowAnimTimer();
                return 0;
            }
            if (timers && wp == settleFocus) {
                KillTimer(w, settleFocus);
                if (observing && !inMenu(GetForegroundWindow())) dismissUnpinned();
                return 0;
            }
            if (wp == rotaryHoverTimer && timers) {
                KillTimer(w, rotaryHoverTimer);
                const ULONGLONG now = GetTickCount64();
                if (headerRotary.hovered && !headerRotary.expanded && theme::current().headerMode == theme::HeaderMode::ring) {
                    headerRotary.expandStartVal = headerRotary.currentExpand(now, theme::current().headerTransitionMs, animationsAllowed());
                    headerRotary.expanded = true;
                    headerRotary.expandAnimStart = now;
                    syncAllPillTargets();
                    invalidate(root.hwnd);
                    syncRowAnimTimer();
                }
                return 0;
            }
            if (wp == rotaryLeaveTimer && timers) {
                KillTimer(w, rotaryLeaveTimer);
                const ULONGLONG now = GetTickCount64();
                if (!headerRotary.hovered && headerRotary.expanded) {
                    headerRotary.expandStartVal = headerRotary.currentExpand(now, theme::current().headerTransitionMs, animationsAllowed());
                    headerRotary.expanded = false;
                    headerRotary.lockedZone = 0;
                    headerRotary.expandAnimStart = now;
                    syncAllPillTargets();
                    invalidate(root.hwnd);
                    syncRowAnimTimer();
                }
                return 0;
            }
            if (wp == rotaryDwellTimer && timers) {
                KillTimer(w, rotaryDwellTimer);
                const ULONGLONG now = GetTickCount64();
                if (headerRotary.hovered && headerRotary.expanded && headerRotary.pendingZone != 0 &&
                    headerRotary.pendingZone != headerRotary.lockedZone && now >= headerRotary.cooldownUntil) {
                    rotateHeader(headerRotary.pendingZone, true);
                }
                return 0;
            }
            if (wp == switchAfterHover && timers) {
                auto target=hoverAnchor;
                stopHoverTimer();
                if(target && !keyboard && !inlineField.window && hot==target && IsWindow(target)) {
                    auto* owner=level(GetParent(target));const int row=GetDlgCtrlID(target);
                    if(owner && expands(*owner,row))openNext(*owner,row,false);
                    else if(owner)if(auto* child=childOf(*owner))closePane(*child);
                }
                return 0;
            }
            if (wp == closeAfterLeave && timers) {
                stopLeaveTimer();
                POINT cursor{};
                RECT owner{}, child{};
                if (inlineField.window || !side.hwnd || !GetCursorPos(&cursor)) return 0;
                GetWindowRect(parentRow(root,sideOwnerRow), &owner);
                if(PtInRect(&owner,cursor))return 0;
                for(auto* p:{&side,&choices,&branch})if(p->hwnd && GetWindowRect(p->hwnd,&child) && PtInRect(&child,cursor))return 0;
                closeSide();
            }
            return 0;
        case WM_VSCROLL: {
            int y = pane->scroll;
            const int vpH = std::max(1, pane->viewportHeight);
            switch (LOWORD(wp)) {
                case SB_LINEUP: y -= px(w, rowHeight()); break;
                case SB_LINEDOWN: y += px(w, rowHeight()); break;
                case SB_PAGEUP: y -= vpH; break;
                case SB_PAGEDOWN: y += vpH; break;
                case SB_TOP: y = 0; break;
                case SB_BOTTOM: y = pane->maxScroll; break;
                default: return 0;
            }
            scrollTo(*pane, std::clamp(y, 0, pane->maxScroll));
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
            if (timers && observing && outside.current(lp)) dismissUnpinned();
            return 0;
        case closeInactive:
            if (timers && observing && wp == watchSession) {
                HWND foreground = GetForegroundWindow();
                if (foreground && !inMenu(foreground)) dismissUnpinned();
                else SetTimer(w, settleFocus, 75, nullptr);
            }
            return 0;
        case WM_CLOSE:
            if (primary) hideTrayPanel(); else closePane(*pane,true);
            return 0;
        case WM_NCHITTEST:
            if (pinned && primary) {
                POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                ScreenToClient(w, &point);
                if (point.y <= px(w, 10)) return HTCAPTION;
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
                for(auto* p:{&root,&side,&choices,&branch})if(p->hwnd){setMaterial(*p);layout(*p);}
            }
            return 0;
        case WM_NCDESTROY:
            if (primary || (helpRow && GetParent(helpRow) == w)) cancelHelp();
            if (primary && extension.closed) extension.closed(extension.context);
            if (primary) {
                KillTimer(w, rowAnim);
                KillTimer(w, rotaryHoverTimer);
                KillTimer(w, rotaryLeaveTimer);
                KillTimer(w, rotaryDwellTimer);
                headerRotary = {};
                pageSlideStart = crownSparkStart = 0;
                lastRevealTick = 0;
                lastRevealPt = {};
                liveMouseActive = false;
                hasLastCursor = false;
                hot = nullptr;
                hotSplit = false;
                hotSince = 0;
                std::fill(std::begin(pops), std::end(pops), PopAnim{});
            }
            if (fieldErrorPane == pane) { fieldErrorPane = nullptr; fieldError.clear(); }
            pane->motion.cancel(w);
            if (pane->font) DeleteObject(pane->font);
            if (pane->smallFont) DeleteObject(pane->smallFont);
            *pane = {};
            syncMenuWatch();
            if (!primary && root.hwnd)invalidate(root.hwnd);
            break;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

bool createPane(Popup& pane, POINT point) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = panelProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = &pane==&root?rootClass:&pane==&side?sideClass:&pane==&choices?choiceClass:branchClass;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    const DWORD extendedStyle = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_CONTROLPARENT;
    auto* parent=parentOf(pane);
    const HWND owner=parent?parentSurface(*parent):host;
    if (!CreateWindowExW(extendedStyle, wc.lpszClassName, &pane == &root ? L"ok-ap" : rowText(pane.ownerRow),
                         WS_POPUP, point.x, point.y, 1, 1, owner, nullptr, wc.hInstance, &pane)) return false;
    const bool cloaked = menu::cloak(pane.hwnd, true);
    createFont(pane);
    setMaterial(pane);
    place(pane);
    RECT final = pane.motion.destination(pane.hwnd);
    const bool primary = &pane == &root;
    POINT origin{};
    if (primary) origin.y = final.top + (final.bottom - final.top) / 2 < rootAnchor.y ? 8 : -8;
    else { RECT anchor{};GetWindowRect(owner,&anchor);origin.x=final.left>=anchor.right?-8:8; }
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
        statusKind = StatusKind::idle;
    } else if(std::wcscmp(message,L"已连接")==0) {
        lstrcpynW(status,message,static_cast<int>(std::size(status)));
        statusTone=menu::StatusTone::connected;
        statusKind = StatusKind::connected;
    } else if (std::wcscmp(message, L"等待游戏") == 0) {
        lstrcpynW(status, message, static_cast<int>(std::size(status)));
        statusTone = menu::StatusTone::muted;
        statusKind = StatusKind::waitingGame;
    } else if (std::wcscmp(message, L"等待画面") == 0) {
        lstrcpynW(status, message, static_cast<int>(std::size(status)));
        statusTone = menu::StatusTone::muted;
        statusKind = StatusKind::waitingFrame;
    } else if (std::wcscmp(message, L"全部任务已暂停") == 0) {
        lstrcpynW(status, L"已暂停", static_cast<int>(std::size(status)));
        statusTone = menu::StatusTone::muted;
        statusKind = StatusKind::paused;
    } else if (std::wcscmp(message, L"正在编辑浮层") == 0) {
        lstrcpynW(status, L"正在编辑浮层", static_cast<int>(std::size(status)));
        statusTone = menu::StatusTone::accent;
        statusKind = StatusKind::editing;
    } else if (std::wcsstr(message, L"16:9")) {
        lstrcpynW(status, L"需 16:9 窗口", static_cast<int>(std::size(status)));
        statusTone = menu::StatusTone::warn;
        statusKind = StatusKind::warning;
    } else if (std::wcsstr(message, L"管理员")) {
        lstrcpynW(status, L"需管理员权限", static_cast<int>(std::size(status)));
        statusTone = menu::StatusTone::warn;
        statusKind = StatusKind::warning;
    } else if (menu::isErrorStatusText(message)) {
        lstrcpynW(status, message, static_cast<int>(std::size(status)));
        statusTone = menu::StatusTone::warn;
        statusKind = StatusKind::warning;
    } else {
        lstrcpynW(status, message, static_cast<int>(std::size(status)));
        statusTone = commands.runningOneTime != 0 ? menu::StatusTone::accent : menu::StatusTone::muted;
        statusKind = StatusKind::active;
    }
}

} // namespace

HWND trayPanelWindow() {
    auto foreground=GetForegroundWindow();
    return level(foreground)?foreground:root.hwnd;
}
void setTrayMenuProvider(TrayMenuProvider provider) {extension=provider;if(root.hwnd)refreshDetails();}
bool showTrayManagementRow(int row) {
    if(!root.hwnd || !hasOptions(row))return false;
    while(page!=PanelPage::manage)cyclePage(1);
    openSide(row,false);return side.hwnd && side.ownerRow==row;
}
bool showTrayComponentActions(int row) {
    if(!showTrayManagementRow(kComponentsRow) || !GetDlgItem(side.hwnd,row))return false;
    openNext(side,row,false);
    return choices.hwnd && choices.ownerRow==row;
}
bool resumeTrayTextEdit(OptionId id) {
    if(!root.hwnd)return false;
    if(!side.hwnd || !GetDlgItem(side.hwnd,static_cast<int>(id))){
        const auto g=optionGroup(id);
        const auto task=std::find_if(std::begin(trayTasks),std::end(trayTasks),[&](const auto& t){return t.group==g;});
        if(task==std::end(trayTasks))return false;
        while(page!=PanelPage::triggers)cyclePage(1);
        openSide(dialogRow+static_cast<int>(task-std::begin(trayTasks)),false);
    }
    return side.hwnd && startField(side,static_cast<int>(id),true);
}
bool trayPanelVisible() { return root.hwnd && IsWindowVisible(root.hwnd); }
bool openHudOptions(HWND app,HWND editor,HWND row,int id,const RECT& area,const TaskSwitches& currentTasks,
                    const TaskOptions& currentOptions,PanelCommands current,const menu::Palette& colors,bool focus) {
    const int logical=hudRowId(id);
    if(!editor || !row || !hasOptions(logical) || IsRectEmpty(&area))return false;
    if(!hud.editor && root.hwnd && !pinned)hideTrayPanel();
    if(hud.editor!=editor && side.hwnd)closeSide();
    if(!hud.editor){
        host=app;switches=currentTasks;options=currentOptions;commands=current;
        palette=menu::palette();keyboard=false;
    }
    hud.editor=editor;hud.row=row;hud.taskId=id;hud.area=area;hud.colors=colors;
    hud.colors.transparency=palette.transparency;GetWindowRect(row,&hud.lastRow);
    keyboard=focus;openNext(root,logical,focus);
    if(!side.hwnd)hud={};
    else PostMessageW(editor,kHudOptionsChanged,0,0);
    return side.hwnd && hud.editor==editor && side.ownerRow==logical;
}
void closeHudOptions(HWND editor,bool focus){
    if(editor && hud.editor==editor){closeSide(focus);hud={};}
}
bool hudOptionsOpen(HWND editor,int id){return editor && hud.editor==editor && side.hwnd && (!id || id==hud.taskId);}
bool hudOptionsEditing(HWND editor){return hudOptionsOpen(editor)&&inlineField.window;}
bool hudOptionsOwns(HWND editor,HWND target){
    if(!hudOptionsOpen(editor)||!target)return false;
    auto top=GetAncestor(target,GA_ROOT);
    return top && (top==side.hwnd || top==choices.hwnd || top==branch.hwnd || inlineField.ownsIme(target));
}
bool resumeHudTextEdit(HWND editor,OptionId id){return hudOptionsOpen(editor) && startField(side,static_cast<int>(id),true);}
void placeHudOptions(HWND editor,const RECT& area){
    if(!hudOptionsOpen(editor))return;
    RECT row{};if(!GetWindowRect(hud.row,&row) || !IsWindowVisible(hud.row)){closeHudOptions(editor);return;}
    if(EqualRect(&row,&hud.lastRow) && EqualRect(&area,&hud.area))return;
    hud.lastRow=row;hud.area=area;
    for(auto* p:{&side,&choices,&branch})if(p->hwnd)place(*p);
}

void trayForegroundChanged(HWND foreground, DWORD eventTime) {
    if (!observing || !foreground || inMenu(foreground)) return;
    if (eventTime && static_cast<LONG>(eventTime - observeSince) <= 0) return;
    checkAfterFocusTransfer();
}

void hideTrayPanel() {
    cancelHelp();
    if(!hud.editor)closeSide();
    if (root.hwnd) {
        if (IsWindowVisible(root.hwnd) && animationsAllowed()) {
            AnimateWindow(root.hwnd, 90, AW_HIDE | AW_BLEND);
        }
        DestroyWindow(root.hwnd);
    }
}

static void updatePanels(const TaskSwitches& tasks,const wchar_t* title,bool fixed,const TaskOptions& settings,
                         PanelCommands current,bool updateTitle) {
    static unsigned generation{};
    const bool languageChanged=options.uiLanguage!=settings.uiLanguage || generation!=i18n::generation;
    generation=i18n::generation;
    const bool hadNote = *note(side) != 0, priorPinned = pinned, hadBanner = showStatusBanner();
    const std::wstring priorBanner = hadBanner ? bannerText() : std::wstring{};
    const bool componentsChanged=commands.installedComponents!=current.installedComponents || commands.busyComponent!=current.busyComponent;
    const bool overlayChanged = commands.overlayEnabled != current.overlayEnabled ||
        commands.overlayEditing != current.overlayEditing || commands.lockKeyAvailable != current.lockKeyAvailable;
    const bool pauseChanged = commands.paused != current.paused || commands.pauseKeyAvailable != current.pauseKeyAvailable;
    const int priorRows = bodyCount();
    const TaskSwitches priorSwitches = switches;
    switches = tasks;
    pinned = fixed;
    options = settings;
    options.themePack = theme::activePackIndex();
    commands = current;
    if(updateTitle)parseStatus(title);
    if (!root.hwnd && !hud.editor) return;
    const auto& curTheme = theme::current();
    const bool themeChanged = activeThemePack != curTheme.themePack || activeHudTheme != curTheme.hudTheme;
    if (themeChanged) {
        activeThemePack = curTheme.themePack;
        activeHudTheme = curTheme.hudTheme;
        if (root.hwnd && !hud.editor) {
            palette = menu::palette();
            for (auto* p : {&root, &side, &choices, &branch}) if (p->hwnd) setMaterial(*p);
        }
    }
    const int rows = bodyCount();
    const bool rootRowsChanged = root.hwnd && priorRows != rows;
    if (rootRowsChanged) {
        for (int i=rows; i<priorRows; ++i) {
            const int id = bodyId(i);
            if (!hud.editor && side.ownerRow==id) closeSide();
            DestroyWindow(GetDlgItem(root.hwnd,id));
        }
        for (int i=priorRows; i<rows; ++i) {
            if (!addRow(root.hwnd,bodyId(i))) { hideTrayPanel(); return; }
        }
    }
    if(languageChanged) {
        cancelHelp();
        for(auto* pane:{&root,&side,&choices,&branch}) if(pane->hwnd) {
            createFont(*pane);
            for(int i=0;i<count(*pane);++i) {
                const int id=idAt(*pane,i);
                SetDlgItemTextW(pane->hwnd,id,rowText(id));
            }
        }
        if(root.hwnd)SetDlgItemTextW(root.hwnd,firstPageId,rowText(firstPageId));
    }

    bool sideRowsChanged = false;
    if (side.hwnd && side.details.empty()) {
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
                resetArmed = false;
            }
            showReset=resetNeeded;
            sideRowsChanged=true;
        }
        const auto next = optionsFor(groupFor(sideOwnerRow), options);
        if (!(next == sideItems)) {
            for (auto id : sideItems) {
                if (next.contains(id)) continue;
                HWND control = GetDlgItem(side.hwnd, static_cast<int>(id));
                if(inlineField.row==control)inlineField.finish(false,true,false);
                if(choices.hwnd && choices.ownerRow==static_cast<int>(id))closePane(choices);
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
    if((componentsChanged || languageChanged) && side.hwnd)refreshDetails();
    const bool rootWidthChanged = [&] {
        RECT r{};
        return root.hwnd && GetWindowRect(root.hwnd, &r) && (r.right - r.left) != measureWidth(root);
    }();
    const bool sideWidthChanged = [&] {
        RECT r{};
        return side.hwnd && GetWindowRect(side.hwnd, &r) && (r.right - r.left) != measureWidth(side);
    }();
    const bool nowBanner = showStatusBanner();
    const bool bannerChanged = (hadBanner != nowBanner) || (nowBanner && priorBanner != bannerText());
    if (root.hwnd && (rootRowsChanged || bannerChanged || priorPinned != pinned || rootWidthChanged)) {
        place(root, true);
        if (side.hwnd) place(side);
    }
    invalidate(root.hwnd);
    if (side.hwnd) {
        if (sideRowsChanged || hadNote != (*note(side) != 0) || priorPinned != pinned || sideWidthChanged) place(side);
        invalidate(side.hwnd);
    }
    for(auto* p:{&choices,&branch})if(p->hwnd){
        if(sideRowsChanged || languageChanged || priorPinned!=pinned || rootWidthChanged || sideWidthChanged)place(*p);
        invalidate(p->hwnd);
    }
    if (changedHelp && hot == changedHelp && !keyboard) {
        if (helpVisible) {
            helpRow = changedHelp;
            showHelp(false);
        } else if (!helpRow) scheduleHelp(changedHelp);
    }
}

void updateTrayPanel(const TaskSwitches& tasks,const wchar_t* title,bool fixed,const TaskOptions& settings,PanelCommands current){
    updatePanels(tasks,title,fixed,settings,current,true);
    hud.published=hud.editor?&settings:nullptr;
}
void updateHudOptions(HWND editor,const TaskSwitches& tasks,const TaskOptions& settings,PanelCommands current){
    if(!hudOptionsOpen(editor))return;
    if(hud.published!=&settings)updatePanels(tasks,nullptr,pinned,settings,current,false);
    hud.published=nullptr;
}
bool showTrayPanel(HWND owner, POINT anchor, const TaskSwitches& tasks, const wchar_t* title,
                   bool fixed, const TaskOptions& settings, const RECT* iconBounds, PanelCommands current,
                   MenuDensity density) {
    if(hud.editor)closeHudOptions(hud.editor);
    cancelHelp();
    host = owner;
    rootAnchor = anchor;
    trayIcon = iconBounds ? *iconBounds : RECT{};
    updateTrayPanel(tasks, title, fixed, settings, current);
    if (!root.hwnd) {
        const auto& curTheme = theme::current();
        activeThemePack = curTheme.themePack;
        activeHudTheme = curTheme.hudTheme;
        palette = menu::palette();
        page=current.page;
        headerRotary={};
        headerRotary.page=static_cast<int>(page);
        pageSlideStart = crownSparkStart = 0;
        liveMouseActive = false;
        menuDensity = density;
        keyboard = false;
        if (!createPane(root, anchor)) return false;
        syncRowAnimTimer();
    }
    SetForegroundWindow(root.hwnd);
    syncMenuWatch();
    SendMessageW(root.hwnd, WM_CHANGEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEFOCUS), 0);
    if (inMenu(GetForegroundWindow())) SetFocus(GetDlgItem(root.hwnd, bodyId(0)));
    else if (observing && !outside.installed()) checkAfterFocusTransfer();
    return true;
}

} // namespace lite
