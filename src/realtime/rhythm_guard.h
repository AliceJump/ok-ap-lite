#pragma once

#include "wake.h"
#include <memory>

namespace lite::realtime {

struct Target {
    HWND window{};
    DWORD pid{}, thread{};
};

// A port must remain alive through stop(). Only the worker sends or releases
// A/D. Its ledger never waits for the potentially suspended capture thread.
class NotePort {
  public:
    virtual bool focused(Target target) const = 0;
    virtual WORD down(Target target, WORD vk) = 0; // accepted scan, or zero
    virtual void up(Target target, WORD vk, WORD scan) = 0;
    virtual ~NotePort() = default;
};
NotePort& windowsNotes();

class RhythmGuard {
  public:
    RhythmGuard();
    ~RhythmGuard();
    RhythmGuard(const RhythmGuard&) = delete;
    RhythmGuard& operator=(const RhythmGuard&) = delete;
    // Frame time is the latest real capture, even when the player is polling
    // a predicted deadline. mask bit 0/1 correspond to A/D.
    bool apply(Target target, unsigned mask, std::uint64_t frameTime, NotePort& port = windowsNotes());
    void stop();
    bool active() const { return static_cast<bool>(session_); }

  private:
    struct Impl;
    std::unique_ptr<Impl> session_;
};

} // namespace lite::realtime
