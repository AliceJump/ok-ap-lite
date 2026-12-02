#include "game_overlay.h"
#include "i18n/text.h"
#include "option_editor.h"
#include "overlay_items.h"
#include "menu_tip.h"
#include "menu_surface.h"
#include "ui_canvas.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <new>
#include <string>
#include <windowsx.h>

namespace lite {
namespace {
constexpr wchar_t editorClass[] = L"OkApGameEditor", hudClass[] = L"OkApGameHud";
constexpr int lockId = 401, pauseId = 402, closeId = 403, headerLockId = 405;
constexpr int panelWidth = 172, headHeight = 28, rowHeight = 24, optHeight = 22, footerHeight = 34;
constexpr int headerActionsWidth = 55;
constexpr int capsuleHeight = 24;
constexpr int taskCount = static_cast<int>(std::size(trayTasks));
constexpr int panelCollapsedHeight = headHeight + 3 + taskCount * rowHeight + 3 + footerHeight;
constexpr UINT repaint = WM_APP + 1, reflow = WM_APP + 2;
constexpr UINT_PTR animTimerId = 7, idleTimerId = 8;
constexpr UINT_PTR helpTimerId = 9, expireHelpTimerId = 10;
constexpr ULONGLONG expandMs = 180, collapseMs = 150, widthMs = 160, nameInMs = 400;
constexpr ULONGLONG pulseMs = 600, accMs = 160, hoverMs = 80, idleWaitMs = 4000, idleDimMs = 600;

bool gameArea(HWND game, RECT& r) {
    POINT origin{};
    if (!game || !IsWindowVisible(game) || IsIconic(game) || !GetClientRect(game, &r) ||
        IsRectEmpty(&r) || !ClientToScreen(game, &origin)) return false;
    OffsetRect(&r, origin.x, origin.y);
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    RECT visible{};
    if (GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &monitor)) {
        if (!IntersectRect(&visible, &monitor.rcWork, &r)) return false;
        r = visible;
    }
    return true;
}

const TaskEntry* taskFor(int id) {
    for (const auto& t : trayTasks) if (t.id == id) return &t;
    return nullptr;
}

bool animationsAllowed(bool highContrast) {
    BOOL enabled = TRUE;
    return !highContrast && SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) && enabled;
}

float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }
float easeOutCubic(float t) { const float u = 1.0f - clamp01(t); return 1.0f - u * u * u; }
float easeOutBack(float t) {
    const float u = clamp01(t) - 1.0f;
    return 1.0f + 2.2f * u * u * u + 1.2f * u * u;
}

COLORREF lerpColor(COLORREF a, COLORREF b, float t) {
    const float k = clamp01(t);
    auto ch = [k](BYTE x, BYTE y) {
        return static_cast<BYTE>(std::lround(x + (y - x) * k));
    };
    return RGB(ch(GetRValue(a), GetRValue(b)), ch(GetGValue(a), GetGValue(b)), ch(GetBValue(a), GetBValue(b)));
}

struct Colors {
    COLORREF capsuleBg, panelBg, edge, ink, muted, green, amber, accent, onAccent, highlight, hover, warnBtn, warnText;
    unsigned capsuleAlpha, panelAlpha, edgeAlpha, hoverAlpha;
    bool highContrast;
};

Colors themeColors(bool hc) {
    if (hc) {
        const COLORREF win = GetSysColor(COLOR_WINDOW);
        const COLORREF text = GetSysColor(COLOR_WINDOWTEXT);
        const COLORREF hl = GetSysColor(COLOR_HIGHLIGHT);
        const COLORREF hlText = GetSysColor(COLOR_HIGHLIGHTTEXT);
        const COLORREF gray = GetSysColor(COLOR_GRAYTEXT);
        return {win, win, text, text, gray, text, text, hl, hlText, hlText, hl, hl, hlText, 255, 255, 255, 255, true};
    }
    return {
        RGB(18, 22, 30), RGB(22, 26, 34), RGB(255, 255, 255),
        RGB(237, 242, 249), RGB(163, 177, 198), RGB(91, 214, 154), RGB(242, 180, 90),
        RGB(63, 169, 245), RGB(6, 19, 31), RGB(127, 208, 255), RGB(255, 255, 255),
        RGB(242, 180, 90), RGB(30, 20, 4),
        158, 224, 18, 20, false
    };
}

void drawPadlock(ui::Canvas& c, float cx, float cy, float scale, COLORREF color, unsigned alpha) {
    const float bw = 7.4f * scale, bh = 5.4f * scale;
    const RECT body{
        static_cast<LONG>(std::lround(cx - bw * 0.5f)),
        static_cast<LONG>(std::lround(cy - 0.5f * scale)),
        static_cast<LONG>(std::lround(cx + bw * 0.5f)),
        static_cast<LONG>(std::lround(cy - 0.5f * scale + bh))
    };
    c.strokeRound(body, 1.5f * scale, 1.2f * scale, color, alpha);
    const float sx = 2.2f * scale;
    const float syTop = cy - 4.2f * scale, syBot = cy - 0.5f * scale;
    c.line(cx - sx, syBot, cx - sx, syTop + 1.2f * scale, 1.2f * scale, color, alpha);
    c.line(cx + sx, syBot, cx + sx, syTop + 1.2f * scale, 1.2f * scale, color, alpha);
    c.line(cx - sx, syTop + 1.2f * scale, cx, syTop, 1.2f * scale, color, alpha);
    c.line(cx, syTop, cx + sx, syTop + 1.2f * scale, 1.2f * scale, color, alpha);
}

void drawPauseBars(ui::Canvas& c, float cx, float cy, float scale, COLORREF color, unsigned alpha) {
    const float barW = 1.8f * scale, barH = 6.5f * scale, gap = 2.0f * scale;
    const float top = cy - barH * 0.5f;
    c.line(cx - gap * 0.5f - barW * 0.5f, top, cx - gap * 0.5f - barW * 0.5f, top + barH, barW, color, alpha);
    c.line(cx + gap * 0.5f + barW * 0.5f, top, cx + gap * 0.5f + barW * 0.5f, top + barH, barW, color, alpha);
}

void drawPlayTri(ui::Canvas& c, float cx, float cy, float scale, COLORREF color, unsigned alpha) {
    const float lx = cx - 2.2f * scale, rx = cx + 2.8f * scale, h = 3.2f * scale;
    c.line(lx, cy - h, rx, cy, 1.3f * scale, color, alpha);
    c.line(rx, cy, lx, cy + h, 1.3f * scale, color, alpha);
    c.line(lx, cy + h, lx, cy - h, 1.3f * scale, color, alpha);
}

void drawCheckbox(ui::Canvas& c, float cx, float cy, float scale, bool on, const Colors& col, unsigned alpha) {
    const float half = 5.5f * scale;
    const RECT box{
        static_cast<LONG>(std::lround(cx - half)),
        static_cast<LONG>(std::lround(cy - half)),
        static_cast<LONG>(std::lround(cx + half)),
        static_cast<LONG>(std::lround(cy + half))
    };
    if (on) {
        c.fillRound(box, 3.0f * scale, col.accent, alpha);
        c.line(cx - 2.9f * scale, cy + 0.1f * scale, cx - 0.7f * scale, cy + 2.3f * scale, 1.4f * scale, col.onAccent, alpha);
        c.line(cx - 0.7f * scale, cy + 2.3f * scale, cx + 3.1f * scale, cy - 2.2f * scale, 1.4f * scale, col.onAccent, alpha);
    } else {
        c.strokeRound(box, 3.0f * scale, 1.2f * scale, col.muted, alpha);
    }
}

} // namespace

struct GameOverlay::View {
    HWND owner{}, game{}, window{}, hot{};
    bool editing{}, paused{}, lockKey{}, pauseKey{}, expanded{}, dragging{}, dirty{};
    bool highContrast{};
    TaskSwitches tasks{};
    TaskOptions options{};
    const overlay::Entry* expandedTask{};
    std::vector<overlay::Entry> entries;
    std::vector<int> items;
    PanelPage page = PanelPage::triggers;
    PanelCommands commands{};
    overlay::Fields fields = overlay::Fields::normal;
    OptionId choiceField{};
    std::wstring choiceGroup;
    std::wstring contextualHelp;
    menu::HoverTip help;
    int accordionHeight() const { return static_cast<int>(items.size()) * optHeight; }
    int baseHeight() const {
        return headHeight + 3 + static_cast<int>(entries.size()) * rowHeight + 3 + footerHeight;
    }
    const overlay::Entry* entryFor(int id, bool expander = false) const {
        for (const auto& e : entries)
            if (expander ? (e.group != TaskGroup::none && overlay::expanderId(e) == id) : e.id == id)
                return &e;
        return nullptr;
    }
    const wchar_t* subLabel(int id) const {
        if(id==kResetOptionsRow)return L"恢复默认";
        if(id==static_cast<int>(OptionId::LaunchGame) && commands.launchingGame)return L"取消启动";
        if (id == overlay::backId)
            return fields == overlay::Fields::values && !choiceGroup.empty() ? choiceGroup.c_str()
                                                                             : optionSpec(choiceField)->label;
        if (id >= overlay::choiceFirst) {
            const auto* choice = overlay::choice(id, choiceField);
            return choice ? (id >= overlay::groupFirst ? choice->group : choice->label) : L"";
        }
        const auto* spec = optionSpec(static_cast<OptionId>(id));
        return spec ? spec->label : L"";
    }
    OverlayPosition* saved{};
    const bool* positionSaveFailed{};
    const bool* settingsSaveFailed{};
    const std::wstring* status{};
    HFONT normal{}, heading{}, small{};
    WNDPROC standardButton{};
    menu::FrameBuffer frame;
    RECT work{};

    int dpi = 96, scroll{}, maxScroll{};
    mutable int cachedEditorWidth{};
    mutable unsigned widthGeneration{};
    unsigned shownGeneration{};

    // Morph and animation state
    bool morphActive{};
    RECT morphFrom{};   // screen coords
    RECT targetShape{}; // screen coords of final collapsed/expanded/capsule shape
    ULONGLONG morphStart{};

    int curCapW{}, fromCapW{}, toCapW{};
    ULONGLONG capWidthStart{};
    bool capWidthAnim{};

    bool prevTaskOn[taskCount]{};
    ULONGLONG nameAnimStart[taskCount]{};
    bool nameAnimActive[taskCount]{};

    ULONGLONG pulseStart{};
    int pulseCount{};

    ULONGLONG accStart{};
    bool accAnimating{};
    float accFrom{}, accTo{}, accProgress{};

    ULONGLONG hotSince{};

    bool idleDimmed{}, idleFading{};
    ULONGLONG idleFadeStart{};
    BYTE idleAlpha{255};

