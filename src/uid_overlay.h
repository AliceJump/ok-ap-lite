#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>
#include <memory>

namespace lite {
class UidOverlay {
  public:
    UidOverlay();
    ~UidOverlay();
    UidOverlay(const UidOverlay&) = delete;
    UidOverlay& operator=(const UidOverlay&) = delete;
    // game must be the currently foreground verified client. Passing null hides while retaining its cached patch.
    void update(HWND game, bool enabled, bool inpaint, unsigned intervalMs, std::uint64_t now);
    unsigned nextDelay(std::uint64_t now) const; // 0 when hidden or disabled
    void hide();                                 // keep the last patch for immediate restoration
    void reset();                                // discard geometry, cached pixels, window and processor
    HWND window() const;

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace lite
