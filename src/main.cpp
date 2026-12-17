#include "capture.h"
#include "debug_boxes.h"
#include "base/runtime.h"
#include "i18n/text.h"
#if defined(OKAP_STARTER)
#include "base/starter.h"
#endif
#include "dialog.h"
#include "game_keys.h"
#include "key_mapping_window.h"
#include "gameplay.h"
#include "combat/characters.h"
#include "command_line.h"
#include "option_editor.h"
#include "option_access.h"
#if !defined(OKAP_STARTER)
#include "import/upstream.h"
#include "notifications/delivery.h"
#include "patrol/patrol_window.h"
#include "route/routes_window.h"
#include "route/runtime_bridge.h"
#include "workshop/workshop_window.h"
#endif
#include "components/features.h"
#include "components/cli.h"
#include "components/manager.h"
#include "management/bridge.h"
#include "maintenance.h"
#include "daily/accounts.h"
#include "daily/controller.h"
#include "device/launcher.h"
#include "device/runtime_settings.h"
#include "device/wgc.h"
#include "device/login_image.h"
#include "diagnostics/logs.h"
#include "uid_overlay.h"
#include "schedule/schedule.h"
#include "local_files.h"
#include "realtime/wake.h"
#include "game_overlay.h"
#include "radial_wheel.h"
#include "pickup.h"
#include "settings_store.h"
#include "theme_config.h"
#include "star_link.h"
#include "tray_panel.h"
#include "tray_details.h"
#include "tray_guide.h"
#include "tray_registry.h"
#include "native_picker.h"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstring>
#include <future>
#include <mutex>
#include <string>
#include <shellapi.h>
#include <windowsx.h>

namespace {
using namespace lite;

constexpr wchar_t kClass[] = L"OkApLiteOverlay";
constexpr UINT kForegroundChanged = WM_APP + 1;
constexpr UINT kTrayCallback = WM_APP + 2;
constexpr UINT kStartMaintenance=WM_APP+0x194, kRestoreComponents=WM_APP+0x195;
constexpr UINT kWakeTrayGuide = WM_APP + 0x197;
constexpr UINT kLayerLayout = WM_APP + 27;
constexpr UINT kForegroundTransition = WM_APP + 29;
constexpr UINT kCliStatus=WM_APP+91;
constexpr UINT kCliTrigger=WM_APP+93, kTriggerCallerGone=WM_APP+94;
constexpr UINT kCliRun=WM_APP+124, kCliPrepare=WM_APP+125;
constexpr UINT kRouteAsyncUpdate = WM_APP + 126;
constexpr INT_PTR cliProtocol=4;
constexpr UINT_PTR kScanTimer = 1;
constexpr UINT_PTR kRetryHook = 2;
constexpr UINT_PTR kRetryTray = 3;
constexpr UINT_PTR kSettleForeground = 4, kRetryLayerHook = 5;
constexpr UINT_PTR kUidTimer = 6, kWaitGame = 7, kLaunchTimer=8, kJobLimit=9, kExportTimer=10, kNoticeTimer=11, kWatchForeground=14, kStartupGuideTimer=15, kRadialWheelTimer=16, kRoutePollTimer=17, kPruneTrayRegistryTimer=18;
constexpr unsigned kSettleForegroundSteps = 10;
constexpr UINT kTrayId = 1;
constexpr int kLockHotkey = 1, kPauseHotkey = 2;
enum class LayerMode { off, locked, editing };
#if defined(OKAP_STARTER)
bool needsRuntime(const TaskSwitches& tasks,const TaskOptions& options,CollectionLanguage language,components::Mask installed) {
    const auto runtime=components::bit(components::PackId::runtime);
    if(!(installed&runtime))return false;
    if(options.uidBlur && !(components::forField(OptionId::UidBlur,1,options,language)&~installed))return true;
    return std::any_of(std::begin(trayTasks),std::end(trayTasks),[&](const auto& task){
        const auto need=components::forTask(task.id,options,language);
        return tasks.*task.enabled && (need&runtime) && !(need&~installed);
    });
}
#endif
struct ResumeAction {UINT message{};WPARAM w{};LPARAM l{};};

void syncForegroundWatch();
void recordDetectedGame(HWND w);
#if !defined(OKAP_STARTER)
void stopCombatWithError(const wchar_t* error);
#endif

struct Overlay {
    HWND window{}, game{};
    HWND layerGame{};
    DWORD layerPid{}, layerThread{};
    HWINEVENTHOOK layoutHook{};
    bool layoutQueued{}, layerFailed{}, paused{}, lockKeyReady{}, pauseKeyReady{}, overlayEnabledDirty{};
    LayerMode layerMode = LayerMode::off;
    OverlayPreferences overlayPrefs{};
    GameOverlay layer;
    management::Bridge menus;
    int maintenancePack=-1;
    PanelComponentAction maintenanceAction{};
    bool handingOver{}, restoreEditing{};
#if !defined(OKAP_STARTER)
    UidOverlay uid;
#endif
    DebugBoxes starBoxes;
    RadialWheel radialWheel;
    UINT radialHoldVk{};
    ULONGLONG radialPressAt{};
    POINT radialAnchor{};
    bool radialOpen{};
    std::uint64_t lastFilteredPulseAt{};
    realtime::PreciseWake precise;
    HICON icon{};
    UINT taskbarCreated{}, trayRetries{};
    bool trayV4{}, pinned{}, trayReady{}, trayRegistryPruned{};
    PanelPage menuPage = PanelPage::triggers;
    DWORD dismissedOnPress{};
    UINT touchPressButton{};
    DWORD touchPressTime{};
    HWINEVENTHOOK hook{}, restoreHook{}, desktopHook{};
    unsigned settleSteps{};
    bool watchForegroundArmed{};
    HWND watchRejected{};
    DWORD watchThread{}, watchPid{};
    ScreenReader screen;
    GameKeys keys;
#if defined(OKAP_STARTER)
    base::IdlePlayback gameplay;
    base::IdleJobs dailyRun;
    base::IconOnlyCollection ocr;
#else
    Gameplay gameplay;
    notices::Events business;
    notices::Delivery balloons;
    std::unique_ptr<combat::CharacterLibrary> characters;
    std::unique_ptr<daily::AccountStore> accounts;
    GameOcr ocr;
    daily::Controller dailyRun;
    std::optional<route::RouteRequest> stagedRouteRequest;
    std::optional<route::Route> completedRouteResult;
    std::mutex asyncRouteMutex;
    std::wstring asyncRouteText;
    route::RouteOutcome asyncRouteOutcome = route::RouteOutcome::completed;
#endif
    device::LaunchController launcher;
    device::RuntimeSettings general;
    std::unique_ptr<ScreenReader> launchCapture;
    HWND launchFocus{};
    std::wstring launchStatus, notice, lastAutoPathFailed;
    std::future<diagnostics::ExportResult> exporting;
    CollectionLanguage language = CollectionLanguage::zhCN;
    bool exitAfterJob{}, headless{}, wantStartupGuide{};
    POINT startupCursor{};
    int requestedJob{}, exitCode{};
    unsigned requestedHours{};
    UINT initialWaitLeft{};
    std::uint64_t initialWaitDeadline{};
    int onlyTrigger{};
    HANDLE triggerClient{},triggerWait{};
    struct TriggerLease { HWND window{}; UINT serial{}; } lease;
    UINT jobSerial{}, lastSerial{};
    int lastJobExit{};
    TaskOptions options;
    StarLinkState star{};
    DialogState dialog{};
    TaskSwitches tasks;
    TaskSwitches effective;
    components::Mask installedComponents{};
    bool inputDenied{}, sprintReady{true}, pickupWaitingForGap{}, settingsDirty{}, hasActiveSchedule{}, gameNon169{};
    UINT interval{};
    std::uint64_t nextDialog{}, nextStar{}, nextPickup{}, releaseAt{}, restoreAt{}, resumeAt{}, forceCombatUntil{};
    int waitAfterRelease{};
    bool starClickActive{};
    bool forceCombatReady() const {
        return !paused && !onlyTrigger && !dailyRun.job() && options.combat.forceOnKey &&
               !(components::forTask(kCombatId, options, language) & ~installedComponents);
    }
    std::uint32_t displayedGroups{};
    const wchar_t* title = L"ok-ap";

    std::uint32_t runningGroups() const {
        auto mask=keys.sprinting() ? groupMask(TaskGroup::sprint) : 0u;
        if(starClickActive && (releaseAt || restoreAt || realtime::nowMs()<resumeAt))mask|=groupMask(TaskGroup::starLink);
#if !defined(OKAP_STARTER)
        mask|=groupMask(gameplay.activeGroup());
        const int job=dailyRun.runningSubtask();
        if(job>0 && job<=static_cast<int>(std::size(panel::dailyItems)))mask|=groupMask(panel::dailyItems[job-1].group);
#endif
        return mask;
    }
    PanelCommands commands() const {
        return {layerMode != LayerMode::off, paused, layerMode == LayerMode::editing,
                lockKeyReady, pauseKeyReady, settingsDirty, menuPage, dailyRun.job(), launcher.pending(),
                runningGroups(),installedComponents,language,components::busyComponent(),
                [](int id)->const std::wstring& {return components::componentMessage(static_cast<components::PackId>(id));},
                hasActiveSchedule, gameNon169};
    }

    void countTaskOrState(int& outRunnable, int& outBlocked) const {
        outRunnable = 0;
        outBlocked = 0;
        const bool pickupRuleErr = effective.pickup && options.collection.filterNames &&
            (collectionRuleError(options.collection.miningBlacklist) ||
             collectionRuleError(options.collection.loggingBlacklist) ||
             collectionRuleError(options.collection.pickupBlacklist));
        for (const auto& t : trayTasks) {
            if (!(effective.*t.enabled)) continue;
            const bool blocked = (gameNon169 && taskRequires16By9(t.id, options)) ||
                                 (t.id == kPickupId && pickupRuleErr);
            if (blocked) ++outBlocked;
            else ++outRunnable;
        }
    }

    bool capturingCharacters() const { return menus.capturing(); }
    bool suspended() const { return paused || handingOver || maintenancePack>=0 || launcher.pending() || layerMode == LayerMode::editing || capturingCharacters(); }

    bool scansNeeded() const {
        return dailyRun.job() || effective.dialogs || effective.star || effective.pickup || effective.combat ||
               (effective.minigame && (options.minigames.jenga || options.minigames.rhythm || options.minigames.treasure));
    }

#if !defined(OKAP_STARTER)
    void publishBusiness(const std::optional<notices::Message>& message) {
        if(message && (trayReady || headless))balloons.send(window,kTrayId,trayReady,options.systemNotifications,*message);
    }
    combat::CharacterLibrary& characterLibrary() {
        if (!characters) characters = std::make_unique<combat::CharacterLibrary>();
        return *characters;
    }

    daily::AccountStore& accountStore() {
        if (!accounts) { accounts=std::make_unique<daily::AccountStore>(); accounts->load(); }
        return *accounts;
    }
#endif

    void applyGeneral() {
        if(general.apply(window,options,headless))return;
        notify(!headless && options.startStopKey && !general.hotkeyReady()
            ? L"启停快捷键已被占用" : L"游戏状态监控未能启动");
    }

    void syncEffective() {
        effective=tasks;
        if(onlyTrigger) {
            effective={};
            for(const auto& task:trayTasks) if(task.id==onlyTrigger)effective.*task.enabled=true;
        }
        for(const auto& task:trayTasks) {
            if(!(effective.*task.enabled))continue;
            const auto need=components::forTask(task.id,options,language);
            if(need & ~installedComponents)effective.*task.enabled=false;
        }
    }
    void refreshComponents() {
        installedComponents=components::installedMask();
        if(maintenancePack>=0)installedComponents&=~components::bit(static_cast<components::PackId>(maintenancePack));
        syncEffective();
    }
    bool hasRequired(components::Mask need) {
        if(!need)return true;
        if(maintenancePack>=0 && (need&components::bit(static_cast<components::PackId>(maintenancePack))))return false;
        // An install or removal in another desktop may have no notification
        // here. Query only on explicit activation, never on a capture tick.
        for(auto id:components::asList(need)) {
            const auto bit=components::bit(id);
            if(components::installed(id))installedComponents|=bit;
            else installedComponents&=~bit;
        }
        return !(need & ~installedComponents);
    }
    bool allow(components::Mask need,ResumeAction after={}) {
        if(handingOver || (maintenancePack>=0 && (need&components::bit(components::PackId::runtime))))return false;
        if(!hasRequired(need))return false;
#if defined(OKAP_STARTER)
        if(need & components::bit(components::PackId::runtime)) {
            base::Resume resume;
            resume.message=after.message; resume.w=after.w; resume.l=after.l;
            resume.paused=paused; resume.headless=headless; resume.exitAfter=exitAfterJob;
            if(!base::requestTransfer(window,resume)) notify(L"高级任务组件校验失败，请重新安装");
            return false;
        }
#endif
        return true;
    }

    const wchar_t* displayTitle() const {
        if (settingsDirty) return L"ok-ap · 设置保存失败";
        if (overlayEnabledDirty) return L"ok-ap · 浮层偏好保存失败";
        if (layer.positionSaveFailed()) return L"ok-ap · 浮层位置保存失败";
        if (launcher.pending() && !launchStatus.empty()) return launchStatus.c_str();
        if (!notice.empty()) return notice.c_str();
        if (!suspended() && !dailyRun.status().empty() && (game || !dailyRun.job()))
            return dailyRun.status().c_str();
        return title;
    }

    void updateControls() {
        const auto* shown = displayTitle();
        SetWindowTextW(window, i18n::Label(shown).get());
        const auto state=commands();
        displayedGroups=state.runningGroups;
        updateTrayPanel(effective, shown, pinned, options, state);
        layer.setSettingsSaveFailed(settingsDirty);
        layer.setStatus(shown);
        layer.update(effective, options, paused, lockKeyReady, pauseKeyReady,state);
    }

    void updateOptionAccess() {
        if((trayPanelVisible() || layer.editorWindow()) && displayedGroups!=runningGroups())updateControls();
    }

    void caption(const wchar_t* value) {
        if (title && wcscmp(title, value) == 0) return;
        title = value;
        updateControls();
    }

    void notify(const std::wstring& text) {
        notice=L"ok-ap · "+text;
        SetTimer(window,kNoticeTimer,6000,nullptr);
        updateControls();
    }

    bool target(HWND w) const {
        return isGameWindow(w) && (options.autoRecordGamePath || options.gameExecutable.empty() ||
            _wcsicmp(device::processPath(w).c_str(),options.gameExecutable.c_str())==0);
    }

    void schedule(UINT ms) {
        if (ms && ms <= 100 && gameplay.preciseTiming() && precise.arm(ms)) {
            if (interval) KillTimer(window,kScanTimer);
            interval=ms;
            return;
        }
        const bool previouslyPrecise=precise.armed();
        precise.reset();
        if (interval == ms && !previouslyPrecise) return;
        if (ms) SetTimer(window, kScanTimer, ms, nullptr);
        else KillTimer(window, kScanTimer);
        interval = ms;
    }

    void detach() {
        schedule(0);
        dailyRun.suspend(keys,screen,gameplay,ocr);
        ocr.cancel();
        gameplay.reset(keys);
        starBoxes.clear();
        keys.detach();
#if !defined(OKAP_STARTER)
        business.resetTreasure();
        characters.reset();
#endif
        game = nullptr;
        screen.release();
        star = {};
        starClickActive=false;
        dialog = {};
        nextDialog = nextStar = nextPickup = releaseAt = restoreAt = resumeAt = forceCombatUntil = 0;
        waitAfterRelease = 0;
        inputDenied = false;
        sprintReady = true;
        pickupWaitingForGap = false;
        if (!layerGame) gameNon169 = false;
    }

    void connectedCaption() {
        caption(sprintReady ? L"ok-ap · 已连接" : L"ok-ap · 冲刺监听不可用");
    }

    void clearInitialWait() {
        if(initialWaitLeft)KillTimer(window,kWaitGame);
        initialWaitLeft=0;
        initialWaitDeadline=0;
    }

    bool syncInitialWait() {
        if(!initialWaitLeft)return true;
        const auto now=GetTickCount64();
        if(paused || maintenancePack>=0 || handingOver) {
            if(initialWaitDeadline) {
                initialWaitLeft=static_cast<UINT>(initialWaitDeadline>now ? initialWaitDeadline-now : 1);
                KillTimer(window,kWaitGame);
                initialWaitDeadline=0;
            }
            return true;
        }
        if(initialWaitDeadline)return true;
        if(!SetTimer(window,kWaitGame,initialWaitLeft,nullptr))return false;
        initialWaitDeadline=now+initialWaitLeft;
        return true;
    }