    int px(int n) const { return MulDiv(n, dpi, 96); }
    RECT headerAction(int right, int top, int id) const {
        const int slot = id == closeId ? 0 : (id == headerLockId ? 1 : 2);
        return {right - px(4 + 17 * (slot + 1)), top + px(3), right - px(4 + 17 * slot), top + px(25)};
    }
    float scale() const { return dpi / 96.0f; }

    int selected() const {
        int n = 0;
        for (const auto& t : trayTasks) n += tasks.*t.enabled;
        return n;
    }
    const wchar_t* runningName() const {
        const int n = commands.runningOneTime;
        return n > 0 && n <= static_cast<int>(std::size(panel::dailyItems)) ? panel::dailyItems[n - 1].name
                                                                            : nullptr;
    }

    bool checked(int id) const {
        if (const auto* t = taskFor(id)) return tasks.*t->enabled;
        if (id >= overlay::choiceFirst && id < overlay::groupFirst) {
            const auto* c = overlay::choice(id, choiceField);
            return c && options.get(choiceField) == c->value;
        }
        if (id >= firstDailyId && id < firstDailyId + static_cast<int>(std::size(panel::dailyItems)))
            return commands.runningOneTime == id - firstDailyId + 1;
        if (const auto* spec = optionSpec(static_cast<OptionId>(id)); spec && spec->visibleInMenu())
            return spec->isToggle() && options.get(spec->id) != 0;
        return false;
    }

    ~View() {
        help.hide();
        if (window) {
            KillTimer(window, animTimerId);
            KillTimer(window, idleTimerId);
            DestroyWindow(window);
        }
        if (normal) DeleteObject(normal);
        if (heading) DeleteObject(heading);
        if (small) DeleteObject(small);
    }

    void invalidate() {
        if (window && !dirty) dirty = PostMessageW(window, repaint, 0, 0) != FALSE;
    }

    void setFonts(UINT value) {
        cachedEditorWidth=0;
        dpi = value ? static_cast<int>(value) : 96;
        LOGFONTW lf{};
        lf.lfHeight = -px(12);
        lf.lfQuality = CLEARTYPE_QUALITY;
        lstrcpynW(lf.lfFaceName, L"Microsoft YaHei UI", LF_FACESIZE);
        HFONT body = CreateFontIndirectW(&lf);
        lf.lfWeight = FW_SEMIBOLD;
        HFONT bold = CreateFontIndirectW(&lf);
        lf.lfHeight = -px(11);
        lf.lfWeight = FW_NORMAL;
        HFONT sm = CreateFontIndirectW(&lf);
        for (HWND child = GetWindow(window, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(body), FALSE);
        if (normal) DeleteObject(normal);
        if (heading) DeleteObject(heading);
        if (small) DeleteObject(small);
        normal = body;
        heading = bold;
        small = sm;
    }

    const wchar_t* statusText() const {
        if (*settingsSaveFailed) return L"设置未保存";
        return *positionSaveFailed ? L"位置未保存" : status->c_str();
    }

    void setNames() {
        cachedEditorWidth=0;
        if (!window) return;
        if (editing) {
            applyAccess();
            SetDlgItemTextW(window, pauseId, i18n::tr(paused ? L"继续任务" : L"暂停任务"));
            const auto current = static_cast<int>(page);
            const std::wstring name = std::wstring(i18n::tr(overlay::categories[current])) + i18n::tr(L"，切换到") +
                                      i18n::tr(overlay::categories[(current + 1) % 3]);
            SetDlgItemTextW(window, overlay::categoryId, name.c_str());
            if(expanded)for(auto id:items)SetDlgItemTextW(window,id,i18n::tr(subLabel(id)));
            for (const auto& task : entries) {
                if (task.kind == overlay::Kind::daily) {
                    const auto label = std::wstring(i18n::tr(task.name)) + (checked(task.id) ? i18n::tr(L"，停止") : L"");
                    SetDlgItemTextW(window, task.id, label.c_str());
                } else SetDlgItemTextW(window,task.id,i18n::tr(task.name));
                if (task.group == TaskGroup::none) continue;
                const auto label = std::wstring(i18n::tr(expanded && expandedTask == &task ? L"收起" : L"展开")) +
                                   i18n::tr(task.shortName) + i18n::tr(L"选项");
                SetDlgItemTextW(window, overlay::expanderId(task), label.c_str());
            }
        } else {
            std::wstring summary = L"ok-ap · ";
            if (paused) summary += i18n::tr(L"已暂停");
            else if (const auto* job = runningName())
                summary += i18n::tr(job);
            else if (!tasks.any()) summary += i18n::tr(L"待机");
            else {
                bool first = true;
                for (const auto& t : trayTasks) if (tasks.*t.enabled) {
                    if (!first) summary += L" · ";
                    summary += i18n::tr(t.shortName);
                    first = false;
                }
            }
            if (const auto* text = statusText(); *text) { summary += L" · "; summary += i18n::tr(text); }
            SetWindowTextW(window, summary.c_str());
        }
    }

    int measureCapsuleWidth() const {
        const int padX = px(10), gap = px(6), dotD = px(7);
        int contentW = 0;
        const int n = selected();
        if (const auto* job = runningName())
            contentW = ui::textWidth(normal, job);
        else if (n > 0) {
            const int sepW = ui::textWidth(normal, L" · ");
            bool first = true;
            for (const auto& t : trayTasks) {
                if (!(tasks.*t.enabled)) continue;
                if (!first) contentW += sepW;
                contentW += ui::textWidth(normal, t.shortName);
                first = false;
            }
        } else {
            contentW = ui::textWidth(normal, L"待机");
        }
        if (paused) {
            contentW += gap + px(9) + ui::textWidth(normal, L"已暂停");
        }
        if (const auto* text = statusText(); *text) {
            contentW += ui::textWidth(normal, L" · ") + ui::textWidth(normal, text);
        }
        return padX + dotD + gap + contentW + padX + px(2);
    }

    void refreshStatus(bool warnAppearedOrChanged) {
        setNames();
        if(editing && i18n::lookup && !IsRectEmpty(&work))position(work,true);
        resetIdleTimer();
        if (warnAppearedOrChanged) triggerPulse(2);
        if (!editing && !IsRectEmpty(&work)) {
            const int nextW = measureCapsuleWidth();
            if (animationsAllowed(highContrast)) {
                fromCapW = curCapW;
                toCapW = nextW;
                capWidthStart = GetTickCount64();
                capWidthAnim = true;
                // Keep window wide enough during transition.
                if (nextW > curCapW) {
                    curCapW = nextW;
                    position(work, true);
                    curCapW = fromCapW;
                }
                syncAnimTimer();
            } else {
                curCapW = toCapW = fromCapW = nextW;
                position(work, true);
            }
        }
        invalidate();
    }

    int travelX() const { return std::max<int>(0, work.right - work.left - px(panelWidth)); }
    int travelY() const { return std::max<int>(0, work.bottom - work.top - px(panelCollapsedHeight)); }

    POINT anchorPos(const RECT& area) const {
        const int maxX = std::max<int>(0, area.right - area.left - px(panelWidth));
        const int maxY = std::max<int>(0, area.bottom - area.top - px(panelCollapsedHeight));
        const int x = area.left + (saved->placed() ? MulDiv(maxX, saved->x, 10000) : std::min(maxX, px(14)));
        const int y = area.top + (saved->placed() ? MulDiv(maxY, saved->y, 10000) : maxY / 5);
        return {x, y};
    }

    std::wstring fieldValue(int id)const {
        if(id>=overlay::groupFirst)return L"›";
        const auto* spec=optionSpec(static_cast<OptionId>(id));
        if(!spec || spec->isToggle())return {};
        if(spec->editor==EditorKind::choice)return optionChoiceLabel(spec->id,options.get(spec->id));
        if(spec->editor==EditorKind::text) {
            const auto* current=options.text(spec->id);return current && !current->empty()?L"已设置":L"编辑";
        }
        if(spec->id==OptionId::GameExecutable && !options.gameExecutable.empty()) {
            const auto slash=options.gameExecutable.find_last_of(L"\\/");
            return options.gameExecutable.substr(slash==std::wstring::npos?0:slash+1);
        }
        return spec->editor==EditorKind::command ? L"›" : optionNumberText(*spec,options.get(spec->id));
    }
    int detailWidth(const std::wstring& text)const {
        if(text.empty())return 0;
        return std::min(px(i18n::lookup ? 112 : 55),ui::textWidth(small,text.c_str())+px(8));
    }
    int editorWidth()const {
        if(!i18n::lookup)return px(panelWidth);
        if(cachedEditorWidth && widthGeneration==i18n::generation)return cachedEditorWidth;
        widthGeneration=i18n::generation;
        int w=px(panelWidth);
        for(const auto& entry:entries) {
            const int margin=8+(entry.kind==overlay::Kind::management?8:22)+(entry.group==TaskGroup::none?0:22);
            const int action=entry.kind==overlay::Kind::daily && checked(entry.id) ? ui::textWidth(small,L"停止")+px(7) : px(4);
            w=std::max(w,ui::textWidth(normal,entry.name)+px(margin)+action);
        }
        if(expanded)for(int id:items)w=std::max(w,px(34)+ui::textWidth(normal,subLabel(id))+detailWidth(fieldValue(id)));
        if(const auto* status=editorStatusText();*status)
            w=std::max(w,px(18+6+7+5+headerActionsWidth+2)+ui::textWidth(heading,L"ok-ap")+ui::textWidth(small,status));
        const auto footer=std::max(ui::textWidth(normal,paused?L"继续":L"暂停"),ui::textWidth(normal,L"锁定"));
        w=std::max(w,2*(footer+px(28)));
        // Bound long paths and unusually long translations inside the game.
        // The full label remains available on its native button and tooltip.
        cachedEditorWidth=std::min(w,px(360));
        return cachedEditorWidth;
    }
    int desiredEditorHeight(int aw, int ah) const {
        (void)aw;
        const int accH = static_cast<int>(std::lround(px(accordionHeight()) * accProgress));
        return std::min(px(baseHeight()) + std::min(accH, px(6 * optHeight)), ah);
    }

    RECT computeTargetRect(const RECT& area) const {
        const POINT pt = anchorPos(area);
        const int aw = area.right - area.left, ah = area.bottom - area.top;
        int w = 0, h = 0;
        if (editing) {
            w = std::min(editorWidth(), aw);
            h = desiredEditorHeight(aw, ah);
        } else {
            const int cw = curCapW > 0 ? curCapW : measureCapsuleWidth();
            w = std::clamp(cw, 1, aw);
            h = std::min(px(capsuleHeight), ah);
        }
        const int x = std::clamp<int>(pt.x, area.left, std::max<int>(area.left, area.right - w));
        const int y = std::clamp<int>(pt.y, area.top, std::max<int>(area.top, area.bottom - h));
        return {x, y, x + w, y + h};
    }

    bool anyAnimationRunning() const {
        if (morphActive || capWidthAnim || accAnimating || idleFading) return true;
        const auto now = GetTickCount64();
        if (animationsAllowed(highContrast)) {
            if (hot && now - hotSince < hoverMs) return true;
            for (int i = 0; i < taskCount; ++i)
                if (nameAnimActive[i] && now - nameAnimStart[i] < nameInMs) return true;
            if (pulseCount > 0 && now - pulseStart < static_cast<ULONGLONG>(pulseCount) * pulseMs) return true;
        }
        return false;
    }

    void syncAnimTimer() {
        if (!window) return;
        if (anyAnimationRunning()) SetTimer(window, animTimerId, 16, nullptr);
        else KillTimer(window, animTimerId);
    }

    void resetIdleTimer() {
        if (!window) return;
        idleDimmed = false;
        idleFading = false;
        idleAlpha = 255;
        KillTimer(window, idleTimerId);
        if (!editing) SetTimer(window, idleTimerId, static_cast<UINT>(idleWaitMs), nullptr);
    }

    void triggerPulse(int count) {
        if (!animationsAllowed(highContrast) || count <= 0) return;
        pulseStart = GetTickCount64();
        pulseCount = count;
        syncAnimTimer();
    }

    bool add(int id, const wchar_t* name) {
        HWND row = CreateWindowExW(0, L"BUTTON", i18n::tr(name), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 1, 1,
            window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
        if (!row) return false;
        const auto previous = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(row, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(buttonProc)));
        if (!previous) { DestroyWindow(row); return false; }
        standardButton = previous;
        if (normal) SendMessageW(row, WM_SETFONT, reinterpret_cast<WPARAM>(normal), FALSE);
        return true;
    }

    bool create(const RECT& area, const RECT* morphSource) {
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = proc;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = editing ? editorClass : hudClass;
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        DWORD ex = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED;
        ex |= editing ? WS_EX_CONTROLPARENT : WS_EX_TRANSPARENT | WS_EX_NOACTIVATE;
        window = CreateWindowExW(ex, wc.lpszClassName, L"ok-ap", WS_POPUP, area.left, area.top, 1, 1,
                                 owner, nullptr, wc.hInstance, this);
        if (!window) return false;
        highContrast = menu::palette().highContrast;
        if (editing) {
            if (!add(headerLockId, L"锁定浮层") || !add(closeId, L"关闭浮层")) return false;
            if (!add(overlay::categoryId, L"切换分类") || !selectPage(page, commands.debug, false))
                return false;
            if (!add(pauseId, L"暂停任务") || !add(lockId, L"锁定浮层")) return false;
        } else if (morphSource)
            entries = overlay::pageEntries(page, commands.debug);
        setFonts(GetDpiForWindow(window));
        setNames();
        for (int i = 0; i < taskCount; ++i) prevTaskOn[i] = tasks.*trayTasks[i].enabled;
        toCapW = curCapW = fromCapW = measureCapsuleWidth();

        if (morphSource && !IsRectEmpty(morphSource) && animationsAllowed(highContrast)) {
            morphFrom = *morphSource;
            morphStart = GetTickCount64();
            morphActive = true;
        }
        position(area, true);
        if (!paint()) return false;
        if (!SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE))
            return false;
        const HWND fg = GetForegroundWindow();
        if (editing && (fg == game || fg == window) && SetForegroundWindow(window))
            SetFocus(GetDlgItem(window, entries.empty() ? overlay::categoryId : entries.front().id));
        syncAnimTimer();
        resetIdleTimer();
        return true;
    }

