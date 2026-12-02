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
        RemoveDirectoryW(folder.c_str());
        RemoveDirectoryW(root.c_str());
        SetEnvironmentVariableW(L"LOCALAPPDATA", hadPrevious ? previous.c_str() : nullptr);
    }
};

LRESULT CALLBACK feedbackHost(HWND window, UINT message, WPARAM w, LPARAM l) {
    // Skip WM_CREATE: it registers hotkeys and publishes the real tray icon.
    if (message == kPanelToggle || message == kPanelPin) return windowProc(window, message, w, l);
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
    app.options.cooldownMs = 417;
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
                    !saved.tasks.star && !saved.tasks.sprint && saved.pinned && saved.star.cooldownMs == 417,
                    "pin save failed to persist all pending settings");
    expectFeedbackTitle(window, paused, "successful retry did not restore the current pause status");
    app.paused = false;
    app.layerMode = LayerMode::editing;
    app.refresh();
    expectFeedbackTitle(window, waiting, "status updates stayed blocked after saving recovered");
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