    void refresh() {
        struct SyncWatch { ~SyncWatch() { syncForegroundWatch(); } } syncWatch;
        if (suspended()) {
            if (game || interval) detach();
            if (paused) caption(L"ok-ap · 全部任务已暂停");
            else if (layerFailed) caption(L"ok-ap · 浮层暂时无法显示");
            else caption(layer.editorWindow() ? L"ok-ap · 正在编辑浮层" : L"ok-ap · 等待游戏");
            return;
        }
        HWND foreground = GetForegroundWindow();
        if (game && game == foreground && !IsIconic(game) && IsWindowVisible(game)) return;
        detach();
        if (!effective.any() && !dailyRun.job() && !forceCombatReady()) {
            caption(L"ok-ap");
        } else if (target(foreground)) {
            game = foreground;
            recordDetectedGame(foreground);
            screen.setCaptureMode(options.captureMode);
            if (dailyRun.job()) clearInitialWait();
            language=gameLanguage(game,options.language);
            syncEffective();
            RECT cb{};
            gameNon169 = GetClientRect(game, &cb) && cb.right >= 1 && cb.bottom >= 1 && !is16By9ClientSize(cb.right, cb.bottom);
            if (dailyRun.job() || effective.pickup || effective.sprint || effective.combat || effective.minigame || forceCombatReady()) {
                const bool ready = keys.bind(window,game,effective.sprint && !dailyRun.job(),forceCombatReady());
                keys.setSprintOptions(options.sprint);
                sprintReady = !effective.sprint || ready;
            }
            int runnable = 0, blocked = 0;
            countTaskOrState(runnable, blocked);
            if (gameNon169 && (dailyRun.job() || (runnable == 0 && blocked > 0))) {
                caption(L"ok-ap · 请设为 16:9 窗口");
            } else {
                connectedCaption();
            }
            if (scansNeeded()) schedule(50);
        } else {
            caption(L"ok-ap · 等待游戏");
        }
    }

    void finishPress() {
        const auto result = screen.releaseButton();
        releaseAt = 0;
        if (result == ClickResult::posted) {
            inputDenied = false;
            connectedCaption();
            restoreAt = realtime::nowMs() + 100;
            resumeAt = restoreAt + waitAfterRelease;
            schedule(100);
        } else {
            screen.finishCursorMove();
            inputDenied = result == ClickResult::accessDenied;
            if (inputDenied) caption(L"ok-ap · 请以管理员运行");
            schedule(50);
        }
        waitAfterRelease = 0;
    }

    void scan() {
        if (suspended() || !game || game != GetForegroundWindow() || IsIconic(game) || !IsWindowVisible(game)) {
            refresh();
            return;
        }
        const auto now = realtime::nowMs();
        if (releaseAt) {
            if (now >= releaseAt) finishPress();
            else schedule(static_cast<UINT>(releaseAt - now));
            return;
        }
        // Unity may consume the posted click on its next game frame. Leave
        // the cursor there briefly without blocking the window message loop.
        if (restoreAt) {
            if (now < restoreAt) {
                schedule(static_cast<UINT>(restoreAt - now));
                return;
            }
            screen.finishCursorMove();
            restoreAt = 0;
        }
        if (now < resumeAt) {
            schedule(static_cast<UINT>(resumeAt - now));
            return;
        }
        const bool permitRhythm=!dailyRun.job() && effective.minigame && options.minigames.rhythm;
        const auto binding = screen.bind(game,permitRhythm);
        const bool rhythmOnly=binding==BindResult::rhythmOnly;
        const bool prevNon169 = gameNon169;
        if (binding == BindResult::ready) gameNon169 = false;
        else if (rhythmOnly || binding == BindResult::wrongAspectRatio) gameNon169 = true;
        if(binding==BindResult::capturePending) {
            // The device still owns this target and may be waiting for its next compositor frame.
            // Release due physical input without discarding the asynchronous capture session.
            auto delay=gameplay.pendingFrame(screen,keys,options,now);
#if !defined(OKAP_STARTER)
            dailyRun.waitingForCapture(now);
#endif
            if(const auto due=dailyRun.releaseDue(keys,screen,now)) delay=std::min(delay,due);
            schedule(delay);
            return;
        }
        if (binding == BindResult::wrongAspectRatio && !dailyRun.job() && effective.sprint) {
            // OR-model: Sprint does not require 16:9, so keep Sprint running with green overall status
            // while non-16:9 tasks remain individually marked red via commands.non169Window.
            ocr.cancel();
            gameplay.reset(keys);
            star = {};
            dialog = {};
            screen.release();
            inputDenied = false;
            connectedCaption();
            if (prevNon169 != gameNon169) updateControls();
            schedule(500);
            return;
        }
        if (binding != BindResult::ready && !rhythmOnly) {
            dailyRun.suspend(keys,screen,gameplay,ocr);
            ocr.cancel();
            gameplay.reset(keys);
            star = {};
            dialog = {};
            screen.release();
            inputDenied = false;
            caption(binding == BindResult::wrongAspectRatio ? L"ok-ap · 请设为 16:9 窗口" : L"ok-ap · 等待画面");
            if (prevNon169 != gameNon169) updateControls();
            schedule(1000);
            return;
        }
        if (!inputDenied) connectedCaption();
        if (prevNon169 != gameNon169) updateControls();
        GameplayStep activity{};
#if !defined(OKAP_STARTER)
        if (const auto job=dailyRun.job()) {
            publishBusiness(business.start(jobSerial,job));
            const auto prior=dailyRun.status();
            const auto result=dailyRun.advance(window,game,screen,keys,gameplay,ocr,language,options,accountStore(),characterLibrary(),now);
            if(const auto& round=dailyRun.roundNotice())publishBusiness(business.round(jobSerial,*round));
            if(!dailyRun.reportIssue().empty())publishBusiness(business.report(jobSerial,dailyRun.reportIssue()));
            if (prior!=dailyRun.status() && !result.finished) {
                updateControls();
                const auto& st = dailyRun.status();
                const auto sep = st.find(L" · ");
                const std::wstring badge = sep != std::wstring::npos ? st.substr(sep + 3) : st;
                if (!badge.empty() && !menu::isErrorStatusText(badge)) {
                    const std::wstring localized = i18n::display(badge);
                    layer.showTransientBadge(localized.c_str(), RGB(91, 214, 154), 1900);
                }
            }
            if (result.finished) {
                const std::wstring finalStatus = dailyRun.status();
                dailyRun.clearStatus();
                publishBusiness(business.finish(jobSerial,job,result.failed,finalStatus));
                lastSerial=jobSerial; lastJobExit=result.failed ? 1 : 0;
                KillTimer(window,kJobLimit);
                KillTimer(window,kRoutePollTimer);
                if(exitAfterJob) exitCode=lastJobExit;
                detach();
                route::RouteOutcome routeOutcome = route::RouteOutcome::completed;
                if (job == jobs::runRoute || job == jobs::runPatrol) {
                    std::optional<route::Route> doneRoute;
                    {
                        std::lock_guard<std::mutex> lock(asyncRouteMutex);
                        doneRoute = std::exchange(completedRouteResult, std::nullopt);
                        routeOutcome = std::exchange(asyncRouteOutcome, route::RouteOutcome::completed);
                    }
                    if (job == jobs::runRoute)
                        route::notifyRoutesWindowJobState(false, false, L"", finalStatus, doneRoute);
                    else
                        patrol::notifyPatrolWindowJobState(false, finalStatus);
                }
                if (exitAfterJob) PostMessageW(window,WM_CLOSE,0,0);
                else {
                    refresh();
                    if (result.failed && finalStatus.size() > 8) notify(finalStatus.substr(8));
                    else if (job == jobs::runRoute && routeOutcome == route::RouteOutcome::shinyPaused) {
                        notify(finalStatus.size() > 8 ? finalStatus.substr(8) : finalStatus);
                    } else updateControls();
                }
            } else schedule(result.nextMs);
            return;
        }
        if (keys.sprinting()) forceCombatUntil = 0;
        const bool forceCombatActive = !keys.sprinting() && now < forceCombatUntil;
        activity = gameplay.step(window, screen, keys, effective, options,
                                            effective.combat && !rhythmOnly ? &characterLibrary() : nullptr, now, rhythmOnly,
                                            forceCombatActive);
        if (activity.error && effective.combat) {
            stopCombatWithError(activity.error);
            return;
        }
        if(activity.treasureEvent!=TreasureEvent::none)
            publishBusiness(business.treasure(activity.treasureEvent));
#endif
        if (rhythmOnly) {
            starBoxes.clear();
            schedule(activity.nextMs);
            return;
        }
        std::optional<Point> action = activity.click;
        bool fromStar = false, pickupSelected=false;
        if (!activity.exclusive && effective.star && now >= nextStar) {
            action = starLinkStep(screen, star, now, options.star);
            fromStar = action.has_value();
            nextStar = now + (star.inScene ? 65 : 250);
        }
        if (!activity.exclusive && !action && effective.dialogs && now >= nextDialog) {
            action = dialogStep(screen, dialog, now, &ocr, language, options.confirmPopup);
            nextDialog = now + 250;
        }
        if(activity.exclusive) starBoxes.clear();
        // Mouse tasks get first choice on this scan. Pickup always rechecks
        // the selected game row before issuing another F.
        if (!activity.exclusive && !action && effective.pickup && now >= nextPickup) {
            Point filteredPt{};
            pickupSelected = canPickUp(screen, options.collection, ocr, language, nullptr, &filteredPt);
            const bool sent = pickupSelected && screen.stillCurrent() && keys.pickup();
            if (sent) {
                layer.pulseTask(kPickupId);
            } else if (!pickupSelected && (filteredPt.x || filteredPt.y) && now - lastFilteredPulseAt >= 900) {
                lastFilteredPulseAt = now;
                layer.pulseTask(kPickupId, RGB(242, 180, 90));
                const RECT r = screen.screenRect({filteredPt.x, filteredPt.y, 1, 1});
                starBoxes.pulseFiltered(window, {r.left, r.top});
            }
            pickupWaitingForGap = pickupSelected && !sent && effective.sprint;
            nextPickup = realtime::nowMs() + (pickupSelected ? 100 : 250);
        }
        if (action) {
            const auto result = screen.press(*action);
            if (result == ClickResult::accessDenied) {
                inputDenied = true;
                caption(L"ok-ap · 请以管理员运行");
            } else if (result == ClickResult::posted) {
                if (activity.click) {
                    gameplay.clickPosted(realtime::nowMs());
                    layer.pulseTask(effective.combat ? kCombatId : kMinigameId);
                } else if (fromStar) {
                    layer.pulseTask(kStarId);
                    const RECT r = screen.screenRect({action->x, action->y, 1, 1});
                    const COLORREF c = star.detectedColor == 4 ? RGB(78, 245, 202)
                        : (star.detectedColor == 2 ? RGB(250, 204, 82) : RGB(252, 129, 129));
                    starBoxes.pulseLockOn(window, {r.left, r.top}, c);
                } else {
                    layer.pulseTask(kDialogId);
                }
                starClickActive=fromStar;
                waitAfterRelease = fromStar ? options.star.afterMs : 0;
                const auto hold = fromStar ? options.star.holdMs : 10;
                if (!hold) finishPress();
                else {
                    releaseAt = realtime::nowMs() + hold;
                    schedule(static_cast<UINT>(hold));
                }
                return;
            }
        }
        // Re-arm for the next due detector, so star-link bursts do not
        // increase the number of story scans or idle wake-ups.
        const auto end = realtime::nowMs();
        std::uint64_t due = end + activity.nextMs;
        if (!activity.exclusive) {
            if (effective.dialogs) due = std::min(due,nextDialog);
            if (effective.star) due = std::min(due,nextStar);
            if (effective.pickup) due = std::min(due,nextPickup);
        }
        const auto natural=static_cast<UINT>(std::clamp<ULONGLONG>(due > end ? due - end : 1,activity.exclusive ? 1 : 16,250));
        const bool insideTask=activity.exclusive || star.inScene || dialog.dialogUntil>now || pickupSelected;
        schedule(device::triggerCycleDelay(natural,options.triggerIntervalMs,insideTask));
    }