    void position(const RECT& area, bool force = false) {
        if (dragging) { work = area; return; }
        if (!force && EqualRect(&work, &area)) return;
        work = area;
        targetShape = computeTargetRect(area);
        RECT bounds = targetShape;
        if (morphActive) {
            UnionRect(&bounds, &morphFrom, &targetShape);
            bounds.right = std::min<LONG>(area.right, bounds.right + px(12));
            bounds.bottom = std::min<LONG>(area.bottom, bounds.bottom + px(12));
            bounds.left = std::max<LONG>(area.left, bounds.left);
            bounds.top = std::max<LONG>(area.top, bounds.top);
        }
        if (editing) {
            const int fullContent =
                px(baseHeight()) + static_cast<int>(std::lround(px(accordionHeight()) * accProgress));
            maxScroll = std::max<int>(0, fullContent - (targetShape.bottom - targetShape.top));
            scroll = std::clamp(scroll, 0, maxScroll);
        } else {
            maxScroll = 0;
            scroll = 0;
        }
        SetWindowPos(window, HWND_TOPMOST, bounds.left, bounds.top,
                     std::max<int>(1, bounds.right - bounds.left),
                     std::max<int>(1, bounds.bottom - bounds.top), SWP_NOACTIVATE);
        if (editing) layout(bounds);
        invalidate();
    }

