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

    bool show(HWND owner, HWND game, bool editing, const TaskSwitches& tasks, const StarOptions& options,
              bool paused, bool lockKeyAvailable, bool pauseKeyAvailable);
    void hide();
    void setPosition(OverlayPosition position);
    void setStatus(const wchar_t* title);
    void update(const TaskSwitches& tasks, const StarOptions& options, bool paused,
                bool lockKeyAvailable, bool pauseKeyAvailable);
    bool owns(HWND window) const;
    HWND editorWindow() const;

private:
    struct View;
    std::unique_ptr<View> view_;
    OverlayPosition position_{};
    std::wstring status_;
};
} // namespace lite