    void keyTimer() {
        if (suspended()) return;
        const bool wasGap = keys.inSprintGap();
        keys.onTimer();
        if (pickupWaitingForGap && !wasGap && keys.inSprintGap()) {
            // Let Windows deliver the Shift-up edge before checking its
            // logical state and taking a fresh picture of the selected row.
            pickupWaitingForGap = false;
            const auto now = realtime::nowMs();
            nextPickup = now + 10;
            if (!releaseAt && !restoreAt && now >= resumeAt) schedule(10);
        }
    }
};

Overlay app;

// Explorer owns the displayed icon. Its DLL is only needed while exchanging
// a notification or looking up the anchor; no shell handle is held while idle.
struct Shell {
    HMODULE dll = LoadLibraryExW(L"shell32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    decltype(&Shell_NotifyIconW) notify = dll ? reinterpret_cast<decltype(notify)>(
        reinterpret_cast<void*>(GetProcAddress(dll, "Shell_NotifyIconW"))) : nullptr;
    decltype(&Shell_NotifyIconGetRect) bounds = dll ? reinterpret_cast<decltype(bounds)>(
        reinterpret_cast<void*>(GetProcAddress(dll, "Shell_NotifyIconGetRect"))) : nullptr;
    ~Shell() { if (dll) FreeLibrary(dll); }
};

NOTIFYICONDATAW iconData() {
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = app.window;
    data.uID = kTrayId;
    return data;
}

void setTip(NOTIFYICONDATAW& data) {
    std::wstring tip = L"ok-ap · ";
    bool first = true;
    for (const auto& task : trayTasks) {
        if (!(app.effective.*task.enabled)) continue;
        if (!first) tip += L"、";
        tip += i18n::tr(task.name);
        first = false;
    }
    if (first) tip += i18n::tr(L"待机");
    if (app.paused) tip += i18n::tr(L"（已暂停）");
    else if (app.layerMode == LayerMode::editing) tip += i18n::tr(L"（编辑浮层）");
    if (!app.lockKeyReady || !app.pauseKeyReady) tip += i18n::tr(L" · 快捷键不可用");
    lstrcpynW(data.szTip, tip.c_str(), ARRAYSIZE(data.szTip));
}

void publishIcon();

void refreshIconTip() {
    if (!app.trayReady) return;
    Shell shell;
    auto data = iconData();
    data.uFlags = NIF_TIP | NIF_SHOWTIP;
    setTip(data);
    if (!shell.notify || !shell.notify(NIM_MODIFY, &data)) publishIcon();
}

void publishIcon() {
    Shell shell;
    auto data = iconData();
    data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    data.hIcon = app.icon;
    data.uCallbackMessage = kTrayCallback;
    setTip(data);
    app.trayReady = shell.notify && (shell.notify(NIM_ADD, &data) || shell.notify(NIM_MODIFY, &data));
    if (app.trayReady) {
        data.uVersion = NOTIFYICON_VERSION_4;
        app.trayV4 = shell.notify(NIM_SETVERSION, &data) != FALSE;
        app.trayRetries = 0;
        KillTimer(app.window, kRetryTray);
        if (!app.trayRegistryPruned && !app.headless) {
            SetTimer(app.window, kPruneTrayRegistryTimer, 250, nullptr);
        }
        if (app.wantStartupGuide && !app.headless) {
            app.wantStartupGuide = false;
            SetTimer(app.window, kStartupGuideTimer, 80, nullptr);
        }
    } else {
        app.trayV4 = false;
        if (app.trayRetries < 5) {
            ++app.trayRetries;
            SetTimer(app.window, kRetryTray, 2000, nullptr);
        } else if (!app.taskbarCreated || FindWindowW(L"Shell_TrayWnd", nullptr)) {
            // A shell can be present before its notification area accepts icons.
            SetTimer(app.window, kRetryTray, 60000, nullptr);
        } else {
            // With no taskbar, stay idle until Explorer announces TaskbarCreated.
            KillTimer(app.window, kRetryTray);
        }
    }
}

void recordDetectedGame(HWND w) {
    if (!w || app.headless || app.onlyTrigger || !app.options.autoRecordGamePath) return;
    const auto path = device::processPath(w);
    if (!device::supportedExecutable(path)) return;
    if (!app.options.gameExecutable.empty() && _wcsicmp(path.c_str(), app.options.gameExecutable.c_str()) == 0) return;
    if (app.settingsDirty && !app.lastAutoPathFailed.empty() &&
        _wcsicmp(path.c_str(), app.lastAutoPathFailed.c_str()) == 0) return;
    auto next = loadTaskOptions();
    if (!next.autoRecordGamePath) {
        app.options.autoRecordGamePath = false;
        return;
    }
    if (!next.setText(OptionId::GameExecutable, path)) return;
    app.settingsDirty = !saveAppSettings({next, app.tasks, app.pinned});
    if (app.settingsDirty) {
        app.lastAutoPathFailed = path;
        app.updateControls();
        return;
    }
    app.lastAutoPathFailed.clear();
    app.options = std::move(next);
    app.language = gameLanguage(w, app.options.language);
    app.applyGeneral();
    app.syncEffective();
    app.updateControls();
}

bool queryTaskbarTrayArea(HWND& bar, RECT& barRect, HWND& notify, RECT& notifyRect,
                          bool& horizontal, bool& rtl) {
    bar = FindWindowW(L"Shell_TrayWnd", nullptr);
    notify = nullptr;
    barRect = {};
    notifyRect = {};
    horizontal = true;
    rtl = false;
    if (!bar || !GetWindowRect(bar, &barRect)) {
        bar = nullptr;
        return false;
    }
    const LONG barW = barRect.right - barRect.left;
    const LONG barH = barRect.bottom - barRect.top;
    if (barW < 100 || barH < 20) {
        bar = nullptr;
        return false;
    }
    horizontal = (barW >= barH);
    rtl = (GetWindowLongW(bar, GWL_EXSTYLE) & WS_EX_LAYOUTRTL) != 0;
    notify = FindWindowExW(bar, nullptr, L"TrayNotifyWnd", nullptr);
    if (notify && GetWindowRect(notify, &notifyRect)) {
        const LONG nw = notifyRect.right - notifyRect.left;
        const LONG nh = notifyRect.bottom - notifyRect.top;
        const bool inTrailingHalf = horizontal
            ? (rtl ? (notifyRect.right <= barRect.left + barW / 2)
                   : (notifyRect.left >= barRect.left + barW / 2))
            : (notifyRect.top >= barRect.top + barH / 2);
        if (nw < 24 || nh < 16 || !inTrailingHalf) {
            notify = nullptr;
            notifyRect = {};
        }
    } else {
        notify = nullptr;
        notifyRect = {};
    }
    return true;
}

bool validShellIconRect(const RECT& r) {
    const int rw = r.right - r.left;
    const int rh = r.bottom - r.top;
    if (rw < 8 || rw > 160 || rh < 8 || rh > 160) return false;
    const POINT c{(r.left + r.right) / 2, (r.top + r.bottom) / 2};

    HWND bar{}, notify{};
    RECT barRect{}, notifyRect{};
    bool horizontal = true, rtl = false;
    const bool hasBar = queryTaskbarTrayArea(bar, barRect, notify, notifyRect, horizontal, rtl);

    for (const wchar_t* cls : {L"TopLevelWindowForOverflowXamlIsland", L"NotifyIconOverflowWindow"}) {
        HWND ov = FindWindowW(cls, nullptr);
        RECT ovr{};
        if (ov && IsWindowVisible(ov) && GetWindowRect(ov, &ovr) &&
            ovr.right - ovr.left >= 24 && ovr.bottom - ovr.top >= 24 && PtInRect(&ovr, c)) {
            if (!hasBar || !horizontal ||
                (!rtl ? c.x >= barRect.left + (barRect.right - barRect.left) / 2
                      : c.x <= barRect.right - (barRect.right - barRect.left) / 2)) {
                return true;
            }
        }
    }

    if (!hasBar) return true;
    if (c.x < barRect.left - 4 || c.x > barRect.right + 4 ||
        c.y < barRect.top - 4 || c.y > barRect.bottom + 4) {
        return false;
    }
    if (notify) {
        if (horizontal) return !rtl ? (c.x >= notifyRect.left - 64) : (c.x <= notifyRect.right + 64);
        return c.y >= notifyRect.top - 64;
    }
    if (horizontal) {
        const LONG barW = barRect.right - barRect.left;
        return !rtl ? (c.x >= barRect.left + barW * 3 / 5)
                    : (c.x <= barRect.right - barW * 3 / 5);
    }
    const LONG barH = barRect.bottom - barRect.top;
    return c.y >= barRect.top + barH * 3 / 5;
}

TrayGuideTarget resolveTrayTarget() {
    TrayGuideTarget target{};
    Shell shell;
    NOTIFYICONIDENTIFIER id{};
    id.cbSize = sizeof(id);
    id.hWnd = app.window;
    id.uID = kTrayId;
    RECT r{};
    if (shell.bounds) {
        const HRESULT hr = shell.bounds(&id, &r);
        if ((hr == S_OK || hr == S_FALSE) && validShellIconRect(r)) {
            target.anchor = r;
            target.center = {(r.left + r.right) / 2, (r.top + r.bottom) / 2};
            target.inOverflow = (hr == S_FALSE);
            return target;
        }
    }
    HWND bar{}, notify{};
    RECT barRect{}, notifyRect{};
    bool horizontal = true, rtl = false;
    if (queryTaskbarTrayArea(bar, barRect, notify, notifyRect, horizontal, rtl)) {
        const UINT dpi = GetDpiForWindow(bar) ? GetDpiForWindow(bar) : GetDpiForSystem();
        target.inOverflow = true;
        if (notify) {
            HWND chevron = FindWindowExW(notify, nullptr, L"Button", nullptr);
            RECT cr{};
            if (chevron && IsWindowVisible(chevron) && GetWindowRect(chevron, &cr) &&
                cr.right - cr.left >= 8 && cr.right - cr.left <= 96 &&
                PtInRect(&notifyRect, {(cr.left + cr.right) / 2, (cr.top + cr.bottom) / 2})) {
                target.anchor = cr;
            } else {
                const int span = MulDiv(32, dpi, 96);
                if (horizontal && !rtl) {
                    target.anchor = {notifyRect.left, notifyRect.top,
                                     std::min(notifyRect.right, notifyRect.left + span), notifyRect.bottom};
                } else if (horizontal && rtl) {
                    target.anchor = {std::max(notifyRect.left, notifyRect.right - span), notifyRect.top,
                                     notifyRect.right, notifyRect.bottom};
                } else {
                    target.anchor = {notifyRect.left, notifyRect.top, notifyRect.right,
                                     std::min(notifyRect.bottom, notifyRect.top + span)};
                }
            }
            target.center = {(target.anchor.left + target.anchor.right) / 2,
                             (target.anchor.top + target.anchor.bottom) / 2};
            return target;
        }
        const int offset = MulDiv(140, dpi, 96), half = MulDiv(16, dpi, 96);
        const LONG cx = horizontal ? (rtl ? barRect.left + offset : barRect.right - offset)
                                   : (barRect.left + barRect.right) / 2;
        const LONG cy = horizontal ? (barRect.top + barRect.bottom) / 2 : barRect.bottom - offset;
        target.center = {cx, cy};
        target.anchor = {cx - half, barRect.top, cx + half, barRect.bottom};
        return target;
    }
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    target.center = {work.right - 80, work.bottom - 18};
    target.anchor = {target.center.x - 16, work.bottom - 36, target.center.x + 16, work.bottom};
    target.inOverflow = true;
    return target;
}

void openPanel(bool rightClick = false, std::optional<POINT> position = {},
               MenuDensity density = MenuDensity::compact);

void triggerTrayGuide(POINT startCursor, TrayGuideMode mode, bool openPanelOnArrive) {
    if (app.headless || !app.trayReady) return;
    const auto target = resolveTrayTarget();
    const bool showCallout = (mode == TrayGuideMode::coldLaunch) && target.inOverflow && !openPanelOnArrive;
    const TrayGuideArrived arrived = [](void* raw) {
        const bool shouldOpen = raw != nullptr;
        if (shouldOpen && !app.headless && !trayPanelVisible()) {
            openPanel();
        }
    };
    showTrayGuide(app.window, app.icon, startCursor, target, mode, showCallout,
                  openPanelOnArrive ? arrived : nullptr, openPanelOnArrive ? reinterpret_cast<void*>(1) : nullptr);
}

bool trayBounds(RECT& r) {
    Shell shell;
    NOTIFYICONIDENTIFIER id{};
    id.cbSize = sizeof(id);
    id.hWnd = app.window;
    id.uID = kTrayId;
    return shell.bounds && SUCCEEDED(shell.bounds(&id, &r)) && validShellIconRect(r);
}

std::optional<MenuDensity> currentTrayDensity() {
    INPUT_MESSAGE_SOURCE source{};
    if (!GetCurrentInputMessageSource(&source)) source.deviceType = IMDT_UNAVAILABLE;
    if (source.deviceType == IMDT_TOUCH) return MenuDensity::touch;
    if (source.deviceType == IMDT_MOUSE || source.deviceType == IMDT_UNAVAILABLE) {
        // Promoted pen and touch mouse messages share the tablet signature.
        // Bit 7 distinguishes a finger from a pen.
        const auto extra = static_cast<ULONG_PTR>(GetMessageExtraInfo());
        if ((extra & 0xffffff00u) == 0xff515700u)
            return (extra & 0x80u) ? MenuDensity::touch : MenuDensity::compact;
    }
    if (source.deviceType == IMDT_UNAVAILABLE) return {};
    return MenuDensity::compact;
}

MenuDensity finishTrayPress(UINT button) {
    const auto source = currentTrayDensity();
    // Explorer's subsequent SELECT / CONTEXTMENU may have no input source.
    const bool sameTouch = app.touchPressButton == button &&
                           GetTickCount() - app.touchPressTime <= GetDoubleClickTime() + 500;
    app.touchPressButton = 0;
    return source.value_or(sameTouch ? MenuDensity::touch : MenuDensity::compact);
}

void openPanel(bool rightClick, std::optional<POINT> position, MenuDensity density) {
    dismissTrayGuideCallout();
    // The explicit menu opening also observes installs performed from another desktop.
    app.refreshComponents();
    RECT r{};
    bool haveIcon = trayBounds(r) && !IsRectEmpty(&r);
    POINT pt{};
    if (position) pt = *position;
    else if (haveIcon) pt = {(r.left + r.right)/2, (r.top + r.bottom)/2};
    else if (app.trayReady) {
        const auto fallback = resolveTrayTarget();
        pt = fallback.center;
        r = fallback.anchor;
        haveIcon = !IsRectEmpty(&r);
    } else GetCursorPos(&pt);
    if (!haveIcon && (position || rightClick)) {
        // Explorer's overflow window can supply a click anchor before
        // Shell_NotifyIconGetRect has usable bounds for its icon.
        const int dx = GetSystemMetrics(SM_CXSMICON);
        const int dy = GetSystemMetrics(SM_CYSMICON);
        r = {pt.x-dx,pt.y-dy,pt.x+dx+1,pt.y+dy+1};
        haveIcon = true;
    }
    showTrayPanel(app.window, pt, app.effective, app.displayTitle(), app.pinned, app.options,
                  haveIcon ? &r : nullptr, app.commands(), density);
}

bool openCompactManagement(int row) {
    if(app.headless)return false;
    const auto required=components::forManagement(row,app.language);
    if(!trayPanelVisible()) {
        if(!app.hasRequired(required))return false;
        app.menuPage=PanelPage::manage;
        openPanel();
    } else {
        // Recheck every component also when a second desktop installed only a
        // dependency of a nested account or schedule field.
        app.refreshComponents();
        app.updateControls();
    }
    if(required & ~app.installedComponents)return false;
    return showTrayManagementRow(row);
}

bool sameLayerGame(HWND game) {
    DWORD pid{};
    return game && game == app.layerGame && GetWindowThreadProcessId(game,&pid) == app.layerThread &&
           pid == app.layerPid && IsWindowVisible(game) && !IsIconic(game);
}

bool wantsTaskMount() {
    return !app.suspended() && (app.effective.any() || app.dailyRun.job());
}

bool wantsVisualMount() {
    if (app.headless || app.handingOver || app.maintenancePack >= 0 || app.capturingCharacters()) return false;
    if (app.layerMode != LayerMode::off) return true;
#if !defined(OKAP_STARTER)
    if (app.options.uidBlur &&
        !(components::forField(OptionId::UidBlur, 1, app.options, app.language) & ~app.installedComponents))
        return true;
#endif
    return false;
}

bool taskMounted() {
    return app.game && app.game == GetForegroundWindow() && IsWindowVisible(app.game) && !IsIconic(app.game);
}

bool visualMounted() {
    if (!sameLayerGame(app.layerGame)) return false;
    if (app.layerMode != LayerMode::off && app.layerFailed) return false;
    const HWND fg = GetForegroundWindow();
    return fg == app.layerGame || (fg && app.layer.owns(fg));
}

bool needsForegroundMount() {
    return (wantsTaskMount() && !taskMounted()) || (wantsVisualMount() && !visualMounted());
}

bool unsettledUnityWindow(HWND w) {
    if (!w || !IsWindow(w)) return false;
    wchar_t cls[64]{};
    if (!GetClassNameW(w, cls, 64) || wcscmp(cls, L"UnityWndClass") != 0) return false;
    RECT client{};
    return !IsWindowVisible(w) || IsIconic(w) || !GetClientRect(w, &client) || client.right < 1 || client.bottom < 1;
}

bool transientShellSwitcher(HWND w) {
    wchar_t cls[64]{};
    if (!w || !GetClassNameW(w, cls, 64)) return false;
    return wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"SecondaryTrayWnd") == 0 ||
           wcscmp(cls, L"MultitaskingViewFrame") == 0 || wcscmp(cls, L"ForegroundStaging") == 0 ||
           wcscmp(cls, L"TaskListThumbnailWnd") == 0;
}

void resetWatchCache() {
    app.watchRejected = nullptr;
    app.watchThread = app.watchPid = 0;
}

void armForegroundSettle() {
    if (!app.window) return;
    app.settleSteps = kSettleForegroundSteps;
    SetTimer(app.window, kSettleForeground, 75, nullptr);
}

void clearForegroundSettle() {
    app.settleSteps = 0;
    if (app.window) KillTimer(app.window, kSettleForeground);
}

void maybeArmForegroundSettle(HWND candidate) {
    if (!needsForegroundMount()) {
        clearForegroundSettle();
        return;
    }
    const HWND fg = GetForegroundWindow();
    if (!fg || (candidate && candidate != fg) || unsettledUnityWindow(candidate) || unsettledUnityWindow(fg) ||
        transientShellSwitcher(fg) || (app.layerMode != LayerMode::off && app.layerFailed)) {
        armForegroundSettle();
    }
}

void syncForegroundWatch() {
    if (!app.window) {
        app.watchForegroundArmed = false;
        resetWatchCache();
        return;
    }
    if (!needsForegroundMount()) {
        if (app.watchForegroundArmed) {
            KillTimer(app.window, kWatchForeground);
            app.watchForegroundArmed = false;
        }
        resetWatchCache();
        return;
    }
    if (!app.watchForegroundArmed) {
        app.watchForegroundArmed = SetTimer(app.window, kWatchForeground, 1000, nullptr) != 0;
    }
}

void unhookForegroundEvents() {
    if (app.hook) UnhookWinEvent(app.hook);
    if (app.restoreHook) UnhookWinEvent(app.restoreHook);
    if (app.desktopHook) UnhookWinEvent(app.desktopHook);
    app.hook = app.restoreHook = app.desktopHook = nullptr;
}

void CALLBACK foregroundEvent(HWINEVENTHOOK, DWORD, HWND foreground, LONG, LONG, DWORD, DWORD eventTime) {
    PostMessageW(app.window, kForegroundChanged, reinterpret_cast<WPARAM>(foreground), eventTime);
}

void CALLBACK foregroundTransitionEvent(HWINEVENTHOOK, DWORD event, HWND window, LONG object, LONG child, DWORD, DWORD) {
    if (event == EVENT_SYSTEM_MINIMIZEEND && (object != OBJID_WINDOW || child != CHILDID_SELF)) return;
    PostMessageW(app.window, kForegroundTransition,
                 event == EVENT_SYSTEM_MINIMIZEEND ? reinterpret_cast<WPARAM>(window) : 0, 0);
}