    void layout(const RECT& windowBounds) {
        const int ox = morphActive ? (targetShape.left - windowBounds.left) : 0;
        const int oy = morphActive ? (targetShape.top - windowBounds.top) : 0;
        const int w = morphActive ? (targetShape.right - targetShape.left) : (windowBounds.right - windowBounds.left);
        auto set = [&](int id, int left, int y, int right, int h, bool visible) {
            HWND c = GetDlgItem(window, id);
            if (!c) return;
            if (!visible) { ShowWindow(c, SW_HIDE); return; }
            SetWindowPos(c, nullptr, ox + left, oy + y, std::max(1, right - left), std::max(1, h),
                         SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
        };
        for (int id : {overlay::categoryId, headerLockId, closeId}) {
            const auto r = headerAction(w, 0, id);
            set(id, r.left, r.top, r.right, r.bottom - r.top, true);
        }
        const int pad = px(4), bodyStart = px(headHeight);
        const int panelHeight =
            morphActive ? targetShape.bottom - targetShape.top : windowBounds.bottom - windowBounds.top;
        const int bodyBottom = std::max(bodyStart, panelHeight - px(footerHeight));
        auto body = [&](int id, int x, int y, int right, int bottom, bool visible = true) {
            const int top = std::max(y, bodyStart), last = std::min(bottom, bodyBottom);
            set(id, x, top, right, last - top, visible && last > top);
        };
        const int row = px(rowHeight);
        const int accH = static_cast<int>(std::lround(px(accordionHeight()) * accProgress));
        int y = bodyStart + px(3) - scroll;
        for (const auto& e : entries) {
            const int right = e.group != TaskGroup::none ? w - pad - px(22) : w - pad;
            body(e.id, pad, y, right, y + row);
            if (e.group != TaskGroup::none)
                body(overlay::expanderId(e), right, y, w - pad, y + row);
            y += row;
            if (expandedTask == &e) {
                if (expanded)
                    for (std::size_t j = 0; j < items.size(); ++j) {
                        const int top = y + px(static_cast<int>(j) * optHeight);
                        const int bottom = y + px(static_cast<int>(j + 1) * optHeight);
                        body(items[j], pad, top, w - pad, std::min(bottom, y + accH), top < y + accH);
                    }
                y += accH;
            }
        }
        const int footY = panelHeight - px(footerHeight) + px(4), mid = w / 2;
        set(pauseId, px(6), footY, mid - px(2), px(24), true);
        set(lockId, mid + px(2), footY, w - px(6), px(24), true);
    }

    void setScroll(int value) {
        const int next = std::clamp(value, 0, maxScroll);
        if (next != scroll) {
            scroll = next;
            RECT wr{};
            GetWindowRect(window, &wr);
            layout(wr);
            invalidate();
        }
    }

    void reveal(HWND child) {
        if (!child || !maxScroll)
            return;
        const int id = GetDlgCtrlID(child), start = px(headHeight), row = px(rowHeight);
        const int bottom = targetShape.bottom - targetShape.top - px(footerHeight);
        int y = start + px(3), h = row;
        bool found = false;
        for (const auto& e : entries) {
            if (id == e.id || (e.group != TaskGroup::none && id == overlay::expanderId(e))) {
                found = true;
                break;
            }
            y += row;
            if (expandedTask == &e && expanded) {
                auto it = std::find(items.begin(), items.end(), id);
                if (it != items.end()) {
                    const int j = static_cast<int>(it - items.begin());
                    y += px(j * optHeight);
                    h = px((j + 1) * optHeight) - px(j * optHeight);
                    found = true;
                    break;
                }
                y += px(static_cast<int>(items.size()) * optHeight);
            }
        }
        if (!found)
            return;
        if (y - scroll < start)
            setScroll(y - start);
        else if (y + h - scroll > bottom)
            setScroll(y + h - bottom);
    }

    void cancelHelp() {
        if (window) {
            KillTimer(window, helpTimerId);
            KillTimer(window, expireHelpTimerId);
        }
        help.hide();
    }
    const wchar_t* helpFor(int id) {
        if(id==kResetOptionsRow)return L"恢复此任务的默认设置，包括隐藏的调节参数。";
        if (id == static_cast<int>(OptionId::GameExecutable) && !options.gameExecutable.empty()) {
            contextualHelp = std::wstring(optionSpec(OptionId::GameExecutable)->description) + L"\n" +
                             options.gameExecutable;
            return contextualHelp.c_str();
        }
        if (auto* e = entryFor(id))
            return e->help;
        if (auto* e = entryFor(id, true))
            return e->help;
        if (auto* spec = optionSpec(static_cast<OptionId>(id)))
            return spec->description;
        if (id == overlay::categoryId) {
            constexpr const wchar_t* names[]{L"当前为常驻任务，点击切换到日常。",
                                             L"当前为日常任务，点击切换到管理。",
                                             L"当前为管理，点击切换到常驻任务。"};
            return names[static_cast<int>(page)];
        }
        if (id == pauseId)
            return L"暂停或继续全部任务。Ctrl+Alt+F11";
        if (id == lockId || id == headerLockId)
            return L"锁定面板并恢复操作游戏。Ctrl+Alt+F10";
        if (id == closeId)
            return L"关闭游戏内浮层。";
        return nullptr;
    }
    void removeRow(int id) {
        if (auto w = GetDlgItem(window, id)) {
            if (w == hot) {
                cancelHelp();
                hot = nullptr;
            }
            if (GetFocus() == w)
                SetFocus(GetDlgItem(window, overlay::categoryId));
            DestroyWindow(w);
        }
    }
    bool selectPage(PanelPage next, bool debug, bool focus) {
        if (static_cast<unsigned>(next) > 2)
            return false;
        auto replacement = overlay::pageEntries(next, debug);
        std::vector<int> added;
        auto ensure = [&](int id, const wchar_t* name) {
            if (GetDlgItem(window, id))
                return true;
            if (!add(id, name))
                return false;
            added.push_back(id);
            return true;
        };
        for (const auto& e : replacement) {
            if (!ensure(e.id, e.name) ||
                (e.group != TaskGroup::none && !ensure(overlay::expanderId(e), e.name))) {
                for (auto id : added)
                    removeRow(id);
                return false;
            }
        }
        cancelHelp();
        if (focus)
            SetFocus(GetDlgItem(window, overlay::categoryId));
        for (int id : items)
            removeRow(id);
        items.clear();
        expanded = false;
        expandedTask = nullptr;
        fields = overlay::Fields::normal;
        choiceGroup.clear();
        accAnimating = false;
        accProgress = accFrom = accTo = 0;
        for (const auto& e : entries)
            if (std::none_of(replacement.begin(), replacement.end(),
                             [&](const auto& x) { return x.id == e.id; })) {
                removeRow(e.id);
                if (e.group != TaskGroup::none)
                    removeRow(overlay::expanderId(e));
            }
        entries = std::move(replacement);
        page = next;
        scroll = 0;
        setNames();
        if (!IsRectEmpty(&work))
            position(work, true);
        if (focus && hot == GetDlgItem(window, overlay::categoryId))
            SetTimer(window, helpTimerId, 500, nullptr);
        return true;
    }
    bool syncOptionRows(const std::vector<int>& next) {
        cachedEditorWidth=0;
        std::vector<int> added;
        for (int id : next)
            if (!GetDlgItem(window, id)) {
                if (!add(id, subLabel(id))) {
                    for (int created : added)
                        removeRow(created);
                    return false;
                }
                added.push_back(id);
            }
        for (int id : items)
            if (std::find(next.begin(), next.end(), id) == next.end())
                removeRow(id);
        items = next;
        applyAccess();
        for (int id : next)
            SetDlgItemTextW(window, id, i18n::tr(subLabel(id)));
        return true;
    }
    bool readOnly()const {return expandedTask && optionsLocked(expandedTask->group,tasks,commands);}
    void applyAccess() {
        if(!window)return;
        const bool locked=readOnly();
        for(int id:items) {
            const auto* s=optionSpec(static_cast<OptionId>(id));
            const bool navigate=id==overlay::backId || id>=overlay::groupFirst || (s && (s->editor==EditorKind::text || s->editor==EditorKind::choice));
            if(auto child=GetDlgItem(window,id))EnableWindow(child,!locked || navigate);
        }
    }
    std::vector<int> nextFields() const {
        return expandedTask ? overlay::subRows(*expandedTask, options, fields, choiceField, choiceGroup)
                            : std::vector<int>{};
    }
    void toggleOptions(const overlay::Entry& task, bool animate = true) {
        cancelHelp();
        const bool close = expanded && expandedTask == &task;
        if (expandedTask != &task)
            accProgress = 0.f;
        fields = overlay::Fields::normal;
        choiceGroup.clear();
        if (close) {
            auto previous = items;
            syncOptionRows({});
            items = std::move(previous);
            expanded = false;
        } else {
            const auto* previous = expandedTask;
            expandedTask = &task;
            if (!syncOptionRows(nextFields())) {
                expandedTask = previous;
                return;
            }
            expanded = true;
        }
        setNames();
        scroll = 0;
        if (animate && animationsAllowed(highContrast)) {
            accFrom = accProgress;
            accTo = expanded ? 1.f : 0.f;
            accStart = GetTickCount64();
            accAnimating = true;
            syncAnimTimer();
        } else {
            accProgress = expanded ? 1.f : 0.f;
            accAnimating = false;
        }
        position(work, true);
        if (close)
            SetFocus(GetDlgItem(window, overlay::expanderId(task)));
    }
    void showFields(overlay::Fields mode, OptionId field, const wchar_t* group, int focus) {
        if (!expanded || !expandedTask)
            return;
        cancelHelp();
        const auto oldMode = fields;
        const auto oldId = choiceField;
        auto oldGroup = choiceGroup;
        fields = mode;
        choiceField = field;
        choiceGroup = group ? group : L"";
        if (!syncOptionRows(nextFields())) {
            fields = oldMode;
            choiceField = oldId;
            choiceGroup = std::move(oldGroup);
            return;
        }
        accAnimating = false;
        accProgress = 1;
        scroll = 0;
        position(work, true);
        if (auto button = GetDlgItem(window, focus)) {
            reveal(button);
            SetFocus(button);
        }
    }
    void back() {
        if (!expanded || !expandedTask)
            return;
        if (fields == overlay::Fields::values && !choiceGroup.empty()) {
            const auto list = optionChoices(choiceField);
            int focus = overlay::backId;
            for (std::size_t i = 0; i < list.size(); ++i)
                if (list[i].group && choiceGroup == list[i].group) {
                    focus = overlay::groupFirst + static_cast<int>(i);
                    break;
                }
            showFields(overlay::Fields::groups, choiceField, nullptr, focus);
        } else if (fields != overlay::Fields::normal)
            showFields(overlay::Fields::normal, choiceField, nullptr, static_cast<int>(choiceField));
        else
            toggleOptions(*expandedTask);
    }
    void activate(int id) {
        cancelHelp();
        if (id == overlay::categoryId) {
            const auto next = static_cast<PanelPage>((static_cast<int>(page) + 1) % 3);
            if (selectPage(next, commands.debug, true))
                SendMessageW(owner, kPanelPageChanged, static_cast<WPARAM>(next), 0);
            return;
        }
        if (const auto* task = entryFor(id, true)) {
            toggleOptions(*task);
            return;
        }
        if (id == lockId || id == headerLockId || id == closeId) {
            PostMessageW(owner, id == closeId ? kOverlayClose : kOverlayLock, 0, 0);
            return;
        }
        if (id == pauseId) {
            SendMessageW(owner, kOverlayPause, 0, 0);
            return;
        }
        if (const auto* e = entryFor(id)) {
            if (e->kind == overlay::Kind::trigger)
                SendMessageW(owner, kPanelToggle, id, 0);
            else if (e->kind == overlay::Kind::daily) {
                const int job = id - firstDailyId + 1;
                if (!commands.runningOneTime || commands.runningOneTime == job)
                    PostMessageW(owner, kRunOneTime, job, 0);
            } else if (id == kGeneralRow)
                toggleOptions(*e);
            else
                PostMessageW(owner, id == kCharactersRow ? kOpenCharacters : kManageSettings, id, 0);
            return;
        }
        if (!expanded || std::find(items.begin(), items.end(), id) == items.end())
            return;
        if (id == overlay::backId) {
            back();
            return;
        }
        const bool locked=readOnly();
        if(id==kResetOptionsRow) {
            if(!locked && expandedTask && groupModified(options,expandedTask->group))
                SendMessageW(owner,kResetTaskOptions,static_cast<WPARAM>(expandedTask->group),0);
            return;
        }
        if (id >= overlay::choiceFirst) {
            if(locked && id<overlay::groupFirst)return;
            const auto* c = overlay::choice(id, choiceField);
            if (!c)
                return;
            if (id >= overlay::groupFirst)
                showFields(overlay::Fields::values, choiceField, c->group, overlay::backId);
            else {
                const HWND sender = window;
                const auto field = choiceField;
                if (SendMessageW(owner, kPanelOption, static_cast<WPARAM>(field), c->value) &&
                    IsWindow(sender) &&
                    GetWindowLongPtrW(sender, GWLP_USERDATA) == reinterpret_cast<LONG_PTR>(this))
                    showFields(overlay::Fields::normal, field, nullptr, static_cast<int>(field));
            }
            return;
        }
        const auto* spec = optionSpec(static_cast<OptionId>(id));
        if (!spec || !spec->visibleInMenu())
            return;
        if(locked && spec->editor!=EditorKind::choice) {
            if(spec->editor==EditorKind::text)if(const auto* current=options.text(spec->id))
                editOptionText(window,*spec,*current,nullptr,true);
            return;
        }
        if (spec->editor == EditorKind::command) {
            PostMessageW(owner, spec->id == OptionId::CharacterLibrary ? kOpenCharacters : kManageSettings, id,
                         0);
        } else if (spec->editor == EditorKind::choice) {
            const auto choices = optionChoices(spec->id);
            if (!choices.empty())
                showFields(choices[0].group ? overlay::Fields::groups : overlay::Fields::values, spec->id,
                           nullptr, overlay::backId);
        } else if (spec->isToggle())
            SendMessageW(owner, kPanelOption, id, !checked(id));
        else {
            const HWND host = owner, sender = window;
            if (spec->editor == EditorKind::text) {
                if(SendMessageW(host,kPrepareTextField,id,0)!=0)return;
                if (const auto* current = options.text(spec->id)) {
                    auto value = editOptionText(sender, *spec, *current);
                    if (value && IsWindow(sender) && IsWindow(host))
                        sendTextOption(host, sender, spec->id, *value);
                }
            } else {
                auto value = editOptionNumber(sender, *spec, options.get(spec->id));
                if (value && IsWindow(sender) && IsWindow(host))
                    SendMessageW(host, kPanelOption, id, *value);
            }
        }
    }
    void moveFocus(int id, WPARAM key) {
        std::vector<int> sequence{overlay::categoryId};
        for (const auto& e : entries) {
            sequence.push_back(e.id);
            if (expanded && expandedTask == &e)
                sequence.insert(sequence.end(), items.begin(), items.end());
        }
        sequence.push_back(pauseId);
        sequence.push_back(lockId);
        auto it = std::find(sequence.begin(), sequence.end(), id);
        int i = it == sequence.end() ? 0 : static_cast<int>(it - sequence.begin());
        const int n = static_cast<int>(sequence.size());
        if (key == VK_HOME)
            i = 0;
        else if (key == VK_END)
            i = n - 1;
        else
            i = (i + (key == VK_UP ? n - 1 : 1)) % n;
        auto next = GetDlgItem(window, sequence[i]);
        reveal(next);
        if (next)
            SetFocus(next);
    }

    void moved() {
        RECT windowRect{}, area{};
        if (!GetWindowRect(window, &windowRect) || !gameArea(game, area)) return;
        work = area;
        const int maxX = std::max<int>(0, area.right - area.left - px(panelWidth));
        const int maxY = std::max<int>(0, area.bottom - area.top - px(panelCollapsedHeight));
        const int x = std::clamp<int>(windowRect.left - area.left, 0, maxX);
        const int y = std::clamp<int>(windowRect.top - area.top, 0, maxY);
        if (maxX) saved->x = MulDiv(x, 10000, maxX);
        else if (!saved->placed()) saved->x = 0;
        if (maxY) saved->y = MulDiv(y, 10000, maxY);
        else if (!saved->placed()) saved->y = 0;
        position(area, true);
        SendMessageW(owner, kOverlayMoved, static_cast<WPARAM>(saved->x), static_cast<LPARAM>(saved->y));
    }

    const wchar_t* editorStatusText() const {
        if (const auto* text = statusText(); *text) return text;
        if (!lockKey || !pauseKey) return L"快捷键被占用";
        if (paused) return L"已暂停";
        return L"";
    }

    void drawPulse(ui::Canvas& c, float cx, float cy, float dotR, const Colors& col, ULONGLONG now) const {
        if (pulseCount <= 0 || !animationsAllowed(highContrast)) return;
        const ULONGLONG elapsed = now - pulseStart;
        const ULONGLONG total = static_cast<ULONGLONG>(pulseCount) * pulseMs;
        if (elapsed >= total) return;
        const float t = static_cast<float>(elapsed % pulseMs) / static_cast<float>(pulseMs);
        const float ringR = dotR * (1.0f + 1.6f * t);
        const unsigned a = static_cast<unsigned>(255.0f * 0.9f * (1.0f - t) + 0.5f);
        const float s = scale();
        // Approximate anti-aliased ring by stroking a circle-radius rounded box.
        const RECT rr{
            static_cast<LONG>(std::lround(cx - ringR)),
            static_cast<LONG>(std::lround(cy - ringR)),
            static_cast<LONG>(std::lround(cx + ringR)),
            static_cast<LONG>(std::lround(cy + ringR))
        };
        c.strokeRound(rr, ringR, 1.5f * s, col.amber, a);
    }

    void paintCapsuleContent(ui::Canvas& c, RECT box, const Colors& col, unsigned contentAlpha, ULONGLONG now) const {
        if (!contentAlpha) return;
        const float s = scale();
        const float dotR = 3.5f * s;
        const float dotCx = box.left + 10.0f * s + dotR;
        const float dotCy = (box.top + box.bottom) * 0.5f;
        const COLORREF dotCol =
            (paused || *statusText()) ? col.amber : (tasks.any() || runningName() ? col.green : col.muted);
        c.fillCircle(dotCx, dotCy, dotR, dotCol, contentAlpha);
        drawPulse(c, dotCx, dotCy, dotR, col, now);

        int x = box.left + px(10 + 7 + 6);
        const int y0 = box.top, y1 = box.bottom;
        const int n = selected();
        if (const auto* job = runningName()) {
            const int w = ui::textWidth(normal, job);
            c.text({x, y0, x + w + 2, y1}, job, normal, col.ink, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX,
                   contentAlpha);
            x += w;
        } else if (n > 0) {
            const int sepW = ui::textWidth(normal, L" · ");
            const unsigned baseNameAlpha = paused ? (contentAlpha * 140u + 127u) / 255u : contentAlpha;
            bool first = true;
            for (int i = 0; i < taskCount; ++i) {
                if (!(tasks.*trayTasks[i].enabled)) continue;
                if (!first) {
                    const unsigned sepAlpha = (baseNameAlpha * 155u + 127u) / 255u;
                    c.text({x, y0, x + sepW + 2, y1}, L" · ", normal, col.ink,
                           DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, sepAlpha);
                    x += sepW;
                }
                const wchar_t* label = trayTasks[i].shortName;
                const int w = ui::textWidth(normal, label);
                COLORREF nameCol = col.ink;
                unsigned nameAlpha = baseNameAlpha;
                if (nameAnimActive[i] && animationsAllowed(highContrast)) {
                    const ULONGLONG el = now - nameAnimStart[i];
                    if (el < nameInMs) {
                        const float t = static_cast<float>(el) / static_cast<float>(nameInMs);
                        nameAlpha = static_cast<unsigned>(baseNameAlpha * t + 0.5f);
                        nameCol = lerpColor(col.highlight, col.ink, t);
                    }
                }
                c.text({x, y0, x + w + 2, y1}, label, normal, nameCol,
                       DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, nameAlpha);
                x += w;
                first = false;
            }
        } else {
            const int w = ui::textWidth(normal, L"待机");
            c.text({x, y0, x + w + 2, y1}, L"待机", normal, col.muted,
                   DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, contentAlpha);
            x += w;
        }
        if (paused) {
            x += px(6);
            drawPauseBars(c, x + 3.0f * s, dotCy, s, col.amber, contentAlpha);
            x += px(9);
            const int pw = ui::textWidth(normal, L"已暂停");
            c.text({x, y0, x + pw + 2, y1}, L"已暂停", normal, col.amber,
                   DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, contentAlpha);
            x += pw;
        }
        if (const auto* text = statusText(); *text) {
            const int sw = ui::textWidth(normal, L" · ") + ui::textWidth(normal, text);
            std::wstring warnText = std::wstring(L" · ") + text;
            c.text({x, y0, x + sw + 2, y1}, warnText.c_str(), normal, col.amber,
                   DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, contentAlpha);
        }
    }

    void paintEditorContent(ui::Canvas& c, RECT box, const Colors& col, unsigned contentAlpha, ULONGLONG now) const {
        if (!contentAlpha) return;
        const float s = scale();
        const int w = box.right - box.left;
        const int head = px(headHeight);
        const int hy0 = box.top;
        const int hy1 = hy0 + head;

        // Header
        {
            const float gripX = box.left + 10.5f * s;
            const float headCy = (hy0 + hy1) * 0.5f;
            for (int r = -1; r <= 1; ++r) {
                for (int colIdx = 0; colIdx <= 1; ++colIdx) {
                    c.fillCircle(gripX + colIdx * 3.0f * s, headCy + r * 3.0f * s, 0.9f * s, col.muted, contentAlpha);
                }
            }
            const int titleL = box.left + px(18);
            const int titleW = ui::textWidth(heading, L"ok-ap");
            c.text({titleL, hy0, titleL + titleW + 2, hy1}, L"ok-ap", heading, col.ink,
                   DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, contentAlpha);

            const wchar_t* st = editorStatusText();
            const bool hasWarn = *st != 0;
            const float dotR = 3.5f * s;
            const float dotCx = titleL + titleW + px(6) + dotR;
            const COLORREF dotCol = hasWarn ? col.amber : (tasks.any() ? col.green : col.muted);
            c.fillCircle(dotCx, headCy, dotR, dotCol, contentAlpha);
            drawPulse(c, dotCx, headCy, dotR, col, now);

            const int btnAreaL = box.left + w - px(headerActionsWidth);
            if (hasWarn) {
                const int stL = static_cast<int>(std::lround(dotCx + dotR + 5.0f * s));
                if (stL < btnAreaL) {
                    c.text({stL, hy0, btnAreaL, hy1}, st, small, col.amber,
                           DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX, contentAlpha);
                }
            }

            for (int id : {overlay::categoryId, headerLockId, closeId}) {
                const RECT rect = headerAction(box.right, hy0, id);
                const auto button = GetDlgItem(window, id);
                const bool highlighted = button && (hot == button || GetFocus() == button);
                if (highlighted)
                    c.fillRound(rect, 4.f * s, col.hover, (col.hoverAlpha * contentAlpha + 127u) / 255u);
                const auto ink = col.highContrast && highlighted ? col.onAccent : col.muted;
                const float cx = (rect.left + rect.right) * .5f, cy = (rect.top + rect.bottom) * .5f;
                if (id == closeId) {
                    c.line(cx - 3.5f * s, cy - 3.5f * s, cx + 3.5f * s, cy + 3.5f * s, 1.3f * s, ink,
                           contentAlpha);
                    c.line(cx + 3.5f * s, cy - 3.5f * s, cx - 3.5f * s, cy + 3.5f * s, 1.3f * s, ink,
                           contentAlpha);
                } else if (id == headerLockId)
                    drawPadlock(c, cx, cy, s, ink, contentAlpha);
                else {
                    const float thick = 1.2f * s;
                    c.line(cx - 5 * s, cy - 2 * s, cx + 4 * s, cy - 2 * s, thick, ink, contentAlpha);
                    c.line(cx + 1.5f * s, cy - 4.5f * s, cx + 4 * s, cy - 2 * s, thick, ink, contentAlpha);
                    c.line(cx + 4 * s, cy + 2 * s, cx - 5 * s, cy + 2 * s, thick, ink, contentAlpha);
                    c.line(cx - 5 * s, cy + 2 * s, cx - 2.5f * s, cy + 4.5f * s, thick, ink, contentAlpha);
                }
            }

            // Header bottom hairline
            c.fillRect({box.left + px(4), hy1 - 1, box.right - px(4), hy1}, col.edge,
                       (col.edgeAlpha * contentAlpha + 127u) / 255u);
        }

        const int bodyStart = hy1;
        RECT bodyClip{box.left, std::max<LONG>(box.top, bodyStart), box.right, box.bottom - px(footerHeight)};
        c.setClip(bodyClip);

        const int pad = px(4), row = px(rowHeight);
        const int accH = static_cast<int>(std::lround(px(accordionHeight()) * accProgress));
        int y = bodyStart + px(3) - scroll;
        HWND focused = GetFocus();

        for (const auto& t : entries) {
            HWND rowWin = GetDlgItem(window, t.id);
            const int rowRight = (t.group != TaskGroup::none) ? box.right - pad - px(22) : box.right - pad;
            const RECT r{box.left + pad, y, rowRight, y + row};
            const bool hov = rowWin && hot == rowWin;
            const bool foc = rowWin && focused == rowWin;
            if (hov || foc) {
                const float hAlpha = hov && animationsAllowed(highContrast)
                    ? clamp01(static_cast<float>(now - hotSince) / static_cast<float>(hoverMs)) : 1.0f;
                c.fillRound(r, 5.0f * s, col.hover,
                            static_cast<unsigned>((col.hoverAlpha * contentAlpha * hAlpha) / 255.0f + 0.5f));
            }
            const float cy = (r.top + r.bottom) * 0.5f;
            int labelOffset = 8, trail = px(4);
            COLORREF textCol = (col.highContrast && (hov || foc)) ? col.onAccent : col.ink;
            if (t.kind == overlay::Kind::trigger) {
                drawCheckbox(c, r.left + 11.5f * s, cy, s, checked(t.id), col, contentAlpha);
                labelOffset = 22;
            } else if (t.kind == overlay::Kind::daily) {
                labelOffset = 22;
                if (checked(t.id)) {
                    c.fillRound({r.left + px(8), static_cast<LONG>(cy) - px(3), r.left + px(15),
                                 static_cast<LONG>(cy) + px(4)},
                                1.3f * s, col.amber, contentAlpha);
                    trail = i18n::lookup?std::max(px(29),ui::textWidth(small,L"停止")+px(7)):px(29);
                    c.text({r.right - trail, r.top, r.right - px(3), r.bottom}, L"停止", small, col.amber,
                           DT_SINGLELINE | DT_VCENTER | DT_RIGHT, contentAlpha);
                } else {
                    if (commands.runningOneTime)
                        textCol = col.muted;
                    drawPlayTri(c, r.left + 11.f * s, cy, s, commands.runningOneTime ? col.muted : col.accent,
                                contentAlpha);
                }
            }
            c.text({r.left + px(labelOffset), r.top, r.right - trail, r.bottom}, t.name, normal, textCol,
                   DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX, contentAlpha);

            if (t.group != TaskGroup::none) {
                HWND optBtn = GetDlgItem(window, overlay::expanderId(t));
                const RECT cr{box.right - pad - px(22), y, box.right - pad, y + row};
                const bool chov = optBtn && hot == optBtn;
                const bool cfoc = optBtn && focused == optBtn;
                if (chov || cfoc) {
                    c.fillRound(cr, 5.0f * s, col.hover, (col.hoverAlpha * contentAlpha + 127u) / 255u);
                }
                const float divAlpha = (1.0f - accProgress) * (col.edgeAlpha * contentAlpha / 255.0f);
                if (divAlpha > 0.5f) {
                    c.line(static_cast<float>(cr.left) + 0.5f, cr.top + 4.0f * s,
                           static_cast<float>(cr.left) + 0.5f, cr.bottom - 4.0f * s, 1.0f * s,
                           col.edge, static_cast<unsigned>(divAlpha));
                }
                const float ccx = (cr.left + cr.right) * 0.5f;
                const float angle = expandedTask == &t ? accProgress * 1.5707963f : 0.0f; // 0 -> 90 deg
                const float cs = std::cos(angle), sn = std::sin(angle);
                auto rot = [&](float dx, float dy) -> std::pair<float, float> {
                    return {ccx + dx * cs - dy * sn, cy + dx * sn + dy * cs};
                };
                auto [x1, y1] = rot(-1.6f * s, -3.2f * s);
                auto [x2, y2] = rot(1.8f * s, 0.0f);
                auto [x3, y3] = rot(-1.6f * s, 3.2f * s);
                const COLORREF cc = (col.highContrast && (chov || cfoc)) ? col.onAccent : col.ink;
                c.line(x1, y1, x2, y2, 1.25f * s, cc, contentAlpha);
                c.line(x2, y2, x3, y3, 1.25f * s, cc, contentAlpha);

                y += row;
                if (expandedTask != &t) continue;
                if (accH > 0) {
                    RECT accClip{box.left, std::max<LONG>(bodyClip.top, y), box.right, std::min<LONG>(bodyClip.bottom, y + accH)};
                    c.setClip(accClip);
                    for (int j = 0; j < static_cast<int>(items.size()); ++j) {
                        const int oid = items[j];
                        const RECT orow{box.left + pad, y + px(j * optHeight), box.right - pad,
                                        y + px((j + 1) * optHeight)};
                        HWND ob = GetDlgItem(window, static_cast<int>(oid));
                        const bool ohov = ob && hot == ob;
                        const bool ofoc = ob && focused == ob;
                        if (ohov || ofoc) {
                            c.fillRound(orow, 5.0f * s, col.hover, (col.hoverAlpha * contentAlpha + 127u) / 255u);
                        }
                        const float ocy = (orow.top + orow.bottom) * 0.5f;
                        if (checked(oid)) {
                            const float ckX = orow.left + 12.0f * s;
                            c.line(ckX - 2.8f * s, ocy + 0.2f * s, ckX - 0.6f * s, ocy + 2.4f * s, 1.3f * s, col.accent, contentAlpha);
                            c.line(ckX - 0.6f * s, ocy + 2.4f * s, ckX + 3.0f * s, ocy - 2.2f * s, 1.3f * s, col.accent, contentAlpha);
                        }
                        const COLORREF oc = readOnly() && oid!=overlay::backId ? col.muted :
                            ((col.highContrast && (ohov || ofoc)) ? col.onAccent : col.ink);
                        if (oid == overlay::backId) {
                            const float x = orow.left + 12 * s;
                            c.line(x + s, ocy - 3 * s, x - 2 * s, ocy, s, col.accent, contentAlpha);
                            c.line(x - 2 * s, ocy, x + s, ocy + 3 * s, s, col.accent, contentAlpha);
                        }
                        const auto value=fieldValue(oid);
                        const int trailing=detailWidth(value);
                        if (trailing) {
                            c.text({orow.right - trailing, orow.top, orow.right - px(6), orow.bottom},
                                   value.c_str(), small, oc,
                                   DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_END_ELLIPSIS, contentAlpha);
                        }
                        c.text({orow.left + px(22), orow.top, orow.right - px(4) - trailing, orow.bottom},
                               subLabel(oid), normal, oc,
                               DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX, contentAlpha);
                    }
                    c.setClip(bodyClip);
                }
                y += accH;
            } else {
                y += row;
            }
        }

        // Footer buttons
        c.setClip(box);
        const int footY = box.bottom - px(footerHeight) + px(4);
        const int mid = box.left + w / 2;
        const RECT pRect{box.left + px(6), footY, mid - px(2), footY + px(24)};
        const RECT lRect{mid + px(2), footY, box.right - px(6), footY + px(24)};

        HWND pBtn = GetDlgItem(window, pauseId);
        HWND lBtn = GetDlgItem(window, lockId);
        const bool phov = pBtn && (hot == pBtn || focused == pBtn);
        const bool lhov = lBtn && (hot == lBtn || focused == lBtn);

        auto paintFooterBg = [&](const RECT& rect, bool hov) {
            if (col.highContrast) {
                if (hov) c.fillRound(rect, 5.0f * s, col.hover, contentAlpha);
                else c.strokeRound(rect, 5.0f * s, 1.0f * s, col.edge, contentAlpha);
                return;
            }
            const unsigned base = std::min(255u, static_cast<unsigned>(std::lround(
                hov ? col.hoverAlpha * 1.8f : static_cast<float>(col.hoverAlpha))));
            c.fillRound(rect, 5.0f * s, col.hover, (base * contentAlpha + 127u) / 255u);
        };

        if (paused) {
            c.fillRound(pRect, 5.0f * s, col.warnBtn, contentAlpha);
            const int tw = ui::textWidth(normal, L"继续");
            const int totalW = px(12) + tw;
            const int startX = (pRect.left + pRect.right - totalW) / 2;
            drawPlayTri(c, startX + 4.0f * s, (pRect.top + pRect.bottom) * 0.5f, s, col.warnText, contentAlpha);
            c.text({startX + px(11), pRect.top, pRect.right, pRect.bottom}, L"继续", normal, col.warnText,
                   DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, contentAlpha);
        } else {
            paintFooterBg(pRect, phov);
            const COLORREF pc = (col.highContrast && phov) ? col.onAccent : col.ink;
            const int tw = ui::textWidth(normal, L"暂停");
            const int totalW = px(12) + tw;
            const int startX = (pRect.left + pRect.right - totalW) / 2;
            drawPauseBars(c, startX + 4.0f * s, (pRect.top + pRect.bottom) * 0.5f, s, pc, contentAlpha);
            c.text({startX + px(11), pRect.top, pRect.right, pRect.bottom}, L"暂停", normal, pc,
                   DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, contentAlpha);
        }

        paintFooterBg(lRect, lhov);
        const COLORREF lc = (col.highContrast && lhov) ? col.onAccent : col.ink;
        const int lw = ui::textWidth(normal, L"锁定");
        const int lTotalW = px(13) + lw;
        const int lStartX = (lRect.left + lRect.right - lTotalW) / 2;
        drawPadlock(c, lStartX + 4.5f * s, (lRect.top + lRect.bottom) * 0.5f, s * 0.92f, lc, contentAlpha);
        c.text({lStartX + px(12), lRect.top, lRect.right, lRect.bottom}, L"锁定", normal, lc,
               DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, contentAlpha);

        if (maxScroll > 0) {
            const int areaH = std::max<int>(1, bodyClip.bottom - bodyStart);
            const int contentH = areaH + maxScroll;
            const int thumb = std::max(px(6), areaH * areaH / std::max(1, contentH));
            const int sy = bodyStart + scroll * (areaH - thumb) / maxScroll;
            c.fillRect({box.right - px(2), sy, box.right, sy + thumb}, col.muted, (160u * contentAlpha + 127u) / 255u);
        }
        c.clearClip();
    }

    void stepAnimations(ULONGLONG now) {
        if (morphActive) {
            const ULONGLONG dur = editing ? expandMs : collapseMs;
            if (now - morphStart >= dur) {
                morphActive = false;
                if (!editing)
                    std::vector<overlay::Entry>().swap(entries);
                if (!dragging) position(work, true);
            }
        }
        if (capWidthAnim) {
            const ULONGLONG el = now - capWidthStart;
            if (el >= widthMs) {
                capWidthAnim = false;
                curCapW = toCapW;
                if (!editing && !morphActive && !dragging) position(work, true);
            } else {
                const float e = easeOutCubic(static_cast<float>(el) / static_cast<float>(widthMs));
                curCapW = fromCapW + static_cast<int>(std::lround((toCapW - fromCapW) * e));
            }
        }
        for (int i = 0; i < taskCount; ++i) {
            if (nameAnimActive[i] && now - nameAnimStart[i] >= nameInMs) nameAnimActive[i] = false;
        }
        if (pulseCount > 0 && now - pulseStart >= static_cast<ULONGLONG>(pulseCount) * pulseMs) {
            pulseCount = 0;
        }
        if (accAnimating) {
            const ULONGLONG el = now - accStart;
            if (el >= accMs) {
                accAnimating = false;
                accProgress = accTo;
            } else {
                const float e = easeOutCubic(static_cast<float>(el) / static_cast<float>(accMs));
                accProgress = accFrom + (accTo - accFrom) * e;
            }
            if (editing && !morphActive && !dragging) position(work, true);
        }
        if (idleFading) {
            const ULONGLONG el = now - idleFadeStart;
            if (el >= idleDimMs) {
                idleFading = false;
                idleAlpha = 140;
            } else {
                const float t = static_cast<float>(el) / static_cast<float>(idleDimMs);
                idleAlpha = static_cast<BYTE>(std::lround(255.0f - 115.0f * t));
            }
        }
        syncAnimTimer();
    }

    bool paint() {
        RECT wr{};
        if (!GetWindowRect(window, &wr) || IsRectEmpty(&wr)) return false;
        const int winW = wr.right - wr.left, winH = wr.bottom - wr.top;
        HDC ref = GetDC(window);
        HDC dc = ref ? frame.begin(ref, winW, winH) : nullptr;
        if (ref) ReleaseDC(window, ref);
        if (!dc || !frame.pixels()) return false;

        const auto now = GetTickCount64();
        const Colors col = themeColors(highContrast);
        const float s = scale();
        ui::Canvas c(dc, frame.pixels(), frame.width(), frame.height());
        c.setClip({0, 0, winW, winH});
        c.clear(0);

        RECT shape{};
        float radius = 0;
        unsigned bgAlpha = 0;
        unsigned capAlpha = 0;
        unsigned panAlpha = 0;

        if (morphActive) {
            const ULONGLONG dur = editing ? expandMs : collapseMs;
            const float t = clamp01(static_cast<float>(now - morphStart) / static_cast<float>(dur));
            const float back = easeOutBack(t);
            const int fromW = morphFrom.right - morphFrom.left, fromH = morphFrom.bottom - morphFrom.top;
            const int toW = targetShape.right - targetShape.left, toH = targetShape.bottom - targetShape.top;
            const int sx = targetShape.left - wr.left;
            const int sy = targetShape.top - wr.top;
            const int sw = std::clamp<int>(static_cast<int>(std::lround(fromW + (toW - fromW) * back)), 1, std::max(1, winW - sx));
            const int sh = std::clamp<int>(static_cast<int>(std::lround(fromH + (toH - fromH) * back)), 1, std::max(1, winH - sy));
            shape = {sx, sy, sx + sw, sy + sh};
            const float fromR = editing ? 12.0f * s : 8.0f * s;
            const float toR = editing ? 8.0f * s : 12.0f * s;
            radius = fromR + (toR - fromR) * t;
            const unsigned fromBg = editing ? col.capsuleAlpha : col.panelAlpha;
            const unsigned toBg = editing ? col.panelAlpha : col.capsuleAlpha;
            bgAlpha = static_cast<unsigned>(std::lround(fromBg + (static_cast<int>(toBg) - static_cast<int>(fromBg)) * t));
            if (editing) {
                capAlpha = static_cast<unsigned>(std::lround(255.0f * clamp01(1.0f - (t * expandMs) / 120.0f)));
                panAlpha = static_cast<unsigned>(std::lround(255.0f * clamp01((t * expandMs - 60.0f) / 120.0f)));
            } else {
                panAlpha = static_cast<unsigned>(std::lround(255.0f * clamp01(1.0f - (t * collapseMs) / 90.0f)));
                capAlpha = static_cast<unsigned>(std::lround(255.0f * clamp01((t * collapseMs - 60.0f) / 90.0f)));
            }
        } else {
            shape = {0, 0, winW, winH};
            if (!editing && capWidthAnim) {
                const int cw = std::clamp<int>(curCapW, 1, std::max<int>(1, winW));
                shape.right = cw;
            }
            radius = editing ? 8.0f * s : 12.0f * s;
            bgAlpha = editing ? col.panelAlpha : col.capsuleAlpha;
            capAlpha = editing ? 0 : 255;
            panAlpha = editing ? 255 : 0;
        }

        const COLORREF bgCol = editing ? (morphActive ? lerpColor(col.capsuleBg, col.panelBg, clamp01(static_cast<float>(now - morphStart) / expandMs)) : col.panelBg)
                                       : (morphActive ? lerpColor(col.panelBg, col.capsuleBg, clamp01(static_cast<float>(now - morphStart) / collapseMs)) : col.capsuleBg);
        c.fillRound(shape, radius, bgCol, bgAlpha);
        c.strokeRound(shape, radius, 1.0f * s, (editing && dragging && !col.highContrast) ? col.accent : col.edge,
                      (editing && dragging && !col.highContrast) ? 160u : col.edgeAlpha);

        c.setClip(shape);
        if (capAlpha) paintCapsuleContent(c, shape, col, capAlpha, now);
        if (panAlpha) paintEditorContent(c, shape, col, panAlpha, now);
        c.clearClip();

        GdiFlush();
        POINT dst{wr.left, wr.top}, src{};
        SIZE size{winW, winH};
        const BYTE globalAlpha = editing ? 255 : idleAlpha;
        BLENDFUNCTION blend{AC_SRC_OVER, 0, globalAlpha, AC_SRC_ALPHA};
        return UpdateLayeredWindow(window, nullptr, &dst, &size, dc, &src, 0, &blend, ULW_ALPHA) != FALSE;
    }

    static LRESULT CALLBACK buttonProc(HWND row, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<View*>(GetWindowLongPtrW(GetParent(row), GWLP_USERDATA));
        if (!self) return DefWindowProcW(row, msg, wp, lp);
        if (msg == WM_ERASEBKGND) return TRUE;
        if (msg == WM_PAINT) { PAINTSTRUCT ps{}; BeginPaint(row, &ps); EndPaint(row, &ps); return 0; }
        if (msg == WM_PRINT || msg == WM_PRINTCLIENT) return 0;
        if (msg == BM_GETCHECK) return self->checked(GetDlgCtrlID(row)) ? BST_CHECKED : BST_UNCHECKED;
        if (msg == BM_CLICK) { self->activate(GetDlgCtrlID(row)); return 0; }
        if (msg == WM_MOUSEMOVE && self->hot != row) {
            self->cancelHelp();
            self->hot = row;
            self->hotSince = GetTickCount64();
            TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, row, 0};
            TrackMouseEvent(&t);
            self->syncAnimTimer();
            self->invalidate();
            if (self->helpFor(GetDlgCtrlID(row)))
                SetTimer(self->window, helpTimerId, 500, nullptr);
        }
        if (msg == WM_MOUSEMOVE && self->help.window()) {
            POINT cursor{};
            if (GetCursorPos(&cursor))
                self->help.moveTo(cursor);
        }
        if (msg == WM_MOUSELEAVE && self->hot == row) {
            self->cancelHelp();
            self->hot = nullptr;
            self->syncAnimTimer();
            self->invalidate();
        }
        if (msg == WM_SETFOCUS) { self->reveal(row); self->invalidate(); }
        if (msg == WM_KILLFOCUS) self->invalidate();
        if (msg == WM_GETDLGCODE) {
            auto* key = reinterpret_cast<const MSG*>(lp);
            if (key && (key->wParam == VK_ESCAPE || key->wParam == VK_RETURN || key->wParam == VK_LEFT ||
                        key->wParam == VK_RIGHT || key->wParam == VK_UP || key->wParam == VK_DOWN ||
                        key->wParam == VK_HOME || key->wParam == VK_END))
                return DLGC_WANTMESSAGE;
        }
        if (msg == WM_KEYDOWN) {
            self->cancelHelp();
            const int id = GetDlgCtrlID(row);
            if (wp == VK_ESCAPE) { PostMessageW(self->owner, kOverlayLock, 0, 0); return 0; }
            if (wp == VK_RETURN) { if (!(lp & (1L << 30))) self->activate(id); return 0; }
            if (wp == VK_RIGHT) {
                auto* task = self->entryFor(id);
                if (!task)
                    task = self->entryFor(id, true);
                if (task && task->group != TaskGroup::none) {
                    if (!self->expanded || self->expandedTask != task)
                        self->toggleOptions(*task, false);
                    if (!self->items.empty()) {
                        const auto next = GetDlgItem(self->window, self->items.front());
                        self->reveal(next);
                        SetFocus(next);
                    }
                    return 0;
                }
                if ((id >= overlay::groupFirst) ||
                    (optionSpec(static_cast<OptionId>(id)) &&
                     optionSpec(static_cast<OptionId>(id))->editor == EditorKind::choice)) {
                    self->activate(id);
                    return 0;
                }
            }
            if (wp == VK_LEFT && self->expanded) {
                self->back();
                return 0;
            }
            if (wp == VK_UP || wp == VK_DOWN || wp == VK_HOME || wp == VK_END) {
                self->moveFocus(id, wp);
                return 0;
            }
        }
        return CallWindowProcW(self->standardButton, row, msg, wp, lp);
    }

