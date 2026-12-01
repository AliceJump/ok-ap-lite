#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>

namespace lite {
inline constexpr UINT_PTR kSprintTimer = 0x4151;

// Timing shared by pickup and sprint. All callbacks run on the host's UI
// thread. The injectable port lets the tests advance time without sending keys.
class KeyPort {
public:
    virtual bool allowed() const = 0;
    virtual bool keyDown(int vk) const = 0;
    virtual bool emitKey(WORD vk, bool down) = 0;
    virtual void releasePickup() = 0;
protected:
    ~KeyPort() = default;
};

class KeySequence {
public:
    // bit 1 = left, bit 2 = right. True only suppresses a Shift event already
    // balanced by our temporary release in the game.
    bool shift(KeyPort& port, unsigned bit, bool down, std::uint64_t now);
    bool pickup(KeyPort& port, std::uint64_t now);
    void advance(KeyPort& port, std::uint64_t now);
    void clear(KeyPort& port);
    void ignoreHeld(unsigned mask) { held_ = mask; }
    bool holding(unsigned bit) const { return (held_ & bit) != 0; }
    bool inSprintGap() const { return gap_ && held_ && (released_ & held_) == held_; }
    std::uint64_t nextDue() const;
private:
    unsigned held_{}, released_{};
    bool gap_{};
    std::uint64_t sprintAt_{}, fUpAt_{};
};

class GameKeys final : private KeyPort {
public:
    GameKeys() = default;
    ~GameKeys() { detach(); }
    GameKeys(const GameKeys&) = delete;
    GameKeys& operator=(const GameKeys&) = delete;

    // game must already have passed isGameWindow. A failed sprint hook
    // leaves the validated game available for pickup.
    bool bind(HWND timerOwner, HWND game, bool sprintEnabled);
    bool pickup();
    bool inSprintGap() const { return sequence_.inSprintGap(); }
    void onTimer();
    void detach();

private:
    static LRESULT CALLBACK keyboardEvent(int code, WPARAM message, LPARAM data);
    bool matchesTarget() const;
    bool allowed() const override;
    bool keyDown(int vk) const override;
    bool emitKey(WORD vk, bool down) override;
    void releasePickup() override;
    bool schedule();

    HWND owner_{}, game_{};
    DWORD pid_{}, thread_{};
    HHOOK hook_{};
    KeySequence sequence_{};
    std::uint64_t armedAt_{};
    WORD pickupScan_{};
};
} // namespace lite