void syncForegroundHook() {
    const bool watchMount = (!app.paused && (app.effective.any() || app.dailyRun.job() || app.forceCombatReady())) ||
                            (!app.headless && (app.layerMode != LayerMode::off || app.options.uidBlur ||
                                               (!app.onlyTrigger && app.options.autoRecordGamePath &&
                                                app.options.gameExecutable.empty())));
    if (!watchMount && !app.options.muteWhenBackground && (app.pinned || !trayPanelVisible())) {
        if (app.window) KillTimer(app.window, kRetryHook);
        clearForegroundSettle();
        unhookForegroundEvents();
        syncForegroundWatch();
        return;
    }
    if (!app.hook) app.hook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
        nullptr, foregroundEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
    if (watchMount) {
        if (!app.restoreHook) app.restoreHook = SetWinEventHook(EVENT_SYSTEM_MINIMIZEEND, EVENT_SYSTEM_MINIMIZEEND,
            nullptr, foregroundTransitionEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
        if (!app.desktopHook) app.desktopHook = SetWinEventHook(EVENT_SYSTEM_DESKTOPSWITCH, EVENT_SYSTEM_DESKTOPSWITCH,
            nullptr, foregroundTransitionEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
    } else {
        if (app.restoreHook) { UnhookWinEvent(app.restoreHook); app.restoreHook = nullptr; }
        if (app.desktopHook) { UnhookWinEvent(app.desktopHook); app.desktopHook = nullptr; }
    }
    const bool ready = app.hook && (!watchMount || (app.restoreHook && app.desktopHook));
    if (ready) {
        if (app.window) KillTimer(app.window, kRetryHook);
    } else if (app.window) {
        SetTimer(app.window, kRetryHook, 1500, nullptr);
    }
    syncForegroundWatch();
}

void CALLBACK gameGeometryEvent(HWINEVENTHOOK, DWORD event, HWND game, LONG object, LONG child, DWORD, DWORD) {
    if (game != app.layerGame || object != OBJID_WINDOW || child != CHILDID_SELF || app.layoutQueued) return;
    if (event == EVENT_OBJECT_LOCATIONCHANGE || event == EVENT_OBJECT_HIDE ||
        event == EVENT_OBJECT_SHOW || event == EVENT_OBJECT_DESTROY) {
        app.layoutQueued = PostMessageW(app.window,kLayerLayout,reinterpret_cast<WPARAM>(game),0) != FALSE;
    }
}

void trackLayerGame(HWND game) {
    if (game == app.layerGame && (!game || (app.layoutHook && sameLayerGame(game)))) return;
    if (app.layoutHook) UnhookWinEvent(app.layoutHook);
    if (app.window) KillTimer(app.window,kRetryLayerHook);
    app.layoutHook = nullptr;
    app.layoutQueued = false;
    app.layerGame = game;
    app.layerPid = app.layerThread = 0;
    if (!game) return;
    app.layerThread = GetWindowThreadProcessId(game,&app.layerPid);
    if (app.layerThread && app.layerPid) {
        app.layoutHook = SetWinEventHook(EVENT_OBJECT_DESTROY,EVENT_OBJECT_LOCATIONCHANGE,nullptr,
            gameGeometryEvent,app.layerPid,app.layerThread,WINEVENT_OUTOFCONTEXT);
    }
    if (!app.layoutHook && app.window) SetTimer(app.window,kRetryLayerHook,1000,nullptr);
}

void refreshLayer(bool settled = false) {
    struct SyncWatch { ~SyncWatch() { syncForegroundWatch(); } } syncWatch;
    HWND fg = GetForegroundWindow();
    const bool capture=app.capturingCharacters();
    HWND target=(!app.headless && !capture && (app.options.uidBlur || app.layerMode!=LayerMode::off) &&
                 (sameLayerGame(fg) || app.target(fg))) ? fg : nullptr;
#if !defined(OKAP_STARTER)
    if(app.options.uidBlur && !app.headless &&
       !(components::forField(OptionId::UidBlur,1,app.options,app.language)&~app.installedComponents)) {
        app.uid.update(target,true,app.options.uidAlgorithm==1,static_cast<unsigned>(app.options.uidIntervalMs),realtime::nowMs());
        const auto delay=app.uid.nextDelay(realtime::nowMs());
        if(app.window) {
            if(delay) SetTimer(app.window,kUidTimer,delay,nullptr); else KillTimer(app.window,kUidTimer);
        }
    } else {
        if(app.window) KillTimer(app.window,kUidTimer);
        app.uid.reset();
    }
#endif
    if (app.headless || app.layerMode == LayerMode::off) { trackLayerGame(target); return; }
    if (capture) { app.layer.hide(); return; }
    if (!fg && !settled && sameLayerGame(app.layerGame)) {
        armForegroundSettle();
        return;
    }
    HWND game = nullptr;
    if (target) game = target;
    else if (fg && app.layer.owns(fg) && sameLayerGame(app.layerGame)) game = app.layerGame;
    if (!game) {
        app.layerFailed = false;
        app.gameNon169 = false;
        app.layer.hide();
        trackLayerGame(nullptr);
        return;
    }
    trackLayerGame(game);
    {
        RECT cb{};
        app.gameNon169 = GetClientRect(game, &cb) && cb.right >= 1 && cb.bottom >= 1 && !is16By9ClientSize(cb.right, cb.bottom);
    }
    app.layerFailed = !app.layer.show(app.window,game,app.layerMode==LayerMode::editing,app.effective,app.options,
                                     app.paused,app.lockKeyReady,app.pauseKeyReady,app.commands());
    if (app.layerFailed) {
        // A closing or resizing game can temporarily have no usable client.
        app.layer.hide();
        if (app.window) SetTimer(app.window,kRetryLayerHook,1000,nullptr);
    } else if (app.layoutHook && app.window) KillTimer(app.window,kRetryLayerHook);
}

void stepForegroundSettle() {
    refreshLayer(true);
    if (app.suspended() || app.effective.any() || app.dailyRun.job() || app.game)
        app.refresh();
    if (!needsForegroundMount() || app.settleSteps <= 1) {
        clearForegroundSettle();
    } else {
        --app.settleSteps;
    }
    syncForegroundWatch();
}

void pollForegroundWatch() {
    if (!needsForegroundMount()) {
        syncForegroundWatch();
        return;
    }
    const HWND fg = GetForegroundWindow();
    if (!fg || !IsWindowVisible(fg) || IsIconic(fg)) {
        resetWatchCache();
        if (fg && unsettledUnityWindow(fg)) armForegroundSettle();
        return;
    }
    if (app.layer.owns(fg) && sameLayerGame(app.layerGame)) {
        syncForegroundWatch();
        return;
    }
    DWORD pid{};
    const DWORD tid = GetWindowThreadProcessId(fg, &pid);
    if (!tid || !pid) {
        resetWatchCache();
        return;
    }
    if (fg == app.watchRejected && tid == app.watchThread && pid == app.watchPid) return;
    if (sameLayerGame(fg) || app.target(fg)) {
        resetWatchCache();
        if (app.options.autoRecordGamePath && isGameWindow(fg)) recordDetectedGame(fg);
        refreshLayer(true);
        if (app.suspended() || app.effective.any() || app.dailyRun.job() || app.game)
            app.refresh();
        if (needsForegroundMount() && (unsettledUnityWindow(fg) || (app.layerMode != LayerMode::off && app.layerFailed)))
            armForegroundSettle();
        syncForegroundWatch();
        return;
    }
    app.watchRejected = fg;
    app.watchThread = tid;
    app.watchPid = pid;
}

void changeLayer(LayerMode next, bool fromTray = false, bool dismissTray = true) {
    const HWND fg = GetForegroundWindow();
    HWND game = app.target(fg) ? fg : sameLayerGame(app.layerGame) ? app.layerGame : nullptr;
    const bool returnToGame = app.layerMode == LayerMode::editing && fg && app.layer.owns(fg);
    const bool fromEditing = app.layerMode == LayerMode::editing;
    app.layerMode = next;
    const bool enabled = next != LayerMode::off;
    if (enabled != app.overlayPrefs.enabled || app.overlayEnabledDirty) {
        app.overlayPrefs.enabled = enabled;
        const bool saved = saveOverlayPreferences(app.overlayPrefs);
        app.overlayEnabledDirty = !saved;
        if (saved) app.layer.setPositionSaveFailed(false);
    }
    if (next == LayerMode::editing || fromEditing) app.detach();
    if (dismissTray) hideTrayPanel();
    if (returnToGame && game && next != LayerMode::editing) SetForegroundWindow(game);
    if (next == LayerMode::off) {
        app.layerFailed = false;
        trackLayerGame(nullptr);
        app.layer.hide();
    } else if (next == LayerMode::editing && fromTray && !app.target(GetForegroundWindow())) {
        const auto selected=device::findGameWindow(game,app.options.gameExecutable);
        if(selected)device::requestGameForeground(selected);
    }
    syncForegroundHook();
    refreshLayer();
    app.refresh();
    app.updateControls();
    refreshIconTip();
}

void stopJob(const wchar_t* reason,int code);
void togglePause() {
    app.paused = !app.paused;
    if(!app.syncInitialWait())stopJob(L"无法等待游戏窗口",1);
    if (app.paused) app.detach();
    syncForegroundHook();
    app.refresh();
    app.updateControls();
    refreshIconTip();
}

bool persistSettings(const TaskOptions& next) {
    const bool languageChanged=app.options.uiLanguage!=next.uiLanguage;
    if(languageChanged && !i18n::selectLanguage(next.uiLanguage)) {
        i18n::selectLanguage(app.options.uiLanguage);
        app.notify(L"界面词库校验失败，请在组件管理中修复语言包。");
        return false;
    }
    app.settingsDirty = !saveAppSettings({next, app.tasks, app.pinned});
    if (app.settingsDirty) {
        if(languageChanged)i18n::selectLanguage(app.options.uiLanguage);
        return false;
    }
    for (const auto id : {OptionId::Green, OptionId::Yellow, OptionId::Red,
                          OptionId::RequireArc, OptionId::MinArea, OptionId::HitFrames}) {
        if (app.options.get(id) != next.get(id)) {
            app.star.streak = 0;
            app.star.targetBox.reset();
            break;
        }
    }
    const bool targetChanged=app.options.gameExecutable!=next.gameExecutable;
    const bool generalChanged=app.options.startStopKey!=next.startStopKey || targetChanged ||
        app.options.exitWhenGameExits!=next.exitWhenGameExits || app.options.muteWhenBackground!=next.muteWhenBackground;
    const bool gameLanguageChanged=app.options.language!=next.language || targetChanged;
    app.options = next;
    if(gameLanguageChanged)app.language=gameLanguage(app.game,next.language);
    if(targetChanged) { resetWatchCache(); trackLayerGame(nullptr); refreshLayer(); }
    if(generalChanged)app.applyGeneral();
    app.syncEffective();
    app.screen.setCaptureMode(next.captureMode);
    app.keys.setSprintOptions(next.sprint);
    return true;
}

void toggleTask(UINT id) {
    const auto task = std::find_if(std::begin(trayTasks),std::end(trayTasks),
                                   [id](const auto& item) { return static_cast<UINT>(item.id)==id; });
    if (task==std::end(trayTasks)) return;
    bool& enabled = app.tasks.*task->enabled;
    if(app.effective.*task->enabled) enabled=false;
    else {
        const auto need=components::forTask(task->id,app.options,app.language);
        if(!app.allow(need,{kEnableInstalledTask,id,0}))return;
        enabled=true;
    }
    app.syncEffective();
    // Hidden options can be edited in the INI while the process is running.
    // Refresh that section without losing any pending task or pin changes.
    persistSettings(loadTaskOptions());
    app.detach();
    syncForegroundHook();
    app.refresh();
    app.updateControls();
    app.layer.onUserTaskInteraction(enabled ? static_cast<int>(id) : 0);
    refreshIconTip();
}

bool optionLocked(OptionId id) {
    return optionsLocked(optionGroup(id),app.effective,app.commands());
}

bool resetTaskOptions(TaskGroup group) {
    if(optionsLocked(group,app.effective,app.commands()))return false;
    auto next=loadTaskOptions();
    if(!resetGroup(next,group))return false;
    const bool saved=persistSettings(next);
    if(saved) {
        app.detach();
        syncForegroundHook();
        refreshLayer();
        app.refresh();
        refreshIconTip();
    }
    app.updateControls();
    return saved;
}

bool changeOption(OptionId id, int value) {
    if (id == OptionId::ThemePack) {
        if (optionLocked(id) || !theme::selectThemePack(value)) return false;
        app.options.themePack = theme::activePackIndex();
        refreshLayer();
        app.updateControls();
        return true;
    }
    const auto* spec = optionSpec(id);
    if (!spec || spec->editor == EditorKind::command || optionLocked(id)) return false;
    TaskOptions next = loadTaskOptions();
    if (!next.set(id, value)) return false;
    const auto language=gameLanguage(app.game,next.language);
    if(!app.allow(components::forField(id,value,next,language),
                  {kPanelOption,static_cast<WPARAM>(id),value}))return false;
    const bool saved = persistSettings(next);
    if(saved && id==OptionId::TriggerInterval && app.interval && app.game && !app.gameplay.preciseTiming())
        app.schedule(1);
    if (saved && (id == OptionId::Jenga || id == OptionId::Rhythm || id == OptionId::Treasure || id == OptionId::Language ||
                  id == OptionId::CaptureMode || id == OptionId::CombatForceOnKey)) {
        app.detach();
        app.refresh();
        if (id == OptionId::CombatForceOnKey) syncForegroundHook();
    }
    if(saved && id==OptionId::MuteWhenBackground)syncForegroundHook();
    if(saved && (id==OptionId::UidBlur || id==OptionId::UidInterval || id==OptionId::UidAlgorithm)) {
        syncForegroundHook(); refreshLayer();
    }
    app.updateControls();
    if (saved && (id == OptionId::Rhythm || id == OptionId::CollectNameFilter)) {
        app.layer.onUserTaskInteraction(id == OptionId::Rhythm ? kMinigameId : kPickupId);
    }
    return saved;
}

bool changeOptionText(HWND sender, const COPYDATASTRUCT* data) {
    DWORD pid{};
    if (!sender || !GetWindowThreadProcessId(sender,&pid) || pid!=GetCurrentProcessId() || !data ||
        (data->dwData & ~static_cast<ULONG_PTR>(0xffff))!=textOptionTag || !data->lpData ||
        data->cbData<sizeof(wchar_t) || data->cbData%sizeof(wchar_t)) return false;
    const auto id=static_cast<OptionId>(data->dwData & 0xffff);
    const auto* spec=optionSpec(id);
    if (!spec || spec->editor!=EditorKind::text || !spec->visibleInMenu() || optionLocked(id)) return false;
    const auto* text=static_cast<const wchar_t*>(data->lpData);
    const auto length=data->cbData/sizeof(wchar_t)-1;
    if (text[length] || std::find(text,text+length,L'\0')!=text+length) return false;
    const std::wstring value(text,length);
    auto settings=loadTaskOptions();
    if(!value.empty() && !app.allow(components::forField(id,1,settings,app.language)))return false;
    std::wstring toStore = value;
    if (id == OptionId::CombatFlashDodgeKey || id == OptionId::CombatFlashParryKey) {
        const wchar_t* fallback = id == OptionId::CombatFlashDodgeKey ? L"lshift" : L"mouse_right";
        if (!value.empty() && !flashKeyToVk(value)) return false;
        toStore = canonicalFlashKey(value, fallback);
    } else if (collectionRuleError(value)) {
        return false;
    }
    if (!settings.setText(id, toStore)) return false;
    const bool saved=persistSettings(settings);
    if(saved && id != OptionId::CombatFlashDodgeKey && id != OptionId::CombatFlashParryKey) {app.ocr.cancel(); app.nextPickup=0;}
    app.updateControls();
    if (saved && (id == OptionId::MiningRules || id == OptionId::LoggingRules || id == OptionId::PickupRules)) {
        app.layer.onUserTaskInteraction(kPickupId);
    }
    return saved;
}

void clearLaunch() {
    KillTimer(app.window,kLaunchTimer);
    app.launchCapture.reset();
    app.launchFocus=nullptr;
    app.launchStatus.clear();
}

void stopJob(const wchar_t* reason,int code) {
    if(!app.dailyRun.job()) return;
    const int prevJob = app.dailyRun.job();
#if !defined(OKAP_STARTER)
    if(code==0 || code==1 || code==4)
        app.publishBusiness(app.business.finish(app.jobSerial,prevJob,code!=0,reason ? reason : L""));
#endif
    app.lastSerial=app.jobSerial; app.lastJobExit=code;
    app.dailyRun.stop(app.keys,app.screen,app.gameplay,app.ocr);
    if(app.launcher.pending()) { app.launcher.cancel(); clearLaunch(); }
    app.clearInitialWait(); KillTimer(app.window,kJobLimit); KillTimer(app.window,kRoutePollTimer);
    app.detach(); app.refresh(); syncForegroundHook();
#if !defined(OKAP_STARTER)
    if (prevJob == jobs::runRoute) {
        std::optional<route::Route> doneRoute;
        {
            std::lock_guard<std::mutex> lock(app.asyncRouteMutex);
            doneRoute = std::exchange(app.completedRouteResult, std::nullopt);
        }
        route::notifyRoutesWindowJobState(false, false, L"", reason ? reason : L"已停止。", doneRoute);
    } else if (prevJob == jobs::runPatrol) {
        patrol::notifyPatrolWindowJobState(false, reason ? reason : L"已停止。");
    }
#endif
    if(reason && *reason) app.notify(reason); else app.updateControls();
    if(app.exitAfterJob) { app.exitCode=code; PostMessageW(app.window,WM_CLOSE,0,0); }
}

bool beginLaunch(device::GameWindow running) {
    if(app.launcher.pending()) return true;
    if(!app.launcher.begin(realtime::nowMs(),running,app.options.gameExecutable,app.options.launchDX11)) {
        app.notify(app.launcher.status());
        return false;
    }
    app.detach(); app.notice.clear();
    app.launchStatus=std::wstring(L"ok-ap · ")+app.launcher.status();
    app.launchFocus=nullptr;
    if(running) { app.launchFocus=running.hwnd; device::requestGameForeground(running); }
    SetTimer(app.window,kLaunchTimer,100,nullptr);
    app.clearInitialWait(); app.updateControls(); return true;
}

void launchTick() {
    if(!app.launcher.pending()) { clearLaunch(); return; }
    const auto game=device::findGameWindow(app.launcher.selected(),app.options.gameExecutable);
    if(game && !app.launchFocus) {
        app.launchFocus=game.hwnd;
        device::requestGameForeground(game);
    }
    bool captured=false,login=false;
    if(game && app.launcher.wantsFrame()) {
        if(!app.launchCapture) app.launchCapture=std::make_unique<ScreenReader>();
        auto& reader=*app.launchCapture;
        reader.setCaptureMode(app.options.captureMode);
        if(reader.bindForLaunch(game.hwnd)==BindResult::ready) {
            if(app.launcher.stage()==device::LaunchStage::login)
                login=device::loginPageVisible(reader,&captured);
            else captured=static_cast<bool>(reader.read({960,540,1,1}));
        }
    }
    const auto before=app.launcher.stage();
    const auto stage=app.launcher.poll(realtime::nowMs(),game,captured,login);
    if(stage!=before) {
        app.launchStatus=std::wstring(L"ok-ap · ")+app.launcher.status();
        app.updateControls();
    }
    if(app.launcher.pending()) return;
    const std::wstring status=app.launcher.status();
    clearLaunch();
    if(stage!=device::LaunchStage::ready && app.dailyRun.job()) { stopJob(status.c_str(),1); return; }
    app.refresh(); app.updateControls();
    if(!app.dailyRun.job()) app.notify(status);
}

void manageDevice(OptionId id) {
    if(id==OptionId::LaunchGame && app.launcher.pending()) {
        app.launcher.cancel(); clearLaunch();
        if(app.dailyRun.job()) stopJob(L"已取消启动",3); else { app.refresh(); app.notify(L"已取消启动"); }
        return;
    }
    auto running=device::findGameWindow(app.game,app.options.gameExecutable);
    if(!running && app.options.autoRecordGamePath && !app.options.gameExecutable.empty()) {
        running=device::findGameWindow(app.game,{});
        if(running)recordDetectedGame(running.hwnd);
    }
    if(id==OptionId::GameExecutable || (!running && app.options.gameExecutable.empty())) {
        auto path = app.options.gameExecutable;
        const HRESULT chosen = picker::choose(app.window, picker::Kind::executable, i18n::tr(L"选择游戏程序"), path);
        if (chosen != S_OK) {
            if (chosen != picker::cancelled) app.notify(L"无法打开游戏程序选择器");
            return;
        }
        if (!device::supportedExecutable(path)) { app.notify(L"游戏程序路径未保存"); return; }
        auto next=loadTaskOptions();
        if(!next.setText(OptionId::GameExecutable,path) || !persistSettings(next)) {
            app.notify(L"游戏程序路径未保存"); return;
        }
        app.detach(); app.refresh(); app.updateControls();
        if(id==OptionId::GameExecutable) return;
        running=device::findGameWindow(nullptr,app.options.gameExecutable);
    }
    beginLaunch(running);
}

UINT startJob(int job,bool menuToggle,unsigned hours=0) {
    if (app.onlyTrigger || !jobs::valid(job)) return 0;
    if (app.dailyRun.job()) {
        if (!menuToggle || app.dailyRun.job()!=job) return 0;
        stopJob(L"任务已停止",3);
        return 0;
    }
    const auto required=components::forJob(job,app.options,app.language);
    if(!menuToggle && !app.hasRequired(required)) {
        if(app.requestedJob==job && (app.headless || app.exitAfterJob)) { app.exitCode=5;PostMessageW(app.window,WM_CLOSE,0,0); }
        return 0;
    }
    if(!app.allow(required,{menuToggle?kRunOneTime:kCliRun,static_cast<WPARAM>(job),hours})) {
        if(app.headless && app.exitAfterJob){app.exitCode=5;PostMessageW(app.window,WM_CLOSE,0,0);}
        return 0;
    }
    if (app.layerMode==LayerMode::editing) changeLayer(LayerMode::locked);
    app.detach();
    app.notice.clear();
#if !defined(OKAP_STARTER)
    if (job == jobs::runRoute) {
        route::RouteRequest req = app.stagedRouteRequest
            ? *std::exchange(app.stagedRouteRequest, std::nullopt)
            : route::RouteRequest{route::RouteRequest::Mode::queue, route::defaultRoutesRoot(),
                                  splitRouteQueue(app.options.route.queue), app.options.route.repeat};
        if (req.mode == route::RouteRequest::Mode::queue && req.queue.empty()) {
            app.notify(L"请先在路线管理中添加路线到队列。");
            if (app.headless || app.exitAfterJob) {
                app.exitCode = 1;
                PostMessageW(app.window, WM_CLOSE, 0, 0);
            }
            return 0;
        }
        {
            std::lock_guard<std::mutex> lock(app.asyncRouteMutex);
            app.completedRouteResult.reset();
            app.asyncRouteText.clear();
            app.asyncRouteOutcome = route::RouteOutcome::completed;
        }
        HWND ownerWin = app.window;
        req.onState = [ownerWin](std::wstring_view, std::wstring_view text) {
            std::lock_guard<std::mutex> lock(app.asyncRouteMutex);
            app.asyncRouteText.assign(text);
            PostMessageW(ownerWin, kRouteAsyncUpdate, 0, 0);
        };
        req.onFinished = [ownerWin](const route::RouteResult& res, const std::optional<route::Route>& route) {
            std::lock_guard<std::mutex> lock(app.asyncRouteMutex);
            app.completedRouteResult = route;
            app.asyncRouteText = res.message;
            app.asyncRouteOutcome = res.outcome;
            PostMessageW(ownerWin, kRouteAsyncUpdate, 1, 0);
        };
        app.dailyRun.startRoute(std::move(req));
        route::notifyRoutesWindowJobState(true, app.dailyRun.isRecordingRoute(), L"", app.dailyRun.status());
    } else if (job == jobs::runPatrol) {
        route::RouteRequest req{};
        if (app.stagedRouteRequest) {
            req = *std::exchange(app.stagedRouteRequest, std::nullopt);
        } else {
            req.mode = route::RouteRequest::Mode::patrolQueue;
            req.queue = splitRouteQueue(app.options.patrol.queue);
        }
        if (req.mode == route::RouteRequest::Mode::patrolQueue && req.queue.empty()) {
            app.notify(L"请先在巡游管理中添加巡游路线到队列。");
            if (app.headless || app.exitAfterJob) {
                app.exitCode = 1;
                PostMessageW(app.window, WM_CLOSE, 0, 0);
            }
            return 0;
        }
        {
            std::lock_guard<std::mutex> lock(app.asyncRouteMutex);
            app.completedRouteResult.reset();
            app.asyncRouteText.clear();
            app.asyncRouteOutcome = route::RouteOutcome::completed;
        }
        HWND ownerWin = app.window;
        req.onState = [ownerWin](std::wstring_view, std::wstring_view text) {
            std::lock_guard<std::mutex> lock(app.asyncRouteMutex);
            app.asyncRouteText.assign(text);
            PostMessageW(ownerWin, kRouteAsyncUpdate, 0, 0);
        };
        req.onFinished = [ownerWin](const route::RouteResult& res, const std::optional<route::Route>&) {
            std::lock_guard<std::mutex> lock(app.asyncRouteMutex);
            app.asyncRouteText = res.message;
            app.asyncRouteOutcome = res.outcome;
            PostMessageW(ownerWin, kRouteAsyncUpdate, 1, 0);
        };
        req.onPatrolProgress = [](const patrol::PatrolProgress& progress) {
            patrol::notifyPatrolWindowProgress(progress);
        };
        app.dailyRun.startPatrol(std::move(req));
        patrol::notifyPatrolWindowJobState(true, app.dailyRun.status());
    } else {
        app.dailyRun.start(job);
    }
    if (!++app.jobSerial) ++app.jobSerial;
    if(hours) SetTimer(app.window,kJobLimit,std::min(hours,12u)*3600000u,nullptr);
    auto game=device::findGameWindow(GetForegroundWindow(),app.options.gameExecutable);
    if(!game && app.options.autoRecordGamePath && !app.options.gameExecutable.empty()) {
        game=device::findGameWindow(GetForegroundWindow(),{});
        if(game)recordDetectedGame(game.hwnd);
    }
    if(game || !app.options.gameExecutable.empty()) {
        if(!beginLaunch(game)) { stopJob(L"游戏启动失败",1); return app.jobSerial; }
    } else {
        app.initialWaitLeft=60000;
        if(!app.syncInitialWait()) { stopJob(L"无法等待游戏窗口",1); return app.jobSerial; }
    }
    syncForegroundHook(); app.refresh(); app.updateControls();
    return app.jobSerial;
#else
    return 0; // A one-time task always enters through the runtime component.
#endif
}

#if !defined(OKAP_STARTER)
void focusGameForRoute() {
    auto found = device::findGameWindow(app.game, app.options.gameExecutable);
    if (!found && app.options.autoRecordGamePath && !app.options.gameExecutable.empty())
        found = device::findGameWindow(nullptr, {});
    if (found)
        device::requestGameForeground(found);
}

int routeOutcomeExitCode(route::RouteOutcome outcome) {
    if (outcome == route::RouteOutcome::completed || outcome == route::RouteOutcome::shinyPaused)
        return 0;
    if (outcome == route::RouteOutcome::cancelled)
        return 3;
    return 1;
}

route::RoutesWindowCallbacks buildRouteCallbacks() {
    route::RoutesWindowCallbacks cb;
    cb.readOptions = [] { return app.options.route; };
    cb.saveOptions = [](const RouteOptions& opts) {
        auto next = loadTaskOptions();
        next.route = opts;
        if (!persistSettings(next))
            return false;
        app.updateControls();
        return true;
    };
    cb.isJobRunning = [] { return app.dailyRun.job() == jobs::runRoute; };
    cb.isRecording = [] { return app.dailyRun.job() == jobs::runRoute && app.dailyRun.isRecordingRoute(); };
    cb.startRequest = [](route::RouteRequest req) {
        app.stagedRouteRequest = std::move(req);
        if (!startJob(jobs::runRoute, true) || app.dailyRun.job() != jobs::runRoute) {
            app.stagedRouteRequest.reset();
            return false;
        }
        focusGameForRoute();
        return true;
    };
    cb.stopActive = [] {
        if (app.dailyRun.job() == jobs::runRoute)
            stopJob(L"任务已停止", 3);
    };
    cb.saveRecording = [](const std::shared_ptr<route::RecordingControl>& control) {
        if (control)
            control->save.store(true);
        app.dailyRun.notifyRouteControl();
        SetTimer(app.window, kRoutePollTimer, 40, nullptr);
        focusGameForRoute();
    };
    cb.cancelRecording = [](const std::shared_ptr<route::RecordingControl>& control) {
        if (control)
            control->cancel.store(true);
        app.dailyRun.notifyRouteControl();
        if (app.dailyRun.job() == jobs::runRoute)
            stopJob(L"已取消录制", 3);
    };
    return cb;
}

patrol::PatrolWindowCallbacks buildPatrolCallbacks() {
    patrol::PatrolWindowCallbacks cb;
    cb.loadQueue = [] { return splitRouteQueue(app.options.patrol.queue); };
    cb.saveQueue = [](const std::vector<std::wstring>& q) {
        auto next = loadTaskOptions();
        next.patrol.queue = joinRouteQueue(q);
        persistSettings(next);
        app.updateControls();
    };
    cb.isRunning = [] { return app.dailyRun.job() == jobs::runPatrol; };
    cb.startPatrol = [](const std::vector<std::wstring>& queue, const std::wstring& singleKey) {
        route::RouteRequest req{};
        if (!singleKey.empty()) {
            req.mode = route::RouteRequest::Mode::patrolSingle;
            req.routeKey = singleKey;
        } else {
            req.mode = route::RouteRequest::Mode::patrolQueue;
            req.queue = queue;
        }
        app.stagedRouteRequest = std::move(req);
        if (!startJob(jobs::runPatrol, true) || app.dailyRun.job() != jobs::runPatrol) {
            app.stagedRouteRequest.reset();
            return false;
        }
        focusGameForRoute();
        return true;
    };
    cb.capturePoint = [](int areaId, std::function<void(std::optional<patrol::PatrolPoint>, std::wstring)> onCaptured) {
        route::RouteRequest req{};
        req.mode = route::RouteRequest::Mode::patrolCapturePoint;
        req.patrolAreaId = areaId;
        req.onPatrolCaptured = std::move(onCaptured);
        app.stagedRouteRequest = std::move(req);
        if (!startJob(jobs::runPatrol, true) || app.dailyRun.job() != jobs::runPatrol) {
            app.stagedRouteRequest.reset();
            return false;
        }
        focusGameForRoute();
        return true;
    };
    cb.stopPatrol = [] {
        if (app.dailyRun.job() == jobs::runPatrol)
            stopJob(L"巡游已停止", 3);
    };
    return cb;
}

workshop::WorkshopWindowCallbacks buildWorkshopCallbacks() {
    workshop::WorkshopWindowCallbacks cb;
    cb.applyCombatPreset = [](int presetIndex, const std::wstring& workName) {
        if (presetIndex >= 0 && presetIndex <= 3) {
            changeOption(OptionId::CombatPreset, presetIndex);
            app.notify(L"已应用工坊战斗预设：" + workName);
        }
    };
    cb.onInstalledChanged = [](const std::wstring&) {
        app.updateControls();
    };
    return cb;
}
#endif

void releaseTriggerLease() {
    if(app.triggerWait)UnregisterWaitEx(app.triggerWait,INVALID_HANDLE_VALUE);
    if(app.triggerClient)CloseHandle(app.triggerClient);
    app.triggerWait=app.triggerClient=nullptr;
}
#if !defined(OKAP_STARTER)
void stopCombatWithError(const wchar_t* error) {
    app.tasks.combat = false;
    app.syncEffective();
    persistSettings(loadTaskOptions());
    if (app.onlyTrigger == kCombatId) {
        app.lastSerial = app.jobSerial;
        app.lastJobExit = 1;
        app.exitCode = 1;
        releaseTriggerLease();
        app.onlyTrigger = 0;
        app.syncEffective();
        if (app.headless || app.exitAfterJob) {
            app.detach();
            PostMessageW(app.window, WM_CLOSE, 0, 0);
            return;
        }
    }
    app.detach();
    syncForegroundHook();
    app.refresh();
    app.notify(error);
    refreshIconTip();
}
#endif
void CALLBACK triggerClientExited(void* data,BOOLEAN) {
    const auto saved=*static_cast<Overlay::TriggerLease*>(data);
    PostMessageW(saved.window,kTriggerCallerGone,saved.serial,0);
}
UINT runForwardedTrigger(int id,DWORD caller) {
    const auto* task=std::find_if(std::begin(trayTasks),std::end(trayTasks),[&](const auto& item){return item.id==id;});
    if(task==std::end(trayTasks) || app.onlyTrigger || app.dailyRun.job() || !caller || caller==GetCurrentProcessId())return 0;
    if(!app.hasRequired(components::forTask(id,app.options,app.language)))return 0;
    HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,caller);
    if(!process)return 0;
    std::vector<wchar_t> image(32768),self(32768);DWORD size=static_cast<DWORD>(image.size());
    if(!QueryFullProcessImageNameW(process,0,image.data(),&size) ||
       !GetModuleFileNameW(nullptr,self.data(),static_cast<DWORD>(self.size())) || _wcsicmp(image.data(),self.data())) {
        CloseHandle(process);return 0;
    }
    if(!++app.jobSerial)++app.jobSerial;
    app.lease={app.window,app.jobSerial}; app.triggerClient=process;
    if(!RegisterWaitForSingleObject(&app.triggerWait,process,triggerClientExited,&app.lease,INFINITE,WT_EXECUTEONLYONCE)){
        releaseTriggerLease();return 0;
    }
    app.detach();app.onlyTrigger=id;app.syncEffective();syncForegroundHook();app.refresh();app.updateControls();
    return app.jobSerial;
}
int prepareCli(int jobOrNegativeTrigger) {
    if(app.handingOver || app.maintenancePack>=0 || !jobOrNegativeTrigger || jobOrNegativeTrigger>jobs::runPatrol ||
       app.dailyRun.job() || app.onlyTrigger || app.launcher.pending())return 3;
    components::Mask need{};
    if(jobOrNegativeTrigger>0)need=components::forJob(jobOrNegativeTrigger,app.options,app.language);
    else {
        if(jobOrNegativeTrigger< -10000)return 3;
        const auto id=-jobOrNegativeTrigger;
        auto it=std::find_if(std::begin(trayTasks),std::end(trayTasks),[&](const auto& t){return t.id==id;});
        if(it==std::end(trayTasks))return 3;
        need=components::forTask(id,app.options,app.language);
    }
    app.refreshComponents();
    if(!app.hasRequired(need))return 5;
#if defined(OKAP_STARTER)
    if(need&components::bit(components::PackId::runtime)) {
        base::Resume resume{};resume.paused=app.paused;resume.headless=app.headless;resume.exitAfter=app.exitAfterJob;
        return base::requestTransfer(app.window,resume) ? 2 : 5;
    }
#endif
    return 1;
}

void exportDiagnostics() {
    if(app.exporting.valid()) { app.notify(L"正在导出诊断日志"); return; }
    std::wstring filename;
    const HRESULT chosen = picker::choose(app.window, picker::Kind::archive, i18n::tr(L"导出诊断日志"), filename);
    if (chosen != S_OK) {
        if (chosen != picker::cancelled) app.notify(L"无法开始导出日志");
        return;
    }
    const auto destination = std::filesystem::path(filename);
    try {
        app.exporting=std::async(std::launch::async,[destination] { return diagnostics::exportLogs(files::dataRoot(),destination); });
        SetTimer(app.window,kExportTimer,150,nullptr);
    } catch(const std::exception&) { app.notify(L"无法开始导出日志"); }
}

bool componentInUse(components::PackId id,components::Mask execution) {
    if(components::holdsLease(id))return true;
    if(id==components::PackId::runtime && GetModuleHandleW(L"okap-runtime.dll"))return true;
    return (execution&components::bit(id))!=0;
}

void restoreComponentMenu(int pack) {
    if(app.restoreEditing){
        app.restoreEditing=false;
        if(app.layerMode!=LayerMode::editing)changeLayer(LayerMode::editing);
    }
    if(openCompactManagement(kComponentsRow))
        showTrayComponentActions(components::componentRowId(static_cast<components::PackId>(pack)));
}

void finishComponentChange(int pack,const std::wstring& result) {
    app.maintenancePack=-1;
    if(!app.syncInitialWait())stopJob(L"无法等待游戏窗口",1);
    SendMessageW(app.window,kComponentsChanged,1,0);
#if defined(OKAP_STARTER)
    if(needsRuntime(app.tasks,app.options,app.language,app.installedComponents)) {
        base::Resume resume;
        resume.message=kRestoreComponents;resume.w=static_cast<WPARAM>(pack);
        resume.paused=app.paused;resume.editing=app.restoreEditing || app.layerMode==LayerMode::editing;
        lstrcpynW(resume.feedback,result.c_str(),static_cast<int>(std::size(resume.feedback)));
        if(base::requestTransfer(app.window,resume))return;
    }
#endif
    if(app.restoreEditing)restoreComponentMenu(pack);
    app.refresh();syncForegroundHook();app.notify(result);
}

LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
    if (app.taskbarCreated && message == app.taskbarCreated) {
        app.touchPressButton = 0;
        app.trayRetries = 0;
        publishIcon();
        return 0;
    }
    switch (message) {
        case WM_CREATE: {
            app.window = hwnd;
            constexpr UINT modifiers = MOD_CONTROL | MOD_ALT | MOD_NOREPEAT;
            app.lockKeyReady = !app.headless && RegisterHotKey(hwnd,kLockHotkey,modifiers,VK_F9) != FALSE;
            app.pauseKeyReady = !app.headless && RegisterHotKey(hwnd,kPauseHotkey,modifiers,VK_F11) != FALSE;
            const auto loaded = loadAppSettings();
            app.options = loaded.options;
            app.options.themePack = theme::activePackIndex();
            i18n::selectLanguage(app.options.uiLanguage);
            app.screen.setCaptureMode(loaded.options.captureMode);
            app.applyGeneral();
            app.tasks = loaded.tasks;
            app.language=gameLanguage(nullptr,loaded.options.language);
            app.refreshComponents();
            app.pinned = loaded.pinned;
            app.menuPage = static_cast<PanelPage>(loadMenuPage());
            app.overlayPrefs = loadOverlayPreferences();
            app.layerMode = !app.headless && app.overlayPrefs.enabled ? LayerMode::locked : LayerMode::off;
            app.layer.setPosition(app.overlayPrefs.position);
            if(!app.headless)app.menus.bind(&app,[](void* owner,management::Snapshot& s) {
                const auto& a=*static_cast<Overlay*>(owner);
                s.owner=a.window;s.game=a.layerGame;
                s.installed=a.installedComponents;s.runningGroups=a.runningGroups();
                s.language=static_cast<int>(a.language);s.runningJob=a.dailyRun.job();
                s.captureMode=static_cast<int>(a.options.captureMode);s.uiLanguage=a.options.uiLanguage;
                s.paused=a.paused;s.editing=a.layerMode==LayerMode::editing;
                s.home=a.options.daily.home;s.commission=a.options.daily.commission;s.claim=a.options.daily.claim;
                s.multiAccount=a.options.daily.multi;s.gameAuto=a.options.commission.gameAuto;s.deleteMail=a.options.claim.deleteReadMail;
                s.stage=a.options.commission.stage.c_str();s.executable=a.options.gameExecutable.c_str();s.lookup=i18n::lookup;
            },[](void* owner,const std::wstring& message){static_cast<Overlay*>(owner)->notify(message);});
            SetPropW(hwnd,L"OkAp.JobProtocol",reinterpret_cast<HANDLE>(cliProtocol));
            if(app.onlyTrigger && (components::forTask(app.onlyTrigger,app.options,app.language)&~app.installedComponents)) {
                app.exitCode=5;PostMessageW(hwnd,WM_CLOSE,0,0);return 0;
            }
            if(app.requestedJob) PostMessageW(hwnd,kCliRun,static_cast<WPARAM>(app.requestedJob),app.requestedHours);
            if(app.headless) {
                syncForegroundHook();
                if(!app.requestedJob && app.effective.any()) PostMessageW(hwnd,kForegroundChanged,reinterpret_cast<WPARAM>(GetForegroundWindow()),GetTickCount());
                return 0;
            }
            app.taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
            // The UI may be elevated to match the game, while Explorer is not.
            if (app.taskbarCreated) ChangeWindowMessageFilterEx(hwnd, app.taskbarCreated, MSGFLT_ALLOW, nullptr);
            ChangeWindowMessageFilterEx(hwnd, kTrayCallback, MSGFLT_ALLOW, nullptr);
            ChangeWindowMessageFilterEx(hwnd, kWakeTrayGuide, MSGFLT_ALLOW, nullptr);
            SetPropW(hwnd, L"OkAp.HasTray", reinterpret_cast<HANDLE>(1));
            const UINT dpi = GetDpiForSystem();
            app.icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1),
                IMAGE_ICON, GetSystemMetricsForDpi(SM_CXSMICON, dpi), GetSystemMetricsForDpi(SM_CYSMICON, dpi), 0));
            if (!app.icon) return -1;
            publishIcon();
            if (!app.onlyTrigger && app.options.autoRecordGamePath) {
                if (const auto running = device::findGameWindow(GetForegroundWindow(), {}))
                    recordDetectedGame(running.hwnd);
            }
            syncForegroundHook();
            if (app.layerMode != LayerMode::off || app.effective.any() || app.options.uidBlur)
                PostMessageW(hwnd,kForegroundChanged,reinterpret_cast<WPARAM>(GetForegroundWindow()),GetTickCount());
            return 0;
        }
        case kWakeTrayGuide: {
            if (app.headless || !app.trayReady) return 0;
            POINT pt{};
            if (!GetCursorPos(&pt))
                pt = {static_cast<LONG>(static_cast<INT_PTR>(w)), static_cast<LONG>(static_cast<INT_PTR>(l))};
            triggerTrayGuide(pt, TrayGuideMode::repeatWake, !trayPanelVisible());
            return 0;
        }
        case kPanelTrackingChanged:
            syncForegroundHook();
            return 0;
        case kPanelToggle:
            toggleTask(static_cast<UINT>(w));
            return 0;
        case kEnableInstalledTask:
            for(const auto& task:trayTasks) if(static_cast<WPARAM>(task.id)==w && !(app.effective.*task.enabled)) {
                toggleTask(task.id);break;
            }
            return 0;
        case kComponentsChanged: {
            const auto before=app.effective;
            const auto previousPackages=app.installedComponents;
            app.refreshComponents();
            i18n::selectLanguage(app.options.uiLanguage);
#if defined(OKAP_STARTER)
            if(!w && app.maintenancePack<0 && needsRuntime(app.effective,app.options,app.language,app.installedComponents))
                app.allow(components::bit(components::PackId::runtime));
#endif
            const bool changed=std::any_of(std::begin(trayTasks),std::end(trayTasks),
                [&](const TaskEntry& entry){return before.*entry.enabled!=app.effective.*entry.enabled;});
            if(changed){app.detach();app.refresh();syncForegroundHook();}
            if(previousPackages!=app.installedComponents && app.options.uidBlur)refreshLayer();
            app.updateControls();return 0;
        }
        case kPrepareTextField: {
            const auto id=static_cast<OptionId>(w);
            const auto* spec=optionSpec(id);
            if(!spec || spec->editor!=EditorKind::text || optionLocked(id))return 1;
            return app.allow(components::forField(id,1,app.options,app.language),
                             {kResumeTextField,w,l}) ? 0 : 1;
        }
        case kResumeTextField: {
            const auto id=static_cast<OptionId>(w);
            const auto* spec=optionSpec(id);
            const auto* current=app.options.text(id);
            if(!spec || !current || spec->editor!=EditorKind::text || optionLocked(id) ||
               !app.allow(components::forField(id,1,app.options,app.language),{kResumeTextField,w,l}))return 0;
            if(l==kEditFromTray) {
                if(!trayPanelVisible())openPanel();
                return resumeTrayTextEdit(id);
            }
            return app.layer.resumeTextEdit(id);
        }
        case management::dataChanged:
#if !defined(OKAP_STARTER)
            if((w&management::accountsChanged) && app.accounts)app.accounts->load();
            if((w&management::charactersChanged) && app.characters)app.characters->reload();
#endif
            return 0;
        case management::captureChanged:
            refreshLayer();
            app.refresh();
            return 0;
        case kOpenCharacters:
            if(w==static_cast<WPARAM>(OptionId::CharacterLibrary) && optionLocked(OptionId::CharacterLibrary))return 0;
            if(app.layerMode==LayerMode::editing && !trayPanelVisible()) {
                if(HWND ed=app.layer.editorWindow()) {
                    if(!app.hasRequired(components::forManagement(kCharactersRow,app.language)))return 0;
                    return SendMessageW(ed,kHudManageRow,kCharactersRow,0);
                }
            }
            return openCompactManagement(kCharactersRow);
        case kRestoreComponents:
            restoreComponentMenu(static_cast<int>(w));return 0;
        case kStartMaintenance: {
            if(app.maintenancePack<0 || app.handingOver || components::busyComponent()>=0)return 0;
            const auto id=static_cast<components::PackId>(app.maintenancePack);
            if(openCompactManagement(kComponentsRow))showTrayComponentActions(components::componentRowId(id));
            std::wstring message;
            if(components::beginComponentAction(hwnd,id,app.maintenanceAction,message))app.notify(message);
            else finishComponentChange(static_cast<int>(id),message.empty()?L"组件状态已刷新。":message);
            return 0;
        }
        case kPanelComponentAction: {
            if(app.headless || app.handingOver || w>static_cast<WPARAM>(components::PackId::maps))return FALSE;
            const auto id=static_cast<components::PackId>(w);
            const auto action=static_cast<PanelComponentAction>(l);
            if(app.maintenancePack>=0 && action!=PanelComponentAction::cancel)return FALSE;
            if(!components::canBeginComponentAction(id,action))return FALSE;
            const bool maintaining=components::componentMaintenanceAction(action);
            const auto execution=maintaining && (app.dailyRun.job() || !app.paused)
                ? components::forExecution(app.dailyRun.job(),app.effective,app.options,app.language) : 0u;
            if(maintaining && componentInUse(id,execution)) {
#if !defined(OKAP_STARTER)
                // Keep an independent one-time session, its serial and its completed game actions.
                if(app.dailyRun.job() && !(execution&components::bit(id))) {
                    app.maintenancePack=static_cast<int>(id);
                    app.maintenanceAction=action;
                    app.refreshComponents();
                    app.syncInitialWait();
                    app.detach();
                    if(id==components::PackId::vision){
                        KillTimer(hwnd,kUidTimer);app.uid.reset();
                    } else if(id==components::PackId::maps){
                        if(HWND rm=route::routesWindow()){
                            SendMessageW(rm,WM_CLOSE,0,0);
                            if(IsWindow(rm))return FALSE;
                        }
                    }
                    std::wstring message;
                    if(components::beginComponentAction(hwnd,id,action,message,true)){
                        app.notify(message);return TRUE;
                    }
                    finishComponentChange(static_cast<int>(id),message.empty()?L"组件状态已刷新。":message);
                    return FALSE;
                }
                if(HWND rm=route::routesWindow()){
                    SendMessageW(rm,WM_CLOSE,0,0);
                    if(IsWindow(rm))return FALSE;
                }
                patrol::closePatrolWindow();
                workshop::closeWorkshopWindow();
#endif
                if(!maintenance::handOver(hwnd,{id,action,app.paused,app.layerMode==LayerMode::editing})){
                    app.notify(L"无法重载助手，组件操作未开始。");return FALSE;
                }
                app.handingOver=true;
                if(app.dailyRun.job() || app.onlyTrigger)app.exitCode=3;
                if(app.dailyRun.job())stopJob(nullptr,3);
                app.detach();
                return TRUE;
            }
            std::wstring feedback;
            const bool handled=components::beginComponentAction(hwnd,id,action,feedback);
            if(!feedback.empty())app.notify(feedback);else app.updateControls();
            return handled;
        }
        case kPanelComponentDone: {
            bool success{};std::wstring result;
            const int pack=components::busyComponent();
            if(!components::completeComponentAction(hwnd,static_cast<UINT>(w),success,result))return 0;
            if(success && pack==static_cast<int>(components::PackId::uiLocales))i18n::reloadLanguage(app.options.uiLanguage);
            // Re-read the actual store, including after an unsuccessful repair or a
            // concurrent installer. Completing an install never synthesizes a user click.
            finishComponentChange(pack,result);
            return success;
        }
        case kManageSettings:
            if(w==kComponentsRow || w==kAccountsRow || w==kScheduleRow)return openCompactManagement(static_cast<int>(w));
            if(w==static_cast<WPARAM>(OptionId::AccountList) || w==static_cast<WPARAM>(OptionId::AccountOverrides))
                return optionLocked(static_cast<OptionId>(w))?0:openCompactManagement(kAccountsRow);
            if(w==kCharactersRow)return SendMessageW(hwnd,kOpenCharacters,w,l);
            if(!app.allow(components::forManagement(static_cast<int>(w),app.language),{kManageSettings,w,l}))return 0;
            if(w==kRoutesRow || w==static_cast<WPARAM>(OptionId::RouteManager)) {
#if !defined(OKAP_STARTER)
                if(!route::showRoutesWindow(hwnd,buildRouteCallbacks()))app.notify(L"无法打开路线管理窗口");
#endif
            } else if(w==kPatrolRow || w==static_cast<WPARAM>(OptionId::PatrolManager)) {
#if !defined(OKAP_STARTER)
                if(!patrol::showPatrolWindow(hwnd,buildPatrolCallbacks()))app.notify(L"无法打开巡游管理窗口");
#endif
            } else if(w==kWorkshopRow) {
#if !defined(OKAP_STARTER)
                if(!workshop::showWorkshopWindow(hwnd,buildWorkshopCallbacks()))app.notify(L"无法打开创意工坊窗口");
#endif
            } else if(w==kImportRow) {
#if !defined(OKAP_STARTER)
                if(upstream::importFromUpstream(hwnd)==upstream::ImportResult::applied) {
                    app.detach();
                    resetWatchCache();
                    trackLayerGame(nullptr);
                    const auto loaded=loadAppSettings();
                    app.options=loaded.options;
                    app.tasks=loaded.tasks;
                    app.pinned=loaded.pinned;
                    app.applyGeneral();
                    app.settingsDirty=false;
                    app.language=gameLanguage(nullptr,app.options.language);
                    app.screen.setCaptureMode(app.options.captureMode);
                    app.keys.setSprintOptions(app.options.sprint);
                    i18n::selectLanguage(app.options.uiLanguage);
                    app.refreshComponents();
                    if(app.accounts)app.accounts->load();
                    if(app.characters)app.characters->reload();
                    syncForegroundHook();
                    refreshLayer();
                    app.refresh();
                    app.notify(L"上游配置已导入");
                    refreshIconTip();
                }
#endif
            }
            else if(w==kKeyMappingRow || w==static_cast<WPARAM>(OptionId::KeyMapping)) {
                if(!showKeyMappingWindow(hwnd))app.notify(L"无法打开按键映射窗口");
            }
            else if(w==kExportLogsRow) exportDiagnostics();
            else if(w==static_cast<WPARAM>(OptionId::GameExecutable) || w==static_cast<WPARAM>(OptionId::LaunchGame))
                manageDevice(static_cast<OptionId>(w));
            return 0;
        case kForceCombatKey: {
            if (app.paused || app.dailyRun.job() || app.onlyTrigger || !app.options.combat.forceOnKey ||
                app.keys.sprinting() || app.starClickActive || !app.game)
                return 0;
            if (!app.hasRequired(components::forTask(kCombatId, app.options, app.language)))
                return 0;
            const auto now = realtime::nowMs();
            app.forceCombatUntil = std::max(app.forceCombatUntil, now + 3000);
            if (!app.tasks.combat) {
                app.tasks.combat = true;
                app.syncEffective();
                app.updateControls();
            }
            if (app.scansNeeded()) app.schedule(1);
            return 0;
        }
        case kRunOneTime: return startJob(static_cast<int>(w),true);
        case kCliRun: return l>=0 && l<=12 ? startJob(static_cast<int>(w),false,static_cast<unsigned>(l)) : 0;
        case kCliPrepare: return prepareCli(static_cast<int>(static_cast<INT_PTR>(w)));
        case kRouteAsyncUpdate: {
#if !defined(OKAP_STARTER)
            std::wstring text;
            std::optional<route::Route> doneRoute;
            route::RouteOutcome outcome = route::RouteOutcome::completed;
            {
                std::lock_guard<std::mutex> lock(app.asyncRouteMutex);
                text = app.asyncRouteText;
                outcome = app.asyncRouteOutcome;
                if (w) doneRoute = app.completedRouteResult;
            }
            if (w && (app.dailyRun.job() == jobs::runRoute || app.dailyRun.job() == jobs::runPatrol)) {
                if (app.game && app.game == GetForegroundWindow() && !IsIconic(app.game) && IsWindowVisible(app.game)) {
                    app.schedule(1);
                } else {
                    const std::wstring msg = text;
                    const wchar_t* defMsg = app.dailyRun.job() == jobs::runPatrol ? L"巡游任务已结束" : L"路线任务已结束";
                    stopJob(msg.empty() ? defMsg : msg.c_str(), routeOutcomeExitCode(outcome));
                }
                return 0;
            }
            if (app.dailyRun.job() == jobs::runPatrol) {
                patrol::notifyPatrolWindowJobState(true, text);
            } else {
                route::notifyRoutesWindowJobState(app.dailyRun.job() == jobs::runRoute,
                                                   app.dailyRun.job() == jobs::runRoute && app.dailyRun.isRecordingRoute(),
                                                   L"", text, doneRoute);
            }
#endif
            return 0;
        }
        case kCliTrigger: return runForwardedTrigger(static_cast<int>(w),static_cast<DWORD>(l));
        case kTriggerCallerGone:
            if(app.onlyTrigger && app.triggerClient && app.lease.serial==w) {
                releaseTriggerLease();
                app.lastSerial=app.jobSerial;app.lastJobExit=0;
                app.detach();app.onlyTrigger=0;app.syncEffective();syncForegroundHook();app.refresh();app.updateControls();
            }
            return 0;
        case kCliStatus:
            if(w==app.jobSerial && (app.dailyRun.job() || app.onlyTrigger)) return 0;
            return w==app.lastSerial ? app.lastJobExit+1 : 4;
        case WM_COPYDATA: return changeOptionText(reinterpret_cast<HWND>(w),reinterpret_cast<const COPYDATASTRUCT*>(l));
        case kPanelPageChanged:
            if (w <= static_cast<WPARAM>(PanelPage::manage)) {
                app.menuPage = static_cast<PanelPage>(w);
                return saveMenuPage(static_cast<int>(w));
            }
            return FALSE;
        case kResetTaskOptions:
            return resetTaskOptions(static_cast<TaskGroup>(w));
        case kPanelOption:
            return changeOption(static_cast<OptionId>(w), static_cast<int>(l));
        case kPanelPin: {
            app.pinned = !app.pinned;
            persistSettings(loadTaskOptions());
            app.updateControls();
            return 0;
        }
        case WM_HOTKEY:
            app.touchPressButton = 0;
            if(w==device::kStartStopHotkey && app.general.hotkeyReady()) {
                auto executeStartStop = [&] {
                    bool canLaunch=app.paused && !app.options.gameExecutable.empty() &&
                        !device::findGameWindow(app.game,app.options.gameExecutable);
                    const auto action=device::startStopAction(app.launcher.pending(),app.paused,canLaunch);
                    if(action==device::StartStopAction::cancelLaunch)manageDevice(OptionId::LaunchGame);
                    else if(action!=device::StartStopAction::launchAndResume || beginLaunch({}))togglePause();
                };
                const UINT vk = (app.options.startStopKey >= 1 && app.options.startStopKey <= 4)
                    ? static_cast<UINT>(VK_F9 + app.options.startStopKey - 1) : 0u;
                const bool keyPhysicallyDown = vk && (GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0;
                const bool inGameContext = !app.headless && !app.launcher.pending() &&
                    app.target(GetForegroundWindow());
                if (!keyPhysicallyDown || !inGameContext) {
                    executeStartStop();
                } else {
                    if (app.radialWheel.animating()) app.radialWheel.close();
                    app.radialHoldVk = vk;
                    app.radialPressAt = GetTickCount64();
                    GetCursorPos(&app.radialAnchor);
                    app.radialOpen = false;
                    SetTimer(hwnd, kRadialWheelTimer, 16, nullptr);
                }
            }
            else if (w == kLockHotkey && app.lockKeyReady)
                changeLayer(app.layerMode==LayerMode::editing ? LayerMode::locked : LayerMode::editing);
            else if (w == kPauseHotkey && app.pauseKeyReady) togglePause();
            return 0;
        case kPanelOverlay:
            if (w == 1) {
                changeLayer(app.layerMode == LayerMode::editing ? LayerMode::locked : LayerMode::editing, true, true);
            } else if (w == 2) {
                app.overlayPrefs.position = {};
                app.layer.setPosition({});
                const bool saved = saveOverlayPreferences(app.overlayPrefs);
                if (saved) app.overlayEnabledDirty = false;
                app.layer.setPositionSaveFailed(!saved);
                refreshLayer();
                app.notify(saved ? L"浮层位置已重置" : L"浮层位置保存失败");
            } else {
                changeLayer(app.layerMode == LayerMode::off ? LayerMode::locked : LayerMode::off, true, false);
            }
            return 0;
        case kOverlayLock:
            if (app.layerMode==LayerMode::editing) changeLayer(LayerMode::locked);
            return 0;
        case kOverlayClose:
            changeLayer(LayerMode::off);
            return 0;
        case kOverlayPause: case kPanelPause:
            togglePause();
            return 0;
        case kOverlayMoved: {
            if (app.layerMode != LayerMode::editing || w > 10000 || l < 0 || l > 10000) return 0;
            OverlayPosition position{static_cast<int>(w),static_cast<int>(l)};
            app.overlayPrefs.position = position;
            app.layer.setPosition(position);
            const bool saved = saveOverlayPreferences(app.overlayPrefs);
            if (saved) app.overlayEnabledDirty = false;
            app.layer.setPositionSaveFailed(!saved);
            app.updateControls();
            return saved;
        }
        case kPanelExit:
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return 0;
        case kPanelDeactivating: {
            // Explorer may deactivate the flyout before delivering its select.
            POINT pt{};
            RECT r{};
            if (w || ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) && GetCursorPos(&pt) && trayBounds(r) && PtInRect(&r, pt)))
                app.dismissedOnPress = GetTickCount();
            return 0;
        }
        case kTrayCallback: {
            const UINT event = LOWORD(l);
            if (app.trayV4 && HIWORD(l) != kTrayId) return 0;
            if (!app.trayV4 && w != kTrayId) return 0;
            if (event == WM_LBUTTONDOWN || event == WM_RBUTTONDOWN ||
                event == WM_LBUTTONDBLCLK || event == WM_RBUTTONDBLCLK) {
                const UINT button = (event == WM_LBUTTONDOWN || event == WM_LBUTTONDBLCLK) ? WM_LBUTTONDOWN : WM_RBUTTONDOWN;
                app.touchPressButton = currentTrayDensity() == MenuDensity::touch ? button : 0;
                app.touchPressTime = GetTickCount();
            }
            if (event == WM_LBUTTONDOWN && trayPanelVisible()) app.dismissedOnPress = GetTickCount();
            if (event == (app.trayV4 ? NIN_SELECT : WM_LBUTTONUP) || event == NIN_KEYSELECT) {
                const auto density = event == NIN_KEYSELECT ? MenuDensity::compact : finishTrayPress(WM_LBUTTONDOWN);
                app.touchPressButton = 0;
                const bool dismissed = event != NIN_KEYSELECT && app.dismissedOnPress &&
                    GetTickCount() - app.dismissedOnPress <= GetDoubleClickTime() + 500;
                app.dismissedOnPress = 0;
                if (dismissed || trayPanelVisible()) hideTrayPanel();
                else if (app.trayV4) openPanel(false, POINT{GET_X_LPARAM(w), GET_Y_LPARAM(w)}, density);
                else openPanel(false, {}, density);
            } else if (event == (app.trayV4 ? WM_CONTEXTMENU : WM_RBUTTONUP)) {
                const auto density = finishTrayPress(WM_RBUTTONDOWN);
                app.dismissedOnPress = 0;
                if (!trayPanelVisible()) openPanel(true, {}, density);
            }
            return 0;
        }
        case WM_DISPLAYCHANGE:
            PostMessageW(hwnd, kForegroundTransition, 0, 0);
            break;
        case kForegroundChanged: {
            if(app.general.poll(app.paused)) { PostMessageW(hwnd,WM_CLOSE,0,0);return 0; }
            const HWND candidate = reinterpret_cast<HWND>(w);
            if(!app.headless && !app.onlyTrigger && app.options.autoRecordGamePath && isGameWindow(candidate))
                recordDetectedGame(candidate);
            trayForegroundChanged(candidate, static_cast<DWORD>(l));
            refreshLayer();
            if (app.suspended()) {
                app.refresh();
                maybeArmForegroundSettle(candidate);
                syncForegroundWatch();
                return 0;
            }
            if (app.effective.any() || app.dailyRun.job() || app.game) {
                // A rapid switch away and back still ends the previous attachment.
                if (app.game && app.game != candidate) {
                    app.screen.cancelCursorMove();
                    app.detach();
                }
                app.refresh();
            }
            maybeArmForegroundSettle(candidate);
            syncForegroundWatch();
            return 0;
        }
        case kForegroundTransition: {
            if(app.general.poll(app.paused)) { PostMessageW(hwnd,WM_CLOSE,0,0);return 0; }
            const HWND candidate = reinterpret_cast<HWND>(w);
            if(!app.headless && !app.onlyTrigger && app.options.autoRecordGamePath && isGameWindow(candidate))
                recordDetectedGame(candidate);
            refreshLayer();
            if (app.suspended() || app.effective.any() || app.dailyRun.job() || app.game)
                app.refresh();
            maybeArmForegroundSettle(candidate);
            syncForegroundWatch();
            return 0;
        }
        case kLayerLayout:
            if (reinterpret_cast<HWND>(w) == app.layerGame && app.layerGame) {
                app.layoutQueued = false;
                refreshLayer();
                if (app.suspended() || (app.game && !taskMounted())) app.refresh();
                syncForegroundWatch();
            }
            return 0;
        case WM_TIMER:
            if(w==management::captureTimer) {app.menus.poll(hwnd);return 0;}
            if (w == kScanTimer && app.interval && !app.precise.armed()) { app.scan(); app.updateOptionAccess(); }
            else if(w==device::kSettingsTimer) {
                if(app.general.poll(app.paused))PostMessageW(hwnd,WM_CLOSE,0,0);
            }
            else if(w==kUidTimer) refreshLayer(true);
            else if(w==kLaunchTimer) launchTick();
            else if(w==kJobLimit) { KillTimer(hwnd,kJobLimit); stopJob(L"任务已到达计划时限",1); }
            else if(w==kRoutePollTimer) {
#if !defined(OKAP_STARTER)
                if (app.dailyRun.job() != jobs::runRoute && app.dailyRun.job() != jobs::runPatrol) {
                    KillTimer(hwnd, kRoutePollTimer);
                } else if (app.dailyRun.pollBackgroundRouteFinish()) {
                    KillTimer(hwnd, kRoutePollTimer);
                    if (app.game && app.game == GetForegroundWindow() && !IsIconic(app.game) && IsWindowVisible(app.game))
                        app.schedule(1);
                    else {
                        std::wstring msg;
                        route::RouteOutcome outcome = route::RouteOutcome::completed;
                        {
                            std::lock_guard<std::mutex> lock(app.asyncRouteMutex);
                            msg = app.asyncRouteText;
                            outcome = app.asyncRouteOutcome;
                        }
                        const wchar_t* defMsg = app.dailyRun.job() == jobs::runPatrol ? L"巡游任务已结束" : L"路线任务已结束";
                        stopJob(msg.empty() ? defMsg : msg.c_str(), routeOutcomeExitCode(outcome));
                    }
                }
#endif
            }
            else if(w==kNoticeTimer) { KillTimer(hwnd,kNoticeTimer); app.notice.clear(); app.updateControls(); }
            else if(w==kExportTimer && app.exporting.valid() &&
                    app.exporting.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
                KillTimer(hwnd,kExportTimer);
                try {
                    auto result=app.exporting.get();
                    app.notify(result.ok ? L"诊断日志已导出" : std::wstring(L"导出失败：")+result.error);
                } catch(const std::exception&) { app.notify(L"诊断日志导出失败"); }
            }
            else if(w==kWaitGame && app.initialWaitLeft && !app.paused) {
                app.clearInitialWait();
                if(app.dailyRun.job() && !app.game)stopJob(L"等待游戏超时",1);
            }
            else if (w == kSprintTimer) { app.keyTimer(); app.updateOptionAccess(); }
            else if (w == kRetryTray && !app.trayReady) publishIcon();
            else if (w == kStartupGuideTimer) {
                KillTimer(hwnd, kStartupGuideTimer);
                if (!app.headless && app.trayReady && !trayPanelVisible()) {
                    POINT live{};
                    if (!GetCursorPos(&live)) live = app.startupCursor;
                    triggerTrayGuide(live, TrayGuideMode::coldLaunch, false);
                }
            }
            else if (w == kPruneTrayRegistryTimer) {
                KillTimer(hwnd, kPruneTrayRegistryTimer);
                if (!app.headless && app.trayReady && !app.trayRegistryPruned) {
                    app.trayRegistryPruned = true;
                    pruneCurrentProcessTrayRegistry();
                }
            }
            else if (w == kRadialWheelTimer) {
                const ULONGLONG now = GetTickCount64();
                if (app.radialWheel.animating()) {
                    if (!app.radialWheel.stepClosing(app.effective, app.options, app.commands(), app.paused, now)) {
                        KillTimer(hwnd, kRadialWheelTimer);
                    }
                    return 0;
                }
                const bool down = app.radialHoldVk && (GetAsyncKeyState(static_cast<int>(app.radialHoldVk)) & 0x8000) != 0;
                if (down) {
                    if (!app.radialOpen && now >= app.radialPressAt && now - app.radialPressAt >= 180) {
                        app.radialOpen = app.radialWheel.open(hwnd, app.radialAnchor, app.effective, app.options,
                                                              app.commands(), app.paused);
                    } else if (app.radialOpen) {
                        POINT cur{};
                        if (GetCursorPos(&cur)) {
                            app.radialWheel.updateCursor(cur, app.effective, app.options, app.commands(), app.paused, now);
                        }
                    }
                } else {
                    const bool wasOpen = app.radialOpen;
                    app.radialOpen = false;
                    app.radialHoldVk = 0;
                    if (!wasOpen) {
                        KillTimer(hwnd, kRadialWheelTimer);
                        bool canLaunch = app.paused && !app.options.gameExecutable.empty() &&
                            !device::findGameWindow(app.game, app.options.gameExecutable);
                        const auto action = device::startStopAction(app.launcher.pending(), app.paused, canLaunch);
                        if (action == device::StartStopAction::cancelLaunch) manageDevice(OptionId::LaunchGame);
                        else if (action != device::StartStopAction::launchAndResume || beginLaunch({})) togglePause();
                    } else {
                        const int sel = app.radialWheel.finish(now);
                        if (sel >= 0 && sel < static_cast<int>(std::size(trayTasks))) {
                            const int tid = trayTasks[sel].id;
                            const bool canToggle = (app.effective.*trayTasks[sel].enabled) ||
                                components::missingRow(tid, app.options, app.commands()) == 0;
                            if (canToggle) {
                                toggleTask(tid);
                                app.layer.pulseTask(tid);
                            }
                        }
                        if (!app.radialWheel.animating()) KillTimer(hwnd, kRadialWheelTimer);
                    }
                }
            }
            else if (w == kSettleForeground) stepForegroundSettle();
            else if (w == kWatchForeground) pollForegroundWatch();
            else if (w == kRetryLayerHook) {
                if (wantsVisualMount()) {
                    refreshLayer(true);
                    if (app.suspended() || app.effective.any() || app.dailyRun.job() || app.game) app.refresh();
                } else {
                    KillTimer(hwnd, kRetryLayerHook);
                }
                syncForegroundWatch();
            } else if (w == kRetryHook) {
                if (!app.hook) trayForegroundChanged(GetForegroundWindow(),GetTickCount());
                syncForegroundHook();
                refreshLayer();
                if (app.effective.any() || app.dailyRun.job() || app.layerMode != LayerMode::off || app.game) app.refresh();
            }
            return 0;
        case WM_DESTROY: {
            closeKeyMappingWindow();
            app.general.reset();
#if !defined(OKAP_STARTER)
            app.balloons.close();
            if(HWND rm=route::routesWindow())DestroyWindow(rm);
            patrol::closePatrolWindow();
            workshop::closeWorkshopWindow();
#endif
            releaseTriggerLease();RemovePropW(hwnd,L"OkAp.JobProtocol");
            components::closeManager();
            KillTimer(hwnd, kRadialWheelTimer);
            app.radialWheel.close();
            app.radialOpen = false;
            app.radialHoldVk = 0;
            KillTimer(hwnd,kJobLimit); KillTimer(hwnd,kNoticeTimer); KillTimer(hwnd,kExportTimer); KillTimer(hwnd,kRoutePollTimer);
            app.launcher.cancel(); clearLaunch();
            KillTimer(hwnd,kUidTimer); app.clearInitialWait();
#if !defined(OKAP_STARTER)
            app.uid.reset();
#endif
            app.dailyRun.stop(app.keys,app.screen,app.gameplay,app.ocr);
            if (app.lockKeyReady) UnregisterHotKey(hwnd,kLockHotkey);
            if (app.pauseKeyReady) UnregisterHotKey(hwnd,kPauseHotkey);
            app.layerMode = LayerMode::off;
            trackLayerGame(nullptr);
            app.layer.hide();
            clearForegroundSettle();
            KillTimer(hwnd, kWatchForeground);
            app.watchForegroundArmed = false;
            resetWatchCache();
            hideTrayPanel();
            app.menus.shutdown();
            KillTimer(hwnd, kRetryHook);
            KillTimer(hwnd, kRetryTray);
            KillTimer(hwnd, kStartupGuideTimer);
            KillTimer(hwnd, kPruneTrayRegistryTimer);
            hideTrayGuide();
            unhookForegroundEvents();
            app.detach();
#if !defined(OKAP_STARTER)
            app.ocr.shutdown();
#endif
            if (app.exporting.valid()) {
                try { app.exporting.wait(); } catch (...) {}
                app.exporting = {};
            }
            if (app.trayReady) {
                Shell shell;
                auto data = iconData();
                if (shell.notify) shell.notify(NIM_DELETE, &data);
            }
            if (app.icon) DestroyIcon(app.icon);
            RemovePropW(hwnd, L"OkAp.HasTray");
            PostQuitMessage(app.exitCode);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, message, w, l);
}
int forwardJob(HWND first,const StartOptions& startup) {
    if (reinterpret_cast<INT_PTR>(GetPropW(first, L"OkAp.JobProtocol")) != cliProtocol) {
        i18n::selectLanguage(loadTaskOptions().uiLanguage);
        writeCommandResult(std::wstring(i18n::tr(L"当前已有其他版本的 ok-ap-lite 正在运行，请先退出后再重试。")) + L"\r\n",
                           true, startup.headless);
        return 3;
    }
    DWORD pid{};GetWindowThreadProcessId(first,&pid);
    HANDLE owner=OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    if(!owner)return 1;
    struct Close {HANDLE h;~Close(){CloseHandle(h);}} close{owner};
    AllowSetForegroundWindow(pid);
    const int selection=startup.job ? startup.job : -startup.triggerId;
    const auto deadline=GetTickCount64()+15000;
    HWND target=first;
    for(;;) {
        DWORD current{};DWORD_PTR ready{};
        if(target && GetWindowThreadProcessId(target,&current) && current==pid &&
           reinterpret_cast<INT_PTR>(GetPropW(target,L"OkAp.JobProtocol"))==cliProtocol &&
           SendMessageTimeoutW(target,kCliPrepare,static_cast<WPARAM>(static_cast<INT_PTR>(selection)),0,SMTO_ABORTIFHUNG,2000,&ready)) {
            if(ready==1)break;
            if(ready!=2)return ready==5 ? 5 : 3;
        }
        if(GetTickCount64()>=deadline || WaitForSingleObject(owner,40)!=WAIT_TIMEOUT)return 1;
        target=FindWindowW(kClass,nullptr);
    }
    DWORD_PTR serial{};
    const UINT msg=startup.job ? kCliRun : kCliTrigger;
    const WPARAM id=static_cast<WPARAM>(startup.job ? startup.job : startup.triggerId);
    const LPARAM parameter=startup.job ? startup.timeoutHours : GetCurrentProcessId();
    if(!SendMessageTimeoutW(target,msg,id,parameter,SMTO_ABORTIFHUNG,5000,&serial) || !serial)return 3;
    if(startup.job && !startup.exitAfter && !startup.headless)return 0;
    while(WaitForSingleObject(owner,200)==WAIT_TIMEOUT) {
        DWORD_PTR status{};
        if(!SendMessageTimeoutW(target,kCliStatus,serial,0,SMTO_ABORTIFHUNG,2000,&status))break;
        if(status)return static_cast<int>(status-1);
    }
    DWORD exitCode{};
    return WaitForSingleObject(owner,2000)==WAIT_OBJECT_0 && GetExitCodeProcess(owner,&exitCode) && exitCode==3 ? 3 : 1;
}
// Keep the starter's lazy WinRT usage reference valid through an in-process
// handoff. Release it on returning from the entry point, outside the loader lock.
struct ShutdownCaptureRuntime {
    ~ShutdownCaptureRuntime() { device::shutdownWgcRuntime(); }
};
} // namespace