    static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            auto* create = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto* self = reinterpret_cast<View*>(GetWindowLongPtrW(w, GWLP_USERDATA));
        if (!self) return DefWindowProcW(w, msg, wp, lp);
        switch (msg) {
            case repaint:
                self->dirty = false;
                self->paint();
                return 0;
            case WM_TIMER:
                if (wp == helpTimerId) {
                    KillTimer(w, helpTimerId);
                    POINT pt{};
                    if (self->hot && GetCursorPos(&pt) && WindowFromPoint(pt) == self->hot) {
                        if (auto* desc = self->helpFor(GetDlgCtrlID(self->hot));
                            desc && self->help.show(self->hot, pt, desc, menu::palette()))
                            SetTimer(w, expireHelpTimerId, 7000, nullptr);
                    }
                    return 0;
                }
                if (wp == expireHelpTimerId) {
                    self->cancelHelp();
                    return 0;
                }
                if (wp == animTimerId) {
                    self->stepAnimations(GetTickCount64());
                    self->dirty = false;
                    self->paint();
                    return 0;
                }
                if (wp == idleTimerId) {
                    KillTimer(w, idleTimerId);
                    if (!self->editing) {
                        self->idleDimmed = true;
                        if (animationsAllowed(self->highContrast)) {
                            self->idleFading = true;
                            self->idleFadeStart = GetTickCount64();
                            self->syncAnimTimer();
                        } else {
                            self->idleAlpha = 140;
                            self->paint();
                        }
                    }
                    return 0;
                }
                break;
            case WM_PAINT: {
                PAINTSTRUCT ps{};
                BeginPaint(w, &ps);
                EndPaint(w, &ps);
                return 0;
            }
            case WM_PRINT:
            case WM_PRINTCLIENT: {
                RECT r{};
                GetClientRect(w, &r);
                if (self->dirty) { self->dirty = false; self->paint(); }
                self->frame.present(reinterpret_cast<HDC>(wp), r.right, r.bottom);
                return 0;
            }
            case WM_ERASEBKGND: return TRUE;
            case WM_MOUSEACTIVATE: if (!self->editing) return MA_NOACTIVATE; break;
            case WM_NCHITTEST: {
                if (!self->editing) return HTTRANSPARENT;
                POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                ScreenToClient(w, &p);
                RECT wr{};
                GetWindowRect(w, &wr);
                RECT localShape = self->morphActive
                    ? RECT{self->targetShape.left - wr.left, self->targetShape.top - wr.top,
                           self->targetShape.right - wr.left, self->targetShape.bottom - wr.top}
                    : RECT{0, 0, wr.right - wr.left, wr.bottom - wr.top};
                if (!PtInRect(&localShape, p)) return HTTRANSPARENT;
                if (p.y >= localShape.top && p.y < localShape.top + self->px(headHeight) &&
                    p.x < localShape.right - self->px(headerActionsWidth))
                    return HTCAPTION;
                break;
            }
            case WM_COMMAND:
                if (LOWORD(wp) == IDCANCEL) { PostMessageW(self->owner, kOverlayLock, 0, 0); return 0; }
                if (lp && reinterpret_cast<HWND>(lp) == GetDlgItem(w, LOWORD(wp)) && HIWORD(wp) == BN_CLICKED)
                    self->activate(LOWORD(wp));
                return 0;
            case WM_CLOSE: PostMessageW(self->owner, kOverlayClose, 0, 0); return 0;
            case WM_MOUSEWHEEL:
                self->setScroll(self->scroll - MulDiv(GET_WHEEL_DELTA_WPARAM(wp), self->px(rowHeight * 2), WHEEL_DELTA));
                return 0;
            case WM_VSCROLL:
                if (LOWORD(wp) == SB_BOTTOM) self->setScroll(self->maxScroll);
                if (LOWORD(wp) == SB_TOP) self->setScroll(0);
                return 0;
            case WM_ENTERSIZEMOVE: {
                self->cancelHelp();
                bool snap = false;
                if (self->morphActive) {
                    self->morphActive = false;
                    snap = true;
                }
                if (self->accAnimating) {
                    self->accAnimating = false;
                    self->accProgress = self->accTo;
                    snap = true;
                }
                if (snap) {
                    self->position(self->work, true);
                    self->syncAnimTimer();
                }
                self->dragging = true;
                self->paint();
                return 0;
            }
            case WM_MOVE:
                if (self->dragging && !self->morphActive) GetWindowRect(w, &self->targetShape);
                return 0;
            case WM_MOVING: {
                auto& moved = *reinterpret_cast<RECT*>(lp);
                const RECT& area = self->work;
                const LONG x = std::clamp<LONG>(moved.left, area.left, std::max(area.left, area.right - (moved.right - moved.left)));
                const LONG y = std::clamp<LONG>(moved.top, area.top, std::max(area.top, area.bottom - (moved.bottom - moved.top)));
                OffsetRect(&moved, x - moved.left, y - moved.top);
                return TRUE;
            }
            case WM_EXITSIZEMOVE:
                if (self->dragging) {
                    self->dragging = false;
                    self->moved();
                }
                return 0;
            case WM_DPICHANGED: PostMessageW(w, reflow, HIWORD(wp), 0); return 0;
            case reflow: {
                self->setFonts(static_cast<UINT>(wp));
                self->toCapW = self->curCapW = self->fromCapW = self->measureCapsuleWidth();
                RECT r{};
                if (gameArea(self->game, r)) self->position(r, true);
                return 0;
            }
            case WM_SETTINGCHANGE:
            case WM_THEMECHANGED:
                self->highContrast = menu::palette().highContrast;
                self->invalidate();
                return 0;
            case WM_NCDESTROY:
                self->window = nullptr;
                SetWindowLongPtrW(w, GWLP_USERDATA, 0);
                break;
        }
        return DefWindowProcW(w, msg, wp, lp);
    }
};

