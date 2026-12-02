#pragma once

#include "vision.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace lite {

enum class BindResult { ready, unavailable, wrongAspectRatio };
enum class ClickResult { posted, skipped, accessDenied };

// Hold one top-down DIB for the largest requested tile. Only the tile being
// examined crosses from the desktop DC into application memory.
class ScreenReader final : public Reader {
public:
    ~ScreenReader() override { release(); }
    ScreenReader() = default;
    ScreenReader(const ScreenReader&) = delete;
    ScreenReader& operator=(const ScreenReader&) = delete;

    BindResult bind(HWND game);
    bool stillCurrent() const;
    int clientHeight() const { return client_.cy; }
    Image read(Rect region) override;
    void release();
    RECT screenRect(Rect region) const;
    ClickResult press(Point point);
    ClickResult releaseButton();
    void finishCursorMove();
    void cancelCursorMove() { originalCursor_.reset(); }

private:
    bool reserve(int width, int height);
    HWND game_ = nullptr;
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

bool isGameWindow(HWND window);

} // namespace lite
