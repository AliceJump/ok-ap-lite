#pragma once

#include "vision.h"
#include "device/backends.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace lite {

enum class BindResult { ready, unavailable, wrongAspectRatio, rhythmOnly, capturePending };
enum class ClickResult { posted, skipped, accessDenied };

// Hold one top-down DIB for the largest requested tile. Only the tile being
// examined crosses from the desktop DC into application memory.
class ScreenReader final : public Reader {
public:
    ~ScreenReader() override { release(); }
    ScreenReader() = default;
    ScreenReader(const ScreenReader&) = delete;
    ScreenReader& operator=(const ScreenReader&) = delete;

    BindResult bind(HWND game, bool allowRhythmOnly = false);
    // Login-gate preview only. Desktop BitBlt still needs actual foreground;
    // window-owned backends may inspect the selected non-minimized window.
    // This binding never permits clicks or scrolling.
    BindResult bindForLaunch(HWND game);
    BindResult bindForScreenshot(HWND game);
    BindResult bindToolWindow(HWND game,HWND child,bool requireGameForeground=true);
    void setCaptureMode(device::CaptureMode mode);
    device::CaptureMode activeCaptureMode() const { return backends_.active(); }
    std::optional<double> captureTimeSeconds() const override { return captureTime_; }
    bool stillCurrent() const;
    int clientWidth() const { return client_.cx; }
    int clientHeight() const { return client_.cy; }
    Image read(Rect region) override;
    Image readPhysical(Rect region);
    bool snapshotPhysical(const Snapshot& save) override;
    void releasePixels();
    void release();
    RECT screenRect(Rect region) const;
    bool moveCursor(Point point);
    ClickResult press(Point point);
    bool scroll(Point point, int notches);
    ClickResult releaseButton();
    void finishCursorMove();
    void cancelCursorMove() { originalCursor_.reset(); }

private:
    BindResult bindImpl(HWND game,bool allowRhythmOnly,bool preview,bool allowBackground);
    bool reserve(int width, int height);
    Image copy(Rect output, Rect physical);
    bool transfer(Rect output,Rect physical,HDC destination,std::uint32_t* pixels,int stride);
    HWND game_ = nullptr;
    HWND toolOwner_{};
    DWORD toolOwnerPid_{},toolOwnerThread_{};
    bool toolForeground_{true};
    DWORD pid_{}, thread_{};
    bool referenceAspect_{}, frameReady_{}, previewOnly_{}, allowBackground_{};
    device::CaptureMode requestedMode_{device::CaptureMode::foreground};
    device::WindowBackends backends_;
    std::optional<double> captureTime_;
    POINT origin_{};
    SIZE client_{};
    HDC screen_ = nullptr;
    HDC memory_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ original_ = nullptr;
    std::uint32_t* pixels_ = nullptr;
    int capacityW_ = 0;
    int capacityH_ = 0;
    std::optional<POINT> originalCursor_;
    POINT clickCursor_{};
    struct PressedButton { HWND window; DWORD pid, thread; LPARAM position; };
    std::optional<PressedButton> pressed_;
};

// Rhythm locates its own HUD in the physical client, including letterboxed
// and ultrawide layouts. Other task readers keep their normalized contract.
class PhysicalReader final : public Reader {
public:
    explicit PhysicalReader(ScreenReader& screen) : screen_(screen) {}
    Image read(Rect region) override { return screen_.readPhysical(region); }
    std::optional<double> captureTimeSeconds() const override { return screen_.captureTimeSeconds(); }
private:
    ScreenReader& screen_;
};

bool isGameWindow(HWND window);
enum class CollectionLanguage;
CollectionLanguage gameLanguage(HWND game, int configured);

} // namespace lite