GameOverlay::GameOverlay() = default;
GameOverlay::~GameOverlay() = default;
void GameOverlay::hide() { view_.reset(); }
bool GameOverlay::owns(HWND w) const {
    if (!w || !view_) return false;
    for (HWND top = GetAncestor(w, GA_ROOT); top; top = GetWindow(top, GW_OWNER))
        if (top == view_->window) return true;
    return false;
}
HWND GameOverlay::editorWindow() const { return view_ && view_->editing ? view_->window : nullptr; }

void GameOverlay::setStatus(const wchar_t* title) {
    const wchar_t* value = title ? std::wcsstr(title, L" · ") : nullptr;
    value = value ? value + 3 : L"";
    if (!std::wcscmp(value, L"已连接") || !std::wcscmp(value, L"等待游戏") || std::wcsstr(value, L"编辑") ||
        std::wcsstr(value, L"已暂停")) value = L"";
    else if (std::wcsstr(value, L"16:9")) value = L"需 16:9";
    else if (std::wcsstr(value, L"管理员")) value = L"需管理员权限";
    if (status_ == value) return;
    status_ = value;
    if (view_ && view_->window) view_->refreshStatus(*value != 0);
}

void GameOverlay::setPositionSaveFailed(bool failed) {
    if (positionSaveFailed_ == failed) return;
    positionSaveFailed_ = failed;
    if (view_ && view_->window) view_->refreshStatus(false);
}

