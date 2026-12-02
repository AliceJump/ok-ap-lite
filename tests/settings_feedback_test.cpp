// Include the real command handlers without starting the tray application.
#include "../src/main.cpp"

#include <cstdio>
#include <cwchar>

namespace {

void requireFeedback(bool ok, const char* why) { if (!ok) throw why; }

struct FeedbackProfile {
    std::wstring root, previous;
    bool hadPrevious{};

    FeedbackProfile() {
        const DWORD size = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
        if (size) {
            previous.resize(size);
            const DWORD used = GetEnvironmentVariableW(L"LOCALAPPDATA", previous.data(), size);
            requireFeedback(used && used < size, "could not preserve profile environment");
            previous.resize(used);
            hadPrevious = true;
        }
        wchar_t temp[MAX_PATH + 1]{}, unique[80]{};
        const DWORD length = GetTempPathW(MAX_PATH, temp);
        requireFeedback(length && length < MAX_PATH, "temp path unavailable");
        std::swprintf(unique, 80, L"OkApSettingsFeedback-%lu-%llu", GetCurrentProcessId(), GetTickCount64());
        root = std::wstring(temp) + unique;
        requireFeedback(CreateDirectoryW(root.c_str(), nullptr) != FALSE, "private profile unavailable");
        if (!SetEnvironmentVariableW(L"LOCALAPPDATA", root.c_str())) {
            RemoveDirectoryW(root.c_str());
            throw "could not isolate profile";
        }
    }