static int runNativeHost(HINSTANCE instance, PWSTR tail, const lite::base::Resume* resume) {
    auto startup=resume ? lite::StartOptions{} : lite::readCommandLine(tail);
    if(resume) {
        app.paused=resume->paused!=FALSE;
        if(resume->editing)app.restoreEditing=true;
        startup.headless=resume->headless!=FALSE;
        startup.exitAfter=resume->exitAfter!=FALSE;
    } else app.paused=startup.startPaused;
    if(!startup.valid || startup.help || startup.listComponents || !startup.installComponent.empty())
        i18n::selectLanguage(loadTaskOptions().uiLanguage);
    if(!startup.valid || startup.help) { lite::showUsage(!startup.valid,startup.headless); return startup.valid ? 0 : 2; }
    if(startup.listComponents || !startup.installComponent.empty()) {
        const int result=components::command(startup);
        if(result==0 && !startup.installComponent.empty())if(HWND owner=FindWindowW(kClass,nullptr))PostMessageW(owner,kComponentsChanged,0,0);
        return result;
    }
    app.headless=startup.headless;
    app.requestedJob=startup.job;
    app.onlyTrigger=startup.triggerId;
    app.requestedHours=startup.timeoutHours;
    app.exitAfterJob=startup.exitAfter || (startup.headless && startup.job!=0);
    // Menus use native buttons. Leave the IME available to text and account editors.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto mutex=lite::desktopMutexName();
    const bool inherited=resume && resume->singleton;
    HANDLE singleton = inherited ? resume->singleton : CreateMutexW(nullptr,FALSE,mutex.c_str());
    if (!singleton) return 1;
    if (!inherited && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(singleton);
        const bool taskRequest=startup.job || startup.triggerId;
        if(!taskRequest && startup.headless)return 0;
        HWND existing=FindWindowW(kClass,nullptr);
        const auto until=GetTickCount64()+2500;
        while(!existing && GetTickCount64()<until) {
            Sleep(25);existing=FindWindowW(kClass,nullptr);
        }
        if(!existing)return !taskRequest ? 0 : 1;
        if(!taskRequest) {
            if (reinterpret_cast<INT_PTR>(GetPropW(existing, L"OkAp.JobProtocol")) != cliProtocol) {
                i18n::selectLanguage(loadTaskOptions().uiLanguage);
                writeCommandResult(std::wstring(i18n::tr(L"当前已有其他版本的 ok-ap-lite 正在运行，请先退出后再重试。")) + L"\r\n",
                                   true, startup.headless);
                return 3;
            }
            DWORD pid{};
            GetWindowThreadProcessId(existing, &pid);
            if (pid) AllowSetForegroundWindow(pid);
            POINT pt{};
            GetCursorPos(&pt);
            PostMessageW(existing, kWakeTrayGuide, static_cast<WPARAM>(pt.x), static_cast<LPARAM>(pt.y));
            return 0;
        }
        const int code=forwardJob(existing,startup);
        if(code==5) {
            i18n::selectLanguage(loadTaskOptions().uiLanguage);
            writeCommandResult(std::wstring(i18n::tr(L"尚未安装所需组件。请使用 --list-components 或打开「管理 → 功能组件」。")) + L"\r\n",
                               true, startup.headless);
        }
        return code;
    }
    if (!resume && app.maintenancePack < 0) components::cleanupOldVersions();
    if (!app.headless && !app.requestedJob && !app.onlyTrigger) {
        if (!resume && !hasSavedSettingsFile()) {
            GetCursorPos(&app.startupCursor);
            app.wantStartupGuide = true;
        }
        lite::theme::ensureDefaults();
        lite::ensureSettingsGuide();
    }
    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = windowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = kClass;
    if (!RegisterClassW(&windowClass)) return 1;
    // A hidden top-level owner receives Explorer's restart broadcast.
    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kClass, L"ok-ap", WS_POPUP,
        0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (!hwnd) return 1;
    if(!app.paused && device::autoLaunchOnStart(app.options.autoStartGame,startup.job || startup.triggerId,resume!=nullptr)) {
        const auto running=device::findGameWindow(nullptr,app.options.gameExecutable);
        if(running || !app.options.gameExecutable.empty())beginLaunch(running);
    }
    if(resume && resume->message) {
        if(*resume->feedback)app.notify(resume->feedback);
        PostMessageW(hwnd,resume->message,resume->w,resume->l);
    }
    MSG msg{};
    for (;;) {
        const auto wake=app.precise.wait(msg);
        if(wake==lite::realtime::Wake::quit) break;
        if(wake==lite::realtime::Wake::deadline) { app.interval=0; app.scan(); app.updateOptionAccess(); continue; }
        if(wake==lite::realtime::Wake::waitFailed) {
            if(app.interval) { SetTimer(hwnd,kScanTimer,app.interval,nullptr); continue; }
            CloseHandle(singleton); return 1;
        }
        if (HWND editor = app.layer.editorWindow(); editor && (msg.hwnd==editor || IsChild(editor,msg.hwnd)) &&
            IsDialogMessageW(editor,&msg)) continue;
        if (HWND panel = trayPanelWindow(); panel && IsDialogMessageW(panel, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
#if defined(OKAP_STARTER)
    if(!base::carrySingleton(singleton))CloseHandle(singleton);
#else
    CloseHandle(singleton);
#endif
    return static_cast<int>(msg.wParam);
}

#if defined(OKAP_RUNTIME_LIBRARY)
extern "C" __declspec(dllexport) int WINAPI okap_runtime_main_v1(HINSTANCE instance, PWSTR tail,
                                                                 const lite::base::Resume* resume) {
    if(resume && resume->bytes!=sizeof(lite::base::Resume)) return 5;
    const ShutdownCaptureRuntime cleanup;
    return runNativeHost(instance,tail,resume);
}
#else
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR tail, int) {
    int pickerExit{};
    if (lite::picker::dispatch(tail, pickerExit)) return pickerExit;
    const ShutdownCaptureRuntime cleanup;
#if defined(OKAP_STARTER)
    using namespace lite;
    maintenance::Request request;
    HANDLE inherited{};
    const auto maintenanceStart=maintenance::receive(tail,request,inherited);
    if(maintenanceStart==maintenance::Startup::invalid)return 2;
    base::Resume pending;
    const base::Resume* restart=nullptr;
    if(maintenanceStart==maintenance::Startup::ready) {
        app.maintenancePack=static_cast<int>(request.pack);
        app.maintenanceAction=request.action;
        pending.message=kStartMaintenance;pending.paused=request.paused;
        pending.editing=request.editing;pending.singleton=inherited;
        restart=&pending;
    } else {
        const auto startup=readCommandLine(tail);
        if(startup.valid && !startup.help && !startup.listComponents && startup.installComponent.empty() &&
           components::installed(components::PackId::runtime)) {
            const auto prefs=loadAppSettings();
            const auto lang=gameLanguage(nullptr,prefs.options.language);
            const bool advanced=startup.job || (startup.triggerId &&
                (components::forTask(startup.triggerId,prefs.options,lang)&components::bit(components::PackId::runtime))) ||
                (!startup.headless && !startup.triggerId && needsRuntime(prefs.tasks,prefs.options,lang,components::installedMask()));
            if(advanced && base::runtime().load()) return base::runtime().run(instance,tail,nullptr);
        }
    }
    const int result=runNativeHost(instance,tail,restart);
    if(const auto* resume=base::pendingTransfer()) {
        if(!base::releaseWindowClasses(instance)) return 5;
        return base::runtime().run(instance,tail,resume);
    }
    return result;
#else
    return runNativeHost(instance,tail,nullptr);
#endif
}
#endif
