#pragma once

#include "tray_panel.h"
#include "overlay_preferences.h"
#include <memory>
#include <string>

namespace lite {
inline constexpr UINT kOverlayLock = WM_APP + 24, kOverlayPause = WM_APP + 25, kOverlayClose = WM_APP + 26;
inline constexpr UINT kOverlayMoved = WM_APP + 28;

class GameOverlay {
public:
    GameOverlay();
    ~GameOverlay();
    GameOverlay(const GameOverlay&) = delete;
    GameOverlay& operator=(const GameOverlay&) = delete;

    bool show(HWND owner, HWND game, bool editing, const TaskSwitches& tasks, const TaskOptions& options,
              bool paused, bool lockKeyAvailable, bool pauseKeyAvailable, PanelCommands commands = {});
    void hide();
    void setPosition(OverlayPosition position);
    // Clear only after an overlay.ini write that includes the current position.
    void setPositionSaveFailed(bool failed);
    bool positionSaveFailed() const { return positionSaveFailed_; }
    void setSettingsSaveFailed(bool failed);
    void setStatus(const wchar_t* title);
    void update(const TaskSwitches& tasks, const TaskOptions& options, bool paused, bool lockKeyAvailable,
                bool pauseKeyAvailable, PanelCommands commands = {});
    void pulseTask(int taskId, COLORREF tint = CLR_INVALID);
    void showTransientBadge(const wchar_t* text, COLORREF dotColor = CLR_INVALID, ULONGLONG holdMs = 1800);
    void onUserTaskInteraction(int focusedTaskId = 0);
    bool owns(HWND window) const;
    HWND editorWindow() const;
    bool resumeTextEdit(OptionId id);

private:
    struct View;
    std::unique_ptr<View> view_;
    OverlayPosition position_{};
    bool positionSaveFailed_{};
    bool settingsSaveFailed_{};
    std::wstring status_;
    ULONGLONG lastMixedReasonPopAt_{};
};
} // namespace lite