    ~FeedbackProfile() {
        const auto folder = root + L"\\ok-ap-lite";
        RemoveDirectoryW((folder + L"\\settings.ini.tmp").c_str());
        DeleteFileW((folder + L"\\settings.ini.tmp").c_str());
        DeleteFileW((folder + L"\\settings.ini").c_str());
        RemoveDirectoryW((folder + L"\\overlay.ini.tmp").c_str());
        DeleteFileW((folder + L"\\overlay.ini.tmp").c_str());
        DeleteFileW((folder + L"\\overlay.ini").c_str());
        RemoveDirectoryW(folder.c_str());
        RemoveDirectoryW(root.c_str());
        SetEnvironmentVariableW(L"LOCALAPPDATA", hadPrevious ? previous.c_str() : nullptr);
    }
};

LRESULT CALLBACK feedbackHost(HWND window, UINT message, WPARAM w, LPARAM l) {
    // Skip WM_CREATE: it registers hotkeys and publishes the real tray icon.
    if (message == kPanelToggle || message == kPanelPin || message == kPanelOption || message == kOverlayMoved ||
        message == kPrepareTextField || message == kResetTaskOptions || message == WM_COPYDATA)
        return windowProc(window, message, w, l);
    return DefWindowProcW(window, message, w, l);
}

void expectFeedbackTitle(HWND window, const wchar_t* expected, const char* why) {
    wchar_t text[128]{};
    requireFeedback(GetWindowTextW(window, text, 128) > 0 && std::wcscmp(text, expected) == 0, why);
}

void exerciseFeedback(HWND window, const FeedbackProfile& profile) {
    constexpr auto failed = L"ok-ap · 设置保存失败";
    constexpr auto connected = L"ok-ap · 已连接";
    constexpr auto paused = L"ok-ap · 全部任务已暂停";
    constexpr auto waiting = L"ok-ap · 等待游戏";
    app.window = window;
    app.options.star.cooldownMs = 417;
    app.paused = true;
    app.layerMode = LayerMode::off;
    requireFeedback(saveAppSettings({app.options, app.tasks, app.pinned}), "initial settings save failed");
    app.refresh();
    expectFeedbackTitle(window, paused, "initial pause status missing");

    const auto blocked = profile.root + L"\\ok-ap-lite\\settings.ini.tmp";
    requireFeedback(CreateDirectoryW(blocked.c_str(), nullptr) != FALSE, "could not block settings save");
    SendMessageW(window, kPanelToggle, kDialogId, 0);
    SendMessageW(window, kPanelToggle, kPickupId, 0);
    requireFeedback(app.settingsDirty && app.tasks.dialogs && app.tasks.pickup,
                    "failed task saves did not retain pending selections");
    requireFeedback(!loadAppSettings().tasks.any(), "failed save changed on-disk task selections");
    expectFeedbackTitle(window, failed, "task save failure was not displayed");

    // Use the same status publishers as a successful scan and a pause refresh.
    app.connectedCaption();
    requireFeedback(std::wcscmp(app.title, connected) == 0, "connection status was not retained");
    expectFeedbackTitle(window, failed, "connection status hid the unsaved-settings warning");
    app.refresh();
    requireFeedback(std::wcscmp(app.title, paused) == 0, "pause status was not retained");
    expectFeedbackTitle(window, failed, "pause status hid the unsaved-settings warning");

    // An editor awaiting a game takes the waiting branch without binding input
    // or inspecting/capturing the user's foreground game.
    app.paused = false;
    app.layerMode = LayerMode::editing;
    app.refresh();
    requireFeedback(std::wcscmp(app.title, waiting) == 0, "waiting status was not retained");
    expectFeedbackTitle(window, failed, "waiting status hid the unsaved-settings warning");
    requireFeedback(app.settingsDirty && !loadAppSettings().tasks.any(),
                    "status refresh persisted or discarded pending changes");

    app.paused = true;
    app.layerMode = LayerMode::off;
    app.refresh();
    requireFeedback(RemoveDirectoryW(blocked.c_str()) != FALSE, "could not unblock settings save");
    SendMessageW(window, kPanelPin, 0, 0);
    const auto saved = loadAppSettings();
    requireFeedback(!app.settingsDirty && saved.tasks.dialogs && saved.tasks.pickup &&
                    !saved.tasks.star && !saved.tasks.sprint && saved.pinned && saved.options.star.cooldownMs == 417,
                    "pin save failed to persist all pending settings");
    expectFeedbackTitle(window, paused, "successful retry did not restore the current pause status");
    app.paused = false;
    app.layerMode = LayerMode::editing;
    app.refresh();
    expectFeedbackTitle(window, waiting, "status updates stayed blocked after saving recovered");
}

void exerciseExternalOptions(HWND window, const FeedbackProfile& profile) {
    app.paused = true;
    app.layerMode = LayerMode::off;
    app.options = {};
    app.tasks = {};
    app.pinned = app.settingsDirty = false;
    requireFeedback(saveAppSettings({app.options, app.tasks, app.pinned}), "could not reset isolated settings");
    const auto path = profile.root + L"\\ok-ap-lite\\settings.ini";
    auto edit = [&](const wchar_t* key, const wchar_t* value) {
        requireFeedback(WritePrivateProfileStringW(L"StarLink", key, value, path.c_str()) != FALSE,
                        "could not stage an external option edit");
    };

    edit(L"RequireArc", L"0");
    edit(L"HitFrames", L"3");
    SendMessageW(window, kPanelToggle, kStarId, 0);
    auto saved = loadAppSettings();
    requireFeedback(!saved.options.star.requireArc && saved.options.star.hitFrames == 3 && saved.tasks.star &&
                    !app.options.star.requireArc && app.options.star.hitFrames == 3,
                    "task save overwrote or ignored an external hidden option");

    edit(L"MinArea", L"91");
    edit(L"CooldownMs", L"509");
    SendMessageW(window, kPanelPin, 0, 0);
    saved = loadAppSettings();
    requireFeedback(saved.pinned && saved.tasks.star && !saved.options.star.requireArc &&
                    saved.options.star.minArea == 91 && saved.options.star.cooldownMs == 509 && app.options.star.minArea == 91,
                    "pin save overwrote external Star Link options");

    edit(L"RequireArc", L"1");
    edit(L"HitFrames", L"2");
    app.star.streak = 1;
    app.star.targetBox = Rect{907, 478, 30, 30};
    requireFeedback(SendMessageW(window, kPanelOption, static_cast<WPARAM>(OptionId::Green), 0) != 0,
                    "color save failed after an external edit");
    saved = loadAppSettings();
    requireFeedback(!saved.options.star.green && saved.options.star.requireArc && saved.options.star.hitFrames == 2 &&
                    saved.options.star.cooldownMs == 509 && saved.options.star.minArea == 91 &&
                    app.star.streak == 0 && !app.star.targetBox,
                    "color save lost external options or retained stale detection history");

    const auto blocked = profile.root + L"\\ok-ap-lite\\settings.ini.tmp";
    requireFeedback(CreateDirectoryW(blocked.c_str(), nullptr) != FALSE, "could not block mixed settings save");
    edit(L"RequireArc", L"0");
    SendMessageW(window, kPanelToggle, kDialogId, 0);
    SendMessageW(window, kPanelPin, 0, 0);
    requireFeedback(app.settingsDirty && app.tasks.dialogs && !app.pinned,
                    "mixed save failures discarded pending task or pin state");
    edit(L"CooldownMs", L"901");
    requireFeedback(RemoveDirectoryW(blocked.c_str()) != FALSE, "could not unblock mixed settings save");
    requireFeedback(SendMessageW(window, kPanelOption, static_cast<WPARAM>(OptionId::Yellow), 0) != 0,
                    "mixed settings retry failed");
    saved = loadAppSettings();
    requireFeedback(!app.settingsDirty && saved.tasks.dialogs && saved.tasks.star && !saved.pinned &&
                    !saved.options.star.green && !saved.options.star.yellow && !saved.options.star.requireArc &&
                    saved.options.star.cooldownMs == 901 && saved.options.star.minArea == 91,
                    "retry failed to merge pending selections with the latest external options");
}

void exerciseTaskLocks(HWND window) {
    app.layerMode=LayerMode::off;
    app.paused=false;
    app.tasks.pickup=true;
    const auto id=OptionId::CollectMining;
    const int value=!TaskOptions{}.get(id);
    app.options.set(id,value);
    app.syncEffective();
    requireFeedback(saveAppSettings({app.options,app.tasks,app.pinned}),"cannot seed option access test");
    requireFeedback(!SendMessageW(window,kPanelOption,static_cast<WPARAM>(id),!value) &&
        !sendTextOption(window,window,OptionId::MiningRules,L"") &&
        SendMessageW(window,kPrepareTextField,static_cast<WPARAM>(OptionId::MiningRules),0) &&
        !SendMessageW(window,kResetTaskOptions,static_cast<WPARAM>(TaskGroup::collection),0),
        "host accepted a write or installed a dependency for a read-only task");
    app.paused=true;
    requireFeedback(SendMessageW(window,kResetTaskOptions,static_cast<WPARAM>(TaskGroup::starLink),0),
        "host did not reset the selected trigger");
    const auto saved=loadAppSettings();
    requireFeedback(!saved.tasks.star && saved.tasks.pickup && saved.tasks.dialogs &&
        !groupModified(saved.options,TaskGroup::starLink) && saved.options.get(id)==value,
        "task reset affected unrelated settings or failed to save its switch");
}
void exerciseMissingComponents(HWND window,const FeedbackProfile& profile) {
    const auto empty=profile.root+L"\\empty-component-store";
    DWORD priorSize=GetEnvironmentVariableW(L"OKAP_COMPONENT_HOME",nullptr,0);
    std::wstring prior(priorSize,wchar_t{});
    if(priorSize)prior.resize(GetEnvironmentVariableW(L"OKAP_COMPONENT_HOME",prior.data(),priorSize));
    requireFeedback(SetEnvironmentVariableW(L"OKAP_COMPONENT_HOME",empty.c_str())!=FALSE,"choose empty component store");
    app.tasks={};app.paused=true;app.onlyTrigger=0;app.refreshComponents();
    requireFeedback(!app.installedComponents,"unexpected optional dependencies in veto test");
    windowProc(window,kPanelToggle,kCombatId,0);
    windowProc(window,kOpenCharacters,0,0);
    for(int row:{kAccountsRow,kScheduleRow,kImportRow})windowProc(window,kManageSettings,row,0);
    requireFeedback(!windowProc(window,kRunOneTime,lite::jobs::commission,0) &&
        !windowProc(window,kPanelOption,static_cast<WPARAM>(OptionId::CollectNameFilter),1) &&
        windowProc(window,kPrepareTextField,static_cast<WPARAM>(OptionId::PickupRules),kEditFromTray) &&
        !sendTextOption(window,window,OptionId::PickupRules,L"sample"),
        "host accepted an activation or edit with unmet component requirements");
    requireFeedback(!app.tasks.any() && !app.dailyRun.job() && !app.options.collection.filterNames &&
        !trayPanelVisible() && !FindWindowW(L"OkApComponents",nullptr) && !FindWindowW(L"OkApCharacterLibrary",nullptr) &&
        !FindWindowW(L"OkApAccountManager",nullptr) && !FindWindowW(L"OkApScheduleManager",nullptr) && !std::filesystem::exists(empty),
        "a disabled command opened a manager, created components or changed the user's task");
    SetEnvironmentVariableW(L"OKAP_COMPONENT_HOME",priorSize?prior.c_str():nullptr);
    app.refreshComponents();
}

void exercisePositionFeedback(HWND window, const FeedbackProfile& profile) {
    constexpr auto failed = L"ok-ap · 浮层位置保存失败";
    app.tasks = {};
    app.paused = true;
    app.layerMode = LayerMode::editing;
    app.overlayPrefs.enabled = true;
    app.overlayPrefs.position = {1200, 2500};
    app.layer.setPosition(app.overlayPrefs.position);
    app.layer.setPositionSaveFailed(false);
    requireFeedback(saveOverlayPreferences(app.overlayPrefs), "could not save initial overlay position");
    const auto blocked = profile.root + L"\\ok-ap-lite\\overlay.ini.tmp";
    requireFeedback(CreateDirectoryW(blocked.c_str(), nullptr) != FALSE, "could not block overlay position save");
    requireFeedback(SendMessageW(window, kOverlayMoved, 2700, 3900) == 0 && app.layer.positionSaveFailed(),
                    "failed overlay save did not retain its warning");
    const auto old = loadOverlayPreferences();
    requireFeedback(old.position.x == 1200 && old.position.y == 2500,
                    "failed overlay save modified the persisted position");
    app.connectedCaption();
    expectFeedbackTitle(window, failed, "runtime status hid an unsaved overlay position");
    changeLayer(LayerMode::locked);
    requireFeedback(app.layer.positionSaveFailed(), "locking cleared an unsaved overlay position");
    expectFeedbackTitle(window, failed, "locking hid the overlay position warning");
    requireFeedback(RemoveDirectoryW(blocked.c_str()) != FALSE, "could not unblock overlay position save");
    // Disabling writes the complete overlay preferences, including the pending position.
    changeLayer(LayerMode::off);
    const auto saved = loadOverlayPreferences();
    requireFeedback(!app.layer.positionSaveFailed() && !saved.enabled &&
                    saved.position.x == 2700 && saved.position.y == 3900,
                    "successful preference save did not persist and clear the pending position");
    expectFeedbackTitle(window, L"ok-ap · 全部任务已暂停", "overlay recovery lost the current runtime status");
}

void exerciseOverlayEnabledFeedback(HWND window, const FeedbackProfile& profile) {
    constexpr auto failed = L"ok-ap · 浮层偏好保存失败";
    constexpr auto paused = L"ok-ap · 全部任务已暂停";
    app.tasks = {};
    app.paused = true;
    app.layerMode = LayerMode::locked;
    app.overlayPrefs.enabled = true;
    app.overlayPrefs.position = {1200, 2500};
    app.layer.setPosition(app.overlayPrefs.position);
    requireFeedback(saveOverlayPreferences(app.overlayPrefs), "could not save initial overlay enabled preference");
    const auto blocked = profile.root + L"\\ok-ap-lite\\overlay.ini.tmp";
    requireFeedback(CreateDirectoryW(blocked.c_str(), nullptr) != FALSE, "could not block overlay enabled save");

    changeLayer(LayerMode::off);
    requireFeedback(app.overlayEnabledDirty && !app.overlayPrefs.enabled && loadOverlayPreferences().enabled,
                    "failed disable did not retain the unsaved enabled preference");
    requireFeedback(!app.layer.positionSaveFailed(), "failed disable created a position-only warning");
    expectFeedbackTitle(window, failed, "failed disable was not displayed");
    app.connectedCaption();
    expectFeedbackTitle(window, failed, "runtime status hid the unsaved enabled preference");
    togglePause();
    togglePause();
    expectFeedbackTitle(window, failed, "pause changes hid the unsaved enabled preference");
    SendMessageW(window, kPanelPin, 0, 0);
    requireFeedback(!app.settingsDirty && app.overlayEnabledDirty,
                    "settings.ini success cleared an unsaved overlay.ini preference");
    expectFeedbackTitle(window, failed, "settings save hid the unsaved enabled preference");

    // Retry the same disabled value; no enabled transition is available to
    // trigger another write after the first failure changed the in-memory value.
    requireFeedback(RemoveDirectoryW(blocked.c_str()) != FALSE, "could not unblock overlay enabled save");
    changeLayer(LayerMode::off);
    requireFeedback(!app.overlayEnabledDirty && !loadOverlayPreferences().enabled,
                    "same-value retry did not persist the disabled preference");
    expectFeedbackTitle(window, paused, "enabled preference recovery retained a stale warning");

    // A position save writes the complete overlay preferences, so it must also
    // preserve pending enablement on failure and clear both warnings on success.
    requireFeedback(CreateDirectoryW(blocked.c_str(), nullptr) != FALSE, "could not block combined overlay save");
    changeLayer(LayerMode::editing);
    requireFeedback(app.overlayEnabledDirty && !loadOverlayPreferences().enabled,
                    "failed enable did not retain its pending preference");
    requireFeedback(SendMessageW(window, kOverlayMoved, 3400, 4600) == 0 &&
                    app.overlayEnabledDirty && app.layer.positionSaveFailed(),
                    "failed position save cleared a pending enabled preference");
    const auto old = loadOverlayPreferences();
    requireFeedback(!old.enabled && old.position.x == 1200 && old.position.y == 2500,
                    "failed combined save changed the persisted preferences");
    requireFeedback(RemoveDirectoryW(blocked.c_str()) != FALSE, "could not unblock combined overlay save");
    requireFeedback(SendMessageW(window, kOverlayMoved, 3400, 4600) != 0,
                    "combined overlay retry failed");
    const auto saved = loadOverlayPreferences();
    requireFeedback(!app.overlayEnabledDirty && !app.layer.positionSaveFailed() && saved.enabled &&
                    saved.position.x == 3400 && saved.position.y == 4600,
                    "position save did not persist and clear all pending overlay preferences");
    expectFeedbackTitle(window, paused, "combined overlay recovery lost the current runtime status");
}

DWORD WINAPI runFeedback(void* desktop) {
    if (!SetThreadDesktop(static_cast<HDESK>(desktop))) return 1;
    HWND window{};
    DWORD result = 0;
    try {
        FeedbackProfile profile;
        WNDCLASSW wc{};
        wc.lpfnWndProc = feedbackHost;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"OkApSettingsFeedbackHost";
        requireFeedback(RegisterClassW(&wc) != 0, "could not register private host");
        window = CreateWindowW(wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1,
                               nullptr, nullptr, wc.hInstance, nullptr);
        requireFeedback(window != nullptr, "could not create private host");
        exerciseFeedback(window, profile);
        exerciseExternalOptions(window, profile);
        exerciseTaskLocks(window);
        exerciseMissingComponents(window,profile);
        exercisePositionFeedback(window, profile);
        exerciseOverlayEnabledFeedback(window, profile);
    } catch (const char* why) {
        std::fprintf(stderr, "Settings feedback: %s (Win32 %lu)\n", why, GetLastError());
        result = 1;
    }
    app.detach();
    if (app.hook) UnhookWinEvent(app.hook);
    app.hook = nullptr;
    if (window) DestroyWindow(window);
    app.window = nullptr;
    return result;
}

} // namespace

int main() {
    wchar_t name[80]{};
    std::swprintf(name, 80, L"OkApSettingsFeedback-%lu", GetCurrentProcessId());
    HDESK desktop = CreateDesktopW(name, nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop) return 1;
    HANDLE worker = CreateThread(nullptr, 0, runFeedback, desktop, 0, nullptr);
    DWORD result = 1;
    if (worker) {
        WaitForSingleObject(worker, INFINITE);
        GetExitCodeThread(worker, &result);
        CloseHandle(worker);
    }
    CloseDesktop(desktop);
    return static_cast<int>(result);
}