void GameOverlay::setSettingsSaveFailed(bool failed) {
    if (settingsSaveFailed_ == failed) return;
    settingsSaveFailed_ = failed;
    if (view_ && view_->window) view_->refreshStatus(false);
}

void GameOverlay::setPosition(OverlayPosition position) {
    if (position_.x == position.x && position_.y == position.y) return;
    position_ = position;
    if (view_ && view_->window && !view_->dragging) {
        RECT r{};
        if (gameArea(view_->game, r)) view_->position(r, true);
    }
}

bool GameOverlay::show(HWND owner, HWND game, bool editing, const TaskSwitches& tasks,
                       const TaskOptions& options, bool paused, bool lockKeyAvailable, bool pauseKeyAvailable,
                       PanelCommands commands) {
    RECT area{};
    if (!owner || !gameArea(game, area)) { hide(); return false; }
    bool fresh = !view_ || !view_->window || view_->owner != owner || view_->game != game || view_->editing != editing;
    RECT morphRect{};
    bool hasMorph = false;
    if (fresh) {
        if (view_ && view_->window && view_->game == game && view_->editing != editing) {
            morphRect = view_->targetShape;
            if (!view_->editing && view_->curCapW > 0) {
                morphRect.right = morphRect.left + std::min<LONG>(view_->curCapW, view_->work.right - view_->work.left);
            }
            hasMorph = !IsRectEmpty(&morphRect);
        }
        hide();
        view_.reset(new(std::nothrow) View{});
        if (!view_) return false;
        view_->owner = owner;
        view_->game = game;
        view_->editing = editing;
        view_->saved = &position_;
        view_->positionSaveFailed = &positionSaveFailed_;
        view_->settingsSaveFailed = &settingsSaveFailed_;
        view_->status = &status_;
    }
    update(tasks, options, paused, lockKeyAvailable, pauseKeyAvailable, commands);
    if (fresh && !view_->create(area, hasMorph ? &morphRect : nullptr)) { hide(); return false; }
    if (!fresh) view_->position(area);
    return true;
}

