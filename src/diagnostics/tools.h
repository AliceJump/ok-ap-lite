#pragma once
#include "options.h"
#include "daily/navigation.h"
#include "game_screenshot.h"
#include "device/tool_window.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <memory>

namespace lite::diagnostics {
class Run {
  public:
    explicit Run(std::filesystem::path outputDirectory = {});
    ~Run();
    void start(Tool tool, const Options& options, std::uint64_t now);
    daily::Tick step(daily::Frame& frame, daily::Navigation& nav, std::uint64_t now);
    void acknowledge(bool sent);
    const std::vector<ScreenshotBox>& boxes() const;
    const std::filesystem::path& screenshotFile() const;
    const std::wstring& message() const;

  private:
    struct State;
    std::unique_ptr<State> state_;
};
// Dispatch only the interaction diagnostic's proposed click. All logical coordinates are game-relative.
// The caller can foreground a user-selected game before starting a manual diagnostic.
bool dispatchClick(HWND game, Point point, Method method);
bool dispatchClick(const device::InteractionTarget& captured,Point point,Method method);
class BandOverlay {
  public:
    BandOverlay();
    ~BandOverlay();
    void update(HWND game, const std::vector<ScreenshotBox>& boxes);
    void hide();

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace lite::diagnostics