void GameOverlay::update(const TaskSwitches& tasks, const TaskOptions& options, bool paused,
                         bool lockKeyAvailable, bool pauseKeyAvailable, PanelCommands commands) {
    if (!view_) return;
    auto& v = *view_;
    bool changed = v.paused != paused || v.lockKey != lockKeyAvailable || v.pauseKey != pauseKeyAvailable;
    commands.paused=paused;
    changed |= v.commands.runningGroups!=commands.runningGroups || v.commands.overlayEditing!=commands.overlayEditing ||
               v.shownGeneration!=i18n::generation;
    v.shownGeneration=i18n::generation;
    changed |= v.options.uiLanguage != options.uiLanguage;
    v.options.uiLanguage=options.uiLanguage;
    changed |= v.commands.runningOneTime != commands.runningOneTime || v.commands.launchingGame!=commands.launchingGame;
    const bool hostPageChanged = commands.page != v.commands.page;
    const bool debugChanged = commands.debug != v.commands.debug;
    v.commands = commands;
    if (!v.window && static_cast<unsigned>(commands.page) < 3)
        v.page = commands.page;
    bool tasksChanged = false;
    const auto now = GetTickCount64();
    for (int i = 0; i < taskCount; ++i) {
        const bool nowOn = tasks.*trayTasks[i].enabled;
        const bool wasOn = v.tasks.*trayTasks[i].enabled;
        if (nowOn != wasOn) {
            changed = true;
            tasksChanged = true;
            if (v.window && !wasOn && nowOn && animationsAllowed(v.highContrast)) {
                v.nameAnimStart[i] = now;
                v.nameAnimActive[i] = true;
            }
        }
    }
    if (v.editing) {
        changed |= v.options.uiLanguage!=options.uiLanguage;
        if (v.expanded) {
            for (int id : v.items)
                if (const auto* spec = optionSpec(static_cast<OptionId>(id))) {
                    changed |= v.options.get(spec->id) != options.get(spec->id);
                    if (const auto* text = options.text(spec->id))
                        changed |= *text != *v.options.text(spec->id);
                }
            if (v.fields != overlay::Fields::normal)
                changed |= v.options.get(v.choiceField) != options.get(v.choiceField);
        }
        v.options = options;
        if (v.window &&
            ((hostPageChanged && v.page != commands.page) || (debugChanged && v.page != PanelPage::triggers))) {
            v.selectPage(hostPageChanged ? commands.page : v.page, commands.debug, false);
            changed = true;
        }
        if (v.window && v.expanded) {
            const auto next = v.nextFields();
            if (next != v.items && v.syncOptionRows(next)) {
                v.position(v.work, true);
                changed = true;
            }
        }
    }
    const bool becamePaused = !v.paused && paused;
    v.tasks = tasks;
    v.paused = paused;
    v.lockKey = lockKeyAvailable;
    v.pauseKey = pauseKeyAvailable;
    if (!changed || !v.window) return;

    v.setNames();
    if(v.editing && !IsRectEmpty(&v.work))v.position(v.work,true);
    v.resetIdleTimer();
    if (becamePaused) v.triggerPulse(1);

    if (!v.editing && !IsRectEmpty(&v.work)) {
        const int nextW = v.measureCapsuleWidth();
        if (animationsAllowed(v.highContrast) && (tasksChanged || nextW != v.toCapW)) {
            v.fromCapW = v.curCapW;
            v.toCapW = nextW;
            v.capWidthStart = now;
            v.capWidthAnim = true;
            if (nextW > v.curCapW) {
                v.curCapW = nextW;
                v.position(v.work, true);
                v.curCapW = v.fromCapW;
            }
            v.syncAnimTimer();
        } else {
            v.curCapW = v.toCapW = v.fromCapW = nextW;
            v.position(v.work, true);
        }
    }
    v.syncAnimTimer();
    v.invalidate();
}

} // namespace lite
